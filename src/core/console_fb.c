/* console_fb.c — portable RGB565 text console renderer. */

#include "console_fb.h"

#include <string.h>

/* Default 16-color high-contrast console palette (RGB565). */
static const uint16_t k_default_palette[16] = {
    OS9_RGB565(0x00, 0x00, 0x00), /*  0 black        */
    OS9_RGB565(0x00, 0x44, 0xAA), /*  1 blue         */
    OS9_RGB565(0x00, 0xAA, 0x44), /*  2 green        */
    OS9_RGB565(0x00, 0xAA, 0xAA), /*  3 cyan         */
    OS9_RGB565(0xAA, 0x22, 0x22), /*  4 red          */
    OS9_RGB565(0xAA, 0x22, 0xAA), /*  5 magenta      */
    OS9_RGB565(0xAA, 0x66, 0x00), /*  6 amber/brown  */
    OS9_RGB565(0xCC, 0xCC, 0xCC), /*  7 light gray   */
    OS9_RGB565(0x55, 0x55, 0x55), /*  8 dark gray    */
    OS9_RGB565(0x44, 0x99, 0xFF), /*  9 bright blue  */
    OS9_RGB565(0x44, 0xFF, 0x66), /* 10 bright green */
    OS9_RGB565(0x44, 0xFF, 0xFF), /* 11 bright cyan  */
    OS9_RGB565(0xFF, 0x55, 0x55), /* 12 bright red   */
    OS9_RGB565(0xFF, 0x66, 0xFF), /* 13 bright mag   */
    OS9_RGB565(0xFF, 0xEE, 0x44), /* 14 yellow       */
    OS9_RGB565(0xFF, 0xFF, 0xFF), /* 15 white        */
};

static inline uint8_t pack_attr(uint8_t fg, uint8_t bg) {
    return (uint8_t)((fg & 0x0Fu) | ((bg & 0x0Fu) << 4));
}

static inline void mark_row(os9_console_fb_t *fb, uint8_t row) {
    if (row < OS9_TEXT_MAX_ROWS) {
        fb->dirty_rows |= (1u << row);
    }
}

void os9_cfb_init(os9_console_fb_t *fb, const os9_font_t *font) {
    memset(fb, 0, sizeof(*fb));
    fb->font = font ? font : &os9_font_5x10;
    uint8_t cols = (uint8_t)(OS9_PANEL_W / fb->font->width);
    uint8_t rows = (uint8_t)(OS9_PANEL_H / fb->font->height);
    if (cols > OS9_TEXT_MAX_COLS) cols = OS9_TEXT_MAX_COLS;
    if (rows > OS9_TEXT_MAX_ROWS) rows = OS9_TEXT_MAX_ROWS;
    fb->cols = cols;
    fb->rows = rows;
    fb->fg = 15u;
    fb->bg = 0u;
    fb->cursor_on = true;
    memcpy(fb->palette, k_default_palette, sizeof(fb->palette));
    os9_cfb_clear(fb);
}

void os9_cfb_clear(os9_console_fb_t *fb) {
    uint8_t a = pack_attr(fb->fg, fb->bg);
    for (uint8_t r = 0; r < fb->rows; r++) {
        memset(fb->ch[r], ' ', fb->cols);
        memset(fb->attr[r], a, fb->cols);
        mark_row(fb, r);
    }
    fb->cx = 0;
    fb->cy = 0;
}

void os9_cfb_set_color(os9_console_fb_t *fb, uint8_t fg, uint8_t bg) {
    fb->fg = (uint8_t)(fg & 0x0Fu);
    fb->bg = (uint8_t)(bg & 0x0Fu);
}

void os9_cfb_goto(os9_console_fb_t *fb, uint8_t col, uint8_t row) {
    mark_row(fb, fb->cy);
    fb->cx = (col < fb->cols) ? col : (uint8_t)(fb->cols - 1u);
    fb->cy = (row < fb->rows) ? row : (uint8_t)(fb->rows - 1u);
    mark_row(fb, fb->cy);
}

static void scroll_up(os9_console_fb_t *fb) {
    uint8_t a = pack_attr(fb->fg, fb->bg);
    for (uint8_t r = 1; r < fb->rows; r++) {
        memcpy(fb->ch[r - 1u], fb->ch[r], fb->cols);
        memcpy(fb->attr[r - 1u], fb->attr[r], fb->cols);
    }
    memset(fb->ch[fb->rows - 1u], ' ', fb->cols);
    memset(fb->attr[fb->rows - 1u], a, fb->cols);
    for (uint8_t r = 0; r < fb->rows; r++) {
        mark_row(fb, r);
    }
}

static void newline(os9_console_fb_t *fb) {
    mark_row(fb, fb->cy);
    fb->cx = 0;
    if (fb->cy + 1u < fb->rows) {
        fb->cy++;
    } else {
        scroll_up(fb);
    }
    mark_row(fb, fb->cy);
}

void os9_cfb_putc(os9_console_fb_t *fb, char c) {
    unsigned char uc = (unsigned char)c;
    if (uc == '\r') {
        mark_row(fb, fb->cy);
        fb->cx = 0;
        return;
    }
    if (uc == '\n') {
        newline(fb);
        return;
    }
    if (uc == '\b') {
        mark_row(fb, fb->cy);
        if (fb->cx > 0) {
            fb->cx--;
            fb->ch[fb->cy][fb->cx] = ' ';
            fb->attr[fb->cy][fb->cx] = pack_attr(fb->fg, fb->bg);
        }
        return;
    }
    if (uc == '\t') {
        unsigned spaces = 4u - (fb->cx & 3u);
        while (spaces--) os9_cfb_putc(fb, ' ');
        return;
    }
    if (uc < 0x20u) return;

    fb->ch[fb->cy][fb->cx] = uc;
    fb->attr[fb->cy][fb->cx] = pack_attr(fb->fg, fb->bg);
    mark_row(fb, fb->cy);
    if (++fb->cx >= fb->cols) {
        newline(fb);
    }
}

void os9_cfb_puts(os9_console_fb_t *fb, const char *s) {
    while (*s) os9_cfb_putc(fb, *s++);
}

void os9_cfb_render_scanline(const os9_console_fb_t *fb, uint8_t row,
                             uint8_t y_in_row, uint16_t out[OS9_PANEL_W]) {
    uint16_t bg_fill = fb->palette[fb->bg & 0x0Fu];
    if (row >= fb->rows || y_in_row >= fb->font->height) {
        for (unsigned x = 0; x < OS9_PANEL_W; x++) out[x] = bg_fill;
        return;
    }
    unsigned gw = fb->font->width;
    unsigned gh = fb->font->height;
    unsigned x = 0;
    for (uint8_t c = 0; c < fb->cols; c++) {
        uint8_t ch = fb->ch[row][c];
        uint8_t a  = fb->attr[row][c];
        uint16_t fg_px = fb->palette[a & 0x0Fu];
        uint16_t bg_px = fb->palette[(a >> 4) & 0x0Fu];
        if (fb->cursor_on && row == fb->cy && c == fb->cx && y_in_row >= gh - 2u) {
            uint16_t tmp = fg_px;
            fg_px = bg_px;
            bg_px = tmp;
        }
        uint8_t bits = 0;
        if (ch < fb->font->count) {
            bits = fb->font->glyphs[(unsigned)ch * gh + y_in_row];
        }
        /* Font glyphs store pixels in the lowest `gw` bits (MSB on left). */
        uint8_t mask = (uint8_t)(1u << (gw - 1u));
        for (unsigned px = 0; px < gw && x < OS9_PANEL_W; px++, x++) {
            out[x] = (bits & mask) ? fg_px : bg_px;
            mask >>= 1;
        }
    }
    while (x < OS9_PANEL_W) {
        out[x++] = bg_fill;
    }
}
