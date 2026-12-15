/* os9_gfx.h — Portable 2D graphics engine, CoCo 3 GrfDrv primitives,
 * Get/Put buffers (backed by os9_mem OS9_BLK_VID_RAM), and 320x320 RGB565
 * scanline renderer (design.md §6.1, §7 M6, §8 #9).
 *
 * Pure C11, fixed capacities from config.h, zero malloc/free, zero SDK headers.
 */
#ifndef PICO_OS9_GFX_H
#define PICO_OS9_GFX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "font.h"
#include "os9_defs.h"
#include "os9_mem.h"

/* ---- Screen Type Descriptor Table ------------------------------------- */

typedef struct {
    uint8_t  sty;
    bool     is_gfx;
    bool     is_native;       /* true for PicoCalc STy 16..22              */
    bool     default_scale;   /* true for CoCo 3 gfx STy 5..8              */
    uint16_t width;           /* pixel width (gfx) or panel width (text)   */
    uint16_t height;          /* pixel height (gfx) or panel height (text) */
    uint8_t  bpp;             /* 1, 2, 4, 8, 16 for gfx; 0 for text        */
    uint8_t  cols;            /* default text columns                      */
    uint8_t  rows;            /* default text rows                         */
    uint8_t  cell_w;          /* character cell pixel width                */
    uint8_t  cell_h;          /* character cell pixel height               */
} os9_sty_info_t;

/* Look up screen type metadata; returns NULL for unsupported STy. */
const os9_sty_info_t *os9_sty_lookup(uint8_t sty);

/* CoCo 3 6-bit RGB (00 R1 G1 B1 R0 G0 B0) -> RGB565 conversion. */
uint16_t os9_coco3_to_rgb565(uint8_t coco_rgb);

/* CoCo 3 6-bit palette value -> RGB565 respecting SS.Montr monitor type
 * (0 = Composite NTSC, 1 = RGB, 2 = Monochrome). */
uint16_t os9_coco3_pal_to_rgb565(uint8_t coco_val, uint8_t monitor_type);

/* Default CoCo 3 16-color palette bytes (cowin.asm L02F3/L02F7). */
extern const uint8_t os9_coco3_default_pal[16];

/* Initialize a 256-entry RGB565 palette (0..15 high-contrast, 16..231 6x6x6
 * RGB cube, 232..255 grayscale ramp). */
void os9_gfx_init_pal256(uint16_t pal256[256]);

/* Initialize a 16-entry RGB565 palette from CoCo 3 6-bit RGB bytes. */
void os9_gfx_pal16_from_coco3(uint16_t pal16[16], const uint8_t coco[16]);

/* ---- Get/Put Buffer Manager (os9_mem OS9_BLK_VID_RAM backed) ----------
 *
 * Buffers of up to 8 KB share blocks, as grfdrv.asm's do (L08E1, L0975): 144
 * bytes of icon must not cost 8 KB. A larger one has its blocks to itself. */

typedef struct {
    bool     in_use;
    uint8_t  group;
    uint8_t  buf_id;
    uint8_t  sty;
    uint8_t  bpp;
    uint16_t width;
    uint16_t height;
    uint16_t stride;
    uint32_t data_bytes;      /* allocated payload capacity in bytes       */
    uint16_t first_blk;       /* first contiguous block in os9_mem         */
    uint16_t num_blks;
    uint16_t blk_off;         /* data's offset in first_blk                */
    uint8_t *data;
    uint32_t serial;          /* no other buffer has had it: 0 for none    */
} os9_gp_buf_t;

/* ---- Graphics Surface (backed by os9_mem OS9_BLK_VID_RAM) ------------- */

typedef struct {
    bool     allocated;
    uint8_t  sty;
    uint16_t width;           /* full surface width in pixels              */
    uint16_t height;          /* full surface height in pixels             */
    uint8_t  bpp;             /* 1, 2, 4, 8, or 16                         */
    uint16_t stride;          /* bytes per scanline                        */
    uint16_t first_blk;       /* first contiguous 8 KB block in os9_mem    */
    uint16_t num_blks;        /* number of contiguous 8 KB blocks          */
    uint8_t *pixels;          /* pointer into os9_mem backing store        */

    /* Working area clip bounds (pixels, inclusive start, exclusive end). */
    uint16_t clip_x0;
    uint16_t clip_y0;
    uint16_t clip_x1;
    uint16_t clip_y1;

    /* Panel vertical centering offset (e.g. 64 for 192px on 320px LCD). */
    uint16_t y_offset;

    /* 20-bit dirty band mask (bit b = 16-pixel panel band [b*16 .. b*16+15]). */
    uint32_t dirty_bands;
} os9_gfx_surface_t;

/* `rows` selects a 24-row (192-line) or 25-row (200-line) CoCo 3 screen
 * (grfdrv.asm L01E0 St.ScSiz); native modes ignore it. */
bool os9_gfx_surface_alloc(os9_gfx_surface_t *s, os9_mem_t *mem, uint8_t sty,
                           uint8_t rows);
void os9_gfx_surface_free(os9_gfx_surface_t *s, os9_mem_t *mem);
void os9_gfx_surface_set_clip(os9_gfx_surface_t *s,
                              uint16_t x0, uint16_t y0,
                              uint16_t x1, uint16_t y1);
void os9_gfx_surface_clear(os9_gfx_surface_t *s, uint16_t color, bool clip_only);
void os9_gfx_surface_mark_all_dirty(os9_gfx_surface_t *s);
void os9_gfx_surface_mark_rows(os9_gfx_surface_t *s, int32_t y0, int32_t y1);

/* Single-pixel read/write (coordinates are surface-absolute). */
uint16_t os9_gfx_get_pixel(const os9_gfx_surface_t *s, int32_t x, int32_t y);

/* What the primitives draw with: FColor, LSet and PSet. `pat` is NULL for none. */
typedef struct {
    uint16_t            color;
    uint8_t             logic;
    const os9_gp_buf_t *pat;
} os9_gfx_pen_t;

/* A pen of one colour, with no logic and no pattern. */
#define OS9_GFX_PLAIN(c) (&(const os9_gfx_pen_t){ .color = (c) })

void     os9_gfx_put_pixel(os9_gfx_surface_t *s, int32_t x, int32_t y,
                           const os9_gfx_pen_t *pen);

/* 2D Primitives (surface-absolute coordinates, clipped to clip_*). */
void os9_gfx_line(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                  int32_t x1, int32_t y1, const os9_gfx_pen_t *pen);
void os9_gfx_box(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                 int32_t x1, int32_t y1, const os9_gfx_pen_t *pen);
void os9_gfx_bar(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                 int32_t x1, int32_t y1, const os9_gfx_pen_t *pen);
void os9_gfx_ellipse(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                     int32_t rx, int32_t ry, const os9_gfx_pen_t *pen, bool filled);
void os9_gfx_arc(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                 int32_t rx, int32_t ry,
                 int32_t xo1, int32_t yo1, int32_t xo2, int32_t yo2,
                 const os9_gfx_pen_t *pen);
/* OS9_E_STKOVF if the area was too intricate to finish. */
uint8_t os9_gfx_ffill(os9_gfx_surface_t *s, int32_t sx, int32_t sy,
                      const os9_gfx_pen_t *pen);

/* Scroll the clip region from line `y0` down by `dy` pixels, or up if `dy` is
 * negative, filling the lines that leaves with `bg`. */
void os9_gfx_scroll_clip(os9_gfx_surface_t *s, uint16_t y0, int16_t dy, uint16_t bg);

/* Draw a character glyph onto a graphics surface at surface-absolute (px, py). */
void os9_gfx_draw_char(os9_gfx_surface_t *s, int32_t px, int32_t py,
                       const os9_font_t *font, uint8_t ch,
                       uint16_t fg, uint16_t bg,
                       bool opaque, bool bold, bool underline);

/* Draw `rows[height]` MSB-aligned 1bpp glyph rows `width` (1..9) pixels wide, the
 * ninth always blank.
 * The last row becomes a solid rule when `underline` is set. */
void os9_gfx_draw_glyph(os9_gfx_surface_t *s, int32_t px, int32_t py,
                        const uint8_t *rows, uint8_t width, uint8_t height,
                        uint16_t fg, uint16_t bg,
                        bool opaque, bool bold, bool underline);

/* A graphics pointer: a Get/Put buffer, its top left at (x, y) of the surface
 * whatever the working area. It is never in the surface, only in what is shown of
 * it. The buffer is a copy, as its owner may go on changing on the other core. */
typedef struct {
    os9_gp_buf_t pic;
    int32_t      x, y;
} os9_gfx_pointer_t;

/* The bits the pointer turns over of the surface's pixel at (x, y): 0 off it. */
uint16_t os9_gfx_pointer_bits(const os9_gfx_pointer_t *ptr, const os9_gfx_surface_t *s,
                              int32_t x, int32_t y);

/* The text cursor: a font's cell with every pixel turned over, whatever is in it
 * (grfdrv.asm L10FA). Like the pointer it is only in what is shown. */
typedef struct {
    int32_t x, y;
    uint8_t w, h;   /* 0 for no cursor */
} os9_gfx_cursor_t;

uint16_t os9_gfx_cursor_bits(const os9_gfx_cursor_t *cur, const os9_gfx_surface_t *s,
                             int32_t x, int32_t y);

/* Put the cursor and the pointer, NULL for none, on a scanline that
 * os9_gfx_render_scanline() has rendered. */
void os9_gfx_render_marks(const os9_gfx_surface_t *s, const os9_gfx_cursor_t *cur,
                          const os9_gfx_pointer_t *ptr,
                          const uint16_t pal16[16], const uint16_t pal256[256],
                          uint16_t panel_y, uint16_t out[OS9_PANEL_W]);

/* The sub-pixel view of a line 640 wide, as pico-coco3's (panel.h there): the panel's
 * red, green and blue stripes, in that order from the left, each take the third of
 * their panel pixel that they cover, filtered over five stripes (1, 2, 3, 2, 1).
 * `wide` is the line's 640 pixels as colours of `pal16`. */
void os9_gfx_subpixel_row(const uint8_t wide[OS9_WIDE_W], const uint16_t pal16[16],
                          uint16_t out[OS9_PANEL_W]);

/* A line of 1 or 2 bits a pixel, as 640 colours. */
void os9_gfx_widen(const uint8_t *row, uint8_t bpp, uint8_t wide[OS9_WIDE_W]);

/* The line of a 640-wide screen at `panel_y` with the marks of
 * os9_gfx_render_marks() in it, or false if this is not one or has no line there. */
bool os9_gfx_wide_line(const os9_gfx_surface_t *s, const os9_gfx_cursor_t *cur,
                       const os9_gfx_pointer_t *ptr, uint16_t panel_y,
                       uint8_t wide[OS9_WIDE_W]);

/* Render one 320-pixel RGB565 panel scanline `panel_y` (0..OS9_PANEL_H-1). */
void os9_gfx_render_scanline(const os9_gfx_surface_t *s,
                             const uint16_t pal16[16],
                             const uint16_t pal256[256],
                             uint16_t border_rgb565,
                             uint16_t panel_y,
                             uint16_t out[OS9_PANEL_W]);

/* Render one 320-pixel RGB565 scanline of a direct CoCo 3 SS.AScrn screen
 * (types 0..4, 192 scanlines vertically placed at `y_offset`). */
void os9_gfx_render_ascrn_scanline(uint8_t ascrn_type,
                                   const uint8_t *pixels,
                                   const uint16_t pal16[16],
                                   uint16_t border_rgb565,
                                   uint16_t y_offset,
                                   uint16_t panel_y,
                                   uint16_t out[OS9_PANEL_W]);

typedef struct {
    os9_gp_buf_t bufs[OS9_MAX_GP_BUFS];
    uint16_t     top;         /* no entry at or above this is in use       */
    uint32_t     serial;      /* the last one given out                    */
} os9_gp_mgr_t;

/* Core 1 finds the pointer and the fonts in here, so a window's calls to whatever
 * changes it are made with the manager's lock held. */

/* Can the buffer's pixels be read: has it all that its size says? */
bool          os9_gp_has_picture(const os9_gp_buf_t *b);
void          os9_gp_init(os9_gp_mgr_t *mgr);
os9_gp_buf_t *os9_gp_find(os9_gp_mgr_t *mgr, uint8_t group, uint8_t buf_id);
uint8_t       os9_gp_def(os9_gp_mgr_t *mgr, os9_mem_t *mem,
                         uint8_t group, uint8_t buf_id, uint32_t byte_len,
                         os9_gp_buf_t **out_buf);
/* All of a group for `buf_id` 0; OS9_E_BADBUF if there was nothing to kill. */
uint8_t       os9_gp_kill(os9_gp_mgr_t *mgr, os9_mem_t *mem,
                          uint8_t group, uint8_t buf_id);
void          os9_gp_kill_all(os9_gp_mgr_t *mgr, os9_mem_t *mem);

/* GetBlk in two steps, as the second takes too long to keep Core 1 waiting: a
 * buffer for `w` x `h` pixels of `s`, and then the pixels themselves. */
uint8_t os9_gp_for_block(os9_gp_mgr_t *mgr, os9_mem_t *mem,
                         const os9_gfx_surface_t *s,
                         uint8_t group, uint8_t buf_id,
                         uint16_t w, uint16_t h, os9_gp_buf_t **out_buf);
void    os9_gp_copy_block(os9_gp_buf_t *b, const os9_gfx_surface_t *s,
                          int32_t x, int32_t y);
uint8_t os9_gp_putblk(os9_gp_mgr_t *mgr, os9_gfx_surface_t *s,
                      uint8_t group, uint8_t buf_id,
                      int32_t x, int32_t y, const os9_gp_buf_t *pat, uint8_t logic);

#endif /* PICO_OS9_GFX_H */
