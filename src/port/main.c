/* main.c — M4 PicoCalc interactive OS-9 Level 2 runtime (design.md §7 M4).
 *
 * Core 0:
 *   - Configures explicit core voltage rail & clocks (HW §3), verifies Plus 2
 *     8 MB QSPI PSRAM (HW §2.4) and carrier 8 MB SPI PSRAM (HW §8 #1).
 *   - Runs the native ARM OS-9 Level 2 kernel (os9_kernel_t + os9_io_t) backed
 *     by 8 MB QSPI PSRAM (1,024 x 8 KB physical blocks) with per-process
 *     6809/6309 VMs, 60 Hz hardware tick, and PicoCalc keyboard translation.
 *   - Boots /h0/cmds/shell from SD card RBF image (/os9/boot.vhd, boot.dsk,
 *     h0.vhd, h0.dsk, or first .vhd/.dsk in /os9/) and optional /d0../d3.
 *   - NEVER calls printf() after Core 1 starts (uses log_printf() ring only).
 *
 * Core 1:
 *   - Owns ST7365P 320x320 LCD (spi1 DMA), STM32 southbridge (i2c1), SD card
 *     + FatFs (spi0), DS3231 RTC (i2c0), and UART0 log drain exclusively.
 *   - Renders 53x32 (default 6x10), 40x32 (8x10), 64x32 (5x10), and 80x32
 *     (4x10) OS-9 VTIO text console with coalesced dirty-row DMA blits.
 *   - Services Core 0 SD RBF sector RPCs with lowest latency.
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
#include "pico_os9_version.h"
#include "rtc.h"
#include "sd_blk.h"
#include "sd_pcf.h"
#include "southbridge.h"

/* ---- Shared boot telemetry (Core 0 writes before launching Core 1) ----- */

static board_info_t         g_board;
static board_psram_t        g_qspi_psram;
static carrier_psram_info_t g_carrier;
static bool                 g_clocks_ok;
static bool                 g_soft_reboot;
static sd_blk_boot_t        g_sd_boot;

static volatile bool   g_core1_ready;
static volatile int8_t g_req_mode      = -1;   /* 0..3 console mode request */
static volatile int8_t g_req_bkl_delta = 0;    /* -1 / +1 backlight step    */
static volatile bool   g_req_reboot    = false;
static volatile bool   g_core1_halted  = false;

/* ---- Core 0 -> Core 1 SPSC OS-9 console byte ring (power of two) ------- */

#define CON_RING 2048u
static uint8_t           s_con_ring[CON_RING];
static volatile uint32_t s_con_head; /* Core 0 only */
static volatile uint32_t s_con_tail; /* Core 1 only */

static void con_push(uint8_t ch) {
    /* Backpressure cleanly if Core 1 is mid-blit/I2C poll so output never drops.
     * Core 1 never waits on Core 0, so this cannot deadlock. */
    uint32_t head = s_con_head;
    while (head - s_con_tail >= CON_RING) {
        tight_loop_contents();
    }
    s_con_ring[head & (CON_RING - 1u)] = ch;
    __dmb();
    s_con_head = head + 1u;
}

static void con_puts_os9(const char *s) {
    while (*s) {
        if (*s == '\n') {
            con_push(0x0Du);
            con_push(0x0Au);
        } else {
            con_push((uint8_t)*s);
        }
        s++;
    }
}

static bool con_pop(uint8_t *ch) {
    uint32_t tail = s_con_tail;
    if (tail == s_con_head) return false;
    __dmb();
    *ch = s_con_ring[tail & (CON_RING - 1u)];
    __dmb();
    s_con_tail = tail + 1u;
    return true;
}

/* ---- Core 1: LCD VTIO console presenter & peripheral owner ------------- */

static os9_console_fb_t s_cfb;
static uint16_t         s_line_buf[2][OS9_PANEL_W];
static uint8_t          s_backlight = 160u;

static void cfb_flush_lcd(void) {
    uint32_t dirty = s_cfb.dirty_rows;
    if (!dirty) return;
    s_cfb.dirty_rows = 0u;

    uint8_t gh = s_cfb.font->height;
    for (uint8_t r = 0; r < s_cfb.rows; r++) {
        if (!(dirty & (1u << r))) continue;
        unsigned y0 = (unsigned)r * gh;
        lcd_blit_begin(0u, y0, OS9_PANEL_W, gh);
        for (uint8_t y = 0; y < gh; y++) {
            uint16_t *buf = s_line_buf[y & 1u];
            os9_cfb_render_scanline(&s_cfb, r, y, buf);
            lcd_blit_row(buf, OS9_PANEL_W);
        }
        lcd_blit_end();
    }
}

static void cfb_boot_printf(uint8_t fg, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void cfb_boot_printf(uint8_t fg, const char *fmt, ...) {
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    os9_cfb_set_color(&s_cfb, fg, 0u);
    os9_cfb_puts(&s_cfb, buf);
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

    log_core1("  lcd          : ST7365P 320x320 RGB565, spi1=%lu Hz (default 53x32)\n",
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

    /* Default 53x32 (6x10) PicoCalc console (design.md §6.1, §7 M4). */
    os9_cfb_init(&s_cfb, &os9_font_6x10);
    os9_cfb_set_color(&s_cfb, 11u, 1u);
    os9_cfb_puts(&s_cfb, " pico-os9 ");
    os9_cfb_puts(&s_cfb, PICO_OS9_VERSION);
    while (s_cfb.cx < s_cfb.cols && s_cfb.cy == 0u) os9_cfb_putc(&s_cfb, ' ');

    cfb_boot_printf(7u, "%s %luMHz  RAM:%luKB  /r0:%luKB  Bat:%u%%\n",
                    g_board.chip,
                    (unsigned long)(g_board.clk_sys_hz / 1000000u),
                    (unsigned long)(g_qspi_psram.ok ? (g_qspi_psram.bytes / 1024u) : 0u),
                    (unsigned long)(g_carrier.ok ? (g_carrier.bytes / 1024u) : 0u),
                    (unsigned)(sb_bat[1] & 0x7Fu));
    if (g_sd_boot.slots[0].mounted) {
        cfb_boot_printf(10u, "/h0:%s  /sd:%s\n",
                        g_sd_boot.slots[0].path,
                        (g_sd_boot.fat_rc == 0) ? "FAT32" : "off");
    } else {
        cfb_boot_printf(12u, "/h0: NOT FOUND (SD det=%d fat=%d)\n",
                        (int)g_sd_boot.card_present, g_sd_boot.fat_rc);
    }
    cfb_boot_printf(8u, "Alt+1..4:Mode  Alt+Up/Dn:Bkl  Ctrl+Alt+Del:Reboot\n");
    os9_cfb_set_color(&s_cfb, 15u, 0u);
    cfb_flush_lcd();

    __dmb();
    g_core1_ready = true;

    uint64_t next_kbd_us   = time_us_64() + 25000u;
    uint64_t next_rtc_us   = time_us_64() + 1000000u;
    uint64_t last_flush_us = time_us_64();

    for (;;) {
        /* 1. Clean reboot gate: stop all SD/I2C activity before watchdog reset (HW §6.1). */
        if (g_req_reboot) {
            sd_pcf_core1_shutdown();
            sd_blk_core1_shutdown();
            log_pump();
            __dmb();
            g_core1_halted = true;
            for (;;) {
                tight_loop_contents();
            }
        }

        /* 2. Lowest-latency service for Core 0 SD block & FAT32 /sd RPCs. */
        bool busy = false;
        while (sd_blk_core1_poll() || sd_pcf_core1_poll()) {
            busy = true;
        }

        /* 3. Drain UART debug log ring. */
        log_pump();

        /* 4. Handle console mode & backlight requests from Core 0 hotkeys. */
        int8_t req_mode = g_req_mode;
        if (req_mode >= 0) {
            g_req_mode = -1;
            os9_cfb_set_mode(&s_cfb, (os9_cfb_mode_t)req_mode);
            cfb_flush_lcd();
            last_flush_us = time_us_64();
            busy = true;
        }
        int8_t bkl_delta = g_req_bkl_delta;
        if (bkl_delta != 0) {
            g_req_bkl_delta = 0;
            apply_backlight_delta(bkl_delta);
            busy = true;
        }

        /* 5. Drain up to 512 OS-9 console output bytes into s_cfb. */
        unsigned drained = 0u;
        uint8_t ch;
        while (drained < 512u && con_pop(&ch)) {
            os9_cfb_put_os9(&s_cfb, ch);
            drained++;
            busy = true;
        }

        /* 6. Flush dirty LCD rows cleanly (coalesced on bursts, immediate when caught up). */
        uint64_t now = time_us_64();
        if (s_cfb.dirty_rows != 0u &&
            (s_con_tail == s_con_head || (now - last_flush_us) >= 16000u)) {
            cfb_flush_lcd();
            last_flush_us = time_us_64();
            busy = true;
        }

        /* 7. Periodic southbridge keyboard poll (40 Hz) and RTC sync (1 Hz). */
        now = time_us_64();
        if (now >= next_kbd_us) {
            next_kbd_us = now + 25000u;
            (void)kbd_poll();
            busy = true;
        }
        if (now >= next_rtc_us) {
            next_rtc_us = now + 1000000u;
            rtc_poll();
        }

        if (!busy) {
            busy_wait_us_32(100);
        }
    }
}

/* ---- Core 0: static OS-9 kernel, I/O manager & SCF/RBF instances ------- */

static os9_kernel_t  s_kernel;
static os9_io_t      s_io;
static os9_scf_dev_t s_term_dev;
static os9_rbf_vol_t s_rbf_vols[SD_BLK_MAX_SLOTS];
static os9_rbf_vol_t s_r0_vol;
static os9_pcf_vol_t s_sd_vol;
static os9_keymap_t  s_keymap;

static void term_tx_byte(void *ctx, uint8_t ch) {
    (void)ctx;
    con_push(ch);
}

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
    case OS9_HOTKEY_MODE_53:
        os9_scf_set_size(&s_term_dev, 53u, 32u);
        g_req_mode = (int8_t)OS9_CFB_53X32;
        log_printf("mode: 53x32 (6x10)\n");
        break;
    case OS9_HOTKEY_MODE_40:
        os9_scf_set_size(&s_term_dev, 40u, 32u);
        g_req_mode = (int8_t)OS9_CFB_40X32;
        log_printf("mode: 40x32 (8x10)\n");
        break;
    case OS9_HOTKEY_MODE_64:
        os9_scf_set_size(&s_term_dev, 64u, 32u);
        g_req_mode = (int8_t)OS9_CFB_64X32;
        log_printf("mode: 64x32 (5x10)\n");
        break;
    case OS9_HOTKEY_MODE_80:
        os9_scf_set_size(&s_term_dev, 80u, 32u);
        g_req_mode = (int8_t)OS9_CFB_80X32;
        log_printf("mode: 80x32 (4x10)\n");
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
        os9_key_result_t res = os9_keymap_feed(&s_keymap, state, code,
                                               feed_os9 ? s_term_dev.kysns_mode : false);
        if (feed_os9) {
            os9_scf_set_kysns(&s_term_dev, s_keymap.kysns);
        }
        if (res.kind == OS9_KEY_HOTKEY) {
            handle_hotkey(res.hotkey);
        } else if (res.kind == OS9_KEY_CHAR && feed_os9) {
            os9_io_scf_feed(&s_io, &s_kernel, &s_term_dev, res.ch);
        }
    }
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
    con_puts_os9("\n");
    con_puts_os9(msg);
    con_puts_os9("\nPress Ctrl+Alt+Del to reboot.\n");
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

    /* 3. Launch Core 1 (LCD, southbridge, SD/FatFs, RTC, UART log pump). */
    multicore_launch_core1(core1_main);
    while (!g_core1_ready) {
        tight_loop_contents();
    }

    /* Core 0 NEVER calls printf from here on — use log_printf() only (AGENTS.md). */
    os9_keymap_init(&s_keymap);

    /* Clear any pre-boot events that arrived before Core 1 drained the FIFO. */
    uint8_t dummy_st, dummy_cd;
    while (kbd_pop(&dummy_st, &dummy_cd)) {}

    if (!g_qspi_psram.ok || g_qspi_psram.bytes < (256u * 1024u)) {
        halt_with_message("ERROR: Plus 2 QSPI PSRAM verification failed.");
    }

    if (!g_sd_boot.slots[0].mounted) {
        halt_with_message(
            "No NitrOS-9 disk image found on SD card.\n"
            "Copy a Level 2 .dsk or .vhd image to:\n"
            "  /os9/boot.vhd  or  /os9/boot.dsk\n"
            "(or any .dsk/.vhd inside /os9/ on SD).");
    }

    /* 4. Initialize native ARM OS-9 Level 2 kernel in 8 MB QSPI PSRAM. */
    uint16_t num_blocks = (uint16_t)(g_qspi_psram.bytes / OS9_BLOCK_SIZE);
    if (num_blocks > OS9_MAX_BLOCKS) num_blocks = OS9_MAX_BLOCKS;

    os9_kernel_init(&s_kernel, (uint8_t *)(uintptr_t)BOARD_PSRAM_BASE,
                    num_blocks, OS9_VM_CPU_6309_NAT);
    /* Reserve top block as NotRAM so NitrOS-9 3.3.0 mfree formats the final
     * free run cleanly (matches CoCo 3 $FF I/O block). */
    os9_mem_mark_not_ram(&s_kernel.mem, (uint16_t)(num_blocks - 1u));
    init_os9_clock_from_rtc(&s_kernel);

    os9_io_init(&s_io);
    os9_io_attach_kernel(&s_io, &s_kernel);

    os9_scf_dev_init(&s_term_dev, term_tx_byte, NULL, 53u, 32u, false);
    os9_io_register_scf(&s_io, "term", &s_term_dev);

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

    uint64_t boot_ms = (time_us_64() - boot_t0_us) / 1000u;
    log_printf("os9: booted '%s' in %lu ms (free=%u KB, %u blocks)\n",
               shell_name, (unsigned long)boot_ms,
               (unsigned)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u)),
               (unsigned)num_blocks);

    /* 7. Main OS-9 scheduler + 60 Hz tick + keyboard loop. */
    uint64_t next_tick_us = time_us_64() + 16667u;
    uint32_t tick_rem     = 0u;
    uint64_t next_hb_us   = time_us_64() + 10000000u;
    uint64_t hb_cycles    = 0u;
    uint64_t hb_busy_us   = 0u;

    for (;;) {
        pump_keyboard(true);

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

        /* Respawn shell if all processes exited (e.g. user ran `ex`). */
        if (os9_kernel_active_procs(&s_kernel) == 0u) {
            flush_all_rbf_vols();
            char rmsg[64];
            snprintf(rmsg, sizeof(rmsg), "\n[shell exited (status %u) - respawning]\n",
                     (unsigned)s_kernel.last_root_exit_status);
            con_puts_os9(rmsg);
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
            log_printf("hb: up=%lus procs=%u free=%uKB cyc=%lu busy=%luus eff=%u.%02uMHz "
                       "sb_err=%lu kbd_ovf=%lu log_drop=%u stack=[%lu/%lu,%lu/%lu]\n",
                       (unsigned long)(t1 / 1000000u),
                       os9_kernel_active_procs(&s_kernel),
                       (unsigned)(s_kernel.mem.free_blocks * (OS9_BLOCK_SIZE / 1024u)),
                       (unsigned long)hb_cycles,
                       (unsigned long)hb_busy_us,
                       eff_khz / 1000u, (eff_khz % 1000u) / 10u,
                       (unsigned long)sb_error_count(),
                       (unsigned long)kbd_overflows(),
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
