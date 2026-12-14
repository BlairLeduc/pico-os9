/* southbridge.c — PicoCalc STM32 MCU on i2c1 (carried from pico-coco3, HW §6). */

#include "southbridge.h"

#include <stdbool.h>
#include <stddef.h>

#include "hardware/gpio.h"
#include "hardware/i2c.h"
#include "pico/stdlib.h"

#define SB_I2C        i2c1
#define SB_PIN_SDA    6
#define SB_PIN_SCL    7
#define SB_ADDR       0x1Fu
#define SB_HZ         10000u
#define SB_TIMEOUT_US 20000u
#define SB_BATCH_TIMEOUT_US 40000u      /* 18 bytes take 16.2 ms           */
#define SB_STOP_US    1000u             /* a STOP takes a bit or two       */

static volatile bool     s_busy;
static volatile uint32_t s_errors;

static sb_status_t sb_status(int rc, int want) {
    if (rc == want) return SB_OK;
    s_errors++;
    return (rc == PICO_ERROR_TIMEOUT) ? SB_TIMEOUT : SB_NACK;
}

static sb_status_t sb_transact(const uint8_t *out, size_t n,
                               uint8_t *reply, size_t want) {
    if (s_busy) return SB_BUSY;
    s_busy = true;

    uint8_t scratch[2];
    uint8_t *in = reply ? reply : scratch;

    sb_status_t st = sb_status(
        i2c_write_timeout_us(SB_I2C, SB_ADDR, out, n, false, SB_TIMEOUT_US), (int)n);
    if (st == SB_OK) {
        st = sb_status(
            i2c_read_timeout_us(SB_I2C, SB_ADDR, in, want, false, SB_TIMEOUT_US),
            (int)want);
    }

    s_busy = false;
    return st;
}

uint32_t sb_init(void) {
    uint32_t hz = i2c_init(SB_I2C, SB_HZ);
    gpio_set_function(SB_PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(SB_PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(SB_PIN_SDA);
    gpio_pull_up(SB_PIN_SCL);
    return hz;
}

sb_status_t sb_read(uint8_t reg, uint8_t reply[2]) {
    if ((reg & ~SB_WRITE) == SB_REG_RST) return SB_REFUSED;
    return sb_transact(&reg, 1, reply, 2);
}

sb_status_t sb_read_n(uint8_t reg, uint8_t *reply, size_t n) {
    if ((reg & ~SB_WRITE) == SB_REG_RST) return SB_REFUSED;
    return sb_transact(&reg, 1, reply, n);
}

/* Clock in one byte; `stop` ends the transaction after it. The SDK's read
 * wants its length before it starts, and disables the block at each call, so
 * it cannot go on from a count it has just read. */
static sb_status_t sb_rx(bool stop, uint8_t *byte, absolute_time_t until) {
    i2c_hw_t *hw = i2c_get_hw(SB_I2C);

    hw->data_cmd = I2C_IC_DATA_CMD_CMD_BITS | (stop ? I2C_IC_DATA_CMD_STOP_BITS : 0u);
    while (!i2c_get_read_available(SB_I2C)) {
        if (hw->raw_intr_stat & I2C_IC_RAW_INTR_STAT_TX_ABRT_BITS) {
            (void)hw->clr_tx_abrt;          /* the block has sent the STOP */
            return SB_NACK;
        }
        if (time_reached(until)) return SB_TIMEOUT;
        tight_loop_contents();
    }
    *byte = (uint8_t)hw->data_cmd;
    return SB_OK;
}

/* Wait for the STOP, so the next transaction does not cut it off. */
static void sb_wait_stop(i2c_hw_t *hw) {
    absolute_time_t until = make_timeout_time_us(SB_STOP_US);
    while (!(hw->raw_intr_stat & I2C_IC_RAW_INTR_STAT_STOP_DET_BITS) &&
           !time_reached(until)) {
        tight_loop_contents();
    }
    (void)hw->clr_stop_det;
}

sb_status_t sb_read_counted(uint8_t reg, uint8_t *dst, unsigned max, unsigned *count) {
    if ((reg & ~SB_WRITE) == SB_REG_RST) return SB_REFUSED;
    if (s_busy) return SB_BUSY;
    s_busy = true;
    *count = 0u;

    i2c_hw_t *hw = i2c_get_hw(SB_I2C);
    uint8_t   n  = 0u;
    sb_status_t st = sb_status(
        i2c_write_timeout_us(SB_I2C, SB_ADDR, &reg, 1, false, SB_TIMEOUT_US), 1);
    if (st != SB_OK) {
        s_busy = false;
        return st;
    }

    absolute_time_t until = make_timeout_time_us(SB_BATCH_TIMEOUT_US);
    hw->enable = 0;
    hw->tar    = SB_ADDR;
    hw->enable = 1;
    (void)hw->clr_stop_det;

    st = sb_rx(false, &n, until);
    if (st == SB_OK) {
        /* The last byte carries the STOP, so one more is always read: the
         * zero after a count of 0, or after one that makes no sense. */
        bool     good  = n <= max;
        unsigned bytes = (good && n > 0u) ? 2u * n : 1u;
        uint8_t  spare;
        for (unsigned i = 0; i < bytes && st == SB_OK; i++) {
            st = sb_rx(i + 1u == bytes, (good && n > 0u) ? &dst[i] : &spare, until);
        }
        if (st == SB_OK && !good) st = SB_BAD_REPLY;
    }
    if (st == SB_TIMEOUT) {
        hw->enable = I2C_IC_ENABLE_ENABLE_BITS | I2C_IC_ENABLE_ABORT_BITS;
    }
    sb_wait_stop(hw);
    if (st == SB_TIMEOUT) (void)hw->clr_tx_abrt;

    if (st == SB_OK) {
        *count = n;
    } else {
        s_errors++;
    }
    s_busy = false;
    return st;
}

sb_status_t sb_write(uint8_t reg, uint8_t value, uint8_t reply[2]) {
    uint8_t out[2] = { (uint8_t)(reg | SB_WRITE), value };
    return sb_transact(out, 2, reply, 2);
}

uint32_t sb_error_count(void) {
    return s_errors;
}
