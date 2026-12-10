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

static volatile bool     s_busy;
static volatile uint32_t s_errors;

static sb_status_t sb_status(int rc, int want) {
    if (rc == want) return SB_OK;
    s_errors++;
    return (rc == PICO_ERROR_TIMEOUT) ? SB_TIMEOUT : SB_NACK;
}

static sb_status_t sb_transact(const uint8_t *out, size_t n, uint8_t reply[2]) {
    if (s_busy) return SB_BUSY;
    s_busy = true;

    uint8_t scratch[2];
    uint8_t *in = reply ? reply : scratch;

    sb_status_t st = sb_status(
        i2c_write_timeout_us(SB_I2C, SB_ADDR, out, n, false, SB_TIMEOUT_US), (int)n);
    if (st == SB_OK) {
        st = sb_status(
            i2c_read_timeout_us(SB_I2C, SB_ADDR, in, 2, false, SB_TIMEOUT_US), 2);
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
    return sb_transact(&reg, 1, reply);
}

sb_status_t sb_write(uint8_t reg, uint8_t value, uint8_t reply[2]) {
    uint8_t out[2] = { (uint8_t)(reg | SB_WRITE), value };
    return sb_transact(out, 2, reply);
}

uint32_t sb_error_count(void) {
    return s_errors;
}
