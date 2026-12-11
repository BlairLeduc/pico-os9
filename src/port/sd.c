/* sd.c — SD card in SPI mode on spi0 (carried from pico-coco3, HW §7.1). */

#include "sd.h"

#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#define SD_SPI      spi0
#define SD_PIN_MISO 16
#define SD_PIN_CS   17
#define SD_PIN_SCK  18
#define SD_PIN_MOSI 19
#define SD_PIN_CD   22

#define SD_INIT_HZ  400000u
#define SD_RUN_HZ   25000000u

#define SD_READY_US   500000u
#define SD_TOKEN_US   200000u
#define SD_ACMD41_US 1000000u

#define R1_IDLE     0x01u
#define R1_ILLEGAL  0x04u
#define TOKEN_START 0xFEu

static bool s_hc;

static uint8_t xfer(uint8_t out) {
    uint8_t in;
    spi_write_read_blocking(SD_SPI, &out, &in, 1);
    return in;
}

static void select_card(void) { gpio_put(SD_PIN_CS, 0); }

static void deselect_card(void) {
    gpio_put(SD_PIN_CS, 1);
    xfer(0xFF);
}

static bool wait_ready(uint32_t us) {
    absolute_time_t until = make_timeout_time_ms(us / 1000u);
    do {
        if (xfer(0xFF) == 0xFF) return true;
    } while (absolute_time_diff_us(get_absolute_time(), until) > 0);
    return false;
}

static uint8_t command(uint8_t cmd, uint32_t arg) {
    select_card();
    if (cmd != 0 && !wait_ready(SD_READY_US)) return 0xFF;

    uint8_t crc = (cmd == 0) ? 0x95u : (cmd == 8) ? 0x87u : 0x01u;
    uint8_t frame[6] = {
        (uint8_t)(0x40u | cmd),
        (uint8_t)(arg >> 24), (uint8_t)(arg >> 16), (uint8_t)(arg >> 8), (uint8_t)arg,
        crc,
    };
    spi_write_blocking(SD_SPI, frame, sizeof(frame));

    for (int i = 0; i < 8; i++) {
        uint8_t r1 = xfer(0xFF);
        if (!(r1 & 0x80u)) return r1;
    }
    return 0xFF;
}

static uint8_t app_command(uint8_t cmd, uint32_t arg) {
    uint8_t r1 = command(55, 0);
    deselect_card();
    if (r1 > R1_IDLE) return r1;
    return command(cmd, arg);
}

static void pins_init(void) {
    static bool done;
    if (done) return;
    done = true;

    spi_init(SD_SPI, SD_INIT_HZ);
    spi_set_format(SD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(SD_PIN_MISO, GPIO_FUNC_SPI);
    gpio_set_function(SD_PIN_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(SD_PIN_MOSI, GPIO_FUNC_SPI);
    gpio_pull_up(SD_PIN_MISO);

    gpio_init(SD_PIN_CS);
    gpio_put(SD_PIN_CS, 1);
    gpio_set_dir(SD_PIN_CS, GPIO_OUT);

    gpio_init(SD_PIN_CD);
    gpio_set_dir(SD_PIN_CD, GPIO_IN);
    gpio_pull_up(SD_PIN_CD);
    busy_wait_us_32(10);
}

bool sd_present(void) {
    pins_init();
    return !gpio_get(SD_PIN_CD);
}

sd_status_t sd_init(uint32_t *hz, bool *high_capacity) {
    pins_init();
    if (!sd_present()) return SD_NO_CARD;

    spi_set_baudrate(SD_SPI, SD_INIT_HZ);
    gpio_put(SD_PIN_CS, 1);
    for (int i = 0; i < 10; i++) xfer(0xFF);

    uint8_t r1 = 0xFF;
    for (int tries = 0; tries < 10 && r1 != R1_IDLE; tries++) {
        r1 = command(0, 0);
        deselect_card();
    }
    if (r1 != R1_IDLE) return SD_NO_REPLY;

    bool v2 = false;
    r1 = command(8, 0x1AAu);
    if (r1 == R1_IDLE) {
        uint8_t r7[4];
        for (int i = 0; i < 4; i++) r7[i] = xfer(0xFF);
        deselect_card();
        if ((r7[2] & 0x0Fu) != 0x01u || r7[3] != 0xAAu) return SD_UNUSABLE;
        v2 = true;
    } else {
        deselect_card();
        if (!(r1 & R1_ILLEGAL)) return SD_REJECTED;
    }

    absolute_time_t until = make_timeout_time_ms(SD_ACMD41_US / 1000u);
    do {
        r1 = app_command(41, v2 ? 0x40000000u : 0);
        deselect_card();
        if (r1 == 0) break;
        if (r1 != R1_IDLE) return SD_REJECTED;
    } while (absolute_time_diff_us(get_absolute_time(), until) > 0);
    if (r1 != 0) return SD_NO_REPLY;

    s_hc = false;
    if (v2) {
        r1 = command(58, 0);
        uint8_t ocr[4];
        for (int i = 0; i < 4; i++) ocr[i] = xfer(0xFF);
        deselect_card();
        if (r1 != 0) return SD_REJECTED;
        s_hc = (ocr[0] & 0x40u) != 0;
    }
    if (!s_hc) {
        r1 = command(16, SD_BLOCK);
        deselect_card();
        if (r1 != 0) return SD_REJECTED;
    }

    uint32_t got = spi_set_baudrate(SD_SPI, SD_RUN_HZ);
    if (hz) *hz = got;
    if (high_capacity) *high_capacity = s_hc;
    return SD_OK;
}

uint32_t sd_reapply_baud(void) {
    return spi_set_baudrate(SD_SPI, SD_RUN_HZ);
}

static uint32_t block_addr(uint32_t block) {
    return s_hc ? block : block * SD_BLOCK;
}

sd_status_t sd_read(uint32_t block, uint8_t *buf) {
    uint8_t r1 = command(17, block_addr(block));
    if (r1 != 0) {
        deselect_card();
        return r1 == 0xFF ? SD_NO_REPLY : SD_REJECTED;
    }

    absolute_time_t until = make_timeout_time_ms(SD_TOKEN_US / 1000u);
    uint8_t tok;
    do {
        tok = xfer(0xFF);
    } while (tok == 0xFF && absolute_time_diff_us(get_absolute_time(), until) > 0);
    if (tok != TOKEN_START) {
        deselect_card();
        return tok == 0xFF ? SD_NO_REPLY : SD_REJECTED;
    }

    spi_read_blocking(SD_SPI, 0xFF, buf, SD_BLOCK);
    xfer(0xFF);
    xfer(0xFF);
    deselect_card();
    return SD_OK;
}

sd_status_t sd_write(uint32_t block, const uint8_t *buf) {
    uint8_t r1 = command(24, block_addr(block));
    if (r1 != 0) {
        deselect_card();
        return r1 == 0xFF ? SD_NO_REPLY : SD_REJECTED;
    }

    xfer(0xFF);
    xfer(TOKEN_START);
    spi_write_blocking(SD_SPI, buf, SD_BLOCK);
    xfer(0xFF);
    xfer(0xFF);

    uint8_t resp = xfer(0xFF);
    if ((resp & 0x1Fu) != 0x05u) {
        deselect_card();
        return SD_REJECTED;
    }
    bool ok = wait_ready(SD_READY_US);
    deselect_card();
    return ok ? SD_OK : SD_NO_REPLY;
}
