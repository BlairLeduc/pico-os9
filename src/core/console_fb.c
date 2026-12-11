/* console_fb.c — portable RGB565 text console renderer + OS-9 VTIO parser. */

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

enum {
    ESC_IDLE     = 0,
    ESC_CURXY_X  = 1,
    ESC_CURXY_Y  = 2,
    ESC_CURSW    = 3,
    ESC_1B_CMD   = 4,
    ESC_1B_ARGS  = 5,
};

static inline uint8_t pack_attr(uint8_t fg, uint8_t bg) {
    return (uint8_t)((fg & 0x0Fu) | ((bg & 0x0Fu) << 4));
}

static inline uint8_t current_attr(const os9_console_fb_t *fb) {
    return fb->reverse ? pack_attr(fb->bg, fb->fg) : pack_attr(fb->fg, fb->bg);
}

static inline void mark_row(os9_console_fb_t *fb, uint8_t row) {
    if (row < OS9_TEXT_MAX_ROWS) {
        fb->dirty_rows |= (1u << row);
    }
}

static inline void set_ul(os9_console_fb_t *fb, uint8_t row, uint8_t col, bool on) {
    uint8_t mask = (uint8_t)(1u << (col & 7u));
    if (on) {
        fb->ul[row][col >> 3] |= mask;
    } else {
        fb->ul[row][col >> 3] &= (uint8_t)~mask;
    }
}

static inline bool get_ul(const os9_console_fb_t *fb, uint8_t row, uint8_t col) {
    return (fb->ul[row][col >> 3] & (uint8_t)(1u << (col & 7u))) != 0u;
}

static const os9_font_t *font_for_mode(os9_cfb_mode_t mode) {
    switch (mode) {
    case OS9_CFB_40X32: return &os9_font_8x10;
    case OS9_CFB_64X32: return &os9_font_5x10;
    case OS9_CFB_80X32: return &os9_font_4x10;
    case OS9_CFB_53X32:
    default:            return &os9_font_6x10;
    }
}

static os9_cfb_mode_t mode_for_font(const os9_font_t *font) {
    if (font == &os9_font_8x10) return OS9_CFB_40X32;
    if (font == &os9_font_5x10) return OS9_CFB_64X32;
    if (font == &os9_font_4x10) return OS9_CFB_80X32;
    return OS9_CFB_53X32;
}

void os9_cfb_init(os9_console_fb_t *fb, const os9_font_t *font) {
    memset(fb, 0, sizeof(*fb));
    fb->font = font ? font : &os9_font_6x10;
    fb->mode = mode_for_font(fb->font);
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

void os9_cfb_set_mode(os9_console_fb_t *fb, os9_cfb_mode_t mode) {
    const os9_font_t *nf = font_for_mode(mode);
    uint8_t old_cols = fb->cols;
    uint8_t new_cols = (uint8_t)(OS9_PANEL_W / nf->width);
    uint8_t new_rows = (uint8_t)(OS9_PANEL_H / nf->height);
    if (new_cols > OS9_TEXT_MAX_COLS) new_cols = OS9_TEXT_MAX_COLS;
    if (new_rows > OS9_TEXT_MAX_ROWS) new_rows = OS9_TEXT_MAX_ROWS;

    fb->font = nf;
    fb->mode = mode;
    fb->cols = new_cols;
    fb->rows = new_rows;

    uint8_t a = pack_attr(fb->fg, fb->bg);
    if (new_cols > old_cols) {
        for (uint8_t r = 0; r < new_rows; r++) {
            memset(&fb->ch[r][old_cols], ' ', (size_t)(new_cols - old_cols));
            memset(&fb->attr[r][old_cols], a, (size_t)(new_cols - old_cols));
            for (uint8_t c = old_cols; c < new_cols; c++) {
                set_ul(fb, r, c, false);
            }
        }
    }
    if (fb->cx >= new_cols) fb->cx = (uint8_t)(new_cols - 1u);
    if (fb->cy >= new_rows) fb->cy = (uint8_t)(new_rows - 1u);

    for (uint8_t r = 0; r < new_rows; r++) {
        mark_row(fb, r);
    }
}

void os9_cfb_set_bell(os9_console_fb_t *fb, void (*on_bell)(void *ctx), void *ctx) {
    fb->on_bell  = on_bell;
    fb->bell_ctx = ctx;
}

void os9_cfb_clear(os9_console_fb_t *fb) {
    uint8_t a = pack_attr(fb->fg, fb->bg);
    for (uint8_t r = 0; r < fb->rows; r++) {
        memset(fb->ch[r], ' ', fb->cols);
        memset(fb->attr[r], a, fb->cols);
        memset(fb->ul[r], 0, sizeof(fb->ul[r]));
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
        memcpy(fb->ul[r - 1u], fb->ul[r], sizeof(fb->ul[r]));
    }
    memset(fb->ch[fb->rows - 1u], ' ', fb->cols);
    memset(fb->attr[fb->rows - 1u], a, fb->cols);
    memset(fb->ul[fb->rows - 1u], 0, sizeof(fb->ul[0]));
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

static void linefeed_keep_x(os9_console_fb_t *fb) {
    mark_row(fb, fb->cy);
    if (fb->cy + 1u < fb->rows) {
        fb->cy++;
    } else {
        scroll_up(fb);
    }
    mark_row(fb, fb->cy);
}

static void erase_eol(os9_console_fb_t *fb, uint8_t row, uint8_t start_col) {
    if (row >= fb->rows || start_col >= fb->cols) return;
    uint8_t a = pack_attr(fb->fg, fb->bg);
    memset(&fb->ch[row][start_col], ' ', (size_t)(fb->cols - start_col));
    memset(&fb->attr[row][start_col], a, (size_t)(fb->cols - start_col));
    for (uint8_t c = start_col; c < fb->cols; c++) {
        set_ul(fb, row, c, false);
    }
    mark_row(fb, row);
}

static void put_printable(os9_console_fb_t *fb, uint8_t uc) {
    fb->ch[fb->cy][fb->cx]   = uc;
    fb->attr[fb->cy][fb->cx] = current_attr(fb);
    set_ul(fb, fb->cy, fb->cx, fb->underline);
    mark_row(fb, fb->cy);
    if (++fb->cx >= fb->cols) {
        newline(fb);
    }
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
            set_ul(fb, fb->cy, fb->cx, false);
        }
        return;
    }
    if (uc == '\t') {
        unsigned spaces = 4u - (fb->cx & 3u);
        while (spaces--) os9_cfb_putc(fb, ' ');
        return;
    }
    if (uc < 0x20u) return;

    put_printable(fb, uc);
}

void os9_cfb_puts(os9_console_fb_t *fb, const char *s) {
    while (*s) os9_cfb_putc(fb, *s++);
}

static void handle_1b_complete(os9_console_fb_t *fb) {
    switch (fb->esc_cmd) {
    case 0x32u: /* FColor */
        fb->fg = (uint8_t)(fb->esc_args[0] & 0x0Fu);
        break;
    case 0x33u: /* BColor */
        fb->bg = (uint8_t)(fb->esc_args[0] & 0x0Fu);
        break;
    case 0x34u: /* Border (ignored in M4 text console) */
    case 0x31u: /* Palette (M6 full CoCo palette mapping) */
    default:
        break;
    }
}

void os9_cfb_put_os9(os9_console_fb_t *fb, uint8_t ch) {
    switch (fb->esc_state) {
    case ESC_CURXY_X:
        fb->esc_args[0] = ch;
        fb->esc_state   = ESC_CURXY_Y;
        return;
    case ESC_CURXY_Y: {
        uint8_t col = (fb->esc_args[0] >= 0x20u) ? (uint8_t)(fb->esc_args[0] - 0x20u) : 0u;
        uint8_t row = (ch >= 0x20u) ? (uint8_t)(ch - 0x20u) : 0u;
        fb->esc_state = ESC_IDLE;
        os9_cfb_goto(fb, col, row);
        return;
    }
    case ESC_CURSW:
        fb->esc_state = ESC_IDLE;
        fb->cursor_on = (ch != 0x20u);
        mark_row(fb, fb->cy);
        return;
    case ESC_1B_CMD:
        fb->esc_cmd = ch;
        switch (ch) {
        case 0x30u: /* DefColr */
            fb->fg        = 15u;
            fb->bg        = 0u;
            fb->reverse   = false;
            fb->underline = false;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Au: /* RevOn */
            fb->reverse   = true;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Bu: /* RevOff */
            fb->reverse   = false;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Cu: /* UndLnOn */
            fb->underline = true;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Du: /* UndLnOff */
            fb->underline = false;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x32u: /* FColor (1 arg) */
        case 0x33u: /* BColor (1 arg) */
        case 0x34u: /* Border (1 arg) */
            fb->esc_need  = 1u;
            fb->esc_got   = 0u;
            fb->esc_state = ESC_1B_ARGS;
            return;
        case 0x31u: /* Palette (2 args) */
            fb->esc_need  = 2u;
            fb->esc_got   = 0u;
            fb->esc_state = ESC_1B_ARGS;
            return;
        default:
            fb->esc_state = ESC_IDLE;
            return;
        }
    case ESC_1B_ARGS:
        if (fb->esc_got < sizeof(fb->esc_args)) {
            fb->esc_args[fb->esc_got] = ch;
        }
        fb->esc_got++;
        if (fb->esc_got >= fb->esc_need) {
            fb->esc_state = ESC_IDLE;
            handle_1b_complete(fb);
        }
        return;
    case ESC_IDLE:
    default:
        break;
    }

    if (ch >= 0x20u) {
        put_printable(fb, ch);
        return;
    }

    /* OS-9 Level 2 CoVDG / VTIO control codes ($00..$1F, covdg.asm DCodeTbl). */
    switch (ch) {
    case 0x00u: /* NUL — ignored (Shell+ padding) */
        break;
    case 0x01u: /* Home cursor */
        os9_cfb_goto(fb, 0u, 0u);
        break;
    case 0x02u: /* Move cursor: $02 <x+$20> <y+$20> */
        fb->esc_state = ESC_CURXY_X;
        break;
    case 0x03u: /* Erase current line and return to col 0 */
        fb->cx = 0u;
        erase_eol(fb, fb->cy, 0u);
        break;
    case 0x04u: /* Erase to end of line */
        erase_eol(fb, fb->cy, fb->cx);
        break;
    case 0x05u: /* Switch cursor ($20=off, $21=on) */
        fb->esc_state = ESC_CURSW;
        break;
    case 0x06u: /* Cursor right (non-destructive) */
        mark_row(fb, fb->cy);
        if (fb->cx + 1u < fb->cols) {
            fb->cx++;
        } else {
            newline(fb);
        }
        mark_row(fb, fb->cy);
        break;
    case 0x07u: /* Bell */
        if (fb->on_bell != NULL) {
            fb->on_bell(fb->bell_ctx);
        }
        break;
    case 0x08u: /* Cursor left (non-destructive) */
        if (fb->cx > 0u) {
            mark_row(fb, fb->cy);
            fb->cx--;
        }
        break;
    case 0x09u: /* Cursor up */
        if (fb->cy > 0u) {
            mark_row(fb, fb->cy);
            fb->cy--;
            mark_row(fb, fb->cy);
        }
        break;
    case 0x0Au: /* Cursor down / LF (keeps column) */
        linefeed_keep_x(fb);
        break;
    case 0x0Bu: /* Erase to end of screen */
        erase_eol(fb, fb->cy, fb->cx);
        for (uint8_t r = (uint8_t)(fb->cy + 1u); r < fb->rows; r++) {
            erase_eol(fb, r, 0u);
        }
        break;
    case 0x0Cu: /* Clear screen and home cursor */
        os9_cfb_clear(fb);
        break;
    case 0x0Du: /* Carriage return */
        mark_row(fb, fb->cy);
        fb->cx = 0u;
        break;
    case 0x1Bu: /* ESC sequence */
        fb->esc_state = ESC_1B_CMD;
        break;
    default:
        break;
    }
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
        if (y_in_row == gh - 2u && get_ul(fb, row, c)) {
            bits = 0xFFu;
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
