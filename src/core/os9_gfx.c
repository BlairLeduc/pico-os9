/* os9_gfx.c — Portable 2D graphics engine, CoCo 3 GrfDrv primitives,
 * Get/Put buffers, and 320x320 RGB565 scanline renderer.
 */
#include "os9_gfx.h"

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

static inline void mark_surface_y(os9_gfx_surface_t *s, int32_t y) {
    int32_t py = y + (int32_t)s->y_offset;
    if (py >= 0 && py < (int32_t)OS9_PANEL_H) {
        s->dirty_bands |= (1u << ((uint32_t)py >> 4));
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
    for (uint32_t b = b0; b <= b1 && b < 20u; b++) {
        s->dirty_bands |= (1u << b);
    }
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

static inline uint16_t apply_logic(uint16_t dst, uint16_t src, uint8_t logic, uint16_t mask) {
    switch (logic & 0x03u) {
    case OS9_LSET_AND: return (uint16_t)((dst & src) & mask);
    case OS9_LSET_OR:  return (uint16_t)((dst | src) & mask);
    case OS9_LSET_XOR: return (uint16_t)((dst ^ src) & mask);
    case OS9_LSET_NONE:
    default:           return (uint16_t)(src & mask);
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

void os9_gfx_put_pixel(os9_gfx_surface_t *s, int32_t x, int32_t y,
                       uint16_t color, uint8_t logic) {
    if (s == NULL || !s->allocated || s->pixels == NULL) return;
    if (x < (int32_t)s->clip_x0 || x >= (int32_t)s->clip_x1 ||
        y < (int32_t)s->clip_y0 || y >= (int32_t)s->clip_y1) {
        return;
    }
    uint16_t mask = color_mask_for_bpp(s->bpp);
    uint16_t val  = color & mask;
    if (logic != OS9_LSET_NONE) {
        uint16_t cur = get_pixel_unchecked(s, (uint16_t)x, (uint16_t)y);
        val = apply_logic(cur, val, logic, mask);
    }
    set_pixel_unchecked(s, (uint16_t)x, (uint16_t)y, val);
    mark_surface_y(s, y);
}

static void hline_clipped(os9_gfx_surface_t *s, int32_t x0, int32_t x1, int32_t y,
                          uint16_t color, uint8_t logic) {
    if (y < (int32_t)s->clip_y0 || y >= (int32_t)s->clip_y1) return;
    if (x0 > x1) {
        int32_t t = x0;
        x0 = x1;
        x1 = t;
    }
    if (x1 < (int32_t)s->clip_x0 || x0 >= (int32_t)s->clip_x1) return;
    if (x0 < (int32_t)s->clip_x0) x0 = (int32_t)s->clip_x0;
    if (x1 >= (int32_t)s->clip_x1) x1 = (int32_t)s->clip_x1 - 1;

    uint16_t mask = color_mask_for_bpp(s->bpp);
    uint16_t cval = color & mask;

    if (logic == OS9_LSET_NONE && s->bpp == 8u) {
        uint8_t *row = s->pixels + (size_t)y * s->stride;
        memset(row + x0, (uint8_t)cval, (size_t)(x1 - x0 + 1));
    } else if (logic == OS9_LSET_NONE && s->bpp == 16u) {
        uint8_t *row = s->pixels + (size_t)y * s->stride;
        uint8_t  hi  = (uint8_t)(cval >> 8);
        uint8_t  lo  = (uint8_t)(cval & 0xFFu);
        for (int32_t x = x0; x <= x1; x++) {
            row[(size_t)x * 2u]      = hi;
            row[(size_t)x * 2u + 1u] = lo;
        }
    } else if (logic == OS9_LSET_NONE) {
        for (int32_t x = x0; x <= x1; x++) {
            set_pixel_unchecked(s, (uint16_t)x, (uint16_t)y, cval);
        }
    } else {
        for (int32_t x = x0; x <= x1; x++) {
            uint16_t cur = get_pixel_unchecked(s, (uint16_t)x, (uint16_t)y);
            set_pixel_unchecked(s, (uint16_t)x, (uint16_t)y,
                                apply_logic(cur, cval, logic, mask));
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
        hline_clipped(s, (int32_t)s->clip_x0, (int32_t)s->clip_x1 - 1,
                      (int32_t)y, color, OS9_LSET_NONE);
    }
}

/* ---- 2D Graphics Primitives ------------------------------------------- */

void os9_gfx_line(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                  int32_t x1, int32_t y1, uint16_t color, uint8_t logic) {
    if (s == NULL || !s->allocated) return;
    if (y0 == y1) {
        hline_clipped(s, x0, x1, y0, color, logic);
        return;
    }
    if (x0 == x1) {
        if (y0 > y1) {
            int32_t t = y0; y0 = y1; y1 = t;
        }
        for (int32_t y = y0; y <= y1; y++) {
            os9_gfx_put_pixel(s, x0, y, color, logic);
        }
        return;
    }

    int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int32_t dy = (y1 >= y0) ? (y1 - y0) : (y0 - y1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx - dy;

    for (;;) {
        os9_gfx_put_pixel(s, x0, y0, color, logic);
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = err * 2;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

void os9_gfx_box(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                 int32_t x1, int32_t y1, uint16_t color, uint8_t logic) {
    if (s == NULL || !s->allocated) return;
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }

    hline_clipped(s, x0, x1, y0, color, logic);
    if (y1 > y0) {
        hline_clipped(s, x0, x1, y1, color, logic);
    }
    for (int32_t y = y0 + 1; y < y1; y++) {
        os9_gfx_put_pixel(s, x0, y, color, logic);
        if (x1 > x0) {
            os9_gfx_put_pixel(s, x1, y, color, logic);
        }
    }
}

void os9_gfx_bar(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                 int32_t x1, int32_t y1, uint16_t color, uint8_t logic) {
    if (s == NULL || !s->allocated) return;
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
    for (int32_t y = y0; y <= y1; y++) {
        hline_clipped(s, x0, x1, y, color, logic);
    }
}

void os9_gfx_ellipse(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                     int32_t rx, int32_t ry, uint16_t color, uint8_t logic,
                     bool filled) {
    if (s == NULL || !s->allocated) return;
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    if (rx == 0 && ry == 0) {
        os9_gfx_put_pixel(s, cx, cy, color, logic);
        return;
    }
    if (rx == 0) {
        os9_gfx_line(s, cx, cy - ry, cx, cy + ry, color, logic);
        return;
    }
    if (ry == 0) {
        hline_clipped(s, cx - rx, cx + rx, cy, color, logic);
        return;
    }

    int64_t rx2 = (int64_t)rx * (int64_t)rx;
    int64_t ry2 = (int64_t)ry * (int64_t)ry;
    int64_t two_rx2 = 2 * rx2;
    int64_t two_ry2 = 2 * ry2;

    int32_t x = 0;
    int32_t y = ry;
    int64_t px = 0;
    int64_t py = two_rx2 * y;

    /* For filled ellipses under XOR/etc., avoid double-drawing any scanline. */
    int32_t last_fill_y = -1;

    /* Region 1 */
    int64_t p = ry2 - (rx2 * ry) + (rx2 / 4);
    while (px < py) {
        if (filled) {
            if (y != last_fill_y) {
                hline_clipped(s, cx - x, cx + x, cy + y, color, logic);
                if (y != 0) {
                    hline_clipped(s, cx - x, cx + x, cy - y, color, logic);
                }
                last_fill_y = y;
            }
        } else {
            os9_gfx_put_pixel(s, cx + x, cy + y, color, logic);
            if (x != 0) os9_gfx_put_pixel(s, cx - x, cy + y, color, logic);
            if (y != 0) {
                os9_gfx_put_pixel(s, cx + x, cy - y, color, logic);
                if (x != 0) os9_gfx_put_pixel(s, cx - x, cy - y, color, logic);
            }
        }
        x++;
        px += two_ry2;
        if (p < 0) {
            p += ry2 + px;
        } else {
            y--;
            py -= two_rx2;
            p += ry2 + px - py;
        }
    }

    /* Region 2 */
    int64_t x2p = (int64_t)(2 * x + 1);
    p = (ry2 * x2p * x2p) / 4 + rx2 * (int64_t)(y - 1) * (int64_t)(y - 1) - rx2 * ry2;
    while (y >= 0) {
        if (filled) {
            if (y != last_fill_y) {
                hline_clipped(s, cx - x, cx + x, cy + y, color, logic);
                if (y != 0) {
                    hline_clipped(s, cx - x, cx + x, cy - y, color, logic);
                }
                last_fill_y = y;
            }
        } else {
            os9_gfx_put_pixel(s, cx + x, cy + y, color, logic);
            if (x != 0) os9_gfx_put_pixel(s, cx - x, cy + y, color, logic);
            if (y != 0) {
                os9_gfx_put_pixel(s, cx + x, cy - y, color, logic);
                if (x != 0) os9_gfx_put_pixel(s, cx - x, cy - y, color, logic);
            }
        }
        y--;
        py -= two_rx2;
        if (p > 0) {
            p += rx2 - py;
        } else {
            x++;
            px += two_ry2;
            p += rx2 - py + px;
        }
    }
}

/* grfdrv.asm L1AB7/L1ADF arc clip-line half-plane test.
 * Given clip line from (xo1, yo1) to (xo2, yo2) (offsets from center):
 * plot point (dx, dy) iff (dy - yo2)*(xo1 - xo2) - (dx - xo2)*(yo1 - yo2) <= 0. */
static inline bool arc_point_visible(int32_t dx, int32_t dy,
                                     int32_t xo1, int32_t yo1,
                                     int32_t xo2, int32_t yo2) {
    int64_t cross = (int64_t)(dy - yo2) * (int64_t)(xo1 - xo2) -
                    (int64_t)(dx - xo2) * (int64_t)(yo1 - yo2);
    return cross <= 0;
}

static inline void arc_plot(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                            int32_t dx, int32_t dy,
                            int32_t xo1, int32_t yo1, int32_t xo2, int32_t yo2,
                            uint16_t color, uint8_t logic) {
    if (arc_point_visible(dx, dy, xo1, yo1, xo2, yo2)) {
        os9_gfx_put_pixel(s, cx + dx, cy + dy, color, logic);
    }
}

void os9_gfx_arc(os9_gfx_surface_t *s, int32_t cx, int32_t cy,
                 int32_t rx, int32_t ry,
                 int32_t xo1, int32_t yo1, int32_t xo2, int32_t yo2,
                 uint16_t color, uint8_t logic) {
    if (s == NULL || !s->allocated) return;
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    if (rx == 0 && ry == 0) {
        arc_plot(s, cx, cy, 0, 0, xo1, yo1, xo2, yo2, color, logic);
        return;
    }

    int64_t rx2 = (int64_t)rx * (int64_t)rx;
    int64_t ry2 = (int64_t)ry * (int64_t)ry;
    int64_t two_rx2 = 2 * rx2;
    int64_t two_ry2 = 2 * ry2;

    int32_t x = 0;
    int32_t y = ry;
    int64_t px = 0;
    int64_t py = two_rx2 * y;

    int64_t p = ry2 - (rx2 * ry) + (rx2 / 4);
    while (px < py) {
        arc_plot(s, cx, cy,  x,  y, xo1, yo1, xo2, yo2, color, logic);
        if (x != 0) arc_plot(s, cx, cy, -x,  y, xo1, yo1, xo2, yo2, color, logic);
        if (y != 0) {
            arc_plot(s, cx, cy,  x, -y, xo1, yo1, xo2, yo2, color, logic);
            if (x != 0) arc_plot(s, cx, cy, -x, -y, xo1, yo1, xo2, yo2, color, logic);
        }
        x++;
        px += two_ry2;
        if (p < 0) {
            p += ry2 + px;
        } else {
            y--;
            py -= two_rx2;
            p += ry2 + px - py;
        }
    }

    int64_t x2p = (int64_t)(2 * x + 1);
    p = (ry2 * x2p * x2p) / 4 + rx2 * (int64_t)(y - 1) * (int64_t)(y - 1) - rx2 * ry2;
    while (y >= 0) {
        arc_plot(s, cx, cy,  x,  y, xo1, yo1, xo2, yo2, color, logic);
        if (x != 0) arc_plot(s, cx, cy, -x,  y, xo1, yo1, xo2, yo2, color, logic);
        if (y != 0) {
            arc_plot(s, cx, cy,  x, -y, xo1, yo1, xo2, yo2, color, logic);
            if (x != 0) arc_plot(s, cx, cy, -x, -y, xo1, yo1, xo2, yo2, color, logic);
        }
        y--;
        py -= two_rx2;
        if (p > 0) {
            p += rx2 - py;
        } else {
            x++;
            px += two_ry2;
            p += rx2 - py + px;
        }
    }
}

/* Iterative scanline flood fill with fixed-size stack (zero recursion/malloc). */
typedef struct {
    int16_t x;
    int16_t y;
} ffill_seed_t;

void os9_gfx_ffill(os9_gfx_surface_t *s, int32_t sx, int32_t sy, uint16_t color) {
    if (s == NULL || !s->allocated || s->pixels == NULL) return;
    if (sx < (int32_t)s->clip_x0 || sx >= (int32_t)s->clip_x1 ||
        sy < (int32_t)s->clip_y0 || sy >= (int32_t)s->clip_y1) {
        return;
    }

    uint16_t mask   = color_mask_for_bpp(s->bpp);
    uint16_t fill_c = color & mask;
    uint16_t seed_c = get_pixel_unchecked(s, (uint16_t)sx, (uint16_t)sy);
    if (seed_c == fill_c) {
        return;
    }

    ffill_seed_t stack[OS9_FFILL_STACK];
    unsigned top = 0u;
    stack[top].x = (int16_t)sx;
    stack[top].y = (int16_t)sy;
    top++;

    int32_t cx0 = (int32_t)s->clip_x0;
    int32_t cx1 = (int32_t)s->clip_x1;
    int32_t cy0 = (int32_t)s->clip_y0;
    int32_t cy1 = (int32_t)s->clip_y1;

    while (top > 0u) {
        top--;
        int32_t x = stack[top].x;
        int32_t y = stack[top].y;

        if (get_pixel_unchecked(s, (uint16_t)x, (uint16_t)y) != seed_c) {
            continue;
        }

        int32_t lx = x;
        while (lx > cx0 && get_pixel_unchecked(s, (uint16_t)(lx - 1), (uint16_t)y) == seed_c) {
            lx--;
        }
        int32_t rx = x;
        while (rx + 1 < cx1 && get_pixel_unchecked(s, (uint16_t)(rx + 1), (uint16_t)y) == seed_c) {
            rx++;
        }

        hline_clipped(s, lx, rx, y, fill_c, OS9_LSET_NONE);

        for (int32_t dir = -1; dir <= 1; dir += 2) {
            int32_t ny = y + dir;
            if (ny < cy0 || ny >= cy1) continue;
            bool in_span = false;
            for (int32_t px = lx; px <= rx; px++) {
                bool match = (get_pixel_unchecked(s, (uint16_t)px, (uint16_t)ny) == seed_c);
                if (match && !in_span) {
                    if (top < OS9_FFILL_STACK) {
                        stack[top].x = (int16_t)px;
                        stack[top].y = (int16_t)ny;
                        top++;
                    }
                    in_span = true;
                } else if (!match) {
                    in_span = false;
                }
            }
        }
    }
}

void os9_gfx_scroll_clip_up(os9_gfx_surface_t *s, uint16_t dy, uint16_t bg) {
    if (s == NULL || !s->allocated || dy == 0u) return;
    if (s->clip_y0 + dy >= s->clip_y1) {
        os9_gfx_surface_clear(s, bg, true);
        return;
    }
    for (uint16_t y = s->clip_y0; y < (uint16_t)(s->clip_y1 - dy); y++) {
        uint16_t src_y = (uint16_t)(y + dy);
        for (uint16_t x = s->clip_x0; x < s->clip_x1; x++) {
            uint16_t v = get_pixel_unchecked(s, x, src_y);
            set_pixel_unchecked(s, x, y, v);
        }
    }
    for (uint16_t y = (uint16_t)(s->clip_y1 - dy); y < s->clip_y1; y++) {
        hline_clipped(s, (int32_t)s->clip_x0, (int32_t)s->clip_x1 - 1,
                      (int32_t)y, bg, OS9_LSET_NONE);
    }
    mark_surface_yrange(s, (int32_t)s->clip_y0, (int32_t)s->clip_y1 - 1);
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
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, fg, OS9_LSET_NONE);
            } else if (opaque) {
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, bg, OS9_LSET_NONE);
            }
            mask >>= 1;
        }
    }
}

void os9_gfx_draw_glyph(os9_gfx_surface_t *s, int32_t px, int32_t py,
                        const uint8_t *rows, uint8_t width, uint8_t height,
                        uint16_t fg, uint16_t bg,
                        bool opaque, bool bold, bool underline) {
    if (s == NULL || !s->allocated || rows == NULL || width > 8u) return;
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
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, fg, OS9_LSET_NONE);
            } else if (opaque) {
                os9_gfx_put_pixel(s, px + (int32_t)rx, py + (int32_t)ry, bg, OS9_LSET_NONE);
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
        os9_mem_free(mem, (uint16_t)(first + i));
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
    if (group == 0u || group == 0xFFu || buf_id == 0u) return OS9_E_BADBUF;
    if (byte_len == 0u || byte_len > 262144u) return OS9_E_ILLARG;

    os9_gp_buf_t *existing = os9_gp_find(mgr, group, buf_id);
    if (existing != NULL) {
        /* Reallocate if existing buffer is smaller than requested. */
        if (existing->data_bytes >= byte_len) {
            if (out_buf != NULL) *out_buf = existing;
            return OS9_E_OK;
        }
        gp_free_entry(mgr, existing, mem);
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

void os9_gp_kill(os9_gp_mgr_t *mgr, os9_mem_t *mem, uint8_t group, uint8_t buf_id) {
    if (mgr == NULL) return;
    for (unsigned i = 0; i < mgr->top; i++) {
        if (!mgr->bufs[i].in_use) continue;
        if (group == 0u || (mgr->bufs[i].group == group &&
                            (buf_id == 0u || mgr->bufs[i].buf_id == buf_id))) {
            gp_free_entry(mgr, &mgr->bufs[i], mem);
        }
    }
}

void os9_gp_kill_all(os9_gp_mgr_t *mgr, os9_mem_t *mem) {
    os9_gp_kill(mgr, mem, 0u, 0u);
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

uint8_t os9_gp_getblk(os9_gp_mgr_t *mgr, os9_mem_t *mem,
                      const os9_gfx_surface_t *s,
                      uint8_t group, uint8_t buf_id,
                      int32_t x, int32_t y, uint16_t w, uint16_t h) {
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
    memset(b->data, 0, need);

    for (uint16_t ry = 0; ry < h; ry++) {
        for (uint16_t rx = 0; rx < w; rx++) {
            uint16_t v = os9_gfx_get_pixel(s, x + (int32_t)rx, y + (int32_t)ry);
            gp_write_pixel(b, rx, ry, v);
        }
    }
    return OS9_E_OK;
}

uint8_t os9_gp_putblk(os9_gp_mgr_t *mgr, os9_gfx_surface_t *s,
                      uint8_t group, uint8_t buf_id,
                      int32_t x, int32_t y, uint8_t logic) {
    if (s == NULL || !s->allocated) return OS9_E_WUNDEF;
    os9_gp_buf_t *b = os9_gp_find(mgr, group, buf_id);
    if (b == NULL || b->data == NULL || b->width == 0u || b->height == 0u ||
        b->bpp == 0u || b->stride == 0u) {
        return OS9_E_BADBUF;
    }
    uint32_t need = (uint32_t)b->stride * (uint32_t)b->height;
    uint32_t row_bits = (uint32_t)b->width * (uint32_t)b->bpp;
    if (need > b->data_bytes || row_bits > (uint32_t)b->stride * 8u) {
        return OS9_E_BADBUF;
    }

    for (uint16_t ry = 0; ry < b->height; ry++) {
        for (uint16_t rx = 0; rx < b->width; rx++) {
            uint16_t v = gp_read_pixel(b, rx, ry);
            os9_gfx_put_pixel(s, x + (int32_t)rx, y + (int32_t)ry, v, logic);
        }
    }
    return OS9_E_OK;
}

void os9_gfx_bar_pat(os9_gfx_surface_t *s, int32_t x0, int32_t y0,
                     int32_t x1, int32_t y1, const os9_gp_buf_t *pat,
                     uint16_t fallback_color, uint8_t logic) {
    if (pat == NULL || !pat->in_use || pat->data == NULL ||
        pat->width == 0u || pat->height == 0u || pat->bpp == 0u || pat->stride == 0u ||
        (uint32_t)pat->stride * (uint32_t)pat->height > pat->data_bytes ||
        (uint32_t)pat->width * (uint32_t)pat->bpp > (uint32_t)pat->stride * 8u) {
        os9_gfx_bar(s, x0, y0, x1, y1, fallback_color, logic);
        return;
    }
    if (s == NULL || !s->allocated) return;
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
    if (x1 < (int32_t)s->clip_x0 || x0 >= (int32_t)s->clip_x1 ||
        y1 < (int32_t)s->clip_y0 || y0 >= (int32_t)s->clip_y1) {
        return;
    }
    if (x0 < (int32_t)s->clip_x0) x0 = (int32_t)s->clip_x0;
    if (x1 >= (int32_t)s->clip_x1) x1 = (int32_t)s->clip_x1 - 1;
    if (y0 < (int32_t)s->clip_y0) y0 = (int32_t)s->clip_y0;
    if (y1 >= (int32_t)s->clip_y1) y1 = (int32_t)s->clip_y1 - 1;

    uint16_t pw = pat->width;
    uint16_t ph = pat->height;
    for (int32_t y = y0; y <= y1; y++) {
        uint16_t py = (uint16_t)((uint32_t)y % ph);
        for (int32_t x = x0; x <= x1; x++) {
            uint16_t px = (uint16_t)((uint32_t)x % pw);
            uint16_t pv = gp_read_pixel(pat, px, py);
            /* GrfDrv PSet semantics (grfdrv.asm L1F60-L1FA9): pattern masks fg;
             * with normal logic (LSet 0), zero pattern pixels leave dst unchanged. */
            if (logic == OS9_LSET_NONE) {
                if (pv != 0u) {
                    os9_gfx_put_pixel(s, x, y, (uint16_t)(fallback_color & pv), OS9_LSET_NONE);
                }
            } else {
                os9_gfx_put_pixel(s, x, y, (uint16_t)(fallback_color & pv), logic);
            }
        }
    }
}
