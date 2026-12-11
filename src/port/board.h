/* board.h — RP2350B clocks, QSPI PSRAM verification, die temp & stack watermarks.
 *
 * Carried from BlairLeduc/pico-coco3 (HW §2.1, §2.3, §2.4, §3, §8.1).
 */
#ifndef PICO_OS9_BOARD_H
#define PICO_OS9_BOARD_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    const char *sdk_board;      /* compile-time PICO_BOARD              */
    const char *sdk_platform;
    char        unique_id[17];  /* physical flash unique ID             */
    const char *chip;           /* physical RP2350A / RP2350B           */
    uint8_t     chip_version;   /* physical RP2350 revision             */
    uint32_t    clk_sys_hz;
    uint32_t    clk_peri_hz;
    uint32_t    qmi_timing;     /* flash QMI m[0].timing                */
    unsigned    vreg_mv;        /* core voltage rail in mV              */
} board_info_t;

typedef struct {
    bool     ok;                /* available and every word round-tripped */
    uint32_t bytes;             /* detected size in bytes                 */
    uint32_t bad;               /* mismatched words                       */
    uint32_t us;                /* duration of check in microseconds      */
    uint32_t timing;            /* qmi_hw->m[1].timing when checked       */
} board_psram_t;

typedef struct {
    uint32_t size[2];
    uint32_t used[2];
} board_stack_t;

/* QSPI PSRAM windows on Pimoroni Pico Plus 2 / Plus 2 W (HW §2.4, §9.3). */
#define BOARD_PSRAM_BASE    0x11000000u
#define BOARD_PSRAM_NOCACHE 0x15000000u

/* Default compile-time clk_sys target in MHz (150 or 300). */
unsigned board_default_clock_mhz(void);

/* Configure core voltage rail explicitly (HW §3), clk_sys (150 or 300 MHz),
 * QMI flash/PSRAM timing, and clk_peri = clk_sys. Call once before peripherals. */
bool board_init_clocks_mhz(unsigned target_mhz);

/* Convenience wrapper using compile-time PICO_OS9_CLK_MHZ. */
bool board_init_clocks(void);

/* Destructive round-trip verification of Plus 2 QSPI PSRAM (HW §2.4). */
bool board_psram_check(board_psram_t *r);

void board_temp_init(void);
int  board_temp_c(void);

void board_identify(board_info_t *info);
void board_log_banner(const board_info_t *info);

void board_stacks_paint(void);
void board_stack_use(board_stack_t *s);

#endif /* PICO_OS9_BOARD_H */
