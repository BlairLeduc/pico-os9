/* console_fb.h — portable RGB565 text console framebuffer with dirty rows
 * and OS-9 Level 2 VTIO / CoVDG control-code interpreter (design.md §6.1).
 *
 * Pure C11, fixed capacities from config.h, no malloc, no SDK headers.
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

/* PicoCalc native text console modes (design.md §6.1, M4). */
typedef enum {
    OS9_CFB_53X32 = 0, /* 6x10 font, 53x32 (STy 17)                   */
    OS9_CFB_40X32 = 1, /* 8x10 font, 40x32 (STy 16)                   */
    OS9_CFB_64X32 = 2, /* 5x10 font, 64x32 (STy 18, default console)  */
    OS9_CFB_80X32 = 3, /* 4x10 font, 80x32 (STy 19)                   */
} os9_cfb_mode_t;

/* What a screen of text holds, which windows on the same one share. */
typedef struct {
    uint32_t dirty_rows;    /* bit r set => character row r needs redraw */
    uint16_t palette[16];
    uint8_t  border;        /* border palette index 0..15 */
    uint8_t  ch[OS9_TEXT_MAX_ROWS][OS9_TEXT_MAX_COLS];
    uint8_t  attr[OS9_TEXT_MAX_ROWS][OS9_TEXT_MAX_COLS]; /* low nibble fg, high bg */
    uint8_t  ul[OS9_TEXT_MAX_ROWS][(OS9_TEXT_MAX_COLS + 7u) / 8u]; /* underline bits */
    uint8_t  bl[OS9_TEXT_MAX_ROWS][(OS9_TEXT_MAX_COLS + 7u) / 8u]; /* blink bits */
    bool     blink_off;     /* blinking characters are drawn in their background */
    uint8_t *vram;          /* the cells as a GIME's, for a program to map, or NULL */
    uint8_t  vram_cols;
    uint32_t moves;         /* odd while rows are being moved, for os9_cfb_snapshot() */
} os9_cfb_screen_t;

/* One window's view of a screen: its working area, cursor and colours. */
typedef struct {
    os9_cfb_screen_t *scr;
    const os9_font_t *font;
    os9_cfb_mode_t    mode;
    uint8_t  cols;
    uint8_t  rows;
    /* Current Working Area (CWArea, cowin.asm): defaults to (0, 0, cols, rows). */
    uint8_t  cw_x;
    uint8_t  cw_y;
    uint8_t  cw_w;
    uint8_t  cw_h;
    uint8_t  cx;            /* absolute column (cw_x .. cw_x+cw_w-1)         */
    uint8_t  cy;            /* absolute row    (cw_y .. cw_y+cw_h-1)         */
    uint8_t  fg;            /* palette index 0..15 */
    uint8_t  bg;            /* palette index 0..15 */
    bool     cursor_on;
    bool     reverse;
    bool     underline;
    bool     blink;

    /* Multi-byte OS-9 VTIO control / escape parser state. */
    uint8_t  esc_state;     /* 0=idle, 1=0x02(x), 2=0x02(y), 3=0x05(arg), 4=0x1B(cmd), 5=0x1B(arg), 6=0x1F(cmd) */
    uint8_t  esc_cmd;
    uint8_t  esc_need;
    uint8_t  esc_got;
    uint8_t  esc_args[4];

    /* Optional bell callback (invoked on $07 BEL). */
    void   (*on_bell)(void *ctx);
    void    *bell_ctx;
} os9_console_fb_t;

void os9_cfb_init(os9_console_fb_t *fb, os9_cfb_screen_t *scr, const os9_font_t *font);
void os9_cfb_set_mode(os9_console_fb_t *fb, os9_cfb_mode_t mode);
void os9_cfb_set_geometry(os9_console_fb_t *fb, const os9_font_t *font,
                          uint8_t cols, uint8_t rows);
bool os9_cfb_set_cwarea(os9_console_fb_t *fb, uint8_t x, uint8_t y,
                        uint8_t w, uint8_t h);
void os9_cfb_set_bell(os9_console_fb_t *fb, void (*on_bell)(void *ctx), void *ctx);
void os9_cfb_clear(os9_console_fb_t *fb);
void os9_cfb_clear_all(os9_console_fb_t *fb);
void os9_cfb_set_color(os9_console_fb_t *fb, uint8_t fg, uint8_t bg);
void os9_cfb_goto(os9_console_fb_t *fb, uint8_t col, uint8_t row);
void os9_cfb_insert_line(os9_console_fb_t *fb);
void os9_cfb_delete_line(os9_console_fb_t *fb);
/* Copy `w` x `h` cells at (x, y) out, and back: character, colours, and underline
 * and blink, os9_cfb_rect_bytes() of them. Cells off the screen are skipped on
 * the way back, as it may have lost a row since to the status bar. */
static inline uint32_t os9_cfb_rect_bytes(uint8_t w, uint8_t h) {
    return 3u * (uint32_t)w * h;
}
void os9_cfb_save_rect(const os9_console_fb_t *fb, uint8_t x, uint8_t y,
                       uint8_t w, uint8_t h, uint8_t *out);
void os9_cfb_restore_rect(os9_console_fb_t *fb, uint8_t x, uint8_t y,
                          uint8_t w, uint8_t h, const uint8_t *in);
/* Text screen memory as a CoCo 3 has it, for programs that map it (SS.ScInf): for
 * each cell a character and a GIME attribute (blink, underline, 3 bits each of
 * foreground and background). `vram` is 2 * cols * rows bytes, which are written
 * here and from then on kept the same as the cells. */
void os9_cfb_set_vram(os9_console_fb_t *fb, uint8_t *vram);
/* Take what a program wrote there into the cells. What the cells have and the GIME
 * does not, such as colours from 8 up, stays where the program changed nothing. */
void os9_cfb_take_vram(os9_console_fb_t *fb);
void os9_cfb_mark_all_dirty(os9_console_fb_t *fb);
/* Show or hide the screen's blinking characters. Returns the rows that changes. */
uint32_t os9_cfb_set_blink_off(os9_cfb_screen_t *scr, bool off);
/* Copy the screen while another core may be writing to it. False if rows were being
 * moved, as a copy of that has a line twice or not at all: try again. */
bool os9_cfb_snapshot(const os9_cfb_screen_t *scr, os9_cfb_screen_t *out);
void os9_cfb_ctrl(os9_console_fb_t *fb, uint8_t ch);
void os9_cfb_ctrl_1f(os9_console_fb_t *fb, uint8_t sub);
/* Which of a font's characters GrfDrv shows for a byte from $80 up (grfdrv.asm
 * NormRMap): mostly the international ones, which are 0-25 of it, or a full stop.
 * The codes from $F0 up that it makes of $80-$9F are past the end of a font. */
uint8_t os9_cfb_high_char(uint8_t ch);

void os9_cfb_put_printable(os9_console_fb_t *fb, uint8_t ch);

/* Plain C / diagnostic text helpers (\n resets col to 0, \b erases). */
void os9_cfb_putc(os9_console_fb_t *fb, char c);
void os9_cfb_puts(os9_console_fb_t *fb, const char *s);

/* OS-9 Level 2 VTIO / CoVDG byte stream ($00..$0D, $1B escapes, printable). */
void os9_cfb_put_os9(os9_console_fb_t *fb, uint8_t ch);

/* A line of an 80-column screen in the 8x10 font, made bold, as 640 colours of the palette, for
 * os9_gfx_subpixel_row(). False for any other screen. */
bool os9_cfb_wide_line(const os9_console_fb_t *fb, uint8_t row, uint8_t y_in_row,
                       uint8_t wide[OS9_WIDE_W]);

/* Render one pixel scanline (y_in_row = 0..font->height-1) of character row
 * `row` into `out[OS9_PANEL_W]` (RGB565). */
void os9_cfb_render_scanline(const os9_console_fb_t *fb, uint8_t row,
                             uint8_t y_in_row, uint16_t out[OS9_PANEL_W]);

#endif /* PICO_OS9_CONSOLE_FB_H */
