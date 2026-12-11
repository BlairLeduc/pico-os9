/* main.c — M6 PicoCalc interactive OS-9 Level 2 runtime (design.md §7 M6).
 *
 * Core 0:
 *   - Configures explicit core voltage rail & clocks (HW §3), verifies Plus 2
 *     8 MB QSPI PSRAM (HW §2.4) and carrier 8 MB SPI PSRAM (HW §8 #1).
 *   - Runs the native ARM OS-9 Level 2 kernel (os9_kernel_t + os9_io_t +
 *     os9_win_mgr_t) backed by 8 MB QSPI PSRAM (1,024 x 8 KB physical blocks),
 *     with /h0, /d0../d3, /r0 (8 MB carrier PSRAM), /sd (FAT32 DT.PCF),
 *     /term + /w + /w1../w7 (WindInt/GrfDrv + PicoCalc native graphics),
 *     /pipe, and /nil.
 *   - NEVER calls printf() after Core 1 starts (uses log_printf() ring only).
 *
 * Core 1:
 *   - Owns ST7365P 320x320 LCD (spi1 DMA), STM32 southbridge (i2c1), SD card
 *     + FatFs (spi0), DS3231 RTC (i2c0), and UART0 log drain exclusively.
 *   - Presents whichever window is active in s_win_mgr (text or graphics,
 *     CoCo 3 STy 1..8 or PicoCalc STy 16..22) plus the toggleable 10 px
 *     status bar via coalesced dirty-row/band RGB565 DMA blits.
 *   - Services Core 0 SD RBF sector and FAT32 /sd RPCs with lowest latency.
 *   - NEVER calls sleep_us()/sleep_ms() (HW §9.7): uses busy_wait_us_32().
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hardware/sync.h"
#include "hardware/timer.h"
#include "hardware/watchdog.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "audio.h"
#include "board.h"
#include "calendar.h"
#include "carrier_psram.h"
#include "config.h"
#include "console_fb.h"
#include "kbd.h"
#include "lcd.h"
#include "log.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_keymap.h"
#include "os9_win.h"
#include "pico_os9_version.h"
#include "rtc.h"
#include "sd_blk.h"
#include "sd_pcf.h"
#include "serial_t1.h"
#include "southbridge.h"

/* ---- Shared boot telemetry & inter-core state ------------------------- */

static board_info_t         g_board;
static board_psram_t        g_qspi_psram;
static carrier_psram_info_t g_carrier;
static bool                 g_clocks_ok;
static bool                 g_soft_reboot;
static sd_blk_boot_t        g_sd_boot;

static volatile bool   g_core1_ready;
static volatile int8_t g_req_bkl_delta = 0;    /* -1 / +1 backlight step    */
static volatile bool   g_req_reboot    = false;
static volatile bool   g_core1_halted  = false;

static volatile uint16_t g_free_kb = 0u;

/* ---- Core 0: static OS-9 kernel, I/O manager & multi-window manager --- */

static os9_kernel_t  s_kernel;
static os9_io_t      s_io;
static os9_win_mgr_t s_win_mgr;
static os9_rbf_vol_t s_rbf_vols[SD_BLK_MAX_SLOTS];
static os9_rbf_vol_t s_r0_vol;
static os9_pcf_vol_t s_sd_vol;
static os9_scf_dev_t s_t1_dev;
static os9_keymap_t  s_keymap;

static void on_audio_bell(void *ctx) {
    (void)ctx;
    audio_bell();
}

static void on_audio_tone(void *ctx, uint8_t vol, uint8_t dur_ticks, uint16_t pitch) {
    (void)ctx;
    audio_tone(vol, dur_ticks, pitch);
}

static void on_kernel_stime(os9_kernel_t *k, const os9_time_t *t, void *ctx) {
    (void)k;
    (void)ctx;
    if (t == NULL) return;
    os9_calendar_t cal = {
        .year   = (uint16_t)(1900u + (uint16_t)t->year),
        .month  = t->month,
        .day    = t->day,
        .hour   = t->hour,
        .minute = t->min,
        .second = t->sec,
    };
    if (os9_calendar_valid(&cal) && cal.year >= 2000u) {
        rtc_request_set_secs((uint32_t)os9_calendar_to_secs(&cal));
    }
}

/* Hardware spinlock protecting structural window surface alloc/free vs Core 1
 * scanline rendering (never disables IRQs; never held across SPI DMA!). */
static spin_lock_t *s_win_lock = NULL;

static void win_lock_cb(void *ctx) {
    (void)ctx;
    if (s_win_lock != NULL) {
        spin_lock_unsafe_blocking(s_win_lock);
    }
}

static void win_unlock_cb(void *ctx) {
    (void)ctx;
    if (s_win_lock != NULL) {
        spin_unlock_unsafe(s_win_lock);
    }
}

static void win_puts_os9(os9_win_t *w, const char *s) {
    while (*s) {
        if (*s == '\n') {
            (void)os9_win_put_byte(w, NULL, 0x0Du);
            (void)os9_win_put_byte(w, NULL, 0x0Au);
        } else {
            (void)os9_win_put_byte(w, NULL, (uint8_t)*s);
        }
        s++;
    }
}

/* ---- Core 1: LCD multi-window presenter & peripheral owner ------------ */

static uint16_t s_line_buf[2][OS9_PANEL_W];
static uint8_t  s_backlight  = 160u;
static uint8_t  s_bat_pct    = 0xFFu;
static bool     s_bat_chg    = false;

static void build_status_info(os9_win_status_info_t *st) {
    os9_calendar_t cal;
    os9_calendar_from_secs((int64_t)g_clock.secs, &cal);
    st->battery_pct = s_bat_pct;
    st->charging    = s_bat_chg;
    st->hour        = cal.hour;
    st->minute      = cal.minute;
    st->free_kb     = g_free_kb;
}

static void lcd_blit_span(const os9_win_status_info_t *st, uint16_t y0, uint16_t h) {
    if (y0 >= OS9_PANEL_H || h == 0u) return;
    if (y0 + h > OS9_PANEL_H) h = (uint16_t)(OS9_PANEL_H - y0);
    lcd_blit_begin(0u, y0, OS9_PANEL_W, h);
    for (uint16_t dy = 0; dy < h; dy++) {
        uint16_t *buf = s_line_buf[dy & 1u];
        os9_win_render_panel_scanline(&s_win_mgr, st, (uint16_t)(y0 + dy), buf);
        lcd_blit_row(buf, OS9_PANEL_W);
    }
    lcd_blit_end();
}

static bool lcd_flush_active_window(void) {
    bool     is_text      = false;
    bool     full         = false;
    bool     status_dirty = false;
    uint32_t dirty = os9_win_consume_dirty(&s_win_mgr, &is_text, &full, &status_dirty);
    if (!full && !status_dirty && dirty == 0u) {
        return false;
    }

    os9_win_status_info_t st;
    build_status_info(&st);

    if (full) {
        lcd_blit_span(&st, 0u, OS9_PANEL_H);
        return true;
    }

    bool status_on = s_win_mgr.status_bar;
    uint16_t content_h = status_on ? (uint16_t)(OS9_PANEL_H - OS9_STATUS_BAR_H)
                                   : (uint16_t)OS9_PANEL_H;

    if (dirty != 0u) {
        if (is_text) {
            /* Compute vertical text offset for centered CoCo 3 240px text vs full 310/320px. */
            win_lock_cb(NULL);
            const os9_win_t *w = &s_win_mgr.wins[s_win_mgr.active_win % OS9_MAX_WINDOWS];
            uint16_t gh   = w->text.font ? w->text.font->height : 10u;
            uint8_t  rows = w->text.rows;
            win_unlock_cb(NULL);

            uint16_t text_h = (uint16_t)rows * gh;
            uint16_t y_off  = (text_h < content_h) ? (uint16_t)((content_h - text_h) / 2u) : 0u;

            /* Coalesce adjacent dirty text rows into contiguous DMA spans. */
            uint8_t r = 0u;
            while (r < rows) {
                if (!(dirty & (1u << r))) {
                    r++;
                    continue;
                }
                uint8_t r0 = r;
                while (r < rows && (dirty & (1u << r))) {
                    r++;
                }
                uint16_t y0 = (uint16_t)(y_off + (uint16_t)r0 * gh);
                uint16_t h  = (uint16_t)((uint16_t)(r - r0) * gh);
                if (y0 < content_h) {
                    if (y0 + h > content_h) h = (uint16_t)(content_h - y0);
                    lcd_blit_span(&st, y0, h);
                }
            }
        } else {
            /* Coalesce adjacent dirty 16-pixel graphics bands into contiguous DMA spans. */
            uint8_t b = 0u;
            while (b < 20u) {
                if (!(dirty & (1u << b))) {
                    b++;
                    continue;
                }
                uint8_t b0 = b;
                while (b < 20u && (dirty & (1u << b))) {
                    b++;
                }
                uint16_t y0 = (uint16_t)b0 * 16u;
                uint16_t h  = (uint16_t)(b - b0) * 16u;
                if (y0 < content_h) {
                    if (y0 + h > content_h) h = (uint16_t)(content_h - y0);
                    lcd_blit_span(&st, y0, h);
                }
            }
        }
    }

    if (status_dirty && status_on) {
        lcd_blit_span(&st, (uint16_t)(OS9_PANEL_H - OS9_STATUS_BAR_H), OS9_STATUS_BAR_H);
    }
    return true;
}

static void boot_banner_printf(os9_console_fb_t *fb, uint8_t fg, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void boot_banner_printf(os9_console_fb_t *fb, uint8_t fg, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    os9_cfb_set_color(fb, fg, 0u);
    os9_cfb_puts(fb, buf);
}

static void apply_backlight_delta(int8_t delta) {
    int val = (int)s_backlight + (int)delta * 16;
    if (val < 16)  val = 16;
    if (val > 240) val = 240;
    uint8_t reply[2];
    if (sb_write(SB_REG_BKL, (uint8_t)val, reply) == SB_OK) {
        s_backlight = (uint8_t)val;
    }
}

static void core1_main(void) {
    /* Core 1 NEVER calls sleep_us/sleep_ms (HW §9.7): use busy_wait_us_32. */
    uint32_t lcd_hz = lcd_init();
    uint32_t sb_hz  = sb_init();
    board_temp_init();
    int temp_c = board_temp_c();

    uint8_t sb_ver[2] = { 0, 0 };
    uint8_t sb_bat[2] = { 0, 0 };
    uint8_t sb_bkl[2] = { 0, 0 };
    sb_status_t sb_ver_st = sb_read(SB_REG_VER, sb_ver);
    sb_status_t sb_bat_st = sb_read(SB_REG_BAT, sb_bat);
    if (sb_bat_st == SB_OK) {
        s_bat_pct = (uint8_t)(sb_bat[1] & 0x7Fu);
        s_bat_chg = (sb_bat[1] & 0x80u) != 0u;
    }
    if (sb_read(SB_REG_BKL, sb_bkl) == SB_OK && sb_bkl[1] >= 16u && sb_bkl[1] <= 240u) {
        s_backlight = sb_bkl[1];
    }

    rtc_source_t rtc_src = rtc_init();
    os9_calendar_t now_cal;
    os9_calendar_from_secs((int64_t)g_clock.secs, &now_cal);

    sd_blk_core1_init(&g_sd_boot);
    sd_pcf_core1_init();

    /* Drain any stale pre-boot key events from the southbridge FIFO (HW §6.1). */
    (void)kbd_poll();

    log_core1("  lcd          : ST7365P 320x320 RGB565, spi1=%lu Hz (multi-win M6)\n",
              (unsigned long)lcd_hz);
    log_core1("  southbridge  : i2c1=%lu Hz ver_st=%d ver=0x%02X bat_st=%d bat=%u%%%s bkl=%u\n",
              (unsigned long)sb_hz, (int)sb_ver_st, sb_ver[1],
              (int)sb_bat_st, (unsigned)(sb_bat[1] & 0x7Fu),
              (sb_bat[1] & 0x80u) ? " chg" : "", (unsigned)s_backlight);
    log_core1("  rtc          : %s (%04u-%02u-%02u %02u:%02u:%02u UTC)\n",
              (rtc_src == RTC_DS3231) ? "DS3231" : "none",
              now_cal.year, now_cal.month, now_cal.day,
              now_cal.hour, now_cal.minute, now_cal.second);
    log_core1("  sd card      : det=%d init=%d hc=%d spi0=%lu Hz fat=%d\n",
              (int)g_sd_boot.card_present, g_sd_boot.sd_status,
              (int)g_sd_boot.sd_hc, (unsigned long)g_sd_boot.sd_hz,
              g_sd_boot.fat_rc);
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        if (g_sd_boot.slots[i].mounted) {
            log_core1("  disk slot %u  : %s (%lu sectors%s)\n",
                      i, g_sd_boot.slots[i].path,
                      (unsigned long)g_sd_boot.slots[i].total_sectors,
                      g_sd_boot.slots[i].read_only ? ", ro" : "");
        }
    }
    log_core1("  die temp     : ~%d C\n", temp_c);

    /* Render initial boot banner into /term (Window 0) before releasing Core 0. */
    os9_console_fb_t *fb0 = &s_win_mgr.wins[0].text;
    os9_cfb_set_color(fb0, 11u, 1u);
    os9_cfb_puts(fb0, " pico-os9 ");
    os9_cfb_puts(fb0, PICO_OS9_VERSION);
    while (fb0->cx < fb0->cols && fb0->cy == 0u) os9_cfb_putc(fb0, ' ');

    boot_banner_printf(fb0, 7u, "%s %luMHz  RAM:%luKB  /r0:%luKB  Bat:%u%%\n",
                       g_board.chip,
                       (unsigned long)(g_board.clk_sys_hz / 1000000u),
                       (unsigned long)(g_qspi_psram.ok ? (g_qspi_psram.bytes / 1024u) : 0u),
                       (unsigned long)(g_carrier.ok ? (g_carrier.bytes / 1024u) : 0u),
                       (unsigned)(sb_bat[1] & 0x7Fu));
    if (g_sd_boot.slots[0].mounted) {
        boot_banner_printf(fb0, 10u, "/h0:%s  /sd:%s\n",
                           g_sd_boot.slots[0].path,
                           (g_sd_boot.fat_rc == 0) ? "FAT32" : "off");
    } else {
        boot_banner_printf(fb0, 12u, "/h0: NOT FOUND (SD det=%d fat=%d)\n",
                           (int)g_sd_boot.card_present, g_sd_boot.fat_rc);
    }
    boot_banner_printf(fb0, 8u, "Alt+1..8/Tab:Win  Alt+F1..4:Font  Alt+S:Bar\n");
    os9_cfb_set_color(fb0, 15u, 0u);
    s_win_mgr.panel_dirty = true;
    (void)lcd_flush_active_window();

    __dmb();
    g_core1_ready = true;

    uint64_t next_kbd_us   = time_us_64() + 25000u;
    uint64_t next_rtc_us   = time_us_64() + 1000000u;
    uint64_t next_bat_us   = time_us_64() + 10000000u;
    uint64_t last_flush_us = time_us_64();
    uint8_t  last_minute   = now_cal.minute;
    uint16_t last_free_kb  = g_free_kb;

    for (;;) {
        /* 1. Clean reboot gate: stop all SD/I2C activity before watchdog reset (HW §6.1). */
        if (g_req_reboot) {
            (void)rtc_core1_service_set();
            uint64_t drain_end = time_us_64() + 10000u; /* bounded 10 ms drain */
            while (serial_t1_core1_poll() && time_us_64() < drain_end) {}
            sd_pcf_core1_shutdown();
            sd_blk_core1_shutdown();
            log_pump();
            __dmb();
            g_core1_halted = true;
            for (;;) {
                tight_loop_contents();
            }
        }

        /* 2. Lowest-latency service for Core 0 SD block, FAT32 /sd, and RTC write RPCs. */
        bool busy = false;
        while (sd_blk_core1_poll() || sd_pcf_core1_poll()) {
            busy = true;
        }
        if (rtc_core1_service_set()) {
            s_win_mgr.status_dirty = true;
            busy = true;
        }

        /* 3. Drain /t1 serial TX & UART debug log ring. */
        if (serial_t1_core1_poll()) {
            busy = true;
        }
        log_pump();

        /* 4. Handle backlight requests from Core 0 hotkeys. */
        int8_t bkl_delta = g_req_bkl_delta;
        if (bkl_delta != 0) {
            g_req_bkl_delta = 0;
            apply_backlight_delta(bkl_delta);
            busy = true;
        }

        /* 5. Coalesced ~60 Hz LCD flush of active window & status bar. */
        uint64_t now = time_us_64();
        if ((now - last_flush_us) >= 16000u || s_win_mgr.panel_dirty) {
            if (lcd_flush_active_window()) {
                last_flush_us = time_us_64();
                busy = true;
            }
        }

        /* 6. Periodic southbridge keyboard poll (40 Hz), RTC sync (1 Hz), battery (0.1 Hz). */
        now = time_us_64();
        if (now >= next_kbd_us) {
            next_kbd_us = now + 25000u;
            (void)kbd_poll();
            busy = true;
        }
        if (now >= next_rtc_us) {
            next_rtc_us = now + 1000000u;
            rtc_poll();
            os9_calendar_t c;
            os9_calendar_from_secs((int64_t)g_clock.secs, &c);
            uint16_t cur_free = g_free_kb;
            if (c.minute != last_minute || cur_free != last_free_kb) {
                last_minute  = c.minute;
                last_free_kb = cur_free;
                s_win_mgr.status_dirty = true;
            }
        }
        if (now >= next_bat_us) {
            next_bat_us = now + 10000000u;
            uint8_t bat[2] = { 0, 0 };
            if (sb_read(SB_REG_BAT, bat) == SB_OK) {
                uint8_t pct = (uint8_t)(bat[1] & 0x7Fu);
                bool    chg = (bat[1] & 0x80u) != 0u;
                if (pct != s_bat_pct || chg != s_bat_chg) {
                    s_bat_pct = pct;
                    s_bat_chg = chg;
                    s_win_mgr.status_dirty = true;
                }
            }
        }

        if (!busy) {
            busy_wait_us_32(100);
        }
    }
}

/* ---- Core 0: OS-9 Kernel Helpers & Hotkey Dispatch -------------------- */

static void init_os9_clock_from_rtc(os9_kernel_t *k) {
    if (g_clock.secs == 0u) return;
    os9_calendar_t cal;
    os9_calendar_from_secs((int64_t)g_clock.secs, &cal);
    os9_time_t t;
    memset(&t, 0, sizeof(t));
    t.year  = (uint8_t)((cal.year >= 1900u) ? (cal.year - 1900u) : 126u);
    t.month = cal.month;
    t.day   = cal.day;
    t.hour  = cal.hour;
    t.min   = cal.minute;
    t.sec   = cal.second;
    os9_kernel_set_time(k, &t);
}

static void flush_all_rbf_vols(void) {
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        if (s_rbf_vols[i].mounted && s_rbf_vols[i].dev.flush != NULL) {
            s_rbf_vols[i].dev.flush(s_rbf_vols[i].dev.ctx);
        }
    }
}

static void trigger_clean_reboot(void) {
    log_printf("os9: clean reboot requested (Ctrl+Alt+Del)\n");
    audio_shutdown();
    flush_all_rbf_vols();
    __dmb();
    g_req_reboot = true;
    while (!g_core1_halted) {
        tight_loop_contents();
    }
    busy_wait_ms(20);
    watchdog_reboot(0u, 0u, 50u);
    for (;;) {
        tight_loop_contents();
    }
}

static void handle_hotkey(os9_hotkey_t hk) {
    os9_win_t *aw = os9_win_active(&s_win_mgr);
    switch (hk) {
    case OS9_HOTKEY_WIN_0:
    case OS9_HOTKEY_WIN_1:
    case OS9_HOTKEY_WIN_2:
    case OS9_HOTKEY_WIN_3:
    case OS9_HOTKEY_WIN_4:
    case OS9_HOTKEY_WIN_5:
    case OS9_HOTKEY_WIN_6:
    case OS9_HOTKEY_WIN_7: {
        uint8_t wid = (uint8_t)(hk - OS9_HOTKEY_WIN_0);
        (void)os9_win_select(&s_win_mgr, wid);
        os9_win_t *nw = os9_win_get(&s_win_mgr, wid);
        log_printf("win: select %u (def=%d refs=%u cx=%u cy=%u procs=%u)\n",
                   (unsigned)wid, nw ? (int)nw->defined : 0,
                   nw ? (unsigned)nw->open_refs : 0u,
                   nw ? (unsigned)nw->text.cx : 0u,
                   nw ? (unsigned)nw->text.cy : 0u,
                   os9_kernel_active_procs(&s_kernel));
        break;
    }
    case OS9_HOTKEY_WIN_NEXT: {
        uint8_t wid = os9_win_cycle(&s_win_mgr);
        log_printf("win: cycle -> %u\n", (unsigned)wid);
        break;
    }
    case OS9_HOTKEY_MODE_53:
        os9_win_set_native_text_mode(aw, OS9_CFB_53X32);
        log_printf("mode: win %u -> 53x%u (6x10)\n", (unsigned)aw->win_id, (unsigned)aw->cw_h);
        break;
    case OS9_HOTKEY_MODE_40:
        os9_win_set_native_text_mode(aw, OS9_CFB_40X32);
        log_printf("mode: win %u -> 40x%u (8x10)\n", (unsigned)aw->win_id, (unsigned)aw->cw_h);
        break;
    case OS9_HOTKEY_MODE_64:
        os9_win_set_native_text_mode(aw, OS9_CFB_64X32);
        log_printf("mode: win %u -> 64x%u (5x10)\n", (unsigned)aw->win_id, (unsigned)aw->cw_h);
        break;
    case OS9_HOTKEY_MODE_80:
        os9_win_set_native_text_mode(aw, OS9_CFB_80X32);
        log_printf("mode: win %u -> 80x%u (4x10)\n", (unsigned)aw->win_id, (unsigned)aw->cw_h);
        break;
    case OS9_HOTKEY_STATUS_BAR:
        os9_win_set_status_bar(&s_win_mgr, !s_win_mgr.status_bar);
        log_printf("bar: %s\n", s_win_mgr.status_bar ? "on" : "off");
        break;
    case OS9_HOTKEY_BKL_UP:
        g_req_bkl_delta = 1;
        break;
    case OS9_HOTKEY_BKL_DOWN:
        g_req_bkl_delta = -1;
        break;
    case OS9_HOTKEY_REBOOT:
        trigger_clean_reboot();
        break;
    case OS9_HOTKEY_NONE:
    default:
        break;
    }
}

static void pump_keyboard(bool feed_os9) {
    uint8_t state, code;
    while (kbd_pop(&state, &code)) {
        os9_win_t *aw = os9_win_active(&s_win_mgr);
        os9_key_result_t res = os9_keymap_feed(&s_keymap, state, code,
                                               feed_os9 ? aw->scf.kysns_mode : false);
        if (feed_os9) {
            os9_scf_set_kysns(&aw->scf, s_keymap.kysns);
        }
        if (res.kind == OS9_KEY_HOTKEY) {
            handle_hotkey(res.hotkey);
        } else if (res.kind == OS9_KEY_CHAR && feed_os9) {
            os9_io_scf_feed(&s_io, &s_kernel, &aw->scf, res.ch);
        }
    }
}

static void pump_serial_t1(void) {
    uint8_t ch;
    while (serial_t1_pop_rx(&ch)) {
        os9_io_scf_feed(&s_io, &s_kernel, &s_t1_dev, ch);
    }
    os9_io_scf_pump_tx(&s_io, &s_kernel, &s_t1_dev);
}

static uint8_t spawn_root_shell(const char *shell_mod_name) {
    uint8_t err = OS9_E_OK;
    const char *init_param = "\r";
    uint8_t pid = os9_kernel_spawn(&s_kernel, shell_mod_name, 0u, 0u,
                                   init_param, 1u, &err);
    if (pid == 0u) {
        log_printf("os9: spawn '%s' failed: err #%u\n", shell_mod_name, (unsigned)err);
        return 0u;
    }
    err = os9_io_init_proc(&s_io, &s_kernel, pid, "/term", "/h0", "/h0/cmds");
    if (err != OS9_E_OK) {
        err = os9_io_init_proc(&s_io, &s_kernel, pid, "/term", "/h0", "/h0");
    }
    if (err != OS9_E_OK) {
        log_printf("os9: init_proc pid=%u failed: err #%u\n", (unsigned)pid, (unsigned)err);
        return 0u;
    }
    return pid;
}

static void halt_with_message(const char *msg) {
    os9_win_t *w0 = os9_win_get(&s_win_mgr, 0u);
    win_puts_os9(w0, "\n");
    win_puts_os9(w0, msg);
    win_puts_os9(w0, "\nPress Ctrl+Alt+Del to reboot.\n");
    log_printf("BOOT HALT: %s\n", msg);
    for (;;) {
        pump_keyboard(false);
        tight_loop_contents();
    }
}

int main(void) {
    uint64_t boot_t0_us = time_us_64();

    board_stacks_paint();
    g_clocks_ok = board_init_clocks();
    stdio_init_all();

    /* Brief settle window for USB-C CH340C UART0 attach. */
    busy_wait_ms(200);

    board_identify(&g_board);
    board_log_banner(&g_board);
    if (!g_clocks_ok) {
        printf("  WARNING      : board_init_clocks() failed\n");
    }

    /* 1. Verify Pimoroni Plus 2 8 MB QSPI PSRAM before trusting it (HW §2.4). */
    board_psram_check(&g_qspi_psram);
    printf("  qspi psram   : %s bytes=%lu bad=%lu us=%lu timing=0x%08lX\n",
           g_qspi_psram.ok ? "PASS" : "FAIL",
           (unsigned long)g_qspi_psram.bytes,
           (unsigned long)g_qspi_psram.bad,
           (unsigned long)g_qspi_psram.us,
           (unsigned long)g_qspi_psram.timing);

    /* 2. Verify PicoCalc carrier 8 MB SPI PSRAM for /r0 (75 MHz fudge with
     *    auto-fallback to 25 MHz std; non-destructive on soft reboot). */
    g_soft_reboot = watchdog_caused_reboot();
    carrier_psram_init_ex(75000000u, true, g_soft_reboot, &g_carrier);
    printf("  carrier psram: %s id=%02X:%02X:%02X bytes=%lu sck=%luMHz%s W=%luKB/s R=%luKB/s bad=%lu\n",
           g_carrier.ok ? "PASS" : "FAIL",
           g_carrier.id[0], g_carrier.id[1], g_carrier.id[2],
           (unsigned long)g_carrier.bytes,
           (unsigned long)(g_carrier.sck_hz / 1000000u),
           g_carrier.fudge ? "(fudge)" : "(std)",
           (unsigned long)g_carrier.write_kbps,
           (unsigned long)g_carrier.read_kbps,
           (unsigned long)g_carrier.bad);

    /* 2b. Initialize chained PWM5 DMA stereo audio (GP26/27, DMA ch 1-2, HW §5). */
    audio_init();
    printf("  audio        : PWM5 GP26/27 rate=%lu Hz top=%lu (DMA ch 1-2, prio 0x40)\n",
           (unsigned long)audio_sample_rate(),
           (unsigned long)audio_pwm_top());

    /* 3. Initialize kernel memory & multi-window manager BEFORE launching Core 1
     *    so Core 1 can render /term immediately from boot! */
    int lock_num = spin_lock_claim_unused(true);
    s_win_lock   = spin_lock_init((uint)lock_num);

    uint16_t num_blocks = 0u;
    if (g_qspi_psram.ok && g_qspi_psram.bytes >= (256u * 1024u)) {
        num_blocks = (uint16_t)(g_qspi_psram.bytes / OS9_BLOCK_SIZE);
        if (num_blocks > OS9_MAX_BLOCKS) num_blocks = OS9_MAX_BLOCKS;
        os9_kernel_init(&s_kernel, (uint8_t *)(uintptr_t)BOARD_PSRAM_BASE,
                        num_blocks, OS9_VM_CPU_6309_NAT);
        os9_mem_mark_not_ram(&s_kernel.mem, (uint16_t)(num_blocks - 1u));
        g_free_kb = (uint16_t)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u));
    }

    os9_win_mgr_init(&s_win_mgr, &s_kernel.mem, &s_kernel, OS9_STY_PC_53X32);
    os9_win_mgr_set_lock(&s_win_mgr, win_lock_cb, win_unlock_cb, NULL);
    os9_win_mgr_set_bell(&s_win_mgr, on_audio_bell, NULL);
    os9_win_mgr_set_tone(&s_win_mgr, on_audio_tone, NULL);
    os9_win_set_status_bar(&s_win_mgr, true);

    os9_kernel_set_bell_cb(&s_kernel, on_audio_bell, NULL);
    os9_kernel_set_stime_cb(&s_kernel, on_kernel_stime, NULL);

    /* 4. Launch Core 1 (LCD presenter, southbridge, SD/FatFs, RTC, UART log pump). */
    multicore_launch_core1(core1_main);
    while (!g_core1_ready) {
        tight_loop_contents();
    }

    /* Core 0 NEVER calls printf from here on — use log_printf() only (AGENTS.md). */
    os9_keymap_init(&s_keymap);

    /* Clear any pre-boot events that arrived before Core 1 drained the FIFO. */
    uint8_t dummy_st, dummy_cd;
    while (kbd_pop(&dummy_st, &dummy_cd)) {}

    if (num_blocks == 0u) {
        halt_with_message("ERROR: Plus 2 QSPI PSRAM verification failed.");
    }

    if (!g_sd_boot.slots[0].mounted) {
        halt_with_message(
            "No NitrOS-9 disk image found on SD card.\n"
            "Copy a Level 2 .dsk or .vhd image to:\n"
            "  /os9/boot.vhd  or  /os9/boot.dsk\n"
            "(or any .dsk/.vhd inside /os9/ on SD).");
    }

    init_os9_clock_from_rtc(&s_kernel);

    os9_io_init(&s_io);
    os9_io_attach_kernel(&s_io, &s_kernel);
    (void)os9_io_register_win_mgr(&s_io, &s_win_mgr);
    serial_t1_init(&s_t1_dev);
    (void)os9_io_register_scf(&s_io, "t1", &s_t1_dev);

    /* 5. Mount /h0 (default /dd) and optional /d0../d3 RBF images via Core 1 RPC. */
    static const char *const k_dev_names[SD_BLK_MAX_SLOTS] = {
        "h0", "d0", "d1", "d2", "d3"
    };
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        os9_block_dev_t bdev;
        if (!sd_blk_make_bdev(i, &bdev)) continue;
        uint8_t err = os9_rbf_mount(&s_rbf_vols[i], &s_io.rbf_cache,
                                    (uint8_t)i, (uint8_t)i, &bdev);
        if (err != OS9_E_OK) {
            log_printf("os9: rbf_mount /%s (%s) failed: err #%u\n",
                       k_dev_names[i], g_sd_boot.slots[i].path, (unsigned)err);
            if (i == 0u) {
                halt_with_message("ERROR: /h0 image is not a valid OS-9 RBF disk.");
            }
            continue;
        }
        os9_io_register_rbf(&s_io, k_dev_names[i], &s_rbf_vols[i], (i == 0u));
        log_printf("os9: mounted /%s <- %s (%lu sectors)\n",
                   k_dev_names[i], g_sd_boot.slots[i].path,
                   (unsigned long)bdev.total_sectors);
    }

    /* 5b. Mount 8 MB carrier PSRAM RAM disk as /r0 (design.md §5.3, §7 M5). */
    if (g_carrier.ok && g_carrier.bytes >= (64u * 1024u)) {
        os9_block_dev_t r0_bdev;
        if (carrier_psram_make_bdev(&r0_bdev, g_carrier.bytes)) {
            bool preserved = false;
            if (g_soft_reboot) {
                uint32_t chk_dir = 0u;
                if (os9_rbf_mount(&s_r0_vol, &s_io.rbf_cache, 5u, 0u, &r0_bdev) == OS9_E_OK &&
                    s_r0_vol.dd_tot == r0_bdev.total_sectors &&
                    os9_rbf_chgdir(&s_r0_vol, s_r0_vol.dd_dir, "", &chk_dir) == OS9_E_OK) {
                    preserved = true;
                }
            }
            if (preserved) {
                os9_io_register_rbf(&s_io, "r0", &s_r0_vol, false);
                log_printf("os9: mounted /r0 (preserved %lu sectors)\n",
                           (unsigned long)r0_bdev.total_sectors);
            } else {
                uint64_t fmt_t0 = time_us_64();
                uint8_t ferr = os9_rbf_format(&s_r0_vol, &s_io.rbf_cache,
                                              5u, 0u, &r0_bdev, 1u, "RAMDISK",
                                              &s_kernel.time);
                uint64_t fmt_us = time_us_64() - fmt_t0;
                if (ferr == OS9_E_OK) {
                    os9_io_register_rbf(&s_io, "r0", &s_r0_vol, false);
                    log_printf("os9: formatted /r0 (%lu sectors, %lu us)\n",
                               (unsigned long)r0_bdev.total_sectors,
                               (unsigned long)fmt_us);
                } else {
                    log_printf("os9: format /r0 failed: err #%u\n", (unsigned)ferr);
                }
            }
        }
    }

    /* 5c. Mount native SD card FAT32 filesystem as /sd (DT.PCF, design.md §5.4). */
    if (g_sd_boot.fat_rc == 0) {
        os9_hostfs_ops_t sd_ops;
        sd_pcf_make_ops(&sd_ops);
        uint8_t perr = os9_pcf_mount(&s_sd_vol, &sd_ops);
        if (perr == OS9_E_OK) {
            os9_io_register_pcf(&s_io, "sd", &s_sd_vol);
            log_printf("os9: mounted /sd (FAT32 DT.PCF)\n");
        } else {
            log_printf("os9: mount /sd failed: err #%u\n", (unsigned)perr);
        }
    }

    /* 6. Load & spawn /h0/cmds/shell. */
    int shell_mod = OS9_MOD_INVALID;
    uint8_t err = os9_io_load_module_file(&s_io, &s_kernel, "/h0/cmds/shell", &shell_mod);
    if (err != OS9_E_OK || shell_mod == OS9_MOD_INVALID) {
        log_printf("os9: load /h0/cmds/shell failed: err #%u\n", (unsigned)err);
        halt_with_message("ERROR: could not load /h0/cmds/shell from /h0.");
    }

    const os9_mod_entry_t *me = &s_kernel.moddir.entries[shell_mod];
    char shell_name[OS9_MOD_NAME_MAX + 1u];
    memcpy(shell_name, me->name, me->name_len);
    shell_name[me->name_len] = '\0';

    if (spawn_root_shell(shell_name) == 0u) {
        halt_with_message("ERROR: failed to spawn initial OS-9 shell.");
    }

    g_free_kb = (uint16_t)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u));
    uint64_t boot_ms = (time_us_64() - boot_t0_us) / 1000u;
    log_printf("os9: booted '%s' in %lu ms (free=%u KB, %u blocks, 8 windows, /t1, audio)\n",
               shell_name, (unsigned long)boot_ms,
               (unsigned)g_free_kb, (unsigned)num_blocks);

    /* Enable UART0 RX interrupt now that boot is complete. */
    serial_t1_enable_rx_irq();

    /* 7. Main OS-9 scheduler + 60 Hz tick + keyboard + /t1 loop. */
    uint64_t next_tick_us = time_us_64() + 16667u;
    uint32_t tick_rem     = 0u;
    uint64_t next_hb_us   = time_us_64() + 10000000u;
    uint64_t hb_cycles    = 0u;
    uint64_t hb_busy_us   = 0u;
    unsigned last_procs   = os9_kernel_active_procs(&s_kernel);

    for (;;) {
        pump_keyboard(true);
        pump_serial_t1();

        /* Exact 60 Hz OS-9 tick (1,000,000 / 60 us). */
        uint64_t now = time_us_64();
        unsigned catchup = 0u;
        while (now >= next_tick_us && catchup < 4u) {
            os9_kernel_tick(&s_kernel);
            tick_rem     += 1000000u;
            next_tick_us += (tick_rem / OS9_TPS);
            tick_rem     %= OS9_TPS;
            catchup++;
        }
        if (now > next_tick_us + 100000u) {
            next_tick_us = now + 16667u;
        }

        /* Execute one OS-9 process slice and measure VM throughput (§8 #12). */
        uint64_t c0 = s_kernel.total_cycles;
        uint64_t t0 = time_us_64();
        bool ran = os9_kernel_step(&s_kernel, 4096u);
        uint64_t t1 = time_us_64();
        if (ran) {
            hb_cycles  += (s_kernel.total_cycles - c0);
            hb_busy_us += (t1 - t0);
        }

        g_free_kb = (uint16_t)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u));
        unsigned cur_procs = os9_kernel_active_procs(&s_kernel);
        if (cur_procs != last_procs) {
            log_printf("os9: procs %u -> %u\n", last_procs, cur_procs);
            last_procs = cur_procs;
        }

        /* Respawn shell if all processes exited (e.g. user ran `ex`). */
        if (os9_kernel_active_procs(&s_kernel) == 0u) {
            flush_all_rbf_vols();
            (void)os9_win_select(&s_win_mgr, 0u);
            char rmsg[64];
            snprintf(rmsg, sizeof(rmsg), "\n[shell exited (status %u) - respawning]\n",
                     (unsigned)s_kernel.last_root_exit_status);
            win_puts_os9(os9_win_get(&s_win_mgr, 0u), rmsg);
            log_printf("os9: root shell exited (status=%u), respawning\n",
                       (unsigned)s_kernel.last_root_exit_status);
            if (spawn_root_shell(shell_name) == 0u) {
                halt_with_message("ERROR: failed to respawn OS-9 shell.");
            }
        }

        /* 10-second UART heartbeat & VM throughput telemetry (§8 #12). */
        if (t1 >= next_hb_us) {
            next_hb_us = t1 + 10000000u;
            board_stack_t st;
            board_stack_use(&st);
            unsigned eff_khz = (hb_busy_us > 0u)
                ? (unsigned)((hb_cycles * 1000u) / hb_busy_us)
                : 0u;
            log_printf("hb: up=%lus win=%u procs=%u free=%uKB cyc=%lu busy=%luus eff=%u.%02uMHz "
                       "sb_err=%lu kbd_ovf=%lu aud_late=%lu t1_ovf=%lu rtc_w=%lu log_drop=%u stack=[%lu/%lu,%lu/%lu]\n",
                       (unsigned long)(t1 / 1000000u),
                       (unsigned)s_win_mgr.active_win,
                       os9_kernel_active_procs(&s_kernel),
                       (unsigned)g_free_kb,
                       (unsigned long)hb_cycles,
                       (unsigned long)hb_busy_us,
                       eff_khz / 1000u, (eff_khz % 1000u) / 10u,
                       (unsigned long)sb_error_count(),
                       (unsigned long)kbd_overflows(),
                       (unsigned long)audio_late_refills(),
                       (unsigned long)serial_t1_rx_overflow(),
                       (unsigned long)g_clock.writes,
                       log_dropped(),
                       (unsigned long)st.used[0], (unsigned long)st.size[0],
                       (unsigned long)st.used[1], (unsigned long)st.size[1]);
            hb_cycles  = 0u;
            hb_busy_us = 0u;
        }

        if (!ran) {
            tight_loop_contents();
        }
    }
}
