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
#include "net.h"
#include "os9_bench.h"
#include "os9_ini.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_keymap.h"
#include "os9_overlay.h"
#include "os9_pcalc.h"
#include "os9_ssp.h"
#include "os9_win.h"
#include "pico_os9_version.h"
#include "rtc.h"
#include "sd.h"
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
static os9_ini_t            g_ini;
static sd_blk_boot_t        g_sd_boot;
static uint32_t             g_boot_ms;

static volatile bool     g_core1_ready;
static volatile uint32_t g_req_lcd_seq      = 0u;
static volatile uint32_t g_done_lcd_seq     = 0u;
static volatile uint8_t  g_req_lcd_val      = 160u;
static volatile uint32_t g_req_kbd_seq      = 0u;
static volatile uint32_t g_done_kbd_seq     = 0u;
static volatile uint8_t  g_req_kbd_val      = 0u;
static volatile bool     g_req_reboot       = false;
static volatile bool     g_core1_halted     = false;
static volatile bool     g_bench_pause_lcd  = false;
static volatile bool     g_bench_force_blit = false;
static volatile uint32_t g_bench_blit_cnt   = 0u;
static volatile int      g_die_temp_c       = 0;

static volatile uint16_t g_free_kb = 0u;

/* Static SRAM workspace for M9 SRAM-vs-PSRAM VM benchmark, /r0 preload & os9.ini
 * save (kept off Core 0's 4 KB stack, HW §2.3). */
static uint8_t  s_bench_sram[OS9_BENCH_BYTES];
static os9_vm_t s_bench_vm;
static uint8_t  s_bench_sec[OS9_SECTOR_SIZE];
static uint8_t  s_preload_chunk[SD_BLK_PRELOAD_CHUNK * OS9_SECTOR_SIZE];
_Static_assert(sizeof(s_bench_sram) >= TMS7000_ROM_SIZE + SP0256_ROM_SIZE,
               "/ssp's ROMs are read through s_bench_sram");
static char     s_ini_save_buf[OS9_INI_MAX_BYTES];

/* ---- Core 0: static OS-9 kernel, I/O manager & multi-window manager --- */

static os9_kernel_t  s_kernel;
static os9_io_t      s_io;
static os9_win_mgr_t s_win_mgr;
static os9_overlay_t s_overlay;
static bool          s_overlay_ready;
static os9_pcalc_t   s_pcalc;
static os9_rbf_vol_t s_rbf_vols[SD_BLK_MAX_SLOTS];
static os9_rbf_vol_t s_r0_vol;
static os9_pcf_vol_t s_sd_vol;
static os9_scf_dev_t s_t1_dev;
static os9_ssp_t     s_ssp;
static os9_scf_dev_t s_ssp_dev;
#if PICO_OS9_WIFI
static os9_net_t     s_net;
static bool          s_net_ok;      /* there is a wifi.ini */
#endif
static bool          s_ssp_ok;      /* its two ROMs are on the card */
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
static volatile uint8_t s_backlight  = 160u;
static volatile uint8_t s_kbd_bkl    = 0u;
static volatile bool    s_bkl_known  = false;
static volatile bool    s_kbkl_known = false;
static volatile uint8_t s_bat_pct    = 0xFFu;
static volatile bool    s_bat_chg    = false;

static void build_status_info(os9_win_status_info_t *st) {
    os9_calendar_t cal;
    os9_calendar_from_secs((int64_t)g_clock.secs, &cal);
    st->battery_pct = s_bat_pct;
    st->charging    = s_bat_chg;
    st->hour        = cal.hour;
    st->minute      = cal.minute;
    st->free_kb     = g_free_kb;
}

#define LCD_LINES_PER_CARD 16u    /* 1.5 ms of a redraw */
#define LCD_CARD_MAX_US    15000u /* of a redraw, about half as long again */

/* The card's turns are counted over a whole redraw, which may be many short spans:
 * rows of text apart from each other are each a span shorter than 16 lines. */
static uint16_t s_card_lines; /* lines drawn since the card's last turn */
static uint32_t s_card_us;    /* the card's time in this redraw         */

static void lcd_redraw_start(void) {
    s_card_lines = 0u;
    s_card_us    = 0u;
}

static void lcd_blit_span(const os9_win_status_info_t *st, uint16_t y0, uint16_t h) {
    if (y0 >= OS9_PANEL_H || h == 0u) return;
    if (y0 + h > OS9_PANEL_H) h = (uint16_t)(OS9_PANEL_H - y0);
    lcd_blit_begin(0u, y0, OS9_PANEL_W, h);
    for (uint16_t dy = 0; dy < h; dy++) {
        uint16_t  y   = (uint16_t)(y0 + dy);
        uint16_t *buf = s_line_buf[dy & 1u];
        os9_win_render_panel_scanline(&s_win_mgr, st, y, buf);
        /* M1/L10: composites from pre-formatted snapshot under internal lock. */
        os9_overlay_composite_scanline(&s_overlay, y, buf);
        lcd_blit_row(buf, OS9_PANEL_W);
        /* Core 0 stands still while it waits for the card, and a whole redraw is
         * 30 ms. The card is on the other SPI, so the panel only waits between
         * two lines. Only now and then, and for so long, or a program that reads
         * all the time makes the redraw several times as long. */
        if (++s_card_lines >= LCD_LINES_PER_CARD) {
            s_card_lines = 0u;
            if (s_card_us < LCD_CARD_MAX_US) {
                uint32_t t0 = time_us_32();
                if (!sd_blk_core1_poll()) (void)sd_pcf_core1_poll();
                s_card_us += time_us_32() - t0;
            }
        }
    }
    lcd_blit_end();
}

static volatile uint32_t g_lcd_worst_us; /* the longest redraw since the last heartbeat */

static bool lcd_flush_dirty(void) {
    bool     is_text      = false;
    bool     full         = false;
    bool     status_dirty = false;
    uint32_t dirty = os9_win_consume_dirty(&s_win_mgr, &is_text, &full, &status_dirty);
    if (!full && !status_dirty && dirty == 0u) {
        return false;
    }

    if (is_text) dirty |= os9_win_freeze(&s_win_mgr);

    lcd_redraw_start();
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

static bool lcd_flush_active_window(void) {
    bool drawn = lcd_flush_dirty();
    os9_win_thaw(&s_win_mgr);
    return drawn;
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

static void apply_backlight_set(uint8_t val) {
    if (val < 16u)  val = 16u;
    if (val > 240u) val = 240u;
    uint8_t reply[2];
    if (sb_write(SB_REG_BKL, val, reply) == SB_OK) {
        s_backlight = val;
        s_bkl_known = true;
    }
}

static void apply_kbd_bkl_set(uint8_t val) {
    if (val > 240u) val = 240u;
    uint8_t reply[2];
    if (sb_write(SB_REG_BK2, val, reply) == SB_OK) {
        s_kbd_bkl    = val;
        s_kbkl_known = true;
    }
}

/* /ssp's ROMs off the card, into s_bench_sram until Core 0 copies them. */
static void load_ssp_roms(void) {
    uint8_t *pic = s_bench_sram, *al2 = s_bench_sram + TMS7000_ROM_SIZE;
    bool have_pic = sd_blk_core1_read_file("/os9/" OS9_SSP_PIC_NAME, pic, TMS7000_ROM_SIZE);
    bool have_al2 = sd_blk_core1_read_file("/os9/" OS9_SSP_AL2_NAME, al2, SP0256_ROM_SIZE);
    bool pic_ok   = have_pic && os9_ssp_is_pic(pic, TMS7000_ROM_SIZE);
    bool al2_ok   = have_al2 && os9_ssp_is_al2(al2, SP0256_ROM_SIZE);
    s_ssp_ok = pic_ok && al2_ok;
    log_core1("  /ssp         : %s (%s %s, %s %s)\n", s_ssp_ok ? "on" : "off",
              OS9_SSP_PIC_NAME, pic_ok ? "ok" : have_pic ? "WRONG DUMP" : "not found",
              OS9_SSP_AL2_NAME, al2_ok ? "ok" : have_al2 ? "WRONG DUMP" : "not found");
}

static void core1_main(void) {
    /* Core 1 NEVER calls sleep_us/sleep_ms (HW §9.7): use busy_wait_us_32. */
    uint32_t lcd_hz = lcd_init();
    uint32_t sb_hz  = sb_init();
    board_temp_init();
    int temp_c = board_temp_c();
    g_die_temp_c = temp_c;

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
        s_bkl_known = true;
    }
    uint8_t sb_bk2[2] = { 0, 0 };
    if (sb_read(SB_REG_BK2, sb_bk2) == SB_OK && sb_bk2[1] <= 240u) {
        s_kbd_bkl    = sb_bk2[1];
        s_kbkl_known = true;
    }
    /* Apply explicit /os9/os9.ini backlight overrides if configured (M9). */
    if (g_ini.lcd_bkl >= 16u && g_ini.lcd_bkl <= 240u) {
        apply_backlight_set(g_ini.lcd_bkl);
    }
    if (g_ini.kbd_bkl <= 240u) {
        apply_kbd_bkl_set(g_ini.kbd_bkl);
    }

    rtc_source_t rtc_src = rtc_init(g_ini.tz_offset_set ? g_ini.tz_offset_min : 0);
    os9_calendar_t now_cal;
    os9_calendar_from_secs((int64_t)g_clock.secs, &now_cal);

    sd_blk_core1_init(&g_ini, &g_sd_boot);
    sd_pcf_core1_init();

    /* Drain any stale pre-boot key events from the southbridge FIFO (HW §6.1). */
    bool kbd_batch = kbd_init();
    (void)kbd_poll();

    log_core1("  lcd          : ST7365P 320x320 RGB565, spi1=%lu Hz (multi-win M6)\n",
              (unsigned long)lcd_hz);
    log_core1("  southbridge  : i2c1=%lu Hz ver_st=%d ver=0x%02X bat_st=%d bat=%u%%%s bkl=%u keys=%s\n",
              (unsigned long)sb_hz, (int)sb_ver_st, sb_ver[1],
              (int)sb_bat_st, (unsigned)(sb_bat[1] & 0x7Fu),
              (sb_bat[1] & 0x80u) ? " chg" : "", (unsigned)s_backlight,
              kbd_batch ? "batch" : "single");
    if (rtc_src == RTC_SHELL || (rtc_src == RTC_DS3231 && g_clock.tz_offset_min != 0)) {
        int tz   = (int)g_clock.tz_offset_min;
        char sgn = (tz < 0) ? '-' : '+';
        int atz  = (tz < 0) ? -tz : tz;
        log_core1("  rtc          : %s (%04u-%02u-%02u %02u:%02u:%02u UTC%c%02d:%02d)\n",
                  (rtc_src == RTC_SHELL) ? "pico-shell" : "DS3231",
                  now_cal.year, now_cal.month, now_cal.day,
                  now_cal.hour, now_cal.minute, now_cal.second,
                  sgn, atz / 60, atz % 60);
    } else {
        log_core1("  rtc          : %s (%04u-%02u-%02u %02u:%02u:%02u UTC)\n",
                  (rtc_src == RTC_DS3231) ? "DS3231" : "none",
                  now_cal.year, now_cal.month, now_cal.day,
                  now_cal.hour, now_cal.minute, now_cal.second);
    }
    log_core1("  sd card      : det=%d init=%d hc=%d spi0=%lu Hz fat=%d\n",
              (int)g_sd_boot.card_present, g_sd_boot.sd_status,
              (int)g_sd_boot.sd_hc, (unsigned long)g_sd_boot.sd_hz,
              g_sd_boot.fat_rc);
    if (g_sd_boot.ini_loaded) {
        log_core1("  os9.ini      : loaded (%u keys%s) cpu=%s sty=%u bar=%s clk=%uMHz\n",
                  g_sd_boot.ini_keys,
                  g_sd_boot.ini_truncated ? ", TRUNCATED" : "",
                  os9_ini_cpu_name(g_ini.cpu_mode),
                  os9_ini_sty_cols(g_ini.console_sty),
                  g_ini.status_bar ? "on" : "off",
                  (unsigned)(g_board.clk_sys_hz / 1000000u));
    } else {
        log_core1("  os9.ini      : defaults (absent)\n");
    }
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        if (g_sd_boot.slots[i].mounted) {
            log_core1("  disk slot %u  : %s (%lu sectors in %lu pieces%s)\n",
                      i, g_sd_boot.slots[i].path,
                      (unsigned long)g_sd_boot.slots[i].total_sectors,
                      (unsigned long)g_sd_boot.slots[i].pieces,
                      g_sd_boot.slots[i].read_only ? ", ro" : "");
            if (g_sd_boot.slots[i].pieces > SD_BLK_MAX_PIECES) {
                log_core1("                 more than %u: slow to read, copy it to the card afresh\n",
                          SD_BLK_MAX_PIECES);
            }
        }
    }
    load_ssp_roms();
    /* Before the shell: Core 1 does nothing else while the radio starts. */
    net_core1_init();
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
    const char *dd_nm = (g_ini.dd_dev[0] != '\0') ? g_ini.dd_dev : "h0";
    if (g_sd_boot.slots[0].mounted) {
        boot_banner_printf(fb0, 10u, "/dd->/%s (%s)  /sd:%s\n",
                           dd_nm, g_sd_boot.slots[0].path,
                           (g_sd_boot.fat_rc == 0) ? "FAT32" : "off");
    } else if (g_ini.dd_dev[0] != '\0') {
        boot_banner_printf(fb0, 10u, "/dd->/%s  /sd:%s\n",
                           dd_nm, (g_sd_boot.fat_rc == 0) ? "FAT32" : "off");
    } else {
        boot_banner_printf(fb0, 12u, "/dd (/h0): NOT FOUND (SD det=%d fat=%d)\n",
                           (int)g_sd_boot.card_present, g_sd_boot.fat_rc);
    }
    boot_banner_printf(fb0, 8u, "F3:Window  F4:Status bar  F5:Menu\n");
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
    uint32_t seen_lcd_seq  = 0u;
    uint32_t seen_kbd_seq  = 0u;
    uint32_t seen_ov_seq   = 0u;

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
        if (net_core1_poll()) {
            busy = true;
        }

        /* 4. Handle backlight requests from pcalc or the F5 menu. */
        uint32_t lcd_seq = g_req_lcd_seq;
        if (lcd_seq != seen_lcd_seq) {
            __dmb();
            uint8_t v = g_req_lcd_val;
            seen_lcd_seq = lcd_seq;
            apply_backlight_set(v);
            __dmb();
            g_done_lcd_seq = lcd_seq;
            busy = true;
        }
        uint32_t kbd_seq = g_req_kbd_seq;
        if (kbd_seq != seen_kbd_seq) {
            __dmb();
            uint8_t v = g_req_kbd_val;
            seen_kbd_seq = kbd_seq;
            apply_kbd_bkl_set(v);
            __dmb();
            g_done_kbd_seq = kbd_seq;
            busy = true;
        }

        /* 5. Coalesced ~60 Hz LCD flush of active window, overlay & status bar
         *    (or paused/continuous blit during M9 LCD-contention benchmark). */
        uint32_t ov_seq = s_overlay.dirty_seq;
        if (ov_seq != seen_ov_seq) {
            seen_ov_seq           = ov_seq;
            s_win_mgr.panel_dirty = true;
        }
        if (g_bench_force_blit) {
            os9_win_status_info_t st;
            build_status_info(&st);
            lcd_redraw_start();
            lcd_blit_span(&st, 0u, OS9_PANEL_H);
            g_bench_blit_cnt++;
            busy = true;
        } else if (!g_bench_pause_lcd) {
            uint64_t now = time_us_64();
            if ((now - last_flush_us) >= 16000u || s_win_mgr.panel_dirty) {
                os9_win_blink_tick(&s_win_mgr, now);
                uint32_t flush_t0 = time_us_32();
                bool     flushed  = lcd_flush_active_window();
                uint32_t flush_us = time_us_32() - flush_t0;
                if (flush_us > g_lcd_worst_us) g_lcd_worst_us = flush_us;
                if (flushed) {
                    last_flush_us = now; /* from its start, or the rate is halved */
                    busy = true;
                }
            }
        }

        /* 6. Periodic southbridge keyboard poll (40 Hz), RTC sync (1 Hz), battery (0.1 Hz). */
        uint64_t now = time_us_64();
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
            g_die_temp_c = board_temp_c();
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
            /* M5: re-sync BKL/BK2 in case user adjusted them via MCU shortcuts. */
            uint8_t breg[2] = { 0, 0 };
            if (sb_read(SB_REG_BKL, breg) == SB_OK && breg[1] >= 16u && breg[1] <= 240u) {
                s_backlight = breg[1];
                s_bkl_known = true;
            }
            if (sb_read(SB_REG_BK2, breg) == SB_OK && breg[1] <= 240u) {
                s_kbd_bkl    = breg[1];
                s_kbkl_known = true;
            }
        }

        if (!busy) {
            busy_wait_us_32(100);
        }
    }
}

/* ---- Core 0: OS-9 Kernel Helpers & Hotkey Dispatch -------------------- */

static void init_os9_clock_from_rtc(os9_kernel_t *k) {
    uint32_t secs = rtc_now_secs();
    if (secs == 0u) return;
    os9_calendar_t cal;
    os9_calendar_from_secs((int64_t)secs, &cal);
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
        (void)os9_rbf_cache_flush_vol(&s_rbf_vols[i]);
    }
    (void)os9_rbf_cache_flush_vol(&s_r0_vol); /* survives a soft reboot */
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
    switch (hk) {
    case OS9_HOTKEY_WIN_NEXT: {
        uint8_t wid = os9_win_cycle(&s_win_mgr);
        log_printf("win: cycle -> %u\n", (unsigned)wid);
        break;
    }
    case OS9_HOTKEY_WIN_PREV: {
        uint8_t wid = os9_win_cycle_back(&s_win_mgr);
        log_printf("win: cycle back -> %u\n", (unsigned)wid);
        break;
    }
    case OS9_HOTKEY_STATUS_BAR:
        os9_win_set_status_bar(&s_win_mgr, !s_win_mgr.status_bar);
        log_printf("bar: %s\n", s_win_mgr.status_bar ? "on" : "off");
        break;
    case OS9_HOTKEY_REBOOT:
        trigger_clean_reboot();
        break;
    case OS9_HOTKEY_MENU:
        if (!s_overlay_ready) break; /* L5: never open before init / during early halt */
        /* M4: release any held mouse buttons and transient kysns before overlay.
         * The menu takes the keys' releases from here on, the stick's too. */
        os9_keymap_clear_transient(&s_keymap);
        os9_joy_keys(&s_win_mgr.joy, 0u);
        os9_win_mouse_button(&s_win_mgr, 0u, false);
        os9_win_mouse_button(&s_win_mgr, 1u, false);
        os9_overlay_toggle(&s_overlay);
        break;
    case OS9_HOTKEY_NONE:
    default:
        break;
    }
}

/* ---- Core 0: PicoCalc `mount`/`pcalc` & F5 Overlay Callbacks ------- */

static void req_set_lcd_bkl(void *ctx, uint8_t val) {
    (void)ctx;
    g_req_lcd_val = val;
    __dmb();
    g_req_lcd_seq++;
}

static void req_set_kbd_bkl(void *ctx, uint8_t val) {
    (void)ctx;
    g_req_kbd_val = val;
    __dmb();
    g_req_kbd_seq++;
}

static void pcalc_get_drive_info(void *ctx, unsigned slot, os9_pcalc_drive_info_t *out) {
    (void)ctx;
    sd_blk_slot_info_t si;
    sd_blk_get_slot_info(slot, &si);
    out->mounted       = si.mounted && (slot < SD_BLK_MAX_SLOTS && s_rbf_vols[slot].mounted);
    out->read_only     = si.read_only;
    out->total_sectors = si.total_sectors;
    snprintf(out->path, sizeof(out->path), "%s", si.path);
}

static uint8_t pcalc_mount_drive(void *ctx, uint8_t drive_idx, const char *path,
                                 os9_block_dev_t *out_bdev) {
    (void)ctx;
    unsigned slot = (unsigned)drive_idx + 1u;
    if (!sd_blk_mount_slot(slot, path, out_bdev)) {
        return OS9_E_PNNF;
    }
    log_printf("mount: /d%u <- %s (%lu sectors)\n",
               (unsigned)drive_idx, path, (unsigned long)out_bdev->total_sectors);
    return OS9_E_OK;
}

static uint8_t pcalc_unmount_drive(void *ctx, uint8_t drive_idx) {
    (void)ctx;
    unsigned slot = (unsigned)drive_idx + 1u;
    (void)sd_blk_unmount_slot(slot);
    log_printf("mount: unmounted /d%u\n", (unsigned)drive_idx);
    return OS9_E_OK;
}

static void pump_keyboard(bool deliver_chars);
static void pump_serial_t1(void);
static void pump_ssp(void);
static void pump_net(void);

static uint8_t map_mkdisk_fr(int fr, bool writing) {
    /* Map FatFs FRESULT values (ff.h: FR_NO_PATH=5, FR_INVALID_NAME=6,
     * FR_DENIED=7, FR_EXIST=8, FR_WRITE_PROTECTED=10). */
    if (fr == 8)  return OS9_E_CEF;
    if (fr == 5)  return OS9_E_PNNF;
    if (fr == 6)  return OS9_E_BPNAM;
    if (fr == 10) return OS9_E_WP;
    if (fr == 7)  return writing ? OS9_E_FULL : OS9_E_FNA;
    return OS9_E_WRITE;
}

static uint8_t pcalc_create_disk(void *ctx, const char *path, uint32_t total_sectors,
                                 char *out_norm_path, size_t out_norm_cap) {
    (void)ctx;
    int fr = 0;
    if (!sd_blk_create_open(path, total_sectors, out_norm_path, out_norm_cap, &fr)) {
        log_printf("mkdisk: open '%s' (%lu sectors) failed (fr=%d)\n",
                   path, (unsigned long)total_sectors, fr);
        return map_mkdisk_fr(fr, false);
    }

    uint64_t last_tick_us = time_us_64();
    uint32_t rem = total_sectors;
    while (rem > 0u) {
        if (!sd_blk_create_chunk(&rem, &fr)) {
            log_printf("mkdisk: write '%s' failed with %lu sectors left (fr=%d)\n",
                       path, (unsigned long)rem, fr);
            init_os9_clock_from_rtc(&s_kernel);
            return map_mkdisk_fr(fr, true);
        }
        /* Yield between 4 KB chunks so Core 1 refreshes LCD/RTC/keyboard and
         * Core 0 drains keyboard (incl. Ctrl+Alt+Del), /t1 RX, and 60 Hz ticks (H1). */
        pump_keyboard(false);
        pump_serial_t1();
        pump_ssp();
        uint64_t now = time_us_64();
        while (now >= last_tick_us + 16667u) {
            os9_kernel_tick(&s_kernel);
            os9_win_mouse_tick(&s_win_mgr);
            last_tick_us += 16667u;
        }
    }

    if (!sd_blk_create_close(true, &fr)) {
        log_printf("mkdisk: commit '%s' failed (fr=%d)\n", path, fr);
        init_os9_clock_from_rtc(&s_kernel);
        return map_mkdisk_fr(fr, true);
    }

    init_os9_clock_from_rtc(&s_kernel);
    log_printf("mkdisk: created %s (%lu sectors)\n",
               (out_norm_path && out_norm_path[0]) ? out_norm_path : path,
               (unsigned long)total_sectors);
    return OS9_E_OK;
}

static uint32_t s_vm_speed_khz = 0u; /* 0 = Max (unthrottled), else target kHz */
static uint64_t s_pace_last_us = 0u;
static int64_t  s_pace_budget  = 0;
static uint32_t s_pace_rem     = 0u;

static uint32_t get_vm_speed_khz(void *ctx) {
    (void)ctx;
    return s_vm_speed_khz;
}

static void set_vm_speed_khz(void *ctx, uint32_t khz) {
    (void)ctx;
    s_vm_speed_khz = khz;
    s_pace_last_us = time_us_64();
    s_pace_budget  = 0;
    s_pace_rem     = 0u;
    if (khz == 0u) {
        log_printf("vm: speed=Max (unthrottled)\n");
    } else {
        log_printf("vm: speed=%lu.%02lu MHz (%lu kHz)\n",
                   (unsigned long)(khz / 1000u),
                   (unsigned long)((khz % 1000u) / 10u),
                   (unsigned long)khz);
    }
}

static void pcalc_get_hw_info(void *ctx, os9_pcalc_hw_info_t *out) {
    (void)ctx;
    out->battery_pct  = s_bat_pct;
    out->charging     = s_bat_chg;
    out->lcd_bkl      = s_backlight;
    out->kbd_bkl      = s_kbd_bkl;
    out->clk_mhz      = (uint16_t)(g_board.clk_sys_hz / 1000000u);
    out->cfg_clk_mhz  = g_ini.clock_mhz;
    out->vm_speed_khz = s_vm_speed_khz;
    net_describe(out->net, sizeof(out->net));
}

static bool pcalc_set_clock_mhz(void *ctx, uint16_t mhz) {
    (void)ctx;
    if (mhz != 150u && mhz != 300u) return false;
    g_ini.clock_mhz = mhz;
    return true;
}

static bool save_current_ini(void *ctx) {
    (void)ctx;
    static os9_ini_t snap;
    snap = g_ini;

    sd_blk_slot_info_t h0;
    sd_blk_get_slot_info(0u, &h0);
    if (h0.mounted && h0.path[0] != '\0') {
        snprintf(snap.boot_disk, sizeof(snap.boot_disk), "%s", h0.path);
    }
    for (unsigned d = 0u; d < OS9_INI_DRIVES; d++) {
        sd_blk_slot_info_t di;
        sd_blk_get_slot_info(d + 1u, &di);
        if (di.mounted && di.path[0] != '\0') {
            snap.drives_explicit[d] = true;
            snprintf(snap.drives[d], sizeof(snap.drives[d]), "%s", di.path);
        } else {
            /* L3: only write `dN = none` if previously explicit; keep auto-discoverable otherwise. */
            snap.drives_explicit[d] = g_ini.drives_explicit[d];
            snap.drives[d][0] = '\0';
        }
    }
    snap.cpu_mode   = s_kernel.default_cpu_mode;
    const os9_win_t *w0 = os9_win_get(&s_win_mgr, 0u);
    if (w0 != NULL && w0->sty >= OS9_STY_PC_40X32 && w0->sty <= OS9_STY_PC_80X32) {
        snap.console_sty = w0->sty;
    }
    snap.status_bar = s_win_mgr.status_bar;
    snap.subpixel   = s_win_mgr.subpixel;
    snap.artifacts      = s_win_mgr.artifacts;
    snap.artifact_phase = s_win_mgr.artifact_phase;
    snap.joystick   = (os9_joy_mode_t)s_win_mgr.joy.mode;
    if (snap.clock_mhz != 150u && snap.clock_mhz != 300u) {
        snap.clock_mhz = (uint16_t)(g_board.clk_sys_hz / 1000000u);
    }
    snap.vm_speed_khz = s_vm_speed_khz;
    /* L4: use queued Core 0 request if pending; omit field if never read from MCU. */
    if (g_req_lcd_seq != g_done_lcd_seq) {
        snap.lcd_bkl = g_req_lcd_val;
    } else if (s_bkl_known) {
        snap.lcd_bkl = s_backlight;
    } else {
        snap.lcd_bkl = 0u;
    }
    if (g_req_kbd_seq != g_done_kbd_seq) {
        snap.kbd_bkl = g_req_kbd_val;
    } else if (s_kbkl_known) {
        snap.kbd_bkl = s_kbd_bkl;
    } else {
        snap.kbd_bkl = OS9_INI_KBD_UNSET;
    }

    size_t n = os9_ini_format(&snap, s_ini_save_buf, sizeof(s_ini_save_buf));
    if (n == 0u) return false;
    bool ok = sd_blk_save_ini(s_ini_save_buf, n);
    if (ok) {
        g_ini = snap;
        g_ini.loaded = true;
        log_printf("ini: saved /os9/os9.ini (%u bytes, clk=%uMHz cpu=%s sty=%u)\n",
                   (unsigned)n, (unsigned)snap.clock_mhz,
                   os9_ini_cpu_name(snap.cpu_mode),
                   os9_ini_sty_cols(snap.console_sty));
    } else {
        log_printf("ini: save /os9/os9.ini FAILED\n");
    }
    return ok;
}

static void bench_append(char *out, size_t cap, size_t *len, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void bench_append(char *out, size_t cap, size_t *len, const char *fmt, ...) {
    if (*len >= cap) return;
    char tmp[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    for (int i = 0; i < n && tmp[i] != '\0' && *len < cap; i++) {
        out[(*len)++] = (tmp[i] == '\n') ? '\r' : tmp[i];
    }
}

typedef struct {
    bool     ok;
    uint32_t cycles;
    uint32_t us;
    uint32_t eff_khz;
    uint16_t csum;
} bench_meas_t;

static void bench_drain_t1_rx(void) {
    /* M3: drain UART0 RX ring between benchmark passes so /t1 never overflows. */
    uint8_t ch;
    while (serial_t1_pop_rx(&ch)) {
        os9_io_scf_feed(&s_io, &s_kernel, &s_t1_dev, ch);
    }
}

static bench_meas_t measure_vm(os9_vm_cpu_mode_t mode, os9_bench_kind_t kind,
                               uint8_t *ram32k) {
    bench_drain_t1_rx();
    os9_bench_result_t res;
    uint64_t t0 = time_us_64();
    bool ok = os9_bench_run_vm(&s_bench_vm, mode, kind, ram32k, &res);
    uint64_t dt = time_us_64() - t0;
    bench_meas_t m = {
        .ok      = ok,
        .cycles  = res.cycles,
        .us      = (uint32_t)dt,
        .eff_khz = (dt > 0u) ? (uint32_t)(((uint64_t)res.cycles * 1000u) / dt) : 0u,
        .csum    = res.checksum,
    };
    return m;
}

/* What a program waits for a sector of the card's first disk, read one at a
 * time as a directory listing reads them: all of them together, and the worst. */
typedef struct {
    uint32_t reads, mean_us, worst_us, redraw_us;
} bench_sd_t;

static bench_sd_t measure_sd(void) {
    bench_sd_t      r = { 0u, 0u, 0u, 0u };
    os9_block_dev_t dev;
    if (!sd_blk_make_bdev(0u, &dev) || dev.total_sectors == 0u) return r;
    uint64_t sum = 0u, start = time_us_64();
    uint32_t drawn = g_bench_blit_cnt;
    for (uint32_t i = 0u; i < 64u; i++) {
        uint32_t t0 = time_us_32();
        uint32_t lsn = (i * 9u) % dev.total_sectors;
        if (i & 1u) lsn = dev.total_sectors - 1u - lsn; /* and back, as to a directory */
        if (!dev.read_sector(dev.ctx, lsn, s_bench_sec)) break;
        uint32_t dt = time_us_32() - t0;
        sum += dt;
        if (dt > r.worst_us) r.worst_us = dt;
        r.reads++;
        busy_wait_us_32(500u); /* a program does something with it */
    }
    drawn = g_bench_blit_cnt - drawn;
    if (drawn > 0u) r.redraw_us = (uint32_t)((time_us_64() - start) / drawn);
    if (r.reads > 0u) r.mean_us = (uint32_t)(sum / r.reads);
    return r;
}

static bool pcalc_run_bench(void *ctx, char *out, size_t cap, size_t *len) {
    (void)ctx;
    /* Allocate 4 contiguous 8 KB blocks (32 KB) in QSPI PSRAM for PSRAM tests. */
    uint16_t blk = os9_mem_alloc_contig(&s_kernel.mem, OS9_BENCH_SLOTS,
                                        OS9_BLK_RAM_IN_USE, false);
    if (blk == OS9_DAT_FREE) {
        return false;
    }
    uint8_t *psram32k = os9_mem_ptr(&s_kernel.mem, blk);
    uint32_t late0 = audio_late_refills();

    /* L11: pause Core 1 LCD flushes (including 1 Hz status bar) during idle runs. */
    g_bench_pause_lcd = true;
    __dmb();
    busy_wait_ms(30); /* allow any in-flight Core 1 blit to finish */

    bench_meas_t t68_sram  = measure_vm(OS9_VM_CPU_6809,     OS9_BENCH_TIGHT, s_bench_sram);
    bench_meas_t t68_psram = measure_vm(OS9_VM_CPU_6809,     OS9_BENCH_TIGHT, psram32k);
    bench_meas_t t63_sram  = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_TIGHT, s_bench_sram);
    bench_meas_t t63_psram = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_TIGHT, psram32k);
    bench_meas_t w68_sram  = measure_vm(OS9_VM_CPU_6809,     OS9_BENCH_SWEEP, s_bench_sram);
    bench_meas_t w68_psram = measure_vm(OS9_VM_CPU_6809,     OS9_BENCH_SWEEP, psram32k);
    bench_meas_t w63_sram  = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_SWEEP, s_bench_sram);
    bench_meas_t w63_psram = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_SWEEP, psram32k);

    bench_sd_t sd_idle = measure_sd();

    /* Core 1 continuous 320x320 LCD blit contention measurement. */
    g_bench_blit_cnt  = 0u;
    g_bench_pause_lcd = false;
    __dmb();
    g_bench_force_blit = true;
    busy_wait_ms(20); /* ensure Core 1 has entered the continuous blit loop */
    uint64_t blit_t0 = time_us_64();
    uint32_t blit_f0 = g_bench_blit_cnt;
    bench_meas_t c63_t_sram  = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_TIGHT, s_bench_sram);
    bench_meas_t c63_t_psram = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_TIGHT, psram32k);
    bench_meas_t c63_w_sram  = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_SWEEP, s_bench_sram);
    bench_meas_t c63_w_psram = measure_vm(OS9_VM_CPU_6309_NAT, OS9_BENCH_SWEEP, psram32k);
    uint32_t blit_frames = g_bench_blit_cnt - blit_f0;
    uint64_t blit_us     = time_us_64() - blit_t0;
    bench_sd_t sd_blit   = measure_sd();
    g_bench_force_blit = false;
    __dmb();

    for (unsigned i = 0u; i < OS9_BENCH_SLOTS; i++) {
        os9_mem_release(&s_kernel.mem, (uint16_t)(blk + i));
    }

    /* Non-destructive live /r0 read throughput check (256 sectors = 64 KB). */
    uint32_t r0_live_kbps = 0u;
    if (g_carrier.ok) {
        uint64_t rt0 = time_us_64();
        for (uint32_t s = 0u; s < 256u; s++) {
            carrier_psram_read_sector(s, s_bench_sec);
        }
        uint64_t rdt = time_us_64() - rt0;
        if (rdt > 0u) {
            r0_live_kbps = (uint32_t)((64u * 1000000u) / rdt);
        }
    }
    bench_drain_t1_rx();
    /* M3: re-sync OS-9 wall clock from RTC so date never falls behind after bench. */
    init_os9_clock_from_rtc(&s_kernel);

    bool csum_ok =
        t68_sram.ok && t68_psram.ok && t63_sram.ok && t63_psram.ok &&
        w68_sram.ok && w68_psram.ok && w63_sram.ok && w63_psram.ok &&
        c63_t_sram.ok && c63_t_psram.ok && c63_w_sram.ok && c63_w_psram.ok &&
        t68_sram.csum == OS9_BENCH_TIGHT_CSUM && t68_psram.csum == OS9_BENCH_TIGHT_CSUM &&
        t63_sram.csum == OS9_BENCH_TIGHT_CSUM && t63_psram.csum == OS9_BENCH_TIGHT_CSUM &&
        w68_sram.csum == OS9_BENCH_SWEEP_CSUM && w68_psram.csum == OS9_BENCH_SWEEP_CSUM &&
        w63_sram.csum == OS9_BENCH_SWEEP_CSUM && w63_psram.csum == OS9_BENCH_SWEEP_CSUM &&
        c63_t_sram.csum == OS9_BENCH_TIGHT_CSUM && c63_t_psram.csum == OS9_BENCH_TIGHT_CSUM &&
        c63_w_sram.csum == OS9_BENCH_SWEEP_CSUM && c63_w_psram.csum == OS9_BENCH_SWEEP_CSUM;

    uint32_t blit_fps10 = (blit_us > 0u)
        ? (uint32_t)(((uint64_t)blit_frames * 10000000u) / blit_us) : 0u;
    uint32_t late_delta = audio_late_refills() - late0;
    unsigned clk_mhz = (unsigned)(g_board.clk_sys_hz / 1000000u);

    log_printf("bench: clk=%uMHz boot=%lums csum=%s aud_late=%lu temp=%dC lcd=%lu.%luFPS(%lufr)\n",
               clk_mhz, (unsigned long)g_boot_ms, csum_ok ? "OK" : "FAIL",
               (unsigned long)late_delta, g_die_temp_c,
               (unsigned long)(blit_fps10 / 10u), (unsigned long)(blit_fps10 % 10u),
               (unsigned long)blit_frames);
    log_printf("bench: 6809 tight  SRAM=%u.%02uMHz(%luus) PSRAM=%u.%02uMHz(%luus)\n",
               (unsigned)(t68_sram.eff_khz / 1000u),  (unsigned)((t68_sram.eff_khz % 1000u) / 10u),
               (unsigned long)t68_sram.us,
               (unsigned)(t68_psram.eff_khz / 1000u), (unsigned)((t68_psram.eff_khz % 1000u) / 10u),
               (unsigned long)t68_psram.us);
    log_printf("bench: 6309 tight  SRAM=%u.%02uMHz(%luus) PSRAM=%u.%02uMHz(%luus)\n",
               (unsigned)(t63_sram.eff_khz / 1000u),  (unsigned)((t63_sram.eff_khz % 1000u) / 10u),
               (unsigned long)t63_sram.us,
               (unsigned)(t63_psram.eff_khz / 1000u), (unsigned)((t63_psram.eff_khz % 1000u) / 10u),
               (unsigned long)t63_psram.us);
    log_printf("bench: 6809 sweep  SRAM=%u.%02uMHz(%luus) PSRAM=%u.%02uMHz(%luus)\n",
               (unsigned)(w68_sram.eff_khz / 1000u),  (unsigned)((w68_sram.eff_khz % 1000u) / 10u),
               (unsigned long)w68_sram.us,
               (unsigned)(w68_psram.eff_khz / 1000u), (unsigned)((w68_psram.eff_khz % 1000u) / 10u),
               (unsigned long)w68_psram.us);
    log_printf("bench: 6309 sweep  SRAM=%u.%02uMHz(%luus) PSRAM=%u.%02uMHz(%luus)\n",
               (unsigned)(w63_sram.eff_khz / 1000u),  (unsigned)((w63_sram.eff_khz % 1000u) / 10u),
               (unsigned long)w63_sram.us,
               (unsigned)(w63_psram.eff_khz / 1000u), (unsigned)((w63_psram.eff_khz % 1000u) / 10u),
               (unsigned long)w63_psram.us);
    log_printf("bench: 6309+LCD    tight S=%u.%02u P=%u.%02u | sweep S=%u.%02u P=%u.%02u MHz\n",
               (unsigned)(c63_t_sram.eff_khz / 1000u),  (unsigned)((c63_t_sram.eff_khz % 1000u) / 10u),
               (unsigned)(c63_t_psram.eff_khz / 1000u), (unsigned)((c63_t_psram.eff_khz % 1000u) / 10u),
               (unsigned)(c63_w_sram.eff_khz / 1000u),  (unsigned)((c63_w_sram.eff_khz % 1000u) / 10u),
               (unsigned)(c63_w_psram.eff_khz / 1000u), (unsigned)((c63_w_psram.eff_khz % 1000u) / 10u));
    log_printf("bench: SD sector  idle=%luus worst=%luus(%lu) | +LCD=%luus worst=%luus(%lu) redraw=%luus\n",
               (unsigned long)sd_idle.mean_us, (unsigned long)sd_idle.worst_us,
               (unsigned long)sd_idle.reads, (unsigned long)sd_blit.mean_us,
               (unsigned long)sd_blit.worst_us, (unsigned long)sd_blit.reads,
               (unsigned long)sd_blit.redraw_us);
    log_printf("bench: /r0 boot W=%lu R=%lu KB/s | live R=%lu KB/s\n",
               (unsigned long)g_carrier.write_kbps,
               (unsigned long)g_carrier.read_kbps,
               (unsigned long)r0_live_kbps);

    bench_append(out, cap, len, "Bench @%uMHz boot=%lums csum=%s temp=%dC\n",
                 clk_mhz, (unsigned long)g_boot_ms, csum_ok ? "OK" : "FAIL", g_die_temp_c);
    bench_append(out, cap, len, "6809 tight S=%u.%02u P=%u.%02u MHz\n",
                 (unsigned)(t68_sram.eff_khz / 1000u),  (unsigned)((t68_sram.eff_khz % 1000u) / 10u),
                 (unsigned)(t68_psram.eff_khz / 1000u), (unsigned)((t68_psram.eff_khz % 1000u) / 10u));
    bench_append(out, cap, len, "6309 tight S=%u.%02u P=%u.%02u MHz\n",
                 (unsigned)(t63_sram.eff_khz / 1000u),  (unsigned)((t63_sram.eff_khz % 1000u) / 10u),
                 (unsigned)(t63_psram.eff_khz / 1000u), (unsigned)((t63_psram.eff_khz % 1000u) / 10u));
    bench_append(out, cap, len, "6809 sweep S=%u.%02u P=%u.%02u MHz\n",
                 (unsigned)(w68_sram.eff_khz / 1000u),  (unsigned)((w68_sram.eff_khz % 1000u) / 10u),
                 (unsigned)(w68_psram.eff_khz / 1000u), (unsigned)((w68_psram.eff_khz % 1000u) / 10u));
    bench_append(out, cap, len, "6309 sweep S=%u.%02u P=%u.%02u MHz\n",
                 (unsigned)(w63_sram.eff_khz / 1000u),  (unsigned)((w63_sram.eff_khz % 1000u) / 10u),
                 (unsigned)(w63_psram.eff_khz / 1000u), (unsigned)((w63_psram.eff_khz % 1000u) / 10u));
    bench_append(out, cap, len, "+LCD(%lu.%luF) T:%u.%02u/%u.%02u W:%u.%02u/%u.%02u\n",
                 (unsigned long)(blit_fps10 / 10u), (unsigned long)(blit_fps10 % 10u),
                 (unsigned)(c63_t_sram.eff_khz / 1000u),  (unsigned)((c63_t_sram.eff_khz % 1000u) / 10u),
                 (unsigned)(c63_t_psram.eff_khz / 1000u), (unsigned)((c63_t_psram.eff_khz % 1000u) / 10u),
                 (unsigned)(c63_w_sram.eff_khz / 1000u),  (unsigned)((c63_w_sram.eff_khz % 1000u) / 10u),
                 (unsigned)(c63_w_psram.eff_khz / 1000u), (unsigned)((c63_w_psram.eff_khz % 1000u) / 10u));
    bench_append(out, cap, len, "/r0 W=%lu R=%lu(live %lu)KB/s late=%lu\n",
                 (unsigned long)g_carrier.write_kbps,
                 (unsigned long)g_carrier.read_kbps,
                 (unsigned long)r0_live_kbps,
                 (unsigned long)late_delta);
    return true;
}

static void ov_on_refresh(void *ctx, os9_ov_drive_info_t drives[OS9_OVERLAY_MAX_DRIVES],
                          bool *status_bar, uint8_t *lcd_bkl, uint8_t *kbd_bkl) {
    (void)ctx;
    for (unsigned d = 0; d < OS9_OVERLAY_MAX_DRIVES; d++) {
        os9_pcalc_drive_info_t di;
        pcalc_get_drive_info(NULL, d + 1u, &di);
        drives[d].mounted       = di.mounted;
        drives[d].read_only     = di.read_only;
        drives[d].total_sectors = di.total_sectors;
        snprintf(drives[d].path, sizeof(drives[d].path), "%s", di.path);
    }
    *status_bar = s_win_mgr.status_bar;
    *lcd_bkl    = s_backlight;
    *kbd_bkl    = s_kbd_bkl;
}

static unsigned ov_on_list_imgs(void *ctx, char paths[][OS9_OVERLAY_PATH_MAX],
                                unsigned max_imgs) {
    (void)ctx;
    return sd_blk_list_images(paths, max_imgs);
}

static uint8_t ov_on_mount(void *ctx, uint8_t drive_idx, const char *path) {
    (void)ctx;
    return os9_pcalc_mount_drive(&s_pcalc, drive_idx, path);
}

static uint8_t ov_on_unmount(void *ctx, uint8_t drive_idx) {
    (void)ctx;
    return os9_pcalc_unmount_drive(&s_pcalc, drive_idx);
}

static void ov_on_set_bar(void *ctx, bool on) {
    (void)ctx;
    os9_win_set_status_bar(&s_win_mgr, on);
}

static os9_joy_mode_t ov_on_get_joy(void *ctx) {
    (void)ctx;
    return (os9_joy_mode_t)s_win_mgr.joy.mode;
}

static void ov_on_set_joy(void *ctx, os9_joy_mode_t mode) {
    (void)ctx;
    os9_win_set_joystick(&s_win_mgr, mode);
    log_printf("joystick: %s\n", os9_joy_mode_label(mode));
}

static bool ov_on_get_view(void *ctx) {
    (void)ctx;
    return s_win_mgr.subpixel;
}

static void ov_on_set_view(void *ctx, bool subpixel) {
    (void)ctx;
    os9_win_set_subpixel(&s_win_mgr, subpixel);
    log_printf("view: %s\n", subpixel ? "subpixel" : "averaged");
}

/* The random phase is a bit of the microsecond timer, which the SD card and the owner's
 * finger settle. */
static void set_artifacts(os9_artifacts_t how, os9_artifact_phase_t phase) {
    os9_win_set_artifacts(&s_win_mgr, how, phase, ((time_us_32() >> 3) & 1u) != 0u);
    log_printf("artifacts: %s, phase %s (%s)\n", os9_artifacts_key(how),
               os9_artifact_phase_key(phase), s_win_mgr.artifact_red ? "red" : "blue");
}

static void ov_on_get_artifacts(void *ctx, os9_artifacts_t *how, os9_artifact_phase_t *phase) {
    (void)ctx;
    *how   = s_win_mgr.artifacts;
    *phase = s_win_mgr.artifact_phase;
}

static void ov_on_set_artifacts(void *ctx, os9_artifacts_t how, os9_artifact_phase_t phase) {
    (void)ctx;
    set_artifacts(how, phase);
}

static void ov_on_reboot(void *ctx) {
    (void)ctx;
    trigger_clean_reboot();
}

static void pump_keyboard(bool feed_os9) {
    uint8_t state, code;
    while (kbd_pop(&state, &code)) {
        if (s_overlay.open) {
            /* Keep Alt/Ctrl/Shift state synced even while overlay is open. */
            if (code == OS9_PCKEY_ALT || code == OS9_PCKEY_CTRL ||
                code == OS9_PCKEY_SHL || code == OS9_PCKEY_SHR) {
                (void)os9_keymap_feed_ex(&s_keymap, state, code, false, false, false);
                if (feed_os9) {
                    os9_scf_set_kysns(&os9_win_active(&s_win_mgr)->scf, s_keymap.kysns);
                }
                continue;
            }
            /* L9: Ctrl+Alt+Del still works cleanly while overlay is open. */
            if (state == OS9_KBD_PRESS && s_keymap.ctrl && s_keymap.alt &&
                code == OS9_PCKEY_DEL) {
                trigger_clean_reboot();
                continue;
            }
            /* on_mount / on_list_imgs run Core 1 RPCs; snapshot publish takes lock. */
            (void)os9_overlay_handle_key(&s_overlay, state, code);
            continue;
        }
        os9_win_t *aw = os9_win_active(&s_win_mgr);
        os9_key_result_t res = os9_keymap_feed_ex(
            &s_keymap, state, code,
            feed_os9 ? aw->scf.kysns_mode : false,
            os9_win_mouse_is_enabled(&s_win_mgr),
            os9_joy_on(&s_win_mgr.joy));
        if (feed_os9) {
            os9_scf_set_kysns(&aw->scf, s_keymap.kysns);
        }
        if (res.kind == OS9_KEY_HOTKEY) {
            if (!os9_win_mouse_hotkey(&s_win_mgr, res.hotkey, res.ch)) handle_hotkey(res.hotkey);
            /* The menu has let go of the arrows and Space, and a window left keeps
             * none of them held. */
            os9_win_t *nw = os9_win_active(&s_win_mgr);
            if (feed_os9) {
                if (nw != aw) os9_scf_set_kysns(&aw->scf, 0u);
                os9_scf_set_kysns(&nw->scf, s_keymap.kysns);
            }
        } else if (res.kind == OS9_KEY_CHAR && feed_os9) {
            os9_io_scf_feed(&s_io, &s_kernel, &aw->scf, res.ch);
        }
        /* After the hotkey: Ctrl+Tab and another window can give the arrows to the
         * keyboard mouse. */
        os9_win_joy_keys(&s_win_mgr, s_keymap.joy);
    }
}

static void pump_serial_t1(void) {
    uint8_t ch;
    while (serial_t1_pop_rx(&ch)) {
        os9_io_scf_feed(&s_io, &s_kernel, &s_t1_dev, ch);
    }
    os9_io_scf_pump_tx(&s_io, &s_kernel, &s_t1_dev);
}

static uint32_t s_ssp_worst_us; /* the longest pump since the last heartbeat */

/* The speech alone: also while Core 0 waits for the card (sd_blk.h). */
static void make_speech(void) {
    uint32_t t0 = time_us_32();
    os9_ssp_pump(&s_ssp);
    uint32_t dt = time_us_32() - t0;
    if (dt > s_ssp_worst_us) s_ssp_worst_us = dt;
}

static void pump_ssp(void) {
    if (!s_ssp_ok) return;
    make_speech();
    os9_io_scf_pump_tx(&s_io, &s_kernel, &s_ssp_dev);
}

static void pump_net(void) {
#if PICO_OS9_WIFI
    if (s_net_ok) os9_net_pump(&s_net, &s_io, &s_kernel, (uint32_t)(time_us_64() / 1000u));
#endif
}

static uint8_t spawn_shell_with_param(const char *shell_mod_name,
                                      const char *term_dev,
                                      const char *param) {
    uint8_t  err = OS9_E_OK;
    uint16_t plen = (uint16_t)strlen(param);
    uint8_t  pid = os9_kernel_spawn(&s_kernel, shell_mod_name, 0u, 0u,
                                    param, plen, &err);
    if (pid == 0u && err == OS9_E_MNF) {
        /* Reload /dd/cmds/shell if a previous shell exited without `link shell`. */
        if (os9_io_load_module_file(&s_io, &s_kernel, "/dd/cmds/shell", NULL) == OS9_E_OK) {
            pid = os9_kernel_spawn(&s_kernel, shell_mod_name, 0u, 0u,
                                   param, plen, &err);
        }
    }
    if (pid == 0u) {
        log_printf("os9: spawn '%s' on %s failed: err #%u\n",
                   shell_mod_name, term_dev, (unsigned)err);
        return 0u;
    }
    err = os9_io_init_proc(&s_io, &s_kernel, pid, term_dev, "/dd", "/dd/cmds");
    if (err != OS9_E_OK) {
        err = os9_io_init_proc(&s_io, &s_kernel, pid, term_dev, "/dd", "/dd");
    }
    if (err != OS9_E_OK) {
        log_printf("os9: init_proc pid=%u (%s) failed: err #%u\n",
                   (unsigned)pid, term_dev, (unsigned)err);
        return 0u;
    }
    return pid;
}

static uint8_t spawn_shell_on(const char *shell_mod_name, const char *term_dev) {
    return spawn_shell_with_param(shell_mod_name, term_dev, "\r");
}

static uint8_t spawn_root_shell(const char *shell_mod_name) {
    return spawn_shell_on(shell_mod_name, "/term");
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

static bool r0_preload_read_cb(void *ctx, uint32_t lsn, uint32_t count, uint8_t *buf) {
    (void)ctx;
    return sd_blk_preload_read_chunk(lsn, count, buf);
}

int main(void) {
    uint64_t boot_t0_us = time_us_64();

    board_stacks_paint();
    /* Start at bootrom-native 150 MHz (explicit 1.10 V rail), read /os9/os9.ini
     * from SD while single-core, then switch ONCE to target clock (150 or 300 MHz)
     * before initializing stdio, QSPI PSRAM check, carrier PSRAM, audio, and Core 1
     * (HW §3). */
    g_clocks_ok = board_init_clocks_mhz(150u);
    sd_blk_early_boot_ini(&g_ini, &g_sd_boot);

    unsigned target_mhz = (g_ini.clock_mhz == 150u || g_ini.clock_mhz == 300u)
                              ? (unsigned)g_ini.clock_mhz
                              : board_default_clock_mhz();
    if (target_mhz != 150u) {
        g_clocks_ok = board_init_clocks_mhz(target_mhz);
        /* L10: re-apply SPI0 baud whenever sd_init succeeded, even if FAT mount failed. */
        if (g_sd_boot.sd_status == (int)SD_OK) {
            g_sd_boot.sd_hz = sd_reapply_baud();
        }
    }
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
                        num_blocks, g_ini.cpu_mode);
        os9_mem_mark_not_ram(&s_kernel.mem, (uint16_t)(num_blocks - 1u));
        g_free_kb = (uint16_t)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u));
    }

    os9_win_mgr_init(&s_win_mgr, &s_kernel.mem, &s_kernel, g_ini.console_sty);
    os9_win_mgr_set_lock(&s_win_mgr, win_lock_cb, win_unlock_cb, NULL);
    os9_win_mgr_set_bell(&s_win_mgr, on_audio_bell, NULL);
    os9_win_mgr_set_tone(&s_win_mgr, on_audio_tone, NULL);
    os9_win_set_status_bar(&s_win_mgr, g_ini.status_bar);
    os9_win_set_subpixel(&s_win_mgr, g_ini.subpixel);
    set_artifacts(g_ini.artifacts, g_ini.artifact_phase);
    os9_win_set_joystick(&s_win_mgr, g_ini.joystick);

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

    if (!g_sd_boot.slots[0].mounted && g_ini.dd_dev[0] == '\0') {
        halt_with_message(
            "No NitrOS-9 disk image found on SD card.\n"
            "Copy a Level 2 .dsk or .vhd image to:\n"
            "  /os9/boot.vhd  or  /os9/boot.dsk\n"
            "(or any .dsk/.vhd inside /os9/ on SD).");
    }

    if (g_ini.vm_speed_khz >= 100u && g_ini.vm_speed_khz <= 20000u) {
        set_vm_speed_khz(NULL, g_ini.vm_speed_khz);
    }

    init_os9_clock_from_rtc(&s_kernel);

    os9_io_init(&s_io);
    os9_io_attach_kernel(&s_io, &s_kernel);
    (void)os9_io_register_win_mgr(&s_io, &s_win_mgr);
    serial_t1_init(&s_t1_dev);
    (void)os9_io_register_scf(&s_io, "t1", &s_t1_dev);
    if (s_ssp_ok) {
        os9_ssp_out_t out;
        audio_speech_out(&out, SSC_SAMPLE_HZ);
        os9_ssp_init(&s_ssp, s_bench_sram, s_bench_sram + TMS7000_ROM_SIZE, &out, &s_ssp_dev);
        (void)os9_io_register_scf(&s_io, "ssp", &s_ssp_dev);
        sd_blk_set_wait_work(make_speech);
    }
#if PICO_OS9_WIFI
    if (g_net.state != NET_OFF) {
        os9_net_ops_t ops = net_ops();
        s_net_ok = os9_net_init(&s_net, &ops, &s_io);
        s_net.may_listen = g_ini.net_listen;
    }
#endif

    /* 5. Mount /h0 (default /dd) and pre-register /d0../d3 for live hot-swap (M8). */
    static const char *const k_dev_names[SD_BLK_MAX_SLOTS] = {
        "h0", "d0", "d1", "d2", "d3"
    };
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        os9_block_dev_t bdev;
        if (sd_blk_make_bdev(i, &bdev)) {
            /* M3: consistent drive_num with live mount (/h0=0, /d0=0../d3=3). */
            uint8_t drv_num = (i == 0u) ? 0u : (uint8_t)(i - 1u);
            uint8_t err = os9_rbf_mount(&s_rbf_vols[i], &s_io.rbf_cache,
                                        (uint8_t)i, drv_num, &bdev);
            if (err != OS9_E_OK) {
                log_printf("os9: rbf_mount /%s (%s) failed: err #%u\n",
                           k_dev_names[i], g_sd_boot.slots[i].path, (unsigned)err);
                if (i == 0u && g_ini.dd_dev[0] == '\0') {
                    halt_with_message("ERROR: /h0 image is not a valid OS-9 RBF disk.");
                }
            } else {
                log_printf("os9: mounted /%s <- %s (%lu sectors)\n",
                           k_dev_names[i], g_sd_boot.slots[i].path,
                           (unsigned long)bdev.total_sectors);
            }
        }
        /* Always register /h0 and /d0../d3 so `mount /dN <img.dsk>` works live. */
        os9_io_register_rbf(&s_io, k_dev_names[i], &s_rbf_vols[i], (i == 0u));
    }

    /* 5a. Initialize PicoCalc `mount`/`pcalc` controller, resident OS-9 modules,
     *     and the F5 System Overlay Menu (design.md §6.2, §7 M8). */
    os9_rbf_vol_t *d_vols[OS9_PCALC_DRIVES] = {
        &s_rbf_vols[1], &s_rbf_vols[2], &s_rbf_vols[3], &s_rbf_vols[4]
    };
    os9_pcalc_ops_t pc_ops = {
        .ctx              = NULL,
        .get_drive_info   = pcalc_get_drive_info,
        .mount_drive      = pcalc_mount_drive,
        .unmount_drive    = pcalc_unmount_drive,
        .create_disk      = pcalc_create_disk,
        .get_hw_info      = pcalc_get_hw_info,
        .set_lcd_bkl      = req_set_lcd_bkl,
        .set_kbd_bkl      = req_set_kbd_bkl,
        .set_clock_mhz    = pcalc_set_clock_mhz,
        .set_vm_speed_khz = set_vm_speed_khz,
        .save_ini         = save_current_ini,
        .run_bench        = pcalc_run_bench,
    };
    os9_pcalc_init(&s_pcalc, &s_kernel, &s_io, &s_win_mgr, d_vols, &pc_ops);
    (void)os9_pcalc_install_modules(&s_kernel);

    os9_overlay_ops_t ov_ops = {
        .ctx              = NULL,
        .on_refresh       = ov_on_refresh,
        .on_list_imgs     = ov_on_list_imgs,
        .on_mount         = ov_on_mount,
        .on_unmount       = ov_on_unmount,
        .on_set_bar       = ov_on_set_bar,
        .on_set_lcd_bkl   = req_set_lcd_bkl,
        .on_set_kbd_bkl   = req_set_kbd_bkl,
        .on_get_speed_khz = get_vm_speed_khz,
        .on_set_speed_khz = set_vm_speed_khz,
        .on_save_ini      = save_current_ini,
        .on_reboot        = ov_on_reboot,
        .on_get_joy       = ov_on_get_joy,
        .on_set_joy       = ov_on_set_joy,
        .on_get_view      = ov_on_get_view,
        .on_set_view      = ov_on_set_view,
        .on_get_artifacts = ov_on_get_artifacts,
        .on_set_artifacts = ov_on_set_artifacts,
    };
    os9_overlay_init(&s_overlay, &ov_ops);
    os9_overlay_set_lock(&s_overlay, win_lock_cb, win_unlock_cb, NULL);
    s_overlay_ready = true;

    /* 5b. Mount 8 MB carrier PSRAM RAM disk as /r0 (design.md §5.3, §7 M5, M9). */
    if (g_carrier.ok && g_carrier.bytes >= (64u * 1024u)) {
        os9_block_dev_t r0_bdev;
        if (carrier_psram_make_bdev(&r0_bdev, g_carrier.bytes)) {
            bool try_preserve = g_soft_reboot && (g_ini.ramdisk_mode != OS9_RAMDISK_FORMAT);
            bool preload_opened = false;
            os9_r0_preload_src_t pre_src;
            memset(&pre_src, 0, sizeof(pre_src));

            if (g_ini.ramdisk_mode == OS9_RAMDISK_PRELOAD && g_ini.ramdisk_path[0] != '\0') {
                uint32_t pre_secs = 0u;
                int pre_fr = 0;
                if (sd_blk_preload_open(g_ini.ramdisk_path, &pre_secs, &pre_fr)) {
                    preload_opened        = true;
                    pre_src.total_sectors = pre_secs;
                    pre_src.chunk_buf     = s_preload_chunk;
                    pre_src.chunk_secs    = SD_BLK_PRELOAD_CHUNK;
                    pre_src.read_sectors  = r0_preload_read_cb;
                } else {
                    /* L6: log exact FatFs error code (e.g. FR_LOCKED if also mounted). */
                    log_printf("os9: preload /r0 open '%s' failed (fr=%d); formatting blank\n",
                               g_ini.ramdisk_path, pre_fr);
                }
            }

            bool pre_oversize = false;
            uint8_t r0_err = OS9_E_OK;
            uint64_t r0_t0 = time_us_64();
            os9_r0_boot_result_t r0_res = os9_rbf_ramdisk_boot(
                &s_r0_vol, &s_io.rbf_cache, 5u, 0u, &r0_bdev,
                try_preserve, preload_opened ? &pre_src : NULL,
                &s_kernel.time, &pre_oversize, &r0_err);
            uint64_t r0_us = time_us_64() - r0_t0;
            if (preload_opened) {
                sd_blk_preload_close();
            }
            if (pre_oversize) {
                log_printf("os9: preload '%s' (%lu sectors) exceeds /r0 (%lu sectors); formatted blank\n",
                           g_ini.ramdisk_path, (unsigned long)pre_src.total_sectors,
                           (unsigned long)r0_bdev.total_sectors);
            }
            if (r0_res == OS9_R0_PRESERVED) {
                os9_io_register_rbf(&s_io, "r0", &s_r0_vol, false);
                log_printf("os9: mounted /r0 (preserved %lu sectors)\n",
                           (unsigned long)s_r0_vol.dd_tot);
            } else if (r0_res == OS9_R0_PRELOADED) {
                os9_io_register_rbf(&s_io, "r0", &s_r0_vol, false);
                log_printf("os9: preloaded /r0 <- %s (%lu sectors, %lu ms)\n",
                           g_ini.ramdisk_path, (unsigned long)pre_src.total_sectors,
                           (unsigned long)(r0_us / 1000u));
            } else if (r0_res == OS9_R0_FORMATTED) {
                os9_io_register_rbf(&s_io, "r0", &s_r0_vol, false);
                log_printf("os9: formatted /r0 (%lu sectors, %lu us)\n",
                           (unsigned long)r0_bdev.total_sectors,
                           (unsigned long)r0_us);
            } else {
                log_printf("os9: format /r0 failed: err #%u\n", (unsigned)r0_err);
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

    /* 5d. Bind /dd default drive (os9.ini `dd`, default /h0). */
    const char *dd_req = (g_ini.dd_dev[0] != '\0') ? g_ini.dd_dev : "h0";
    if (!os9_io_set_default_dd_by_name(&s_io, dd_req)) {
        if (g_ini.dd_dev[0] != '\0') {
            log_printf("os9: /dd target '/%s' unavailable, falling back to /h0\n", dd_req);
            (void)os9_io_set_default_dd_by_name(&s_io, "h0");
        }
    }
    const char *dd_active = os9_io_get_dd_target_name(&s_io);
    if (dd_active == NULL) {
        halt_with_message("ERROR: /dd boot drive not mounted (check SD /os9/boot.dsk).");
    }
    log_printf("os9: /dd -> /%s\n", dd_active);

    /* 5e. Publish resident OS-9 Device Descriptor modules in moddir (mdir / xmode). */
    (void)os9_io_install_dev_descriptors(&s_io, &s_kernel);

    /* 6. Load /dd/cmds/shell, falling back to /h0 if custom /dd lacks it (M4). */
    int shell_mod = OS9_MOD_INVALID;
    uint8_t err = os9_io_load_module_file(&s_io, &s_kernel, "/dd/cmds/shell", &shell_mod);
    if ((err != OS9_E_OK || shell_mod == OS9_MOD_INVALID) &&
        strcmp(dd_active, "h0") != 0 &&
        os9_io_set_default_dd_by_name(&s_io, "h0")) {
        log_printf("os9: /%s/cmds/shell unavailable (err #%u); falling back /dd -> /h0\n",
                   dd_active, (unsigned)err);
        dd_active = "h0";
        shell_mod = OS9_MOD_INVALID;
        err = os9_io_load_module_file(&s_io, &s_kernel, "/dd/cmds/shell", &shell_mod);
    }
    if (err != OS9_E_OK || shell_mod == OS9_MOD_INVALID) {
        log_printf("os9: load /dd/cmds/shell failed: err #%u\n", (unsigned)err);
        halt_with_message("ERROR: could not load /dd/cmds/shell from /dd.");
    }

    const os9_mod_entry_t *me = &s_kernel.moddir.entries[shell_mod];
    char shell_name[OS9_MOD_NAME_MAX + 1u];
    memcpy(shell_name, me->name, me->name_len);
    shell_name[me->name_len] = '\0';

    uint8_t startup_pid = 0u;
    if (g_ini.startup && os9_io_file_exists(&s_io, "/dd/startup")) {
        startup_pid = spawn_shell_with_param(shell_name, "/term", "startup\r");
        if (startup_pid != 0u) {
            log_printf("os9: running /dd/startup (pid=%u)\n", (unsigned)startup_pid);
        }
    }
    if (startup_pid == 0u) {
        if (spawn_root_shell(shell_name) == 0u) {
            halt_with_message("ERROR: failed to spawn initial OS-9 shell.");
        }
    }

    g_free_kb = (uint16_t)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u));
    uint64_t boot_ms = (time_us_64() - boot_t0_us) / 1000u;
    g_boot_ms = (uint32_t)boot_ms;
    log_printf("os9: booted '%s' in %lu ms (free=%u KB, %u blocks, 8 windows, /t1, audio)\n",
               shell_name, (unsigned long)boot_ms,
               (unsigned)g_free_kb, (unsigned)num_blocks);

#if PICO_OS9_BENCH_BOOT
    {
        static char s_bout[512];
        size_t blen = 0u;
        (void)pcalc_run_bench(NULL, s_bout, sizeof(s_bout), &blen);
    }
#endif

    if (g_ini.t1_shell) {
        if (spawn_shell_on(shell_name, "/t1") != 0u) {
            log_printf("os9: spawned secondary shell on /t1 (os9.ini t1_shell=on)\n");
        }
    }

    /* Enable UART0 RX interrupt now that boot is complete. */
    serial_t1_enable_rx_irq();

    /* 7. Main OS-9 scheduler + 60 Hz tick + keyboard + /t1 loop. */
    uint64_t next_tick_us = time_us_64() + 16667u;
    uint32_t tick_rem     = 0u;
    uint64_t next_hb_us   = time_us_64() + 10000000u;
    uint64_t hb_cycles    = 0u;
    uint64_t hb_busy_us   = 0u;
    uint32_t hb_ssp_lines = 0u;
    unsigned last_procs     = os9_kernel_active_procs(&s_kernel);
    uint32_t last_fault_seq = 0u;

    for (;;) {
        pump_keyboard(true);
        pump_serial_t1();
        pump_ssp();
        pump_net();

        /* Exact 60 Hz OS-9 tick (1,000,000 / 60 us). */
        uint64_t now = time_us_64();
        unsigned catchup = 0u;
        while (now >= next_tick_us && catchup < 4u) {
            os9_kernel_tick(&s_kernel);
            os9_win_mouse_tick(&s_win_mgr);
            tick_rem     += 1000000u;
            next_tick_us += (tick_rem / OS9_TPS);
            tick_rem     %= OS9_TPS;
            catchup++;
        }
        if (now > next_tick_us + 100000u) {
            /* M3: re-sync OS-9 wall clock from RTC after any long stall. */
            init_os9_clock_from_rtc(&s_kernel);
            next_tick_us = now + 16667u;
        }

        /* Execute one OS-9 process slice (optionally paced to s_vm_speed_khz)
         * and measure VM throughput (§8 #12). */
        bool     ran = false;
        uint64_t t1  = now;
        if (s_vm_speed_khz == 0u) {
            uint64_t c0 = s_kernel.total_cycles;
            uint64_t t0 = time_us_64();
            ran = os9_kernel_step(&s_kernel, 4096u);
            t1  = time_us_64();
            if (ran) {
                hb_cycles  += (s_kernel.total_cycles - c0);
                hb_busy_us += (t1 - t0);
            }
        } else {
            uint64_t dt_us = (now >= s_pace_last_us) ? (now - s_pace_last_us) : 0u;
            if (dt_us > 20000u) dt_us = 20000u;
            if (dt_us > 0u) {
                s_pace_last_us = now;
                uint64_t num   = dt_us * (uint64_t)s_vm_speed_khz + s_pace_rem;
                s_pace_budget += (int64_t)(num / 1000u);
                s_pace_rem     = (uint32_t)(num % 1000u);
                int64_t max_b  = (int64_t)s_vm_speed_khz * 20;
                if (s_pace_budget > max_b) s_pace_budget = max_b;
            }
            if (s_pace_budget > 0) {
                uint32_t slice = (s_pace_budget > 512) ? 512u : (uint32_t)s_pace_budget;
                uint64_t c0    = s_kernel.total_cycles;
                uint64_t t0    = time_us_64();
                ran = os9_kernel_step(&s_kernel, slice);
                t1  = time_us_64();
                if (ran) {
                    uint64_t used  = s_kernel.total_cycles - c0;
                    s_pace_budget -= (int64_t)used;
                    hb_cycles     += used;
                    hb_busy_us    += (t1 - t0);
                } else {
                    s_pace_budget = 0;
                    s_pace_rem    = 0u;
                }
            }
        }

        g_free_kb = (uint16_t)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u));
        unsigned cur_procs = os9_kernel_active_procs(&s_kernel);
        if (cur_procs != last_procs) {
            log_printf("os9: procs %u -> %u\n", last_procs, cur_procs);
            last_procs = cur_procs;
        }

        if (s_kernel.last_fault_seq != last_fault_seq) {
            last_fault_seq = s_kernel.last_fault_seq;
            log_printf("os9: FAULT #%lu pid=%u mod=%s+$%04X reason=%u PC=$%04X addr=$%04X S=$%04X U=$%04X\n",
                       (unsigned long)last_fault_seq,
                       (unsigned)s_kernel.last_fault_pid,
                       s_kernel.last_fault_mod[0] ? s_kernel.last_fault_mod : "?",
                       (unsigned)((uint16_t)(s_kernel.last_fault_pc - s_kernel.last_fault_mod_base)),
                       (unsigned)s_kernel.last_fault_reason,
                       (unsigned)s_kernel.last_fault_pc,
                       (unsigned)s_kernel.last_fault_addr,
                       (unsigned)s_kernel.last_fault_s,
                       (unsigned)s_kernel.last_fault_u);
        }

        /* OS-9 SysGo handoff: once /dd/startup shell exits, spawn interactive shell. */
        if (startup_pid != 0u && os9_kernel_find_proc(&s_kernel, startup_pid) == NULL) {
            log_printf("os9: /dd/startup finished (status=%u), spawning interactive shell\n",
                       (unsigned)s_kernel.last_root_exit_status);
            startup_pid = 0u;
            if (spawn_root_shell(shell_name) == 0u) {
                halt_with_message("ERROR: failed to spawn interactive OS-9 shell.");
            }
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
                       "temp=%dC lcd=%luus sb_err=%lu kbd=%lu/%luus kbd_ovf=%lu aud_late=%lu t1_ovf=%lu rtc_w=%lu log_drop=%u stack=[%lu/%lu,%lu/%lu]\n",
                       (unsigned long)(t1 / 1000000u),
                       (unsigned)s_win_mgr.active_win,
                       os9_kernel_active_procs(&s_kernel),
                       (unsigned)g_free_kb,
                       (unsigned long)hb_cycles,
                       (unsigned long)hb_busy_us,
                       eff_khz / 1000u, (eff_khz % 1000u) / 10u,
                       g_die_temp_c,
                       (unsigned long)g_lcd_worst_us,
                       (unsigned long)sb_error_count(),
                       (unsigned long)kbd_events(),
                       (unsigned long)kbd_longest_poll_us(),
                       (unsigned long)kbd_overflows(),
                       (unsigned long)audio_late_refills(),
                       (unsigned long)serial_t1_rx_overflow(),
                       (unsigned long)g_clock.writes,
                       log_dropped(),
                       (unsigned long)st.used[0], (unsigned long)st.size[0],
                       (unsigned long)st.used[1], (unsigned long)st.size[1]);
            hb_cycles  = 0u;
            hb_busy_us = 0u;
            g_lcd_worst_us = 0u;
            if (s_ssp.lines != hb_ssp_lines) {
                hb_ssp_lines = s_ssp.lines;
                log_printf("hb: ssp lines=%lu pump=%luus late=%lu resets=%lu\n",
                           (unsigned long)s_ssp.lines, (unsigned long)s_ssp_worst_us,
                           (unsigned long)audio_speech_underruns(),
                           (unsigned long)s_ssp.resets);
            }
            s_ssp_worst_us = 0u;
            if (g_net.state != NET_OFF) {
                char net[64];
                net_describe(net, sizeof(net));
                log_printf("hb: net %s joins=%lu poll=%luus ctl=%luus open=%lu calls=%lu rx=%lu tx=%lu test_rx=%lu test_tx=%lu\n", net,
                           (unsigned long)g_net.joins, (unsigned long)g_net.poll_us,
                           (unsigned long)g_net.ctl_us, (unsigned long)g_net.open,
                           (unsigned long)g_net.calls,
                           (unsigned long)g_net.tcp_rx, (unsigned long)g_net.tcp_tx,
                           (unsigned long)g_net.test_rx,
                           (unsigned long)g_net.test_tx);
                g_net.poll_us = 0u;
                g_net.ctl_us  = 0u;
            }
        }

        if (!ran) {
            tight_loop_contents();
        }
    }
}
