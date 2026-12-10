/* lcd.c — ST7365P 320x320 RGB565 panel on spi1 (carried from pico-coco3, HW §4). */

#include "lcd.h"

#include <stdbool.h>
#include <stddef.h>

#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/timer.h"
#include "pico/stdlib.h"

#include "config.h"

#define LCD_SPI      spi1
#define LCD_PIN_SCK  10
#define LCD_PIN_TX   11
#define LCD_PIN_RX   12
#define LCD_PIN_CS   13
#define LCD_PIN_DCX  14
#define LCD_PIN_RST  15

#ifndef PICO_OS9_LCD_SPI_HZ
#define PICO_OS9_LCD_SPI_HZ (75u * 1000u * 1000u)
#endif

/* Claimed explicitly so DMA channels never depend on init order (HW §10). */
#define LCD_DMA_CH 0

#define CMD_SWRESET 0x01
#define CMD_SLPOUT  0x11
#define CMD_INVON   0x21
#define CMD_DISPON  0x29
#define CMD_CASET   0x2A
#define CMD_RASET   0x2B
#define CMD_RAMWR   0x2C
#define CMD_MADCTL  0x36
#define CMD_COLMOD  0x3A

static dma_channel_config s_dma_cfg;
static bool s_dma_busy;

static void lcd_cmd(uint8_t cmd, const uint8_t *data, size_t n) {
    spi_set_format(LCD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_put(LCD_PIN_DCX, 0);
    gpio_put(LCD_PIN_CS, 0);
    spi_write_blocking(LCD_SPI, &cmd, 1);
    if (n) {
        gpio_put(LCD_PIN_DCX, 1);
        spi_write_blocking(LCD_SPI, data, n);
    }
    gpio_put(LCD_PIN_CS, 1);
}

#define LCD_CMD(c, ...)                                                   \
    do {                                                                  \
        static const uint8_t d_[] = { __VA_ARGS__ };                      \
        lcd_cmd((c), d_, sizeof(d_));                                     \
    } while (0)

static void lcd_window(unsigned x, unsigned y, unsigned w, unsigned h) {
    unsigned x1 = x + w - 1u, y1 = y + h - 1u;
    uint8_t col[4] = { (uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    uint8_t row[4] = { (uint8_t)(y >> 8), (uint8_t)y, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    lcd_cmd(CMD_CASET, col, 4);
    lcd_cmd(CMD_RASET, row, 4);
    lcd_cmd(CMD_RAMWR, NULL, 0);
}

static void lcd_pixels_begin(void) {
    /* DO NOT MOVE: spi_set_format and D/CX write MUST precede CS low to
     * guarantee the 40 ns CS-high interval (HW §4.3, §10). */
    spi_set_format(LCD_SPI, 16, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_put(LCD_PIN_DCX, 1);
    gpio_put(LCD_PIN_CS, 0);
}

static void lcd_dma_wait(void) {
    if (s_dma_busy) {
        dma_channel_wait_for_finish_blocking(LCD_DMA_CH);
        s_dma_busy = false;
    }
}

static void lcd_pixels_end(void) {
    lcd_dma_wait();
    spi_hw_t *hw = spi_get_hw(LCD_SPI);
    while (hw->sr & SPI_SSPSR_BSY_BITS) tight_loop_contents();
    while (spi_is_readable(LCD_SPI)) (void)hw->dr;
    hw->icr = SPI_SSPICR_RORIC_BITS;
    gpio_put(LCD_PIN_CS, 1);
    spi_set_format(LCD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
}

static void lcd_dma_start(const uint16_t *src, uint32_t count, bool read_inc) {
    channel_config_set_read_increment(&s_dma_cfg, read_inc);
    dma_channel_configure(LCD_DMA_CH, &s_dma_cfg,
                          &spi_get_hw(LCD_SPI)->dr, src, count, true);
    s_dma_busy = true;
}

uint32_t lcd_reapply_baud(void) {
    return spi_set_baudrate(LCD_SPI, PICO_OS9_LCD_SPI_HZ);
}

uint32_t lcd_init(void) {
    gpio_init(LCD_PIN_CS);
    gpio_init(LCD_PIN_DCX);
    gpio_init(LCD_PIN_RST);
    gpio_set_dir(LCD_PIN_CS, GPIO_OUT);
    gpio_set_dir(LCD_PIN_DCX, GPIO_OUT);
    gpio_set_dir(LCD_PIN_RST, GPIO_OUT);
    gpio_put(LCD_PIN_CS, 1);
    gpio_put(LCD_PIN_RST, 1);

    uint32_t baud = spi_init(LCD_SPI, PICO_OS9_LCD_SPI_HZ);
    gpio_set_function(LCD_PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(LCD_PIN_TX, GPIO_FUNC_SPI);
    gpio_set_function(LCD_PIN_RX, GPIO_FUNC_SPI);

    dma_channel_claim(LCD_DMA_CH);
    s_dma_cfg = dma_channel_get_default_config(LCD_DMA_CH);
    channel_config_set_transfer_data_size(&s_dma_cfg, DMA_SIZE_16);
    channel_config_set_dreq(&s_dma_cfg, spi_get_dreq(LCD_SPI, true));
    channel_config_set_write_increment(&s_dma_cfg, false);

    /* Core 1 safe busy-waits (never sleep_ms, HW §9.7). */
    busy_wait_ms(10);
    gpio_put(LCD_PIN_RST, 0);
    busy_wait_ms(10);
    gpio_put(LCD_PIN_RST, 1);
    busy_wait_ms(120);
    lcd_cmd(CMD_SWRESET, NULL, 0);
    busy_wait_ms(120);

    LCD_CMD(0xE0, 0x00, 0x03, 0x09, 0x08, 0x16, 0x0A, 0x3F, 0x78,
                  0x4C, 0x09, 0x0A, 0x08, 0x16, 0x1A, 0x0F);
    LCD_CMD(0xE1, 0x00, 0x16, 0x19, 0x03, 0x0F, 0x05, 0x32, 0x45,
                  0x46, 0x04, 0x0E, 0x0D, 0x35, 0x37, 0x0F);
    LCD_CMD(0xC0, 0x17, 0x15);
    LCD_CMD(0xC1, 0x41);
    LCD_CMD(0xC5, 0x00, 0x12, 0x80);
    LCD_CMD(CMD_MADCTL, 0x48);
    LCD_CMD(CMD_COLMOD, 0x55);
    LCD_CMD(0xB0, 0x00);
    LCD_CMD(0xB1, 0xA0);
    lcd_cmd(CMD_INVON, NULL, 0);
    LCD_CMD(0xB4, 0x02);
    LCD_CMD(0xB6, 0x02, 0x02, 0x3B);
    LCD_CMD(0xB7, 0x06);
    LCD_CMD(0xE9, 0x00);
    LCD_CMD(0xF7, 0xA9, 0x51, 0x2C, 0x82);

    lcd_cmd(CMD_SLPOUT, NULL, 0);
    busy_wait_ms(120);

    lcd_fill(0, 0, OS9_PANEL_W, OS9_PANEL_H, 0x0000);
    lcd_cmd(CMD_DISPON, NULL, 0);
    busy_wait_ms(20);

    return baud;
}

void lcd_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t rgb565) {
    uint16_t colour = rgb565;
    if (!w || !h) return;
    lcd_window(x, y, w, h);
    lcd_pixels_begin();
    lcd_dma_start(&colour, (uint32_t)w * h, false);
    lcd_pixels_end();
}

void lcd_blit_begin(unsigned x, unsigned y, unsigned w, unsigned h) {
    lcd_window(x, y, w, h);
    lcd_pixels_begin();
}

void lcd_blit_row(const uint16_t *px, unsigned n) {
    lcd_dma_wait();
    lcd_dma_start(px, n, true);
}

void lcd_blit_end(void) {
    lcd_pixels_end();
}
