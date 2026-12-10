/* main.c — M0 PicoCalc hardware bring-up firmware (design.md §7 M0).
 *
 * Verifies every PicoCalc subsystem before any OS-9 kernel code is written:
 *   1. RP2350B clocks, explicit core rail (HW §3), physical board identity.
 *   2. Pimoroni Plus 2 8 MB QSPI PSRAM round-trip check (HW §2.4).
 *   3. PicoCalc carrier 8 MB SPI PSRAM (APS6404L on GP20/21/2/3): Read ID,
 *      25 MHz standard Mode 0 + 75 MHz high-speed fudge benchmark (§8 #1).
 *   4. Core 1 brings up ST7365P LCD (spi1 DMA), STM32 southbridge (i2c1),
 *      SD card + FatFs (spi0), DS3231 RTC (i2c0 when enabled), and die temp.
 *   5. Draws boot banner + PASS/FAIL report on the LCD and UART, then runs
 *      an interactive dual-core keyboard echo loop (Core 1 polls I2C kbd ->
 *      Core 0 receives keys & logs via SPSC ring -> Core 1 renders LCD).
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hardware/sync.h"
#include "hardware/timer.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "ff.h"

#include "board.h"
#include "calendar.h"
#include "carrier_psram.h"
#include "config.h"
#include "console_fb.h"
#include "kbd.h"
#include "lcd.h"
#include "log.h"
#include "pico_os9_version.h"
#include "rtc.h"
#include "sd.h"
#include "southbridge.h"
#include "storage.h"

/* ---- Shared M0 boot probe results (Core 0 writes before launching Core 1) */

static board_info_t         g_board;
static board_psram_t        g_qspi_psram;
static carrier_psram_info_t g_carrier_std;
static carrier_psram_info_t g_carrier_fast;
static bool                 g_clocks_ok;

static volatile bool g_core1_ready;

/* ---- Core 0 -> Core 1 SPSC console character ring (power of two) ------- */

#define CON_RING 256u
static char              s_con_ring[CON_RING];
static volatile uint32_t s_con_head; /* Core 0 only */
static volatile uint32_t s_con_tail; /* Core 1 only */

static void con_push(char c) {
    uint32_t head = s_con_head;
    if (head - s_con_tail >= CON_RING) return;
    s_con_ring[head & (CON_RING - 1u)] = c;
    __dmb();
    s_con_head = head + 1u;
}

static bool con_pop(char *c) {
    uint32_t tail = s_con_tail;
    if (tail == s_con_head) return false;
    __dmb();
    *c = s_con_ring[tail & (CON_RING - 1u)];
    __dmb();
    s_con_tail = tail + 1u;
    return true;
}

/* ---- Core 1: LCD text console presenter & peripheral owner ------------- */

static os9_console_fb_t s_cfb;
static uint16_t         s_line_buf[2][OS9_PANEL_W];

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

static void cfb_printf(uint8_t fg, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void cfb_printf(uint8_t fg, const char *fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    os9_cfb_set_color(&s_cfb, fg, 0u);
    os9_cfb_puts(&s_cfb, buf);
}

static void core1_main(void) {
    /* Core 1 NEVER calls sleep_us/sleep_ms (HW §9.7): use busy_wait_us_32. */
    uint32_t lcd_hz = lcd_init();
    uint32_t sb_hz  = sb_init();
    board_temp_init();
    int temp_c = board_temp_c();

    uint8_t sb_ver[2] = { 0, 0 };
    uint8_t sb_bat[2] = { 0, 0 };
    sb_status_t sb_ver_st = sb_read(SB_REG_VER, sb_ver);
    sb_status_t sb_bat_st = sb_read(SB_REG_BAT, sb_bat);

    rtc_source_t rtc_src = rtc_init();
    os9_calendar_t now_cal;
    os9_calendar_from_secs((int64_t)g_clock.secs, &now_cal);

    bool sd_det = sd_present();
    uint32_t sd_hz = 0u;
    bool sd_hc = false;
    sd_status_t sd_st = sd_det ? sd_init(&sd_hz, &sd_hc) : SD_NO_CARD;
    int fat_rc = -1;
    unsigned root_entries = 0u;
    if (sd_st == SD_OK) {
        fat_rc = storage_mount();
        if (fat_rc == FR_OK) {
            DIR dir;
            FILINFO fno;
            if (f_opendir(&dir, "/") == FR_OK) {
                while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0') {
                    root_entries++;
                }
                f_closedir(&dir);
            }
            storage_unmount();
        }
    }

    /* Log Core 1 bring-up results to UART before Core 0 begins streaming. */
    log_core1("  lcd          : ST7365P 320x320 RGB565, spi1=%lu Hz\n",
              (unsigned long)lcd_hz);
    log_core1("  southbridge  : i2c1=%lu Hz ver_st=%d ver=0x%02X bat_st=%d bat=%u%%%s\n",
              (unsigned long)sb_hz, (int)sb_ver_st, sb_ver[1],
              (int)sb_bat_st, (unsigned)(sb_bat[1] & 0x7Fu),
              (sb_bat[1] & 0x80u) ? " chg" : "");
    log_core1("  rtc          : %s (%04u-%02u-%02u %02u:%02u:%02u UTC)\n",
              (rtc_src == RTC_DS3231) ? "DS3231" : "none",
              now_cal.year, now_cal.month, now_cal.day,
              now_cal.hour, now_cal.minute, now_cal.second);
    log_core1("  sd card      : det=%d init=%d hc=%d spi0=%lu Hz fat=%d root_entries=%u\n",
              (int)sd_det, (int)sd_st, (int)sd_hc, (unsigned long)sd_hz,
              fat_rc, root_entries);
    log_core1("  die temp     : ~%d C\n", temp_c);
    log_core1("M0 ready — type on PicoCalc keyboard to echo (Ctrl+L clears).\n");

    /* Draw crisp M0 status screen on 320x320 LCD (64x32 with 5x10 font). */
    os9_cfb_init(&s_cfb, &os9_font_5x10);
    os9_cfb_set_color(&s_cfb, 11u, 1u);
    os9_cfb_puts(&s_cfb, " pico-os9 M0 Hardware Bring-Up");
    while (s_cfb.cx < s_cfb.cols && s_cfb.cy == 0u) os9_cfb_putc(&s_cfb, ' ');

    cfb_printf(7u,  "Ver : %s  %s rev%u  %lu MHz  %umV  ~%dC\n",
               PICO_OS9_VERSION, g_board.chip, g_board.chip_version,
               (unsigned long)(g_board.clk_sys_hz / 1000000u),
               g_board.vreg_mv, temp_c);
    cfb_printf(7u,  "Tgt : %s  ID:%s\n", g_board.sdk_board, g_board.unique_id);
    cfb_printf(8u,  "---------------------------------------------------------------\n");

    cfb_printf(g_qspi_psram.ok ? 10u : 12u,
               "QSPI PSRAM : %s  %lu KB  bad=%lu  %lu us\n",
               g_qspi_psram.ok ? "PASS" : "FAIL",
               (unsigned long)(g_qspi_psram.bytes / 1024u),
               (unsigned long)g_qspi_psram.bad,
               (unsigned long)g_qspi_psram.us);

    cfb_printf(g_carrier_std.ok ? 10u : 12u,
               "Carrier STD: %s  ID=%02X:%02X:%02X %luKB @%luMHz W:%lu R:%lu KB/s\n",
               g_carrier_std.ok ? "PASS" : "FAIL",
               g_carrier_std.id[0], g_carrier_std.id[1], g_carrier_std.id[2],
               (unsigned long)(g_carrier_std.bytes / 1024u),
               (unsigned long)(g_carrier_std.sck_hz / 1000000u),
               (unsigned long)g_carrier_std.write_kbps,
               (unsigned long)g_carrier_std.read_kbps);

    cfb_printf(g_carrier_fast.ok ? 10u : 14u,
               "Carrier FST: %s  @%luMHz bad=%lu W:%lu R:%lu KB/s\n",
               g_carrier_fast.ok ? "PASS" : "FAIL",
               (unsigned long)(g_carrier_fast.sck_hz / 1000000u),
               (unsigned long)g_carrier_fast.bad,
               (unsigned long)g_carrier_fast.write_kbps,
               (unsigned long)g_carrier_fast.read_kbps);

    cfb_printf(10u, "LCD ST7365P: PASS  320x320 RGB565  spi1=%lu MHz\n",
               (unsigned long)(lcd_hz / 1000000u));

    cfb_printf((sb_ver_st == SB_OK) ? 10u : 12u,
               "Southbridge: %s  ver=0x%02X  bat=%u%%%s\n",
               (sb_ver_st == SB_OK) ? "PASS" : "FAIL",
               sb_ver[1], (unsigned)(sb_bat[1] & 0x7Fu),
               (sb_bat[1] & 0x80u) ? " (chg)" : "");

    if (!sd_det) {
        cfb_printf(14u, "SD / FatFs : NONE  (no card in slot)\n");
    } else if (sd_st == SD_OK && fat_rc == FR_OK) {
        cfb_printf(10u, "SD / FatFs : PASS  %s @%lu MHz  root=%u entries\n",
                   sd_hc ? "SDHC" : "SDSC",
                   (unsigned long)(sd_hz / 1000000u), root_entries);
    } else {
        cfb_printf(12u, "SD / FatFs : FAIL  sd=%d fat=%d\n", (int)sd_st, fat_rc);
    }

    if (rtc_src == RTC_DS3231) {
        cfb_printf(10u, "DS3231 RTC : PASS  %04u-%02u-%02u %02u:%02u:%02u UTC\n",
                   now_cal.year, now_cal.month, now_cal.day,
                   now_cal.hour, now_cal.minute, now_cal.second);
    } else {
        cfb_printf(14u, "DS3231 RTC : NONE  (%s)\n",
                   PICO_OS9_DS3231 ? "not detected on i2c0" : "disabled by UART1");
    }

    cfb_printf(8u,  "---------------------------------------------------------------\n");
    cfb_printf(15u, "Keyboard echo (Ctrl+L clears):\n> ");
    cfb_flush_lcd();

    __dmb();
    g_core1_ready = true;

    uint64_t next_kbd_us = time_us_64() + 30000u;
    for (;;) {
        log_pump();

        char ch;
        bool drew = false;
        while (con_pop(&ch)) {
            if (ch == 0x0C) {
                os9_cfb_set_color(&s_cfb, 15u, 0u);
                os9_cfb_clear(&s_cfb);
                os9_cfb_puts(&s_cfb, "> ");
            } else {
                os9_cfb_set_color(&s_cfb, 15u, 0u);
                os9_cfb_putc(&s_cfb, ch);
            }
            drew = true;
        }
        if (drew) cfb_flush_lcd();

        uint64_t now = time_us_64();
        if (now >= next_kbd_us) {
            next_kbd_us = now + 30000u;
            kbd_poll();
            rtc_poll();
        }
        busy_wait_us_32(200);
    }
}

/* ---- Core 0: boot checks, then interactive echo + heartbeat ------------ */

int main(void) {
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

    /* 1. Verify Pimoroni Plus 2 QSPI PSRAM (8 MB on QMI CS1 / GP47). */
    board_psram_check(&g_qspi_psram);
    printf("  qspi psram   : %s bytes=%lu bad=%lu us=%lu timing=0x%08lX\n",
           g_qspi_psram.ok ? "PASS" : "FAIL",
           (unsigned long)g_qspi_psram.bytes,
           (unsigned long)g_qspi_psram.bad,
           (unsigned long)g_qspi_psram.us,
           (unsigned long)g_qspi_psram.timing);

    /* 2. Verify PicoCalc carrier board SPI PSRAM (APS6404L, GP20/21/2/3):
     *    First at conservative 25 MHz standard Mode 0, then bench 75 MHz fudge. */
    carrier_psram_init(25000000u, false, &g_carrier_std);
    printf("  carrier std  : %s id=%02X %02X %02X %02X %02X %02X %02X %02X "
           "bytes=%lu sck=%lu Hz bad=%lu w=%lu KB/s r=%lu KB/s\n",
           g_carrier_std.ok ? "PASS" : "FAIL",
           g_carrier_std.id[0], g_carrier_std.id[1], g_carrier_std.id[2], g_carrier_std.id[3],
           g_carrier_std.id[4], g_carrier_std.id[5], g_carrier_std.id[6], g_carrier_std.id[7],
           (unsigned long)g_carrier_std.bytes,
           (unsigned long)g_carrier_std.sck_hz,
           (unsigned long)g_carrier_std.bad,
           (unsigned long)g_carrier_std.write_kbps,
           (unsigned long)g_carrier_std.read_kbps);

    g_carrier_fast = g_carrier_std;
    uint32_t fast_hz = 0u;
    if (carrier_psram_set_speed(75000000u, true, &fast_hz)) {
        carrier_psram_verify(&g_carrier_fast);
    } else {
        g_carrier_fast.ok = false;
    }
    printf("  carrier fast : %s sck=%lu Hz bad=%lu w=%lu KB/s r=%lu KB/s\n",
           g_carrier_fast.ok ? "PASS" : "FAIL",
           (unsigned long)g_carrier_fast.sck_hz,
           (unsigned long)g_carrier_fast.bad,
           (unsigned long)g_carrier_fast.write_kbps,
           (unsigned long)g_carrier_fast.read_kbps);

    if (!g_carrier_fast.ok) {
        carrier_psram_set_speed(25000000u, false, NULL);
    }

    /* 3. Launch Core 1 for LCD, southbridge, SD/FatFs, RTC, and log pump. */
    multicore_launch_core1(core1_main);
    while (!g_core1_ready) {
        tight_loop_contents();
    }

    /* Core 0 NEVER calls printf from here on — use log_printf() only (AGENTS.md). */
    uint64_t next_hb_us = time_us_64() + 10000000u;
    for (;;) {
        uint8_t state, code;
        while (kbd_pop(&state, &code)) {
            if (state == KBD_STATE_PRESS || state == KBD_STATE_HOLD) {
                log_printf("key: state=%u code=0x%02X (%c)\n",
                           state, code, (code >= 0x20u && code < 0x7Fu) ? (char)code : '.');
                if (code == '\r' || code == '\n') {
                    con_push('\n');
                    con_push('>');
                    con_push(' ');
                } else if (code == 0x08u || code == 0x7Fu) {
                    con_push('\b');
                } else if (code == 0x0Cu) {
                    con_push(0x0C);
                } else if (code >= 0x20u && code < 0x7Fu) {
                    con_push((char)code);
                }
            }
        }

        uint64_t now = time_us_64();
        if (now >= next_hb_us) {
            next_hb_us = now + 10000000u;
            board_stack_t st;
            board_stack_use(&st);
            log_printf("hb: up=%lus sb_err=%lu kbd_ovf=%lu log_drop=%u stack=[%lu/%lu, %lu/%lu]\n",
                       (unsigned long)(now / 1000000u),
                       (unsigned long)sb_error_count(),
                       (unsigned long)kbd_overflows(),
                       log_dropped(),
                       (unsigned long)st.used[0], (unsigned long)st.size[0],
                       (unsigned long)st.used[1], (unsigned long)st.size[1]);
        }

        tight_loop_contents();
    }
}
