/* console_fb.h — portable RGB565 text console framebuffer with dirty rows.
 *
 * Used by the M0 PicoCalc bring-up banner/echo and tested directly on the
 * host. Pure C11, fixed capacities from config.h, no malloc, no SDK headers.
 */
#ifndef PICO_OS9_CONSOLE_FB_H
#define PICO_OS9_CONSOLE_FB_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "font.h"

/* Standard RGB565 helper (5-bit R, 6-bit G, 5-bit B). */
#define OS9_RGB565(r, g, b) \
    ((uint16_t)((((uint16_t)(r) & 0xF8u) << 8) | (((uint16_t)(g) & 0xFCu) << 3) | (((uint16_t)(b) & 0xF8u) >> 3)))

typedef struct {
    const os9_font_t *font;
    uint8_t  cols;
    uint8_t  rows;
    uint8_t  cx;
    uint8_t  cy;
    uint8_t  fg;            /* palette index 0..15 */
    uint8_t  bg;            /* palette index 0..15 */
    bool     cursor_on;
    uint32_t dirty_rows;    /* bit r set => character row r needs redraw */
    uint16_t palette[16];
    uint8_t  ch[OS9_TEXT_MAX_ROWS][OS9_TEXT_MAX_COLS];
    uint8_t  attr[OS9_TEXT_MAX_ROWS][OS9_TEXT_MAX_COLS]; /* low nibble fg, high bg */
} os9_console_fb_t;

void os9_cfb_init(os9_console_fb_t *fb, const os9_font_t *font);
void os9_cfb_clear(os9_console_fb_t *fb);
void os9_cfb_set_color(os9_console_fb_t *fb, uint8_t fg, uint8_t bg);
void os9_cfb_goto(os9_console_fb_t *fb, uint8_t col, uint8_t row);
void os9_cfb_putc(os9_console_fb_t *fb, char c);
void os9_cfb_puts(os9_console_fb_t *fb, const char *s);

/* Render one pixel scanline (y_in_row = 0..font->height-1) of character row
 * `row` into `out[OS9_PANEL_W]` (RGB565). */
void os9_cfb_render_scanline(const os9_console_fb_t *fb, uint8_t row,
                             uint8_t y_in_row, uint16_t out[OS9_PANEL_W]);

#endif /* PICO_OS9_CONSOLE_FB_H */
