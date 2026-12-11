/* board.c — RP2350B clocks, Plus 2 QSPI PSRAM verification, die temp & stacks.
 *
 * Adapted from BlairLeduc/pico-coco3 (HW §2.1, §2.3, §2.4, §3, §8.1).
 */

#include "board.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/psram.h"
#include "hardware/sync.h"
#include "hardware/vreg.h"
#include "hardware/xip_cache.h"
#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "pico_os9_version.h"

#if PICO_RP2350
#include "hardware/structs/qmi.h"
#include "hardware/structs/sysinfo.h"
#endif

#ifndef PICO_OS9_CLK_MHZ
#define PICO_OS9_CLK_MHZ 150u
#endif

#define BOARD_MHZ_BOOT 150u

/* APS6404L QSPI limits (hardware/psram.h). */
#define PSRAM_MAX_HZ        133000000u
#define PSRAM_MAX_SELECT_NS      8000u
#define PSRAM_MIN_DESELECT_NS      18u

static void __no_inline_not_in_flash_func(flash_timing_scale)(unsigned mul) {
    uint32_t irq = save_and_disable_interrupts();
    uint32_t t   = qmi_hw->m[0].timing;
    uint32_t div = (t & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB;
    uint32_t rx  = (t & QMI_M0_TIMING_RXDELAY_BITS) >> QMI_M0_TIMING_RXDELAY_LSB;
    div *= mul;
    rx  *= mul;
    if (div > 255u) div = 255u;
    if (rx > 7u) rx = 7u;
    t &= ~(QMI_M0_TIMING_CLKDIV_BITS | QMI_M0_TIMING_RXDELAY_BITS);
    t |= (div << QMI_M0_TIMING_CLKDIV_LSB) | (rx << QMI_M0_TIMING_RXDELAY_LSB);
    qmi_hw->m[0].timing = t;
    __dsb();
    __isb();
    restore_interrupts(irq);
}

static void __no_inline_not_in_flash_func(psram_timing_set)(uint32_t hz) {
    uint32_t div = (hz + PSRAM_MAX_HZ - 1u) / PSRAM_MAX_HZ;
    if (div == 1u && hz > 100000000u) div = 2u;
    uint32_t rx = div;
    if (hz / div > 100000000u) rx += 1u;
    uint32_t period_fs = (uint32_t)(1000000000000000ull / hz);
    uint32_t max_select = (uint32_t)(((uint64_t)PSRAM_MAX_SELECT_NS * 1000000ull) /
                                     (64ull * (uint64_t)period_fs));
    uint32_t min_deselect = (PSRAM_MIN_DESELECT_NS * 1000000u + (period_fs - 1u)) / period_fs -
                            (div + 1u) / 2u;

    uint32_t irq = save_and_disable_interrupts();
    uint32_t t = qmi_hw->m[1].timing;
    t &= ~(QMI_M1_TIMING_CLKDIV_BITS | QMI_M1_TIMING_RXDELAY_BITS |
           QMI_M1_TIMING_MAX_SELECT_BITS | QMI_M1_TIMING_MIN_DESELECT_BITS);
    t |= (div << QMI_M1_TIMING_CLKDIV_LSB) | (rx << QMI_M1_TIMING_RXDELAY_LSB) |
         (max_select << QMI_M1_TIMING_MAX_SELECT_LSB) |
         (min_deselect << QMI_M1_TIMING_MIN_DESELECT_LSB);
    qmi_hw->m[1].timing = t;
    __dsb();
    __isb();
    restore_interrupts(irq);
}

unsigned board_default_clock_mhz(void) {
    return PICO_OS9_CLK_MHZ;
}

bool board_init_clocks_mhz(unsigned target_mhz) {
    if (target_mhz != 150u && target_mhz != 300u) {
        target_mhz = BOARD_MHZ_BOOT;
    }
    const enum vreg_voltage target_vreg =
        (target_mhz > BOARD_MHZ_BOOT) ? VREG_VOLTAGE_1_20 : VREG_VOLTAGE_1_10;

    /* Always set core rail explicitly: it survives reset (HW §3). */
    if (target_mhz > BOARD_MHZ_BOOT) {
        if (clock_get_hz(clk_sys) != target_mhz * 1000000u) {
            if (clock_get_hz(clk_sys) != BOARD_MHZ_BOOT * 1000000u &&
                !set_sys_clock_khz(BOARD_MHZ_BOOT * 1000u, false)) {
                return false;
            }
            vreg_set_voltage(target_vreg);
            busy_wait_us_32(1000);
            flash_timing_scale(target_mhz / BOARD_MHZ_BOOT);
            if (!set_sys_clock_khz(target_mhz * 1000u, false)) {
                return false;
            }
        } else {
            vreg_set_voltage(target_vreg);
        }
    } else {
        if (clock_get_hz(clk_sys) != target_mhz * 1000000u) {
            if (!set_sys_clock_khz(target_mhz * 1000u, false)) {
                return false;
            }
        }
        vreg_set_voltage(target_vreg);
        busy_wait_us_32(1000);
    }

    if (psram_is_available()) {
        psram_timing_set(clock_get_hz(clk_sys));
    }

    clock_configure(clk_peri,
                    0,
                    CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS,
                    clock_get_hz(clk_sys),
                    clock_get_hz(clk_sys));
    return true;
}

bool board_init_clocks(void) {
    return board_init_clocks_mhz(PICO_OS9_CLK_MHZ);
}

/* ---- QSPI PSRAM round-trip check (HW §2.4) ---------------------------- */

static uint32_t xs32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

#define PSRAM_WORD0        0x5A5AC3C3u
#define PSRAM_CHECK_RANDOM 16384u

static void psram_round_trip(void) {
    xip_cache_clean_all();
    xip_cache_invalidate_all();
}

static uint32_t psram_pass(volatile uint32_t *w, uint32_t words, uint32_t inv) {
    uint32_t bad = 0, seed;
    w[0] = PSRAM_WORD0 ^ inv;
    for (uint32_t o = 1; o < words; o <<= 1) w[o] = (o * 0x9E3779B1u) ^ inv;
    seed = 0x2545F491u;
    for (uint32_t i = 0; i < PSRAM_CHECK_RANDOM; i++) {
        uint32_t o = xs32(&seed) & (words - 1u);
        w[o] = o ^ 0xA5A5A5A5u ^ inv;
    }
    psram_round_trip();
    seed = 0x2545F491u;
    for (uint32_t i = 0; i < PSRAM_CHECK_RANDOM; i++) {
        uint32_t o = xs32(&seed) & (words - 1u);
        if (w[o] != (o ^ 0xA5A5A5A5u ^ inv)) bad++;
    }
    uint32_t v0 = w[0];
    if (v0 != (PSRAM_WORD0 ^ inv) && v0 != (0xA5A5A5A5u ^ inv)) bad++;
    for (uint32_t o = 1; o < words; o <<= 1) {
        uint32_t v = w[o];
        if (v != ((o * 0x9E3779B1u) ^ inv) && v != (o ^ 0xA5A5A5A5u ^ inv)) bad++;
    }
    return bad;
}

bool board_psram_check(board_psram_t *r) {
    memset(r, 0, sizeof(*r));
    r->timing = qmi_hw->m[1].timing;
    if (!psram_is_available()) return false;
    r->bytes = (uint32_t)psram_get_size();
    if (r->bytes == 0u || (r->bytes & (r->bytes - 1u)) != 0u) return false;

    uint64_t t0 = time_us_64();
    volatile uint32_t *w = (volatile uint32_t *)BOARD_PSRAM_BASE;
    uint32_t words = r->bytes / 4u;
    r->bad  = psram_pass(w, words, 0u);
    r->bad += psram_pass(w, words, 0xFFFFFFFFu);
    r->us   = (uint32_t)(time_us_64() - t0);
    r->ok   = (r->bad == 0u);
    return r->ok;
}

/* ---- Die temperature sensor (HW §8.1) --------------------------------- */

static unsigned s_temp_input;

void board_temp_init(void) {
    adc_init();
    adc_set_temp_sensor_enabled(true);
#if PICO_RP2350
    s_temp_input = (sysinfo_hw->package_sel & SYSINFO_PACKAGE_SEL_BITS) ? 4u : 8u;
#else
    s_temp_input = 4u;
#endif
}

int board_temp_c(void) {
    hw_write_masked(&adc_hw->cs, s_temp_input << ADC_CS_AINSEL_LSB, ADC_CS_AINSEL_BITS);
    uint32_t sum = 0;
    for (unsigned i = 0; i < 16u; i++) sum += adc_read();
    float v = (float)sum * (3.3f / 4096.0f / 16.0f);
    float t = 27.0f - (v - 0.706f) / 0.001721f;
    return (int)(t + (t >= 0.0f ? 0.5f : -0.5f));
}

/* ---- Physical board identity (HW §2.1) -------------------------------- */

void board_identify(board_info_t *info) {
    memset(info, 0, sizeof(*info));

    info->sdk_board = PICO_BOARD;
#if PICO_RP2350
    info->sdk_platform = "rp2350";
    info->chip = (sysinfo_hw->package_sel & SYSINFO_PACKAGE_SEL_BITS) ? "RP2350A" : "RP2350B";
    info->chip_version = (uint8_t)((sysinfo_hw->chip_id >> 28) & 0xFu);
#else
    info->sdk_platform = "unknown";
    info->chip = "unknown";
    info->chip_version = 0;
#endif
    pico_get_unique_board_id_string(info->unique_id, sizeof(info->unique_id));

    info->clk_sys_hz  = clock_get_hz(clk_sys);
    info->clk_peri_hz = clock_get_hz(clk_peri);
#if PICO_RP2350
    info->qmi_timing  = qmi_hw->m[0].timing;
    info->vreg_mv     = 550u + 50u * (unsigned)vreg_get_voltage();
#endif
}

void board_log_banner(const board_info_t *info) {
    printf("\npico-os9 (%s) — NitrOS-9 Level 2 for the PicoCalc\n", PICO_OS9_VERSION);
    printf("  build target : board=%s platform=%s\n", info->sdk_board, info->sdk_platform);
    printf("  module       : id=%s chip=%s rev=%u\n",
           info->unique_id, info->chip, info->chip_version);
    printf("  clocks       : clk_sys=%lu Hz clk_peri=%lu Hz\n",
           (unsigned long)info->clk_sys_hz, (unsigned long)info->clk_peri_hz);
#if PICO_RP2350
    unsigned div = (info->qmi_timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB;
    printf("  flash, core  : QMI clkdiv %u rxdelay %lu (%lu kHz), core rail ~%u mV\n",
           div,
           (unsigned long)((info->qmi_timing & QMI_M0_TIMING_RXDELAY_BITS) >>
                           QMI_M0_TIMING_RXDELAY_LSB),
           (unsigned long)(div ? info->clk_sys_hz / div / 1000u : 0u),
           info->vreg_mv);
#endif
}

/* ---- Stack high-water marks (HW §2.3) --------------------------------- */

extern uint32_t __StackBottom, __StackTop, __StackOneBottom, __StackOneTop;

#define STACK_PAINT 0x05900590u

void board_stacks_paint(void) {
    for (uint32_t *p = &__StackOneBottom; p < &__StackOneTop; p++) *p = STACK_PAINT;
    uint32_t *limit = (uint32_t *)((uintptr_t)__builtin_frame_address(0) - 256u);
    for (uint32_t *p = &__StackBottom; p < limit; p++) *p = STACK_PAINT;
}

static uint32_t untouched(const uint32_t *bottom, const uint32_t *top) {
    const uint32_t *p = bottom;
    while (p < top && *p == STACK_PAINT) p++;
    return (uint32_t)((const uint8_t *)p - (const uint8_t *)bottom);
}

void board_stack_use(board_stack_t *s) {
    s->size[0] = (uint32_t)((uint8_t *)&__StackTop - (uint8_t *)&__StackBottom);
    s->size[1] = (uint32_t)((uint8_t *)&__StackOneTop - (uint8_t *)&__StackOneBottom);
    s->used[0] = s->size[0] - untouched(&__StackBottom, &__StackTop);
    s->used[1] = s->size[1] - untouched(&__StackOneBottom, &__StackOneTop);
}
