/* os9_gfx.c — Portable 2D graphics engine, CoCo 3 GrfDrv primitives,
 * Get/Put buffers, and 320x320 RGB565 scanline renderer.
 */
#include "os9_gfx.h"

#include "hot.h"

#include <string.h>

#include "console_fb.h"

/* Default CoCo 3 16-color palette (cowin.asm L02F3/L02F7):
 * white, blue, black, green, red, yellow, magenta, cyan (repeated for 8..15). */
const uint8_t os9_coco3_default_pal[16] = {
    0x3Fu, 0x09u, 0x00u, 0x12u, 0x24u, 0x36u, 0x2Du, 0x1Bu,
    0x3Fu, 0x09u, 0x00u, 0x12u, 0x24u, 0x36u, 0x2Du, 0x1Bu,
};

/* Screen type metadata table (cowin.asm L07F9 + design.md §6.1). */
static const os9_sty_info_t k_sty_table[] = {
    /* STy, is_gfx, is_nat, scale,  W,    H,   bpp, cols, rows, cw, ch */
    { OS9_STY_TXT_40,     false, false, false, 320u, 240u,  0u, 40u, 24u, 8u, 10u },
    { OS9_STY_TXT_80,     false, false, false, 320u, 240u,  0u, 80u, 24u, 4u, 10u },
    { OS9_STY_GFX_640_2,  true,  false, true,  640u, 192u,  1u, 80u, 24u, 8u,  8u },
    { OS9_STY_GFX_320_4,  true,  false, true,  320u, 192u,  2u, 40u, 24u, 8u,  8u },
    { OS9_STY_GFX_640_4,  true,  false, true,  640u, 192u,  2u, 80u, 24u, 8u,  8u },
    { OS9_STY_GFX_320_16, true,  false, true,  320u, 192u,  4u, 40u, 24u, 8u,  8u },
    { OS9_STY_PC_40X32,   false, true,  false, 320u, 320u,  0u, 40u, 32u, 8u, 10u },
    { OS9_STY_PC_53X32,   false, true,  false, 320u, 320u,  0u, 53u, 32u, 6u, 10u },
    { OS9_STY_PC_64X32,   false, true,  false, 320u, 320u,  0u, 64u, 32u, 5u, 10u },
    { OS9_STY_PC_80X32,   false, true,  false, 320u, 320u,  0u, 80u, 32u, 4u, 10u },
    { OS9_STY_PC_16C,     true,  true,  false, 320u, 320u,  4u, 40u, 32u, 8u, 10u },
    { OS9_STY_PC_256C,    true,  true,  false, 320u, 320u,  8u, 40u, 32u, 8u, 10u },
    { OS9_STY_PC_RGB565,  true,  true,  false, 320u, 320u, 16u, 40u, 32u, 8u, 10u },
};

const os9_sty_info_t *os9_sty_lookup(uint8_t sty) {
    for (size_t i = 0; i < sizeof(k_sty_table) / sizeof(k_sty_table[0]); i++) {
        if (k_sty_table[i].sty == sty) {
            return &k_sty_table[i];
        }
    }
    return NULL;
}

uint16_t os9_coco3_to_rgb565(uint8_t c) {
    /* CoCo 3 GIME 6-bit RGB: bit5=R1, bit4=G1, bit3=B1, bit2=R0, bit1=G0, bit0=B0. */
    uint8_t r2 = (uint8_t)(((c >> 4) & 2u) | ((c >> 2) & 1u));
    uint8_t g2 = (uint8_t)(((c >> 3) & 2u) | ((c >> 1) & 1u));
    uint8_t b2 = (uint8_t)(((c >> 2) & 2u) | (c & 1u));
    return OS9_RGB565((uint16_t)r2 * 85u, (uint16_t)g2 * 85u, (uint16_t)b2 * 85u);
}

/* Standard CoCo 3 GIME composite NTSC 64-color palette (4 luma x 16 phase). */
static const uint16_t k_coco3_cmp_rgb565[64] = {
    /* Luma 0 ($00..$0F): black + dark chroma */
    OS9_RGB565(0x00, 0x00, 0x00), OS9_RGB565(0x00, 0x3A, 0x00),
    OS9_RGB565(0x16, 0x36, 0x00), OS9_RGB565(0x36, 0x2A, 0x00),
    OS9_RGB565(0x4E, 0x16, 0x00), OS9_RGB565(0x5A, 0x04, 0x12),
    OS9_RGB565(0x54, 0x00, 0x34), OS9_RGB565(0x42, 0x00, 0x56),
    OS9_RGB565(0x24, 0x04, 0x6C), OS9_RGB565(0x04, 0x18, 0x6C),
    OS9_RGB565(0x00, 0x2C, 0x5C), OS9_RGB565(0x00, 0x38, 0x40),
    OS9_RGB565(0x00, 0x3E, 0x20), OS9_RGB565(0x00, 0x3E, 0x06),
    OS9_RGB565(0x00, 0x3A, 0x00), OS9_RGB565(0x00, 0x36, 0x00),
    /* Luma 1 ($10..$1F): dark gray + medium-dark chroma */
    OS9_RGB565(0x55, 0x55, 0x55), OS9_RGB565(0x1E, 0x7A, 0x10),
    OS9_RGB565(0x4C, 0x70, 0x00), OS9_RGB565(0x7A, 0x5A, 0x00),
    OS9_RGB565(0x9A, 0x3E, 0x0C), OS9_RGB565(0xAA, 0x24, 0x3C),
    OS9_RGB565(0xA4, 0x18, 0x72), OS9_RGB565(0x88, 0x1E, 0xA4),
    OS9_RGB565(0x58, 0x32, 0xC2), OS9_RGB565(0x28, 0x4E, 0xC4),
    OS9_RGB565(0x04, 0x66, 0xAC), OS9_RGB565(0x00, 0x78, 0x80),
    OS9_RGB565(0x00, 0x82, 0x4E), OS9_RGB565(0x00, 0x82, 0x24),
    OS9_RGB565(0x0C, 0x7C, 0x0C), OS9_RGB565(0x18, 0x76, 0x04),
    /* Luma 2 ($20..$2F): light gray + bright chroma */
    OS9_RGB565(0xAA, 0xAA, 0xAA), OS9_RGB565(0x5C, 0xCC, 0x4C),
    OS9_RGB565(0x98, 0xC0, 0x28), OS9_RGB565(0xCE, 0xA4, 0x24),
    OS9_RGB565(0xF4, 0x80, 0x40), OS9_RGB565(0xFF, 0x62, 0x7E),
    OS9_RGB565(0xF8, 0x54, 0xC0), OS9_RGB565(0xD4, 0x5A, 0xF8),
    OS9_RGB565(0x9A, 0x72, 0xFF), OS9_RGB565(0x5E, 0x94, 0xFF),
    OS9_RGB565(0x34, 0xB4, 0xF8), OS9_RGB565(0x24, 0xCA, 0xC8),
    OS9_RGB565(0x28, 0xD4, 0x8E), OS9_RGB565(0x36, 0xD4, 0x5C),
    OS9_RGB565(0x4C, 0xCE, 0x3E), OS9_RGB565(0x62, 0xC6, 0x34),
    /* Luma 3 ($30..$3F): white + pastel chroma */
    OS9_RGB565(0xFF, 0xFF, 0xFF), OS9_RGB565(0xB4, 0xFF, 0xAA),
    OS9_RGB565(0xE0, 0xFF, 0x8E), OS9_RGB565(0xFF, 0xEC, 0x8C),
    OS9_RGB565(0xFF, 0xCE, 0xA0), OS9_RGB565(0xFF, 0xB8, 0xCE),
    OS9_RGB565(0xFF, 0xB0, 0xF8), OS9_RGB565(0xF2, 0xB6, 0xFF),
    OS9_RGB565(0xCC, 0xC8, 0xFF), OS9_RGB565(0xA4, 0xE0, 0xFF),
    OS9_RGB565(0x8A, 0xF6, 0xFF), OS9_RGB565(0x84, 0xFF, 0xF0),
    OS9_RGB565(0x8A, 0xFF, 0xCA), OS9_RGB565(0x98, 0xFF, 0xAC),
    OS9_RGB565(0xAC, 0xFF, 0x98), OS9_RGB565(0xC0, 0xFF, 0x92),
};

/* NitrOS-9 3.3.0 GrfDrv RGB-to-composite 64-entry translation table
 * (verified from roms/nos96309l2v030300coco3_40d_1.dsk GrfDrv+$7CD, design.md §8). */
static const uint8_t k_coco3_rgb_to_cmp[64] = {
    0x00u, 0x0Cu, 0x02u, 0x0Eu, 0x07u, 0x09u, 0x05u, 0x10u,
    0x1Cu, 0x2Cu, 0x0Du, 0x1Du, 0x0Bu, 0x1Bu, 0x0Au, 0x2Bu,
    0x22u, 0x11u, 0x12u, 0x21u, 0x03u, 0x01u, 0x13u, 0x32u,
    0x1Eu, 0x2Du, 0x1Fu, 0x2Eu, 0x0Fu, 0x3Cu, 0x2Fu, 0x3Du,
    0x17u, 0x08u, 0x15u, 0x06u, 0x27u, 0x16u, 0x26u, 0x36u,
    0x19u, 0x2Au, 0x1Au, 0x3Au, 0x18u, 0x29u, 0x28u, 0x38u,
    0x14u, 0x04u, 0x23u, 0x33u, 0x25u, 0x35u, 0x24u, 0x34u,
    0x20u, 0x3Bu, 0x31u, 0x3Eu, 0x37u, 0x39u, 0x3Fu, 0x30u,
};

uint16_t os9_coco3_pal_to_rgb565(uint8_t coco_val, uint8_t monitor_type) {
    uint8_t c = (uint8_t)(coco_val & 0x3Fu);
    if (monitor_type == 0u) {
        return k_coco3_cmp_rgb565[k_coco3_rgb_to_cmp[c] & 0x3Fu];
    }
    if (monitor_type == 2u) {
        /* Monochrome: compute BT.601 luminance from RGB levels. */
        uint8_t r2 = (uint8_t)(((c >> 4) & 2u) | ((c >> 2) & 1u));
        uint8_t g2 = (uint8_t)(((c >> 3) & 2u) | ((c >> 1) & 1u));
        uint8_t b2 = (uint8_t)(((c >> 2) & 2u) | (c & 1u));
        uint16_t y = (uint16_t)((r2 * 85u * 77u + g2 * 85u * 150u + b2 * 85u * 29u) >> 8);
        return OS9_RGB565(y, y, y);
    }
    return os9_coco3_to_rgb565(c);
}

void os9_gfx_pal16_from_coco3(uint16_t pal16[16], const uint8_t coco[16]) {
    for (unsigned i = 0; i < 16u; i++) {
        pal16[i] = os9_coco3_to_rgb565(coco[i]);
    }
}

void os9_gfx_init_pal256(uint16_t pal256[256]) {
    static const uint8_t k_ansi16[16][3] = {
        { 0x00, 0x00, 0x00 }, { 0x00, 0x44, 0xAA }, { 0x00, 0xAA, 0x44 }, { 0x00, 0xAA, 0xAA },
        { 0xAA, 0x22, 0x22 }, { 0xAA, 0x22, 0xAA }, { 0xAA, 0x66, 0x00 }, { 0xCC, 0xCC, 0xCC },
        { 0x55, 0x55, 0x55 }, { 0x44, 0x99, 0xFF }, { 0x44, 0xFF, 0x66 }, { 0x44, 0xFF, 0xFF },
        { 0xFF, 0x55, 0x55 }, { 0xFF, 0x66, 0xFF }, { 0xFF, 0xEE, 0x44 }, { 0xFF, 0xFF, 0xFF },
    };
    for (unsigned i = 0; i < 16u; i++) {
        pal256[i] = OS9_RGB565(k_ansi16[i][0], k_ansi16[i][1], k_ansi16[i][2]);
    }
    unsigned idx = 16u;
    for (unsigned r = 0; r < 6u; r++) {
        for (unsigned g = 0; g < 6u; g++) {
            for (unsigned b = 0; b < 6u; b++) {
                pal256[idx++] = OS9_RGB565(r * 51u, g * 51u, b * 51u);
            }
        }
    }
    for (unsigned g = 0; g < 24u; g++) {
        uint8_t v = (uint8_t)(8u + g * 10u);
        pal256[idx++] = OS9_RGB565(v, v, v);
    }
}

/* ---- Surface Lifecycle & Dirty Band Tracking -------------------------- */

static inline uint16_t stride_for(uint16_t width, uint8_t bpp) {
    uint32_t bits = (uint32_t)width * (uint32_t)bpp;
    return (uint16_t)((bits + 7u) / 8u);
}

/* Core 1 may be taking them: what was drawn is there before its bit is. */
static inline void add_bands(os9_gfx_surface_t *s, uint32_t bands) {
    (void)__atomic_fetch_or(&s->dirty_bands, bands, __ATOMIC_RELEASE);
}

static inline void mark_surface_y(os9_gfx_surface_t *s, int32_t y) {
    int32_t py = y + (int32_t)s->y_offset;
    if (py >= 0 && py < (int32_t)OS9_PANEL_H) {
        add_bands(s, 1u << ((uint32_t)py >> 4));
    }
}

static inline void mark_surface_yrange(os9_gfx_surface_t *s, int32_t y0, int32_t y1) {
    if (y0 > y1) {
        int32_t t = y0;
        y0 = y1;
        y1 = t;
    }
    int32_t py0 = y0 + (int32_t)s->y_offset;
    int32_t py1 = y1 + (int32_t)s->y_offset;
    if (py1 < 0 || py0 >= (int32_t)OS9_PANEL_H) return;
    if (py0 < 0) py0 = 0;
    if (py1 >= (int32_t)OS9_PANEL_H) py1 = (int32_t)OS9_PANEL_H - 1;
    uint32_t b0 = (uint32_t)py0 >> 4;
    uint32_t b1 = (uint32_t)py1 >> 4;
    add_bands(s, (2u << b1) - (1u << b0));
}

void os9_gfx_surface_mark_rows(os9_gfx_surface_t *s, int32_t y0, int32_t y1) {
    mark_surface_yrange(s, y0, y1);
}

void os9_gfx_surface_mark_all_dirty(os9_gfx_surface_t *s) {
    s->dirty_bands = 0x000FFFFFu; /* all 20 x 16px bands */
}

bool os9_gfx_surface_alloc(os9_gfx_surface_t *s, os9_mem_t *mem, uint8_t sty,
                           uint8_t rows) {
    const os9_sty_info_t *info = os9_sty_lookup(sty);
    if (s == NULL || mem == NULL || info == NULL || !info->is_gfx) {
        return false;
    }
    os9_gfx_surface_free(s, mem);

    uint16_t height = info->height;
    if (!info->is_native && rows == OS9_COCO3_MAX_ROWS) {
        height = (uint16_t)(OS9_COCO3_MAX_ROWS * info->cell_h);
    }
    uint16_t stride = stride_for(info->width, info->bpp);
    uint32_t bytes  = (uint32_t)stride * (uint32_t)height;
    uint16_t nblks  = (uint16_t)((bytes + OS9_BLOCK_SIZE - 1u) / OS9_BLOCK_SIZE);

    uint16_t first = os9_mem_alloc_contig(mem, nblks, OS9_BLK_VID_RAM, true);
    if (first == OS9_DAT_FREE) {
        return false;
    }

    memset(s, 0, sizeof(*s));
    s->allocated = true;
    s->sty       = sty;
    s->width     = info->width;
    s->height    = height;
    s->bpp       = info->bpp;
    s->stride    = stride;
    s->first_blk = first;
    s->num_blks  = nblks;
    s->pixels    = os9_mem_ptr(mem, first);
    s->clip_x0   = 0u;
    s->clip_y0   = 0u;
    s->clip_x1   = info->width;
    s->clip_y1   = height;
    s->y_offset  = (height < OS9_PANEL_H)
                       ? (uint16_t)((OS9_PANEL_H - height) / 2u)
                       : 0u;
    os9_gfx_surface_mark_all_dirty(s);
    return true;
}

void os9_gfx_surface_free(os9_gfx_surface_t *s, os9_mem_t *mem) {
    if (s == NULL) return;
    if (s->allocated && mem != NULL && s->first_blk != OS9_DAT_FREE) {
        for (uint16_t i = 0; i < s->num_blks; i++) {
            os9_mem_free(mem, (uint16_t)(s->first_blk + i));
        }
    }
    memset(s, 0, sizeof(*s));
    s->first_blk = OS9_DAT_FREE;
}

void os9_gfx_surface_set_clip(os9_gfx_surface_t *s,
                              uint16_t x0, uint16_t y0,
                              uint16_t x1, uint16_t y1) {
    if (s == NULL || !s->allocated) return;
    if (x0 >= s->width)  x0 = 0u;
    if (y0 >= s->height) y0 = 0u;
    if (x1 > s->width)   x1 = s->width;
    if (y1 > s->height)  y1 = s->height;
    if (x1 <= x0)        x1 = (uint16_t)(x0 + 1u);
    if (y1 <= y0)        y1 = (uint16_t)(y0 + 1u);
    s->clip_x0 = x0;
    s->clip_y0 = y0;
    s->clip_x1 = x1;
    s->clip_y1 = y1;
}

/* ---- Low-level Pixel Access (with LSet Logic) ------------------------- */

static inline uint16_t color_mask_for_bpp(uint8_t bpp) {
    switch (bpp) {
    case 1u:  return 0x0001u;
    case 2u:  return 0x0003u;
    case 4u:  return 0x000Fu;
    case 8u:  return 0x00FFu;
    case 16u: return 0xFFFFu;
    default:  return 0x000Fu;
    }
}

/* grfdrv.asm L1FA3-L1FAE, bit by bit: `src` is drawn where `pat` is set. Without
 * a pattern `pat` is all ones. */
static inline uint16_t apply_logic(uint16_t dst, uint16_t src, uint16_t pat, uint8_t logic) {
    src &= pat;
    switch (logic & 0x03u) {
    case OS9_LSET_AND: return (uint16_t)(dst & (src | (uint16_t)~pat));
    case OS9_LSET_OR:  return (uint16_t)(dst | src);
    case OS9_LSET_XOR: return (uint16_t)(dst ^ src);
    case OS9_LSET_NONE:
    default:           return (uint16_t)((dst & (uint16_t)~pat) | src);
    }
}

static inline uint16_t get_pixel_unchecked(const os9_gfx_surface_t *s, uint16_t x, uint16_t y) {
    const uint8_t *row = s->pixels + (size_t)y * s->stride;
    switch (s->bpp) {
    case 1u: {
        uint8_t shift = (uint8_t)(7u - (x & 7u));
        return (uint16_t)((row[x >> 3] >> shift) & 1u);
    }
    case 2u: {
        uint8_t shift = (uint8_t)(6u - 2u * (x & 3u));
        return (uint16_t)((row[x >> 2] >> shift) & 3u);
    }
    case 4u: {
        uint8_t b = row[x >> 1];
        return (uint16_t)((x & 1u) ? (b & 0x0Fu) : (b >> 4));
    }
    case 8u:
        return row[x];
    case 16u: {
        size_t off = (size_t)x * 2u;
        return (uint16_t)(((uint16_t)row[off] << 8) | row[off + 1u]);
    }
    default:
        return 0u;
    }
}

static inline void set_pixel_unchecked(os9_gfx_surface_t *s, uint16_t x, uint16_t y, uint16_t v) {
    uint8_t *row = s->pixels + (size_t)y * s->stride;
    switch (s->bpp) {
    case 1u: {
        uint8_t shift = (uint8_t)(7u - (x & 7u));
        uint8_t m     = (uint8_t)(1u << shift);
        row[x >> 3]   = (uint8_t)((row[x >> 3] & ~m) | (((uint8_t)v & 1u) << shift));
        break;
    }
    case 2u: {
        uint8_t shift = (uint8_t)(6u - 2u * (x & 3u));
        uint8_t m     = (uint8_t)(3u << shift);
        row[x >> 2]   = (uint8_t)((row[x >> 2] & ~m) | (((uint8_t)v & 3u) << shift));
        break;
    }
    case 4u: {
        uint8_t *p = &row[x >> 1];
        if (x & 1u) {
            *p = (uint8_t)((*p & 0xF0u) | ((uint8_t)v & 0x0Fu));
        } else {
            *p = (uint8_t)((*p & 0x0Fu) | (((uint8_t)v & 0x0Fu) << 4));
        }
        break;
    }
    case 8u:
        row[x] = (uint8_t)v;
        break;
    case 16u: {
        size_t off   = (size_t)x * 2u;
        row[off]     = (uint8_t)(v >> 8);
        row[off + 1] = (uint8_t)(v & 0xFFu);
        break;
    }
    default:
        break;
    }
}

uint16_t os9_gfx_get_pixel(const os9_gfx_surface_t *s, int32_t x, int32_t y) {
    if (s == NULL || !s->allocated || s->pixels == NULL) return 0u;
    if (x < 0 || y < 0 || x >= (int32_t)s->width || y >= (int32_t)s->height) return 0u;
    return get_pixel_unchecked(s, (uint16_t)x, (uint16_t)y);
}

static uint16_t gp_read_pixel(const os9_gp_buf_t *b, uint16_t x, uint16_t y);

/* On the CoCo's screens any buffer's bytes are a pattern, even one DefGPB made
 * with no picture in it (grfdrv.asm L061D). The native screens need a picture. */
static bool pattern_ok(const os9_gfx_surface_t *s, const os9_gp_buf_t *p) {
    if (p == NULL || !p->in_use || p->data == NULL || p->data_bytes == 0u) return false;
    if (s->bpp <= 4u) return true;
    return p->width != 0u && p->height != 0u && p->bpp != 0u && p->stride != 0u &&
           (uint32_t)p->stride * p->height <= p->data_bytes &&
           (uint32_t)p->width * p->bpp <= (uint32_t)p->stride * 8u;
}

/* The pattern's bits for the pixel at (x, y) of the window. GrfDrv takes any
 * buffer's data for 32 x 8 pixels of the screen's own type, whatever it was
 * loaded as (grfdrv.asm L1F60-L1F95). The native modes tile it at its own size,
 * and widen its pixels to theirs. */
static uint16_t pattern_bits(const os9_gfx_surface_t *s, const os9_gp_buf_t *p,
                             int32_t x, int32_t y) {
    uint16_t mask = color_mask_for_bpp(s->bpp);
    if (s->bpp > 4u) {
        uint16_t own = color_mask_for_bpp(p->bpp);
        uint16_t v   = gp_read_pixel(p, (uint16_t)((uint32_t)x % p->width),
                                     (uint16_t)((uint32_t)y % p->height));
        return (own < mask) ? (uint16_t)(v * (mask / own)) : (uint16_t)(v & mask);
    }
    uint32_t bit = ((uint32_t)x & 31u) * s->bpp;
    uint32_t off = ((uint32_t)y & 7u) * 4u * s->bpp + (bit >> 3);
    uint8_t  v   = p->data[off % p->data_bytes];
    return (uint16_t)((v >> (8u - s->bpp - (bit & 7u))) & mask);
}

static bool in_clip(const os9_gfx_surface_t *s, int32_t x, int32_t y) {
    return x >= (int32_t)s->clip_x0 && x < (int32_t)s->clip_x1 &&
           y >= (int32_t)s->clip_y0 && y < (int32_t)s->clip_y1;
}

static inline void plot_unchecked(os9_gfx_surface_t *s, int32_t x, int32_t y,
                                  uint16_t color, uint16_t pat, uint8_t logic) {
    uint16_t cur = get_pixel_unchecked(s, (uint16_t)x, (uint16_t)y);
    set_pixel_unchecked(s, (uint16_t)x, (uint16_t)y, apply_logic(cur, color, pat, logic));
}

/* A pattern's origin is the window's, not the screen's. */
static inline uint16_t pen_bits(const os9_gfx_surface_t *s, const os9_gfx_pen_t *pen,
                                int32_t x, int32_t y) {
    return pattern_ok(s, pen->pat)
        ? pattern_bits(s, pen->pat, x - (int32_t)s->clip_x0, y - (int32_t)s->clip_y0)
        : color_mask_for_bpp(s->bpp);
}

void os9_gfx_put_pixel(os9_gfx_surface_t *s, int32_t x, int32_t y, const os9_gfx_pen_t *pen) {
    if (s == NULL || !s->allocated || s->pixels == NULL || !in_clip(s, x, y)) return;
    if (pen->pat == NULL && pen->logic == OS9_LSET_NONE) {
        set_pixel_unchecked(s, (uint16_t)x, (uint16_t)y, pen->color);
    } else {
        plot_unchecked(s, x, y, pen->color, pen_bits(s, pen, x, y), pen->logic);
    }
    mark_surface_y(s, y);
}

static void hline_clipped(os9_gfx_surface_t *s, int32_t x0, int32_t x1, int32_t y,
                          const os9_gfx_pen_t *pen) {
    if (y < (int32_t)s->clip_y0 || y >= (int32_t)s->clip_y1) return;
    if (x0 > x1) {
        int32_t t = x0;
        x0 = x1;
        x1 = t;
    }
    if (x1 < (int32_t)s->clip_x0 || x0 >= (int32_t)s->clip_x1) return;
    if (x0 < (int32_t)s->clip_x0) x0 = (int32_t)s->clip_x0;
    if (x1 >= (int32_t)s->clip_x1) x1 = (int32_t)s->clip_x1 - 1;

    uint16_t mask  = color_mask_for_bpp(s->bpp);
    uint16_t cval  = pen->color & mask;
    bool     pat   = pattern_ok(s, pen->pat);
    bool     plain = !pat && pen->logic == OS9_LSET_NONE;

    if (plain && s->bpp == 8u) {
        uint8_t *row = s->pixels + (size_t)y * s->stride;
        memset(row + x0, (uint8_t)cval, (size_t)(x1 - x0 + 1));
    } else if (plain && s->bpp == 16u) {
        uint8_t *row = s->pixels + (size_t)y * s->stride;
        uint8_t  hi  = (uint8_t)(cval >> 8);
        uint8_t  lo  = (uint8_t)(cval & 0xFFu);
        for (int32_t x = x0; x <= x1; x++) {
            row[(size_t)x * 2u]      = hi;
            row[(size_t)x * 2u + 1u] = lo;
        }
    } else if (plain) {
        for (int32_t x = x0; x <= x1; x++) {
            set_pixel_unchecked(s, (uint16_t)x, (uint16_t)y, cval);
        }
    } else {
        int32_t px = -(int32_t)s->clip_x0, py = y - (int32_t)s->clip_y0;
        for (int32_t x = x0; x <= x1; x++) {
            plot_unchecked(s, x, y, cval,
                           pat ? pattern_bits(s, pen->pat, x + px, py) : mask, pen->logic);
        }
    }
    mark_surface_y(s, y);
}

void os9_gfx_surface_clear(os9_gfx_surface_t *s, uint16_t color, bool clip_only) {
    if (s == NULL || !s->allocated || s->pixels == NULL) return;
    if (!clip_only) {
        uint16_t mask = color_mask_for_bpp(s->bpp);
        uint16_t c    = color & mask;
        size_t   total = (size_t)s->stride * s->height;
        if (s->bpp == 1u) {
            memset(s->pixels, c ? 0xFFu : 0x00u, total);
        } else if (s->bpp == 2u) {
            uint8_t rep = (uint8_t)(c | (c << 2) | (c << 4) | (c << 6));
            memset(s->pixels, rep, total);
        } else if (s->bpp == 4u) {
            uint8_t rep = (uint8_t)(c | (c << 4));
            memset(s->pixels, rep, total);
        } else if (s->bpp == 8u) {
            memset(s->pixels, (uint8_t)c, total);
        } else if (s->bpp == 16u) {
            uint8_t hi = (uint8_t)(c >> 8);
            uint8_t lo = (uint8_t)(c & 0xFFu);
            for (size_t i = 0; i < total; i += 2u) {
                s->pixels[i]      = hi;
                s->pixels[i + 1u] = lo;
            }
        }
        os9_gfx_surface_mark_all_dirty(s);
        return;
    }

    for (uint16_t y = s->clip_y0; y < s->clip_y1; y++) {
        hline_clipped(s, (int32_t)s->clip_x0, (int32_t)s->clip_x1 - 1, (int32_t)y,
                      OS9_GFX_PLAIN(color));
    }
}

/* ---- 2D Graphics Primitives ------------------------------------------- */

static void vline(os9_gfx_surface_t *s, int32_t x, int32_t y0, int32_t y1,
                  const os9_gfx_pen_t *pen) {
    for (int32_t y = y0; y <= y1; y++) {
        os9_gfx_put_pixel(s, x, y, pen);
    }
}

/* GrfDrv's L1724 as released in NitrOS-9 3.3.0 (its later source starts the
 * error halfway and keeps the ends as given): from the left end, each step along
 * one axis only, so a slope is a staircase with no diagonal gaps. */
void os9_gfx_line(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                  int32_t x1, int32_t y1, const os9_gfx_pen_t *pen) {
    if (s == NULL || !s->allocated) return;
    if (y0 == y1) {
        hline_clipped(s, x0, x1, y0, pen);
        return;
    }
    if (x0 == x1) {
        vline(s, x0, (y0 < y1) ? y0 : y1, (y0 < y1) ? y1 : y0, pen);
        return;
    }
    if (x0 > x1) {
        int32_t t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }

    int32_t dx  = x1 - x0;
    int32_t dy  = (y1 >= y0) ? (y1 - y0) : (y0 - y1);
    int32_t sy  = (y0 < y1) ? 1 : -1;
    int32_t err = 0;

    for (;;) {
        os9_gfx_put_pixel(s, x0, y0, pen);
        if (x0 == x1 && y0 == y1) break;
        if (err < 0) {
            err += dx;
            y0  += sy;
        } else {
            err -= dy;
            x0++;
        }
    }
}

/* Four whole sides (grfdrv.asm L1790): under XOR the corners cancel. */
void os9_gfx_box(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                 int32_t x1, int32_t y1, const os9_gfx_pen_t *pen) {
    if (s == NULL || !s->allocated) return;
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }

    hline_clipped(s, x0, x1, y0, pen);
    vline(s, x1, y0, y1, pen);
    vline(s, x0, y0, y1, pen);
    hline_clipped(s, x0, x1, y1, pen);
}

void os9_gfx_bar(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                 int32_t x1, int32_t y1, const os9_gfx_pen_t *pen) {
    if (s == NULL || !s->allocated) return;
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
    for (int32_t y = y0; y <= y1; y++) {
        hline_clipped(s, x0, x1, y, pen);
    }
}

/* One quarter of an ellipse stands for four points, or two lines if filled. */
typedef struct {
    os9_gfx_surface_t *s;
    int32_t  cx, cy;
    const os9_gfx_pen_t *pen;
    bool     filled;
    bool     clipped;               /* an arc: only one side of its clip line */
    int32_t  xo1, yo1, xo2, yo2;
} ellipse_t;

/* grfdrv.asm L1AB7/L1ADF arc clip-line half-plane test.
 * Given clip line from (xo1, yo1) to (xo2, yo2) (offsets from center):
 * plot point (dx, dy) iff (dy - yo2)*(xo1 - xo2) - (dx - xo2)*(yo1 - yo2) >= 0,
 * which is also what the vertical and horizontal cases (L1A9D-L1AB1) test. */
static bool arc_point_visible(const ellipse_t *e, int32_t dx, int32_t dy) {
    if (e->xo1 == e->xo2 && e->yo1 == e->yo2) return dx <= e->xo1; /* no line: L1AA4 */
    int64_t cross = (int64_t)(dy - e->yo2) * (int64_t)(e->xo1 - e->xo2) -
                    (int64_t)(dx - e->xo2) * (int64_t)(e->yo1 - e->yo2);
    return cross >= 0;
}

static void ellipse_point(const ellipse_t *e, int32_t dx, int32_t dy) {
    if (e->clipped && !arc_point_visible(e, dx, dy)) return;
    os9_gfx_put_pixel(e->s, e->cx + dx, e->cy + dy, e->pen);
}

static void ellipse_quad(const ellipse_t *e, int32_t x, int32_t y) {
    if (e->filled) {
        hline_clipped(e->s, e->cx - x, e->cx + x, e->cy + y, e->pen);
        hline_clipped(e->s, e->cx - x, e->cx + x, e->cy - y, e->pen);
        return;
    }
    ellipse_point(e, x, y);
    ellipse_point(e, -x, y);
    ellipse_point(e, -x, -y);
    ellipse_point(e, x, -y);
}

/* grfdrv.asm L18C5: GrfDrv's own decision terms, which are not quite the
 * textbook's, and so its own pixels. Points drawn twice cancel under XOR there
 * too. */
static void ellipse_draw(const ellipse_t *e, int32_t rx, int32_t ry) {
    int64_t a = (int64_t)rx * rx, b = (int64_t)ry * ry;
    int32_t x = 0, y = ry;

    int64_t d = 2 * b - 2 * a * ry + a;
    while (a * y > b * x) {
        bool step = d >= 0;
        /* A line inside the next one at the same height shows only under XOR. */
        if (!e->filled || step || e->pen->logic == OS9_LSET_XOR || a * y <= b * (x + 1)) {
            ellipse_quad(e, x, y);
        }
        if (step) {
            y--;
            d -= 4 * a * y;
        }
        d += b * (4 * x + 6);
        x++;
    }

    d = 2 * b * x * (x + 1) + 2 * a * (y - 1) * (y - 1) + b - 2 * a * b;
    while (y >= 0) {
        ellipse_quad(e, x, y);
        if (d < 0) {
            x++;
            d += 4 * b * x;
        }
        d += a * (6 - 4 * y);
        y--;
    }
}

void os9_gfx_ellipse(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                     int32_t rx, int32_t ry, const os9_gfx_pen_t *pen, bool filled) {
    if (s == NULL || !s->allocated) return;
    ellipse_t e = { .s = s, .cx = cx, .cy = cy, .pen = pen, .filled = filled };
    ellipse_draw(&e, (rx < 0) ? -rx : rx, (ry < 0) ? -ry : ry);
}

void os9_gfx_arc(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                 int32_t rx, int32_t ry,
                 int32_t xo1, int32_t yo1, int32_t xo2, int32_t yo2,
                 const os9_gfx_pen_t *pen) {
    if (s == NULL || !s->allocated) return;
    ellipse_t e = { .s = s, .cx = cx, .cy = cy, .pen = pen,
                    .clipped = true, .xo1 = xo1, .yo1 = yo1, .xo2 = xo2, .yo2 = yo2 };
    ellipse_draw(&e, (rx < 0) ? -rx : rx, (ry < 0) ? -ry : ry);
}

/* ---- Flood Fill --------------------------------------------------------
 *
 * GrfDrv's own (grfdrv.asm L1C4F-L1DEE), step for step. With a pattern, or any
 * logic but plain, what is painted can still look unpainted, so the order it
 * goes in and the bytes it skips decide the picture. Such a fill can also go
 * round a hole for ever, as 3.3.0's do: 32 passes over the first line end it, as
 * in GrfDrv's later source, or OS9_FFILL_SPANS.
 */
typedef struct {
    int16_t dy : 2;                 /* -1 up, 1 down                        */
    int16_t y : 14;
    int16_t x0, x1;                 /* the span to look past                */
} ffill_span_t;

typedef struct {
    os9_gfx_surface_t *s;
    uint16_t seed;                  /* the colour being replaced            */
    int32_t  unit;                  /* pixels in a byte                     */
    int32_t  left, right;           /* the window's first and last column   */
    unsigned top;
    unsigned lost;                  /* spans there was no room for          */
    ffill_span_t stack[OS9_FFILL_STACK + 1u];
} ffill_t;

static bool ffill_is_seed(const ffill_t *f, int32_t x, int32_t y) {
    return os9_gfx_get_pixel(f->s, x, y) == f->seed;
}

/* Is every pixel of x's byte still the seed colour? */
static bool ffill_byte_is_seed(const ffill_t *f, int32_t x, int32_t y) {
    if (x < 0 || x >= (int32_t)f->s->width) return false;
    int32_t first = x & ~(f->unit - 1);
    for (int32_t i = 0; i < f->unit; i++) {
        if (!ffill_is_seed(f, first + i, y)) return false;
    }
    return true;
}

static int32_t ffill_step_right(const ffill_t *f, int32_t x, int32_t y) { /* X1F08 */
    return ffill_byte_is_seed(f, x, y) ? (x & ~(f->unit - 1)) + f->unit : x + 1;
}

static int32_t ffill_step_left(const ffill_t *f, int32_t x, int32_t y) { /* L1F34 */
    return ffill_byte_is_seed(f, x, y) ? (x & ~(f->unit - 1)) - 1 : x - 1;
}

static int32_t ffill_go_left(const ffill_t *f, int32_t x, int32_t y) { /* FFILL.1 */
    while (x >= f->left && ffill_is_seed(f, x, y)) x = ffill_step_left(f, x, y);
    return (x < f->left) ? f->left : ffill_step_right(f, x, y);
}

static void ffill_push(ffill_t *f, bool must, int32_t dy, int32_t y, int32_t x0, int32_t x1) {
    if (f->top >= OS9_FFILL_STACK) {
        f->lost++;
        if (!must || f->top > OS9_FFILL_STACK) return;
    }
    f->stack[f->top++] = (ffill_span_t){ dy, y, (int16_t)x0, (int16_t)x1 };
}

uint8_t os9_gfx_ffill(os9_gfx_surface_t *s, int32_t sx, int32_t sy, const os9_gfx_pen_t *pen) {
    if (s == NULL || !s->allocated || s->pixels == NULL || !in_clip(s, sx, sy)) return OS9_E_OK;

    ffill_t f;
    f.s     = s;
    f.seed  = get_pixel_unchecked(s, (uint16_t)sx, (uint16_t)sy);
    f.unit  = (s->bpp < 8u) ? 8 / (int32_t)s->bpp : 1;
    f.left  = (int32_t)s->clip_x0;
    f.right = (int32_t)s->clip_x1 - 1;
    f.top   = 0u;
    f.lost  = 0u;
    if (f.seed == (pen->color & color_mask_for_bpp(s->bpp))) return OS9_E_OK;

    /* L1CC6: the first line, then the lines above and below it. */
    int32_t  org0 = ffill_go_left(&f, sx, sy), x = org0;
    while (x <= f.right && ffill_is_seed(&f, x, sy)) x = ffill_step_right(&f, x, sy);
    int32_t  org1 = (x > f.right) ? f.right : ffill_step_left(&f, x, sy);
    unsigned passes = 32u;              /* over the first line (gr002A) */
    bool     plain  = pen->logic == OS9_LSET_NONE && !pattern_ok(s, pen->pat);
    hline_clipped(s, org0, org1, sy, pen);
    ffill_push(&f, false, -1, sy, org0, org1);
    ffill_push(&f, false, 1, sy, org0, org1);

    for (unsigned spans = 0u; f.top > 0u; ) { /* L1C93 */
        ffill_span_t p    = f.stack[--f.top];
        int32_t      y    = p.y + p.dy, end = p.x1;
        if (y < (int32_t)s->clip_y0 || y >= (int32_t)s->clip_y1) continue;

        int32_t from = p.x0 - 2;        /* gr009B */
        x = ffill_go_left(&f, p.x0, y);
        /* L1D58: the first seed pixel under the span. */
        while (x <= end && !ffill_is_seed(&f, x, y)) x = ffill_step_right(&f, x, y);
        if (x > end) continue;
        if (x <= from) ffill_push(&f, false, -p.dy, y, x, from);

        bool more = false;
        do {                        /* L1D87, and again from L1DAA */
            from = x;
            while (x <= f.right && ffill_is_seed(&f, x, y)) x = ffill_step_right(&f, x, y);
            x = (x > f.right) ? f.right : ffill_step_left(&f, x, y);
            if (!plain && ++spans > OS9_FFILL_SPANS) return OS9_E_STKOVF;
            if (y == sy && x >= org0 && from <= org1 && --passes == 0u) {
                return (f.lost != 0u) ? OS9_E_STKOVF : OS9_E_OK;
            }
            hline_clipped(s, from, x, y, pen);
            ffill_push(&f, false, p.dy, y, from, x);
            do {
                x    = ffill_step_right(&f, x, y);
                more = x <= f.right && x <= end;
            } while (more && !ffill_is_seed(&f, x, y));
        } while (more);
        x--;                        /* L1DCB */
        if (end + 2 <= x) ffill_push(&f, true, -p.dy, y, end + 2, x);
    }
    return (f.lost != 0u) ? OS9_E_STKOVF : OS9_E_OK;
}

static void copy_clip_row(os9_gfx_surface_t *s, uint16_t dst_y, uint16_t src_y) {
    for (uint16_t x = s->clip_x0; x < s->clip_x1; x++) {
        set_pixel_unchecked(s, x, dst_y, get_pixel_unchecked(s, x, src_y));
    }
}

void os9_gfx_scroll_clip(os9_gfx_surface_t *s, uint16_t y0, int16_t dy, uint16_t bg) {
    if (s == NULL || !s->allocated || dy == 0) return;
    if (y0 < s->clip_y0) y0 = s->clip_y0;
    if (y0 >= s->clip_y1) return;
    uint16_t y1 = s->clip_y1;
    uint16_t n  = (uint16_t)((dy < 0) ? -dy : dy);
    if (n > y1 - y0) n = (uint16_t)(y1 - y0);
    uint16_t fill = y0;
    if (dy < 0) {
        for (uint16_t y = y0; y < (uint16_t)(y1 - n); y++) {
            copy_clip_row(s, y, (uint16_t)(y + n));
        }
        fill = (uint16_t)(y1 - n);
    } else {
        for (uint16_t y = y1; y > (uint16_t)(y0 + n); y--) {
            copy_clip_row(s, (uint16_t)(y - 1u), (uint16_t)(y - 1u - n));
        }
    }
    for (uint16_t y = fill; y < (uint16_t)(fill + n); y++) {
        hline_clipped(s, (int32_t)s->clip_x0, (int32_t)s->clip_x1 - 1,
                      (int32_t)y, OS9_GFX_PLAIN(bg));
    }
    mark_surface_yrange(s, (int32_t)y0, (int32_t)y1 - 1);
}

void os9_gfx_draw_char(os9_gfx_surface_t *s, int32_t px, int32_t py,
                       const os9_font_t *font, uint8_t ch,
                       uint16_t fg, uint16_t bg,
                       bool opaque, bool bold, bool underline) {
    if (s == NULL || !s->allocated || font == NULL) return;
    unsigned gw = font->width;
    unsigned gh = font->height;
    unsigned eff_h = gh;
    if (py >= 0 && (int32_t)s->clip_y1 > py && (uint32_t)(py + (int32_t)eff_h) > s->clip_y1) {
        eff_h = (unsigned)((int32_t)s->clip_y1 - py);
    }
    unsigned ul_row = (eff_h >= 10u) ? (gh - 2u) : ((eff_h > 0u) ? (eff_h - 1u) : 0u);
    for (unsigned ry = 0; ry < gh; ry++) {
        uint8_t bits = 0u;
        if (ch < font->count) {
            bits = font->glyphs[(unsigned)ch * gh + ry];
        }
        if (bold) {
            bits |= (uint8_t)(bits >> 1);
        }
        if (underline && ry == ul_row) {
            bits = 0xFFu;
        }
        uint8_t mask = (uint8_t)(1u << (gw - 1u));
        for (unsigned rx = 0; rx < gw; rx++) {
            if (bits & mask) {
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, OS9_GFX_PLAIN(fg));
            } else if (opaque) {
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, OS9_GFX_PLAIN(bg));
            }
            mask >>= 1;
        }
    }
}

void os9_gfx_draw_glyph(os9_gfx_surface_t *s, int32_t px, int32_t py,
                        const uint8_t *rows, uint8_t width, uint8_t height,
                        uint16_t fg, uint16_t bg,
                        bool opaque, bool bold, bool underline) {
    if (s == NULL || !s->allocated || rows == NULL || width > 9u) return;
    for (uint8_t ry = 0u; ry < height; ry++) {
        uint8_t bits = rows[ry];
        if (bold) {
            bits |= (uint8_t)(bits >> 1);
        }
        if (underline && ry == (uint8_t)(height - 1u)) {
            bits = 0xFFu;
        }
        for (uint8_t rx = 0u; rx < width; rx++) {
            if (bits & (uint8_t)(0x80u >> rx)) {
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, OS9_GFX_PLAIN(fg));
            } else if (opaque) {
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, OS9_GFX_PLAIN(bg));
            }
        }
    }
}

/* ---- Scanline Renderer (320-pixel RGB565 panel output) ---------------- */

static inline uint16_t avg_rgb565(uint16_t a, uint16_t b) {
    /* Fast bit-exact 50/50 RGB565 average without overflow. */
    return (uint16_t)(((a & b) + (((a ^ b) & 0xF7DEu) >> 1)));
}

void os9_gfx_render_scanline(const os9_gfx_surface_t *s,
                             const uint16_t pal16[16],
                             const uint16_t pal256[256],
                             uint16_t border_rgb565,
                             uint16_t panel_y,
                             uint16_t out[OS9_PANEL_W]) {
    if (s == NULL || !s->allocated || s->pixels == NULL ||
        panel_y < s->y_offset || panel_y >= (uint16_t)(s->y_offset + s->height)) {
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            out[x] = border_rgb565;
        }
        return;
    }

    uint16_t sy = (uint16_t)(panel_y - s->y_offset);
    const uint8_t *row = s->pixels + (size_t)sy * s->stride;

    switch (s->sty) {
    case OS9_STY_GFX_640_2: {
        /* 640x192 1bpp -> 320px 2:1 horizontal average. */
        uint16_t c0 = pal16[0];
        uint16_t c1 = pal16[1];
        uint16_t cm = avg_rgb565(c0, c1);
        for (unsigned bx = 0; bx < 80u; bx++) {
            uint8_t b = row[bx];
            unsigned x = bx * 4u;
            for (unsigned pair = 0; pair < 4u; pair++) {
                uint8_t two = (uint8_t)((b >> (6u - 2u * pair)) & 3u);
                out[x + pair] = (two == 0u) ? c0 : (two == 3u) ? c1 : cm;
            }
        }
        break;
    }

    case OS9_STY_GFX_320_4: {
        /* 320x192 2bpp -> 1:1 exact pixel mapping. */
        for (unsigned bx = 0; bx < 80u; bx++) {
            uint8_t b = row[bx];
            unsigned x = bx * 4u;
            out[x + 0u] = pal16[(b >> 6) & 3u];
            out[x + 1u] = pal16[(b >> 4) & 3u];
            out[x + 2u] = pal16[(b >> 2) & 3u];
            out[x + 3u] = pal16[b & 3u];
        }
        break;
    }

    case OS9_STY_GFX_640_4: {
        /* 640x192 2bpp -> 320px 2:1 horizontal average. */
        for (unsigned bx = 0; bx < 160u; bx++) {
            uint8_t b = row[bx];
            unsigned x = bx * 2u;
            out[x + 0u] = avg_rgb565(pal16[(b >> 6) & 3u], pal16[(b >> 4) & 3u]);
            out[x + 1u] = avg_rgb565(pal16[(b >> 2) & 3u], pal16[b & 3u]);
        }
        break;
    }

    case OS9_STY_GFX_320_16:
    case OS9_STY_PC_16C: {
        /* 320x192 or 320x320 4bpp -> 1:1 exact pixel mapping. */
        for (unsigned bx = 0; bx < 160u; bx++) {
            uint8_t b = row[bx];
            unsigned x = bx * 2u;
            out[x + 0u] = pal16[b >> 4];
            out[x + 1u] = pal16[b & 0x0Fu];
        }
        break;
    }

    case OS9_STY_PC_256C: {
        /* 320x320 8bpp -> 1:1 pal256 lookup. */
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            out[x] = pal256[row[x]];
        }
        break;
    }

    case OS9_STY_PC_RGB565: {
        /* 320x320 16bpp big-endian RGB565 -> host RGB565. */
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            size_t off = x * 2u;
            out[x] = (uint16_t)(((uint16_t)row[off] << 8) | row[off + 1u]);
        }
        break;
    }

    default:
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            out[x] = border_rgb565;
        }
        break;
    }
}

uint16_t os9_gfx_pointer_bits(const os9_gfx_pointer_t *ptr, const os9_gfx_surface_t *s,
                              int32_t x, int32_t y) {
    int32_t px = x - ptr->x, py = y - ptr->y;
    if (px < 0 || py < 0 || px >= (int32_t)ptr->pic.width || py >= (int32_t)ptr->pic.height) {
        return 0u;
    }
    uint16_t v = gp_read_pixel(&ptr->pic, (uint16_t)px, (uint16_t)py);
    if (s->bpp == 16u && ptr->pic.bpp != 16u) return (v != 0u) ? 0xFFFFu : 0u; /* ours */
    return v & color_mask_for_bpp(s->bpp);
}

uint16_t os9_gfx_cursor_bits(const os9_gfx_cursor_t *cur, const os9_gfx_surface_t *s,
                             int32_t x, int32_t y) {
    bool in = x >= cur->x && x < cur->x + (int32_t)cur->w &&
              y >= cur->y && y < cur->y + (int32_t)cur->h;
    return in ? color_mask_for_bpp(s->bpp) : 0u;
}

void os9_gfx_render_marks(const os9_gfx_surface_t *s, const os9_gfx_cursor_t *cur,
                          const os9_gfx_pointer_t *ptr,
                          const uint16_t pal16[16], const uint16_t pal256[256],
                          uint16_t panel_y, uint16_t out[OS9_PANEL_W]) {
    const int32_t y = (int32_t)panel_y - (int32_t)s->y_offset;
    if (y < 0 || y >= (int32_t)s->height) return;
    if (cur != NULL && (y < cur->y || y >= cur->y + (int32_t)cur->h)) cur = NULL;
    if (ptr != NULL && (y < ptr->y || y >= ptr->y + (int32_t)ptr->pic.height)) ptr = NULL;

    int32_t x0 = (int32_t)s->width, x1 = -1; /* from the first pixel of either to the last */
    if (cur != NULL) {
        x0 = cur->x;
        x1 = cur->x + (int32_t)cur->w - 1;
    }
    if (ptr != NULL) {
        int32_t end = ptr->x + (int32_t)ptr->pic.width - 1;
        if (ptr->x < x0) x0 = ptr->x;
        if (end > x1) x1 = end;
    }
    const int32_t step = (s->width > OS9_PANEL_W) ? (int32_t)(s->width / OS9_PANEL_W) : 1;
    x0 = (x0 > 0) ? x0 / step : 0;
    x1 = (x1 < 0) ? -1 : x1 / step;
    if (x1 >= (int32_t)OS9_PANEL_W) x1 = (int32_t)OS9_PANEL_W - 1;
    for (int32_t px = x0; px <= x1; px++) {
        /* Where a panel pixel is two of the screen's, the pointer turns over both if
         * either, or half of its lines would be half as strong. */
        uint16_t pbits = 0u, rgb[2] = { 0u, 0u };
        bool     any   = false;
        for (int32_t i = 0; ptr != NULL && i < step; i++) {
            pbits |= os9_gfx_pointer_bits(ptr, s, px * step + i, y);
        }
        for (int32_t i = 0; i < step && i < 2; i++) {
            uint16_t bits = pbits;
            if (cur != NULL) bits ^= os9_gfx_cursor_bits(cur, s, px * step + i, y);
            any = any || bits != 0u;
            uint16_t v = os9_gfx_get_pixel(s, px * step + i, y) ^ bits;
            rgb[i] = (s->bpp == 16u) ? v : (s->bpp == 8u) ? pal256[v] : pal16[v];
        }
        if (any) out[px] = (step == 1) ? rgb[0] : avg_rgb565(rgb[0], rgb[1]);
    }
}

/* Stripe s of the line's 960, s = 3x + m, is over pixel 2x, half of each of 2x and
 * 2x + 1, or 2x + 1. With the filter put through, panel pixel x is made of the six
 * from 2x - 2: red (1, 5, 8, 4, 0, 0)/18, green (0, 2, 7, 7, 2, 0)/18 and blue
 * (0, 0, 4, 8, 5, 1)/18. Six of one colour come out as that colour. */
void OS9_HOT2(os9_gfx_subpixel_row)(const uint8_t wide[OS9_WIDE_W], const uint16_t pal16[16],
                                    uint16_t out[OS9_PANEL_W]) {
    uint8_t r[16], g[16], b[16];
    for (unsigned i = 0; i < 16u; i++) {
        r[i] = (uint8_t)(pal16[i] >> 11);
        g[i] = (uint8_t)((pal16[i] >> 5) & 0x3Fu);
        b[i] = (uint8_t)(pal16[i] & 0x1Fu);
    }
    /* Past either end of the line is more of its end pixel. */
    unsigned c2 = wide[0], c3 = wide[1], c0 = c2, c1 = c2;
    for (unsigned x = 0; x < OS9_PANEL_W; x++) {
        bool     last = x == OS9_PANEL_W - 1u;
        unsigned c4 = last ? c3 : wide[2u * x + 2u], c5 = last ? c3 : wide[2u * x + 3u];
        if (c0 == c1 && c1 == c2 && c2 == c3 && c3 == c4 && c4 == c5) {
            out[x] = pal16[c2];
        } else {
            unsigned red   = r[c0] + 5u * r[c1] + 8u * r[c2] + 4u * r[c3];
            unsigned green = 2u * g[c1] + 7u * ((unsigned)g[c2] + g[c3]) + 2u * g[c4];
            unsigned blue  = 4u * b[c2] + 8u * b[c3] + 5u * b[c4] + b[c5];
            /* (v + 9) / 18, exactly for every v here. */
            out[x] = (uint16_t)((((red + 9u) * 3641u >> 16) << 11) |
                                (((green + 9u) * 3641u >> 16) << 5) | ((blue + 9u) * 3641u >> 16));
        }
        c0 = c2; c1 = c3; c2 = c4; c3 = c5;
    }
}

void OS9_HOT2(os9_gfx_widen)(const uint8_t *row, uint8_t bpp, uint8_t wide[OS9_WIDE_W]) {
    unsigned per = 8u / bpp, mask = (1u << bpp) - 1u;
    for (unsigned x = 0; x < OS9_WIDE_W; row++) {
        unsigned v = *row;
        for (unsigned i = 0; i < per; i++) {
            v <<= bpp;
            wide[x++] = (uint8_t)((v >> 8) & mask);
        }
    }
}

bool os9_gfx_wide_line(const os9_gfx_surface_t *s, const os9_gfx_cursor_t *cur,
                       const os9_gfx_pointer_t *ptr, uint16_t panel_y,
                       uint8_t wide[OS9_WIDE_W]) {
    if (!s->allocated || s->pixels == NULL || s->width != OS9_WIDE_W || s->bpp > 2u ||
        panel_y < s->y_offset || panel_y >= s->y_offset + s->height) {
        return false;
    }
    const int32_t y = (int32_t)panel_y - (int32_t)s->y_offset;
    os9_gfx_widen(s->pixels + (size_t)y * s->stride, s->bpp, wide);
    if (cur != NULL) {
        for (int32_t x = cur->x; x < cur->x + (int32_t)cur->w; x++) {
            if (x >= 0 && x < (int32_t)OS9_WIDE_W) wide[x] ^= (uint8_t)os9_gfx_cursor_bits(cur, s, x, y);
        }
    }
    if (ptr != NULL) {
        /* A picture may be 65535 wide, and this is done with the lock held. */
        int32_t x0 = (ptr->x < 0) ? 0 : ptr->x, x1 = ptr->x + (int32_t)ptr->pic.width;
        if (x1 > (int32_t)OS9_WIDE_W) x1 = (int32_t)OS9_WIDE_W;
        if (y < ptr->y || y >= ptr->y + (int32_t)ptr->pic.height) x1 = x0;
        for (int32_t x = x0; x < x1; x++) wide[x] ^= (uint8_t)os9_gfx_pointer_bits(ptr, s, x, y);
    }
    return true;
}

void os9_gfx_render_ascrn_scanline(uint8_t ascrn_type,
                                   const uint8_t *pixels,
                                   const uint16_t pal16[16],
                                   uint16_t border_rgb565,
                                   uint16_t y_offset,
                                   uint16_t panel_y,
                                   uint16_t out[OS9_PANEL_W]) {
    if (pixels == NULL || panel_y < y_offset || panel_y >= (uint16_t)(y_offset + 192u)) {
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            out[x] = border_rgb565;
        }
        return;
    }

    uint16_t sy = (uint16_t)(panel_y - y_offset);
    switch (ascrn_type) {
    case OS9_ASCRN_640_2: {
        /* 640x192 1bpp (80 B/row) -> 320px 2:1 horizontal average. */
        const uint8_t *row = pixels + (size_t)sy * 80u;
        uint16_t c0 = pal16[0];
        uint16_t c1 = pal16[1];
        uint16_t cm = avg_rgb565(c0, c1);
        for (unsigned bx = 0; bx < 80u; bx++) {
            uint8_t  b = row[bx];
            unsigned x = bx * 4u;
            for (unsigned pair = 0; pair < 4u; pair++) {
                uint8_t two = (uint8_t)((b >> (6u - 2u * pair)) & 3u);
                out[x + pair] = (two == 0u) ? c0 : (two == 3u) ? c1 : cm;
            }
        }
        break;
    }

    case OS9_ASCRN_320_4: {
        /* 320x192 2bpp (80 B/row) -> 1:1 exact pixel mapping. */
        const uint8_t *row = pixels + (size_t)sy * 80u;
        for (unsigned bx = 0; bx < 80u; bx++) {
            uint8_t  b = row[bx];
            unsigned x = bx * 4u;
            out[x + 0u] = pal16[(b >> 6) & 3u];
            out[x + 1u] = pal16[(b >> 4) & 3u];
            out[x + 2u] = pal16[(b >> 2) & 3u];
            out[x + 3u] = pal16[b & 3u];
        }
        break;
    }

    case OS9_ASCRN_160_16: {
        /* 160x192 4bpp (80 B/row) -> 320px 2:1 exact horizontal pixel doubling. */
        const uint8_t *row = pixels + (size_t)sy * 80u;
        for (unsigned bx = 0; bx < 80u; bx++) {
            uint8_t  b  = row[bx];
            uint16_t c0 = pal16[b >> 4];
            uint16_t c1 = pal16[b & 0x0Fu];
            unsigned x  = bx * 4u;
            out[x + 0u] = c0;
            out[x + 1u] = c0;
            out[x + 2u] = c1;
            out[x + 3u] = c1;
        }
        break;
    }

    case OS9_ASCRN_640_4: {
        /* 640x192 2bpp (160 B/row) -> 320px 2:1 horizontal average. */
        const uint8_t *row = pixels + (size_t)sy * 160u;
        for (unsigned bx = 0; bx < 160u; bx++) {
            uint8_t  b = row[bx];
            unsigned x = bx * 2u;
            out[x + 0u] = avg_rgb565(pal16[(b >> 6) & 3u], pal16[(b >> 4) & 3u]);
            out[x + 1u] = avg_rgb565(pal16[(b >> 2) & 3u], pal16[b & 3u]);
        }
        break;
    }

    case OS9_ASCRN_320_16: {
        /* 320x192 4bpp (160 B/row) -> 1:1 exact pixel mapping. */
        const uint8_t *row = pixels + (size_t)sy * 160u;
        for (unsigned bx = 0; bx < 160u; bx++) {
            uint8_t  b = row[bx];
            unsigned x = bx * 2u;
            out[x + 0u] = pal16[b >> 4];
            out[x + 1u] = pal16[b & 0x0Fu];
        }
        break;
    }

    default:
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            out[x] = border_rgb565;
        }
        break;
    }
}

/* ---- Get/Put Buffer Manager ------------------------------------------- */

void os9_gp_init(os9_gp_mgr_t *mgr) {
    memset(mgr, 0, sizeof(*mgr));
    for (unsigned i = 0; i < OS9_MAX_GP_BUFS; i++) {
        mgr->bufs[i].first_blk = OS9_DAT_FREE;
    }
}

os9_gp_buf_t *os9_gp_find(os9_gp_mgr_t *mgr, uint8_t group, uint8_t buf_id) {
    if (mgr == NULL || group == 0u || buf_id == 0u) return NULL;
    for (unsigned i = 0; i < mgr->top; i++) {
        if (mgr->bufs[i].in_use &&
            mgr->bufs[i].group == group &&
            mgr->bufs[i].buf_id == buf_id) {
            return &mgr->bufs[i];
        }
    }
    return NULL;
}

static void gp_free_entry(os9_gp_mgr_t *mgr, os9_gp_buf_t *b, os9_mem_t *mem) {
    if (!b->in_use) return;
    uint16_t first = b->first_blk;
    uint16_t nblks = b->num_blks;
    memset(b, 0, sizeof(*b));
    b->first_blk = OS9_DAT_FREE;
    while (mgr->top > 0u && !mgr->bufs[mgr->top - 1u].in_use) {
        mgr->top--;
    }
    if (mem == NULL || first == OS9_DAT_FREE) return;
    for (unsigned i = 0; i < mgr->top; i++) {
        if (mgr->bufs[i].in_use && mgr->bufs[i].first_blk == first) {
            return; /* the block still holds another buffer */
        }
    }
    for (uint16_t i = 0; i < nblks; i++) {
        os9_mem_release(mem, (uint16_t)(first + i)); /* a process may have it mapped */
    }
}

/* Find `len` (<= 8 KB) free bytes in a block that already holds small buffers. */
static bool gp_find_gap(const os9_gp_mgr_t *mgr, uint32_t len,
                        uint16_t *out_blk, uint16_t *out_off) {
    enum { GRAINS = OS9_BLOCK_SIZE / OS9_GP_GRAIN };
    unsigned want = (unsigned)((len + OS9_GP_GRAIN - 1u) / OS9_GP_GRAIN);
    int32_t  prev = -1;
    for (;;) {
        /* The shared blocks in ascending order, each visited once. */
        int32_t blk = -1;
        for (unsigned i = 0; i < mgr->top; i++) {
            const os9_gp_buf_t *b = &mgr->bufs[i];
            if (b->in_use && b->num_blks == 1u && (int32_t)b->first_blk > prev &&
                (blk < 0 || (int32_t)b->first_blk < blk)) {
                blk = (int32_t)b->first_blk;
            }
        }
        if (blk < 0) return false;
        prev = blk;

        uint32_t taken[GRAINS / 32u] = { 0u }; /* a bit each: Core 0's stack is 4 KB */
        for (unsigned i = 0; i < mgr->top; i++) {
            const os9_gp_buf_t *b = &mgr->bufs[i];
            if (!b->in_use || (int32_t)b->first_blk != blk) continue;
            unsigned g0 = b->blk_off / OS9_GP_GRAIN;
            unsigned n  = (unsigned)((b->data_bytes + OS9_GP_GRAIN - 1u) / OS9_GP_GRAIN);
            for (unsigned g = g0; g < g0 + n && g < GRAINS; g++) {
                taken[g / 32u] |= 1u << (g % 32u);
            }
        }
        unsigned run = 0u;
        for (unsigned g = 0; g < GRAINS; g++) {
            run = ((taken[g / 32u] >> (g % 32u)) & 1u) ? 0u : run + 1u;
            if (run == want) {
                *out_blk = (uint16_t)blk;
                *out_off = (uint16_t)((g + 1u - want) * OS9_GP_GRAIN);
                return true;
            }
        }
    }
}

uint8_t os9_gp_def(os9_gp_mgr_t *mgr, os9_mem_t *mem,
                   uint8_t group, uint8_t buf_id, uint32_t byte_len,
                   os9_gp_buf_t **out_buf) {
    if (mgr == NULL || mem == NULL) return OS9_E_BUG;
    if (group == 0u || buf_id == 0u) return OS9_E_BADBUF;
    if (byte_len == 0u || byte_len > 262144u) return OS9_E_ILLARG;

    os9_gp_buf_t *existing = os9_gp_find(mgr, group, buf_id);
    if (existing != NULL) {
        /* A buffer keeps its size: what does not fit is refused (grfdrv.asm L0B3F). */
        if (existing->data_bytes < byte_len) return OS9_E_BUFSIZ;
        if (out_buf != NULL) *out_buf = existing;
        return OS9_E_OK;
    }

    unsigned idx = 0u;
    while (idx < mgr->top && mgr->bufs[idx].in_use) {
        idx++;
    }
    if (idx >= OS9_MAX_GP_BUFS) {
        return OS9_E_TBLFUL;
    }

    uint16_t nblks = (uint16_t)((byte_len + OS9_BLOCK_SIZE - 1u) / OS9_BLOCK_SIZE);
    uint16_t first = OS9_DAT_FREE;
    uint16_t off   = 0u;
    if (nblks == 1u && gp_find_gap(mgr, byte_len, &first, &off)) {
        memset(os9_mem_ptr(mem, first) + off, 0, byte_len);
    } else {
        first = os9_mem_alloc_contig(mem, nblks, OS9_BLK_VID_RAM, true);
        if (first == OS9_DAT_FREE) {
            return OS9_E_NORAM;
        }
    }

    os9_gp_buf_t *slot = &mgr->bufs[idx];
    memset(slot, 0, sizeof(*slot));
    slot->in_use     = true;
    slot->group      = group;
    slot->buf_id     = buf_id;
    slot->serial     = ++mgr->serial;
    slot->data_bytes = byte_len;
    slot->first_blk  = first;
    slot->num_blks   = nblks;
    slot->blk_off    = off;
    slot->data       = os9_mem_ptr(mem, first) + off;
    if (idx >= mgr->top) {
        mgr->top = (uint16_t)(idx + 1u);
    }
    if (out_buf != NULL) {
        *out_buf = slot;
    }
    return OS9_E_OK;
}

uint8_t os9_gp_kill(os9_gp_mgr_t *mgr, os9_mem_t *mem, uint8_t group, uint8_t buf_id) {
    uint8_t err = OS9_E_BADBUF;
    if (mgr == NULL) return err;
    for (unsigned i = 0; i < mgr->top; i++) {
        os9_gp_buf_t *b = &mgr->bufs[i];
        if (b->in_use && b->group == group && (buf_id == 0u || b->buf_id == buf_id)) {
            gp_free_entry(mgr, b, mem);
            err = OS9_E_OK;
        }
    }
    return err;
}

void os9_gp_kill_all(os9_gp_mgr_t *mgr, os9_mem_t *mem) {
    if (mgr == NULL) return;
    for (unsigned i = 0; i < mgr->top; i++) gp_free_entry(mgr, &mgr->bufs[i], mem);
}

bool os9_gp_has_picture(const os9_gp_buf_t *b) {
    return b->data != NULL && b->width != 0u && b->height != 0u && b->bpp != 0u &&
           (uint32_t)b->stride * b->height <= b->data_bytes &&
           (uint32_t)b->width * b->bpp <= (uint32_t)b->stride * 8u;
}

static uint16_t gp_read_pixel(const os9_gp_buf_t *b, uint16_t x, uint16_t y) {
    const uint8_t *row = b->data + (size_t)y * b->stride;
    switch (b->bpp) {
    case 1u: {
        uint8_t shift = (uint8_t)(7u - (x & 7u));
        return (uint16_t)((row[x >> 3] >> shift) & 1u);
    }
    case 2u: {
        uint8_t shift = (uint8_t)(6u - 2u * (x & 3u));
        return (uint16_t)((row[x >> 2] >> shift) & 3u);
    }
    case 4u: {
        uint8_t byte = row[x >> 1];
        return (uint16_t)((x & 1u) ? (byte & 0x0Fu) : (byte >> 4));
    }
    case 8u:
        return row[x];
    case 16u: {
        size_t off = (size_t)x * 2u;
        return (uint16_t)(((uint16_t)row[off] << 8) | row[off + 1u]);
    }
    default:
        return 0u;
    }
}

static void gp_write_pixel(os9_gp_buf_t *b, uint16_t x, uint16_t y, uint16_t v) {
    uint8_t *row = b->data + (size_t)y * b->stride;
    switch (b->bpp) {
    case 1u: {
        uint8_t shift = (uint8_t)(7u - (x & 7u));
        uint8_t m     = (uint8_t)(1u << shift);
        row[x >> 3]   = (uint8_t)((row[x >> 3] & ~m) | (((uint8_t)v & 1u) << shift));
        break;
    }
    case 2u: {
        uint8_t shift = (uint8_t)(6u - 2u * (x & 3u));
        uint8_t m     = (uint8_t)(3u << shift);
        row[x >> 2]   = (uint8_t)((row[x >> 2] & ~m) | (((uint8_t)v & 3u) << shift));
        break;
    }
    case 4u: {
        uint8_t *p = &row[x >> 1];
        if (x & 1u) {
            *p = (uint8_t)((*p & 0xF0u) | ((uint8_t)v & 0x0Fu));
        } else {
            *p = (uint8_t)((*p & 0x0Fu) | (((uint8_t)v & 0x0Fu) << 4));
        }
        break;
    }
    case 8u:
        row[x] = (uint8_t)v;
        break;
    case 16u: {
        size_t off   = (size_t)x * 2u;
        row[off]     = (uint8_t)(v >> 8);
        row[off + 1] = (uint8_t)(v & 0xFFu);
        break;
    }
    default:
        break;
    }
}

uint8_t os9_gp_for_block(os9_gp_mgr_t *mgr, os9_mem_t *mem,
                         const os9_gfx_surface_t *s,
                         uint8_t group, uint8_t buf_id,
                         uint16_t w, uint16_t h, os9_gp_buf_t **out_buf) {
    if (s == NULL || !s->allocated) return OS9_E_WUNDEF;
    if (w == 0u || h == 0u) return OS9_E_BUFSIZ;

    uint16_t stride = stride_for(w, s->bpp);
    uint32_t need   = (uint32_t)stride * (uint32_t)h;

    os9_gp_buf_t *b = os9_gp_find(mgr, group, buf_id);
    if (b != NULL) {
        if (b->data_bytes < need) {
            return OS9_E_BUFSIZ;
        }
    } else {
        uint8_t err = os9_gp_def(mgr, mem, group, buf_id, need, &b);
        if (err != OS9_E_OK) return err;
    }

    b->sty    = s->sty;
    b->bpp    = s->bpp;
    b->width  = w;
    b->height = h;
    b->stride = stride;
    *out_buf  = b;
    return OS9_E_OK;
}

void os9_gp_copy_block(os9_gp_buf_t *b, const os9_gfx_surface_t *s, int32_t x, int32_t y) {
    memset(b->data, 0, (size_t)b->stride * b->height);
    for (uint16_t ry = 0; ry < b->height; ry++) {
        for (uint16_t rx = 0; rx < b->width; rx++) {
            uint16_t v = os9_gfx_get_pixel(s, x + (int32_t)rx, y + (int32_t)ry);
            gp_write_pixel(b, rx, ry, v);
        }
    }
}

uint8_t os9_gp_putblk(os9_gp_mgr_t *mgr, os9_gfx_surface_t *s,
                      uint8_t group, uint8_t buf_id,
                      int32_t x, int32_t y, const os9_gp_buf_t *pat, uint8_t logic) {
    if (s == NULL || !s->allocated) return OS9_E_WUNDEF;
    os9_gp_buf_t *b = os9_gp_find(mgr, group, buf_id);
    if (b == NULL || !os9_gp_has_picture(b)) return OS9_E_BADBUF;

    /* A pattern is not followed across the block: GrfDrv looks up the byte for
     * its corner, and uses that all over (grfdrv.asm L0DD7, L0EE1). */
    uint16_t mask = color_mask_for_bpp(s->bpp);
    uint16_t bits[8];
    int32_t  unit = (s->bpp < 8u) ? 8 / (int32_t)s->bpp : 1;
    int32_t  px = (x - (int32_t)s->clip_x0) & ~(unit - 1), py = y - (int32_t)s->clip_y0;
    for (int32_t i = 0; i < unit; i++) {
        bits[i] = pattern_ok(s, pat) ? pattern_bits(s, pat, px + i, py) : mask;
    }

    for (uint16_t ry = 0; ry < b->height; ry++) {
        int32_t dy = y + (int32_t)ry;
        for (uint16_t rx = 0; rx < b->width; rx++) {
            int32_t dx = x + (int32_t)rx;
            if (!in_clip(s, dx, dy)) continue;
            plot_unchecked(s, dx, dy, gp_read_pixel(b, rx, ry) & mask,
                           bits[(dx - (int32_t)s->clip_x0) & (unit - 1)], logic);
        }
        if (dy >= 0) mark_surface_y(s, dy);
    }
    return OS9_E_OK;
}
