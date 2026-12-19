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
    ESC_1F_CMD   = 6,
};

static inline uint8_t pack_attr(uint8_t fg, uint8_t bg) {
    return (uint8_t)((fg & 0x0Fu) | ((bg & 0x0Fu) << 4));
}

static inline uint8_t current_attr(const os9_console_fb_t *fb) {
    return fb->reverse ? pack_attr(fb->bg, fb->fg) : pack_attr(fb->fg, fb->bg);
}

static inline void mark_row(os9_console_fb_t *fb, uint8_t row) {
    if (row < OS9_TEXT_MAX_ROWS) {
        /* Core 1 may be taking them: what was written is there before its bit is. */
        (void)__atomic_fetch_or(&fb->scr->dirty_rows, 1u << row, __ATOMIC_RELEASE);
    }
}

static inline void set_bit(uint8_t *bits, uint8_t col, bool on) {
    uint8_t mask = (uint8_t)(1u << (col & 7u));
    if (on) {
        bits[col >> 3] |= mask;
    } else {
        bits[col >> 3] &= (uint8_t)~mask;
    }
}

static inline bool get_bit(const uint8_t *bits, uint8_t col) {
    return (bits[col >> 3] & (uint8_t)(1u << (col & 7u))) != 0u;
}

/* Underline and blink, as they go with a character. */
static inline void set_flags(os9_console_fb_t *fb, uint8_t row, uint8_t col,
                             bool underline, bool blink) {
    set_bit(fb->scr->ul[row], col, underline);
    set_bit(fb->scr->bl[row], col, blink);
}

/* The GIME's code for a character: these are not where ASCII has them, and it has
 * no grave accent. */
static uint8_t gime_char(uint8_t ch) {
    return (ch == '^') ? 0x60u : (ch == '_') ? 0x7Fu : (ch == '`') ? (uint8_t)'\'' : ch;
}

/* And back, its arrows at $5E and $5F being the nearest that the fonts have. */
static uint8_t from_gime_char(uint8_t ch) {
    ch &= 0x7Fu;
    return (ch == 0x60u) ? (uint8_t)'^' : (ch == 0x7Fu) ? (uint8_t)'_' : ch;
}

static uint8_t gime_attr(const os9_cfb_screen_t *scr, uint8_t row, uint8_t col) {
    uint8_t a = scr->attr[row][col];
    return (uint8_t)((get_bit(scr->bl[row], col) ? 0x80u : 0u) |
                     (get_bit(scr->ul[row], col) ? 0x40u : 0u) |
                     ((a & 7u) << 3) | ((a >> 4) & 7u));
}

/* Put `n` cells in the screen memory programs map, if there is any. */
static void show_cells(os9_console_fb_t *fb, uint8_t row, uint8_t col, uint8_t n) {
    const os9_cfb_screen_t *scr = fb->scr;
    if (scr->vram == NULL) return;
    uint8_t *v = &scr->vram[((unsigned)row * scr->vram_cols + col) * 2u];
    for (; n > 0u && col < scr->vram_cols; n--, col++) {
        *v++ = gime_char(scr->ch[row][col]);
        *v++ = gime_attr(scr, row, col);
    }
}

void os9_cfb_set_vram(os9_console_fb_t *fb, uint8_t *vram) {
    fb->scr->vram      = vram;
    fb->scr->vram_cols = fb->cols;
    for (uint8_t r = 0; r < fb->rows; r++) show_cells(fb, r, 0u, fb->cols);
}

void os9_cfb_take_vram(os9_console_fb_t *fb) {
    os9_cfb_screen_t *scr = fb->scr;
    const uint8_t    *v   = scr->vram;
    if (v == NULL) return;
    for (uint8_t r = 0; r < fb->rows; r++) {
        bool changed = false;
        for (uint8_t c = 0; c < scr->vram_cols; c++, v += 2) {
            if (v[0] != gime_char(scr->ch[r][c])) {
                uint8_t ch = from_gime_char(v[0]);
                changed |= ch != scr->ch[r][c];
                scr->ch[r][c] = ch;
            }
            if (v[1] != gime_attr(scr, r, c)) {
                uint8_t a = scr->attr[r][c], fg = (v[1] >> 3) & 7u, bg = v[1] & 7u;
                if (fg == (a & 7u)) fg = a & 0x0Fu;
                if (bg == ((a >> 4) & 7u)) bg = a >> 4;
                scr->attr[r][c] = pack_attr(fg, bg);
                set_flags(fb, r, c, (v[1] & 0x40u) != 0u, (v[1] & 0x80u) != 0u);
                changed = true;
            }
        }
        if (changed) mark_row(fb, r);
    }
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

static inline uint8_t cw_right(const os9_console_fb_t *fb) {
    return (uint8_t)(fb->cw_x + fb->cw_w);
}

static inline uint8_t cw_bottom(const os9_console_fb_t *fb) {
    return (uint8_t)(fb->cw_y + fb->cw_h);
}

void os9_cfb_mark_all_dirty(os9_console_fb_t *fb) {
    if (fb->rows >= 32u) {
        fb->scr->dirty_rows = 0xFFFFFFFFu;
    } else {
        fb->scr->dirty_rows = (1u << fb->rows) - 1u;
    }
}

uint32_t os9_cfb_set_blink_off(os9_cfb_screen_t *scr, bool off) {
    if (scr->blink_off == off) return 0u;
    scr->blink_off = off;
    uint32_t rows = 0u;
    for (unsigned r = 0; r < OS9_TEXT_MAX_ROWS; r++) {
        for (unsigned i = 0; i < sizeof(scr->bl[r]); i++) {
            if (scr->bl[r][i] != 0u) rows |= 1u << r;
        }
    }
    return rows;
}

void os9_cfb_init(os9_console_fb_t *fb, os9_cfb_screen_t *scr, const os9_font_t *font) {
    memset(fb, 0, sizeof(*fb));
    memset(scr, 0, sizeof(*scr));
    fb->scr  = scr;
    fb->font = font ? font : &os9_font_6x10;
    fb->mode = mode_for_font(fb->font);
    uint8_t cols = (uint8_t)(OS9_PANEL_W / fb->font->width);
    uint8_t rows = (uint8_t)(OS9_PANEL_H / fb->font->height);
    if (cols > OS9_TEXT_MAX_COLS) cols = OS9_TEXT_MAX_COLS;
    if (rows > OS9_TEXT_MAX_ROWS) rows = OS9_TEXT_MAX_ROWS;
    fb->cols = cols;
    fb->rows = rows;
    fb->cw_x = 0u;
    fb->cw_y = 0u;
    fb->cw_w = cols;
    fb->cw_h = rows;
    fb->fg = 15u;
    fb->bg = 0u;
    fb->scr->border = 0u;
    fb->cursor_on = true;
    memcpy(fb->scr->palette, k_default_palette, sizeof(fb->scr->palette));
    os9_cfb_clear_all(fb);
}

void os9_cfb_set_geometry(os9_console_fb_t *fb, const os9_font_t *font,
                          uint8_t cols, uint8_t rows) {
    if (font == NULL) font = fb->font ? fb->font : &os9_font_6x10;
    if (cols == 0u) cols = 1u;
    if (rows == 0u) rows = 1u;
    if (cols > OS9_TEXT_MAX_COLS) cols = OS9_TEXT_MAX_COLS;
    if (rows > OS9_TEXT_MAX_ROWS) rows = OS9_TEXT_MAX_ROWS;

    uint8_t old_cols = fb->cols;
    uint8_t old_rows = fb->rows;
    fb->font = font;
    fb->mode = mode_for_font(font);
    fb->cols = cols;
    fb->rows = rows;
    fb->cw_x = 0u;
    fb->cw_y = 0u;
    fb->cw_w = cols;
    fb->cw_h = rows;

    uint8_t a = pack_attr(fb->fg, fb->bg);
    if (cols > old_cols) {
        for (uint8_t r = 0; r < rows; r++) {
            memset(&fb->scr->ch[r][old_cols], ' ', (size_t)(cols - old_cols));
            memset(&fb->scr->attr[r][old_cols], a, (size_t)(cols - old_cols));
            for (uint8_t c = old_cols; c < cols; c++) {
                set_flags(fb, r, c, false, false);
            }
        }
    }
    if (rows > old_rows) {
        for (uint8_t r = old_rows; r < rows; r++) {
            memset(fb->scr->ch[r], ' ', cols);
            memset(fb->scr->attr[r], a, cols);
            memset(fb->scr->ul[r], 0, sizeof(fb->scr->ul[r]));
            memset(fb->scr->bl[r], 0, sizeof(fb->scr->bl[r]));
            show_cells(fb, r, 0u, cols);
        }
    }
    if (fb->cx >= cols) fb->cx = (uint8_t)(cols - 1u);
    if (fb->cy >= rows) fb->cy = (uint8_t)(rows - 1u);
    os9_cfb_mark_all_dirty(fb);
}

void os9_cfb_set_mode(os9_console_fb_t *fb, os9_cfb_mode_t mode) {
    const os9_font_t *nf = font_for_mode(mode);
    uint8_t new_cols = (uint8_t)(OS9_PANEL_W / nf->width);
    uint8_t new_rows = (uint8_t)(OS9_PANEL_H / nf->height);
    os9_cfb_set_geometry(fb, nf, new_cols, new_rows);
    fb->mode = mode;
}

bool os9_cfb_set_cwarea(os9_console_fb_t *fb, uint8_t x, uint8_t y,
                        uint8_t w, uint8_t h) {
    if (w == 0u || h == 0u) return false;
    if ((unsigned)x + w > fb->cols || (unsigned)y + h > fb->rows) {
        return false;
    }
    mark_row(fb, fb->cy);
    fb->cw_x = x;
    fb->cw_y = y;
    fb->cw_w = w;
    fb->cw_h = h;
    fb->cx   = x;
    fb->cy   = y;
    mark_row(fb, fb->cy);
    return true;
}

void os9_cfb_set_bell(os9_console_fb_t *fb, void (*on_bell)(void *ctx), void *ctx) {
    fb->on_bell  = on_bell;
    fb->bell_ctx = ctx;
}

void os9_cfb_clear_all(os9_console_fb_t *fb) {
    uint8_t a = pack_attr(fb->fg, fb->bg);
    for (uint8_t r = 0; r < fb->rows; r++) {
        memset(fb->scr->ch[r], ' ', fb->cols);
        memset(fb->scr->attr[r], a, fb->cols);
        memset(fb->scr->ul[r], 0, sizeof(fb->scr->ul[r]));
        memset(fb->scr->bl[r], 0, sizeof(fb->scr->bl[r]));
        show_cells(fb, r, 0u, fb->cols);
        mark_row(fb, r);
    }
    fb->cx = fb->cw_x;
    fb->cy = fb->cw_y;
}

void os9_cfb_clear(os9_console_fb_t *fb) {
    uint8_t a = pack_attr(fb->fg, fb->bg);
    uint8_t r1 = cw_bottom(fb);
    uint8_t c1 = cw_right(fb);
    for (uint8_t r = fb->cw_y; r < r1; r++) {
        memset(&fb->scr->ch[r][fb->cw_x], ' ', fb->cw_w);
        memset(&fb->scr->attr[r][fb->cw_x], a, fb->cw_w);
        for (uint8_t c = fb->cw_x; c < c1; c++) {
            set_flags(fb, r, c, false, false);
        }
        show_cells(fb, r, fb->cw_x, fb->cw_w);
        mark_row(fb, r);
    }
    fb->cx = fb->cw_x;
    fb->cy = fb->cw_y;
}

void os9_cfb_set_color(os9_console_fb_t *fb, uint8_t fg, uint8_t bg) {
    fb->fg = (uint8_t)(fg & 0x0Fu);
    fb->bg = (uint8_t)(bg & 0x0Fu);
}

void os9_cfb_goto(os9_console_fb_t *fb, uint8_t col, uint8_t row) {
    mark_row(fb, fb->cy);
    if (col >= fb->cw_w) col = (uint8_t)(fb->cw_w - 1u);
    if (row >= fb->cw_h) row = (uint8_t)(fb->cw_h - 1u);
    fb->cx = (uint8_t)(fb->cw_x + col);
    fb->cy = (uint8_t)(fb->cw_y + row);
    mark_row(fb, fb->cy);
}

static void copy_cw_row(os9_console_fb_t *fb, uint8_t dst_r, uint8_t src_r) {
    uint8_t x0 = fb->cw_x;
    uint8_t w  = fb->cw_w;
    memcpy(&fb->scr->ch[dst_r][x0], &fb->scr->ch[src_r][x0], w);
    memcpy(&fb->scr->attr[dst_r][x0], &fb->scr->attr[src_r][x0], w);
    for (uint8_t c = x0; c < (uint8_t)(x0 + w); c++) {
        set_flags(fb, dst_r, c, get_bit(fb->scr->ul[src_r], c),
                  get_bit(fb->scr->bl[src_r], c));
    }
    show_cells(fb, dst_r, x0, w);
    mark_row(fb, dst_r);
}

static void clear_cw_row(os9_console_fb_t *fb, uint8_t row, uint8_t start_abs_col) {
    uint8_t c1 = cw_right(fb);
    if (row >= fb->rows || start_abs_col >= c1) return;
    if (start_abs_col < fb->cw_x) start_abs_col = fb->cw_x;
    uint8_t a = pack_attr(fb->fg, fb->bg);
    uint8_t n = (uint8_t)(c1 - start_abs_col);
    memset(&fb->scr->ch[row][start_abs_col], ' ', n);
    memset(&fb->scr->attr[row][start_abs_col], a, n);
    for (uint8_t c = start_abs_col; c < c1; c++) {
        set_flags(fb, row, c, false, false);
    }
    show_cells(fb, row, start_abs_col, n);
    mark_row(fb, row);
}

/* Before and after moving rows, for a reader on the other core. */
static void moving(os9_console_fb_t *fb) {
    __atomic_store_n(&fb->scr->moves, fb->scr->moves + 1u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

bool os9_cfb_snapshot(const os9_cfb_screen_t *scr, os9_cfb_screen_t *out) {
    uint32_t before = __atomic_load_n(&scr->moves, __ATOMIC_ACQUIRE);
    if ((before & 1u) != 0u) return false;
    memcpy(out, scr, sizeof(*out));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return __atomic_load_n(&scr->moves, __ATOMIC_ACQUIRE) == before;
}

static void scroll_up(os9_console_fb_t *fb) {
    uint8_t y0 = fb->cw_y;
    uint8_t y1 = cw_bottom(fb);
    os9_cfb_take_vram(fb);
    moving(fb);
    for (uint8_t r = (uint8_t)(y0 + 1u); r < y1; r++) {
        copy_cw_row(fb, (uint8_t)(r - 1u), r);
    }
    clear_cw_row(fb, (uint8_t)(y1 - 1u), fb->cw_x);
    moving(fb);
}

/* Neither moves the cursor, not even to column 0 (grfdrv.asm L1291, L12C5). */
void os9_cfb_insert_line(os9_console_fb_t *fb) {
    uint8_t y1 = cw_bottom(fb);
    if (fb->cy < fb->cw_y || fb->cy >= y1) return;
    os9_cfb_take_vram(fb);
    moving(fb);
    for (uint8_t r = (uint8_t)(y1 - 1u); r > fb->cy; r--) {
        copy_cw_row(fb, r, (uint8_t)(r - 1u));
    }
    clear_cw_row(fb, fb->cy, fb->cw_x);
    moving(fb);
}

void os9_cfb_delete_line(os9_console_fb_t *fb) {
    uint8_t y1 = cw_bottom(fb);
    if (fb->cy < fb->cw_y || fb->cy >= y1) return;
    os9_cfb_take_vram(fb);
    moving(fb);
    for (uint8_t r = fb->cy; (uint8_t)(r + 1u) < y1; r++) {
        copy_cw_row(fb, r, (uint8_t)(r + 1u));
    }
    clear_cw_row(fb, (uint8_t)(y1 - 1u), fb->cw_x);
    moving(fb);
}

void os9_cfb_save_rect(const os9_console_fb_t *fb, uint8_t x, uint8_t y,
                       uint8_t w, uint8_t h, uint8_t *out) {
    for (unsigned r = y; r < (unsigned)y + h; r++) {
        for (unsigned c = x; c < (unsigned)x + w; c++, out += 3) {
            bool on = r < fb->rows && c < fb->cols;
            out[0] = on ? fb->scr->ch[r][c] : (uint8_t)' ';
            out[1] = on ? fb->scr->attr[r][c] : 0u;
            out[2] = 0u;
            if (on && get_bit(fb->scr->ul[r], (uint8_t)c)) out[2] |= 1u;
            if (on && get_bit(fb->scr->bl[r], (uint8_t)c)) out[2] |= 2u;
        }
    }
}

void os9_cfb_restore_rect(os9_console_fb_t *fb, uint8_t x, uint8_t y,
                          uint8_t w, uint8_t h, const uint8_t *in) {
    for (unsigned r = y; r < (unsigned)y + h; r++) {
        for (unsigned c = x; c < (unsigned)x + w; c++, in += 3) {
            if (r >= fb->rows || c >= fb->cols) continue;
            fb->scr->ch[r][c]   = in[0];
            fb->scr->attr[r][c] = in[1];
            set_flags(fb, (uint8_t)r, (uint8_t)c, (in[2] & 1u) != 0u, (in[2] & 2u) != 0u);
        }
        if (r < fb->rows) {
            show_cells(fb, (uint8_t)r, x, w);
            mark_row(fb, (uint8_t)r);
        }
    }
}

static void newline(os9_console_fb_t *fb) {
    mark_row(fb, fb->cy);
    fb->cx = fb->cw_x;
    if ((uint8_t)(fb->cy + 1u) < cw_bottom(fb)) {
        fb->cy++;
    } else {
        scroll_up(fb);
    }
    mark_row(fb, fb->cy);
}

static void linefeed_keep_x(os9_console_fb_t *fb) {
    mark_row(fb, fb->cy);
    if ((uint8_t)(fb->cy + 1u) < cw_bottom(fb)) {
        fb->cy++;
    } else {
        scroll_up(fb);
    }
    mark_row(fb, fb->cy);
}

uint8_t os9_cfb_high_char(uint8_t ch) {
    if (ch < 0x80u) return ch;
    if (ch >= 0xC0u) {
        uint8_t v = (uint8_t)((ch & 0xDFu) - 0xC1u);
        return (v <= 0x19u) ? v : (uint8_t)'.';
    }
    uint8_t v = (uint8_t)((ch & 0xEFu) - 0x90u);
    return (v >= 0x1Au) ? v : (uint8_t)'.';
}

void os9_cfb_put_printable(os9_console_fb_t *fb, uint8_t uc) {
    /* The GIME looks at 7 bits of a character, and its last is an underscore. The one
     * it lacks, a grave accent, NitrOS-9 shows as an apostrophe and we do not. */
    uc = os9_cfb_high_char(uc) & 0x7Fu;
    if (uc == 0x7Fu) uc = '_';
    if (fb->cy < fb->rows && fb->cx < fb->cols) {
        fb->scr->ch[fb->cy][fb->cx]   = uc;
        fb->scr->attr[fb->cy][fb->cx] = current_attr(fb);
        set_flags(fb, fb->cy, fb->cx, fb->underline, fb->blink);
        show_cells(fb, fb->cy, fb->cx, 1u);
        mark_row(fb, fb->cy);
    }
    if ((uint8_t)(fb->cx + 1u) < cw_right(fb)) {
        fb->cx++;
    } else {
        newline(fb);
    }
}

void os9_cfb_putc(os9_console_fb_t *fb, char c) {
    unsigned char uc = (unsigned char)c;
    if (uc == '\r') {
        mark_row(fb, fb->cy);
        fb->cx = fb->cw_x;
        return;
    }
    if (uc == '\n') {
        newline(fb);
        return;
    }
    if (uc == '\b') {
        mark_row(fb, fb->cy);
        if (fb->cx > fb->cw_x) {
            fb->cx--;
            fb->scr->ch[fb->cy][fb->cx] = ' ';
            fb->scr->attr[fb->cy][fb->cx] = pack_attr(fb->fg, fb->bg);
            set_flags(fb, fb->cy, fb->cx, false, false);
            show_cells(fb, fb->cy, fb->cx, 1u);
        }
        return;
    }
    if (uc == '\t') {
        unsigned rel = (unsigned)(fb->cx - fb->cw_x);
        unsigned spaces = 4u - (rel & 3u);
        while (spaces--) os9_cfb_putc(fb, ' ');
        return;
    }
    if (uc < 0x20u) return;

    os9_cfb_put_printable(fb, uc);
}

void os9_cfb_puts(os9_console_fb_t *fb, const char *s) {
    while (*s) os9_cfb_putc(fb, *s++);
}

void os9_cfb_ctrl_1f(os9_console_fb_t *fb, uint8_t sub) {
    /* grfdrv.asm L1483: $1F sub-commands. */
    switch (sub) {
    case 0x20u: fb->reverse   = true;  break; /* Inverse on  */
    case 0x21u: fb->reverse   = false; break; /* Inverse off */
    case 0x22u: fb->underline = true;  break; /* Underline on */
    case 0x23u: fb->underline = false; break; /* Underline off */
    case 0x24u: fb->blink     = true;  break; /* Blink on    */
    case 0x25u: fb->blink     = false; break; /* Blink off   */
    case 0x30u: os9_cfb_insert_line(fb); break;
    case 0x31u: os9_cfb_delete_line(fb); break;
    default: break;
    }
}

void os9_cfb_ctrl(os9_console_fb_t *fb, uint8_t ch) {
    /* OS-9 Level 2 CoVDG / GrfDrv single-byte control codes ($00..$0D). */
    switch (ch) {
    case 0x00u: /* NUL — ignored */
        break;
    case 0x01u: /* Home cursor */
        os9_cfb_goto(fb, 0u, 0u);
        break;
    case 0x03u: /* Erase current line; the cursor stays (grfdrv.asm L1352) */
        clear_cw_row(fb, fb->cy, fb->cw_x);
        break;
    case 0x04u: /* Erase to end of line */
        clear_cw_row(fb, fb->cy, fb->cx);
        break;
    case 0x06u: /* Cursor right (non-destructive) */
        mark_row(fb, fb->cy);
        if ((uint8_t)(fb->cx + 1u) < cw_right(fb)) {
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
        if (fb->cx > fb->cw_x) {
            mark_row(fb, fb->cy);
            fb->cx--;
        } else if (fb->cy > fb->cw_y) { /* to the end of the line above (L11F9) */
            mark_row(fb, fb->cy);
            fb->cy--;
            fb->cx = (uint8_t)(fb->cw_x + fb->cw_w - 1u);
            mark_row(fb, fb->cy);
        }
        break;
    case 0x09u: /* Cursor up */
        if (fb->cy > fb->cw_y) {
            mark_row(fb, fb->cy);
            fb->cy--;
            mark_row(fb, fb->cy);
        }
        break;
    case 0x0Au: /* Cursor down / LF (keeps column) */
        linefeed_keep_x(fb);
        break;
    case 0x0Bu: /* Erase to end of working area */
        clear_cw_row(fb, fb->cy, fb->cx);
        for (uint8_t r = (uint8_t)(fb->cy + 1u); r < cw_bottom(fb); r++) {
            clear_cw_row(fb, r, fb->cw_x);
        }
        break;
    case 0x0Cu: /* Clear working area and home cursor */
        os9_cfb_clear(fb);
        break;
    case 0x0Du: /* Carriage return */
        mark_row(fb, fb->cy);
        fb->cx = fb->cw_x;
        break;
    default:
        break;
    }
}

static void handle_1b_complete(os9_console_fb_t *fb) {
    switch (fb->esc_cmd) {
    case 0x32u: /* FColor */
        fb->fg = (uint8_t)(fb->esc_args[0] & 0x0Fu);
        break;
    case 0x33u: /* BColor */
        fb->bg = (uint8_t)(fb->esc_args[0] & 0x0Fu);
        break;
    case 0x34u: /* Border */
        fb->scr->border = (uint8_t)(fb->esc_args[0] & 0x0Fu);
        break;
    case 0x31u: /* Palette */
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
    case ESC_1F_CMD:
        fb->esc_state = ESC_IDLE;
        os9_cfb_ctrl_1f(fb, ch);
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
        case 0x3Au: /* CoVDG RevOn (standalone console_fb compatibility) */
            fb->reverse   = true;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Bu: /* CoVDG RevOff */
            fb->reverse   = false;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Cu: /* CoVDG UndLnOn */
            fb->underline = true;
            fb->esc_state = ESC_IDLE;
            return;
        case 0x3Du: /* CoVDG UndLnOff */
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
        os9_cfb_put_printable(fb, ch);
        return;
    }

    switch (ch) {
    case 0x02u:
        fb->esc_state = ESC_CURXY_X;
        break;
    case 0x05u:
        fb->esc_state = ESC_CURSW;
        break;
    case 0x1Bu:
        fb->esc_state = ESC_1B_CMD;
        break;
    case 0x1Fu:
        fb->esc_state = ESC_1F_CMD;
        break;
    default:
        os9_cfb_ctrl(fb, ch);
        break;
    }
}

/* One line of a cell in `font`, and the colours of its set and clear pixels. */
static uint8_t cell_line(const os9_console_fb_t *fb, const os9_font_t *font, uint8_t row,
                         uint8_t c, uint8_t y, uint8_t *fg, uint8_t *bg) {
    uint8_t ch = fb->scr->ch[row][c], a = fb->scr->attr[row][c];
    /* The cursor is the whole cell, its colours changed over (grfdrv.asm L158B). */
    if (fb->cursor_on && row == fb->cy && c == fb->cx) {
        a = (uint8_t)((a >> 4) | (a << 4));
    }
    *bg = a >> 4;
    /* The underline goes too, but not the cursor, which is in the background. */
    *fg = (fb->scr->blink_off && get_bit(fb->scr->bl[row], c)) ? *bg : (a & 0x0Fu);
    if (y == font->height - 2u && get_bit(fb->scr->ul[row], c)) return 0xFFu;
    return (ch < font->count) ? font->glyphs[(unsigned)ch * font->height + y] : 0u;
}

bool os9_cfb_wide_line(const os9_console_fb_t *fb, uint8_t row, uint8_t y_in_row,
                       uint8_t wide[OS9_WIDE_W]) {
    const os9_font_t *font = &os9_font_8x10;
    if (fb->cols * font->width != OS9_WIDE_W || row >= fb->rows || y_in_row >= font->height ||
        fb->font->height != font->height) {
        return false;
    }
    for (uint8_t c = 0; c < fb->cols; c++) {
        uint8_t fg, bg, bits = cell_line(fb, font, row, c, y_in_row, &fg, &bg);
        bits |= (uint8_t)(bits >> 1); /* or an upright is half a panel pixel, and faint */
        for (unsigned px = 0; px < 8u; px++) *wide++ = ((bits << px) & 0x80u) ? fg : bg;
    }
    return true;
}

void os9_cfb_render_scanline(const os9_console_fb_t *fb, uint8_t row,
                             uint8_t y_in_row, uint16_t out[OS9_PANEL_W]) {
    uint16_t bg_fill = fb->scr->palette[fb->scr->border & 0x0Fu];
    if (row >= fb->rows || y_in_row >= fb->font->height) {
        for (unsigned x = 0; x < OS9_PANEL_W; x++) out[x] = bg_fill;
        return;
    }
    unsigned gw = fb->font->width;
    unsigned x = 0;
    for (uint8_t c = 0; c < fb->cols; c++) {
        uint8_t  fg, bg, bits = cell_line(fb, fb->font, row, c, y_in_row, &fg, &bg);
        uint16_t fg_px = fb->scr->palette[fg], bg_px = fb->scr->palette[bg];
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
