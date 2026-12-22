/* os9_vdg_gfx.c — CoVDG's CoCo 2 graphics (covdg.asm, NitrOS-9 3.3.0). */

#include "os9_vdg_gfx.h"

#include <string.h>

#define Y_MAX 191u

/* A byte with each pixel in one colour (Mode1Clr). */
static const uint8_t k_ink[4] = { 0x00u, 0x55u, 0xAAu, 0xFFu };

/* Where a pixel is, and its bits of the byte (XY2Addr). The cursor may be past the right
 * of a 128 wide screen, from when it was 256 wide. That is on the next line, and for the
 * last in the 2 KB of the block after the screen. */
static uint16_t addr(const os9_vdgfx_t *g, uint8_t x, uint8_t y, uint8_t *mask) {
    *mask = g->two ? (uint8_t)(0x80u >> (x & 7u)) : (uint8_t)(0xC0u >> ((x & 3u) * 2u));
    return (uint16_t)((Y_MAX - y) * OS9_VDGFX_STRIDE + (g->two ? x >> 3 : x >> 2));
}

static void touch(os9_vdgfx_t *g, uint32_t bands) {
    (void)__atomic_fetch_or(&g->dirty, bands, __ATOMIC_RELEASE);
}

static void put(os9_vdgfx_t *g, uint16_t at, uint8_t mask) {
    g->pix[at] = (uint8_t)((g->pix[at] & ~mask) | (mask & g->pen));
    touch(g, 1u << (at / (OS9_VDGFX_STRIDE * 16u)));
}

static void put_xy(os9_vdgfx_t *g, uint8_t x, uint8_t y) {
    uint8_t        mask;
    const uint16_t at = addr(g, x, y, &mask);
    put(g, at, mask);
}

static void set_ink(os9_vdgfx_t *g) {
    g->ink = k_ink[g->colour & 3u];
    if (g->two && g->ink != 0u) g->ink = 0xFFu;
    g->pen = g->ink;
}

uint8_t os9_vdgfx_mode(os9_vdgfx_t *g, uint8_t mode, uint8_t colour) {
    g->colour = colour;
    if (mode > 1u) {
        g->ink = g->pen = k_ink[colour & 3u];
        return OS9_E_BMODE;
    }
    g->two = mode == 0u;
    set_ink(g);
    return OS9_E_OK;
}

os9_vdgfx_view_t os9_vdgfx_view(const os9_vdgfx_t *g) {
    return (os9_vdgfx_view_t){ .pix = g->pix,
                               .two = g->two || (g->colour & 8u) != 0u,
                               .css = (g->colour & 4u) != 0u };
}

/* ---- Lines and circles ------------------------------------------------- */

/* DrawLine, which steps across or up, never both. */
static void line_to(os9_vdgfx_t *g, uint8_t x, uint8_t y) {
    const unsigned bits  = g->two ? 1u : 2u;
    const uint8_t  first = g->two ? 0x80u : 0xC0u, last = g->two ? 0x01u : 0x03u;
    const bool     left  = g->x >= x;
    const int      dy    = (g->y > y) ? g->y - y : y - g->y;
    const int      dx    = left ? g->x - x : x - g->x;
    const int      down  = (y >= g->y) ? -(int)OS9_VDGFX_STRIDE : (int)OS9_VDGFX_STRIDE;
    uint8_t        mask, to_mask;
    const uint16_t to = addr(g, x, y, &to_mask);
    uint16_t       at = addr(g, g->x, g->y, &mask);

    /* The error starts at half of the longer side. A step across to the next pixel has a
     * half of 0, and CoVDG then starts with what was on its stack: 0 is what is meant. */
    int err = (dy >= dx) ? -((dy + 1) / 2) : dx / 2;
    for (;;) {
        put(g, at, mask);
        if (at == to && mask == to_mask) break;
        if (err < 0) {
            err += dx;
            at = (uint16_t)(at + down);
            continue;
        }
        err -= dy;
        mask = left ? (uint8_t)(mask << bits) : (uint8_t)(mask >> bits);
        if (mask == 0u) {
            mask = left ? last : first;
            at   = left ? (uint16_t)(at - 1u) : (uint16_t)(at + 1u);
        }
    }
    g->x = x;
    g->y = y;
}

/* A circle is as wide as it is high in either mode, so its X here is always of 256. */
static void circle_dot(os9_vdgfx_t *g, int dx, int dy) {
    const int x = g->x * (g->two ? 1 : 2) + dx, y = g->y + dy;
    if (x < 0 || x > 255 || y < 0 || y > (int)Y_MAX) return;
    put_xy(g, (uint8_t)(g->two ? x : x >> 1), (uint8_t)y);
}

static void circle_dots(os9_vdgfx_t *g, int a, int b) {
    for (unsigned i = 0; i < 4u; i++) {
        const int p = (i & 1u) ? -a : a, q = (i & 2u) ? -b : b;
        circle_dot(g, p, q);
        circle_dot(g, q, p);
    }
}

static void circle(os9_vdgfx_t *g, uint8_t r) {
    int x = 0, y = r, d = 3 - 2 * r;
    while (x < y) {
        circle_dots(g, x, y);
        if (d < 0) {
            d += 4 * x + 6;
        } else {
            y--;
            d += 4 * (x - y) + 10;
        }
        x++;
    }
    if (x == y) circle_dots(g, x, y);
}

/* ---- Flood fill (Do1D) ------------------------------------------------- */

#define FILL_STACK 128u         /* FFStSz: 512 bytes, 4 to an entry */

typedef struct {
    int8_t  dir;                /* 1 is up, on the screen as in Y */
    uint8_t x0, y, x1;
} fill_span_t;

typedef struct {
    os9_vdgfx_t *g;
    uint8_t      seed;          /* the byte filled with the colour filled over */
    unsigned     n;
    bool         full;
    fill_span_t  stack[FILL_STACK];
} fill_t;

static void fill_push(fill_t *f, int8_t dir, unsigned x0, uint8_t y, uint8_t x1) {
    if (f->n == FILL_STACK) {
        f->full = true;         /* and it goes on with what is there */
        return;
    }
    f->stack[f->n++] = (fill_span_t){ dir, (uint8_t)x0, y, x1 };
}

/* The pixel there is the colour being filled over; one off the right is not. */
static bool fill_seed(const fill_t *f, unsigned x, uint8_t y) {
    if (x > (f->g->two ? 255u : 127u)) return false;
    uint8_t        mask;
    const uint16_t at = addr(f->g, (uint8_t)x, y, &mask);
    return ((f->g->pix[at] ^ f->seed) & mask) == 0u;
}

/* Fill from here to the last on the right that can be, a byte at a time where all of it
 * is the seed's colour. */
static uint8_t fill_right(const fill_t *f, unsigned x, uint8_t y) {
    const unsigned per = f->g->two ? 8u : 4u;
    do {
        uint8_t        mask;
        const uint16_t at = addr(f->g, (uint8_t)x, y, &mask);
        if (x % per == 0u && f->g->pix[at] == f->seed) {
            put(f->g, at, 0xFFu);
            x += per;
        } else {
            put(f->g, at, mask);
            x++;
        }
    } while (fill_seed(f, x, y));
    return (uint8_t)(x - 1u);
}

/* The rows next to a span, one way: what can be filled there is a span of its own, and
 * so is what goes past either end of it, to look back from. */
static void fill_next(fill_t *f, const fill_span_t *s) {
    const uint8_t y = (uint8_t)(s->y + s->dir);
    unsigned      x = s->x0;
    if (fill_seed(f, x, y)) {
        while (x > 0u && fill_seed(f, x - 1u, y)) x--;
    } else {
        do {
            if (++x > s->x1) return;
        } while (!fill_seed(f, x, y));
    }
    if (x < s->x0) fill_push(f, (int8_t)-s->dir, x, y, s->x0);
    uint8_t end;
    for (;;) {
        end = fill_right(f, x, y);
        fill_push(f, s->dir, x, y, end);
        x = end + 1u;                               /* not that colour, or off the screen */
        do {
            if (x >= s->x1) goto past;
            x++;
        } while (!fill_seed(f, x, y));
    }
past:
    if (s->x1 < 254u && end >= s->x1 + 2u) fill_push(f, (int8_t)-s->dir, s->x1 + 2u, y, end);
}

static uint8_t flood(os9_vdgfx_t *g) {
    static fill_t f;                                /* only Core 0 draws */
    uint8_t       mask;
    if (!g->two && g->x > 127u) return OS9_E_OK;    /* off the right of the screen */
    /* $0F with a bad mode leaves stripes for a colour (not all of a byte the same), and what
     * was filled in them would be to fill again, for ever. */
    if (g->two && g->pen != 0u && g->pen != 0xFFu) return OS9_E_OK;
    const uint16_t at = addr(g, g->x, g->y, &mask);
    f.g    = g;
    f.n    = 0u;
    f.full = false;
    f.seed = (g->pix[at] & mask) ? 0xFFu : 0u;      /* the colour of the pixel there */
    for (unsigned c = 0; c < 4u && !g->two; c++) {
        if (((k_ink[c] ^ g->pix[at]) & mask) == 0u) f.seed = k_ink[c];
    }
    if (f.seed == g->pen) return OS9_E_OK;

    unsigned x = g->x;
    while (x > 0u && fill_seed(&f, x - 1u, g->y)) x--;
    const uint8_t end = fill_right(&f, x, g->y);
    fill_push(&f, -1, x, g->y, end);
    fill_push(&f, 1, x, g->y, end);
    while (f.n > 0u) {
        const fill_span_t s = f.stack[--f.n];
        if ((s.dir < 0) ? s.y > 0u : s.y < Y_MAX) fill_next(&f, &s);
    }
    return f.full ? OS9_E_WRITE : OS9_E_OK;
}

/* ---- The codes --------------------------------------------------------- */

static void clear(os9_vdgfx_t *g, uint8_t with) {
    memset(g->pix, with, OS9_VDGFX_BYTES);
    touch(g, 0xFFFu);
    g->x = g->y = 0u;
}

uint8_t os9_vdgfx_need(uint8_t code) {
    switch (code) {
    case 0x12u: case 0x13u: case 0x14u: case 0x1Du: return 0u;
    case 0x10u: case 0x11u: case 0x1Au: case 0x1Cu: return 1u;
    default:                                        return 2u;
    }
}

/* The codes that erase take the colour away as they come, and the shape gives it back. */
void os9_vdgfx_begin(os9_vdgfx_t *g, uint8_t code) {
    if (code == 0x17u || code == 0x19u || code == 0x1Cu) g->pen = 0u;
}

uint8_t os9_vdgfx_draw(os9_vdgfx_t *g, uint8_t code, uint8_t a, uint8_t b) {
    const uint8_t x = g->two ? a : (uint8_t)(a >> 1), y = b > Y_MAX ? Y_MAX : b;
    switch (code) {
    case 0x10u:
        clear(g, g->two ? ((a & 1u) ? 0xFFu : 0u) : k_ink[a & 3u]);
        return OS9_E_OK;
    case 0x13u:
        clear(g, 0u);
        return OS9_E_OK;
    case 0x14u:
        g->x = g->y = 0u;
        return OS9_E_OK;
    case 0x15u:
        g->x = x;
        g->y = y;
        return OS9_E_OK;
    case 0x16u:
    case 0x17u:
        line_to(g, x, y);
        break;
    case 0x18u:
    case 0x19u:
        g->x = x;
        g->y = y;
        put_xy(g, x, y);
        break;
    case 0x1Au:
    case 0x1Cu:
        circle(g, a);
        break;
    case 0x1Du:
        return flood(g);
    default:
        return OS9_E_OK;
    }
    g->pen = g->ink;
    return OS9_E_OK;
}

uint8_t os9_vdgfx_at_cursor(const os9_vdgfx_t *g) {
    uint8_t        mask;
    const uint16_t at = addr(g, g->x, g->y, &mask);
    uint8_t        c  = g->pix[at] & mask;
    for (uint8_t m = mask; (m & 1u) == 0u; m >>= 1) c >>= 1;
    return (uint8_t)((g->colour & 0xFCu) | c);
}

/* ---- Its picture, in the GIME's palette slots (XRoar's tcc1014.c) ------- */

void os9_vdgfx_line(const os9_vdgfx_view_t *v, uint16_t line, const uint16_t pal[16],
                    uint16_t out[OS9_VDGFX_W]) {
    const uint8_t  *row = v->pix + (size_t)line * OS9_VDGFX_STRIDE;
    const uint16_t *in  = v->two ? &pal[v->css ? 10u : 8u] : &pal[v->css ? 4u : 0u];
    for (unsigned i = 0; i < OS9_VDGFX_STRIDE; i++) {
        const unsigned b = row[i];
        if (v->two) {
            for (unsigned m = 0x80u; m != 0u; m >>= 1) *out++ = in[(b & m) ? 1u : 0u];
        } else {
            for (int sh = 6; sh >= 0; sh -= 2) {
                const uint16_t c = in[(b >> sh) & 3u];
                *out++ = c;
                *out++ = c;
            }
        }
    }
}

uint16_t os9_vdgfx_border(const os9_vdgfx_view_t *v, const uint16_t pal[16]) {
    return pal[v->css ? 11u : 9u];
}

/* ---- Artifact colours (design.md §6.1, §8 #36) -------------------------- */

#define RGB565(r, g, b) \
    ((uint16_t)((((r) & 0xF8u) << 8) | (((g) & 0xFCu) << 3) | ((b) >> 3)))

const char *os9_artifacts_key(os9_artifacts_t how) {
    static const char *const k[] = { "off", "simple", "full" };
    return k[how < OS9_ARTIFACTS_COUNT ? how : OS9_ARTIFACTS_OFF];
}

const char *os9_artifact_phase_key(os9_artifact_phase_t phase) {
    static const char *const k[] = { "blue", "red", "random" };
    return k[phase < OS9_PHASE_COUNT ? phase : OS9_PHASE_BLUE];
}

/* XRoar 1.13's 2-bit table (vo_render.c), by phase and by a pair of pixels, left then right. */
static const uint16_t k_art2[2][4] = {
    { 0x0000u, RGB565(0x00, 0x80, 0xFF), RGB565(0xFF, 0x80, 0x00), 0xFFFFu },
    { 0x0000u, RGB565(0xFF, 0x80, 0x00), RGB565(0x00, 0x80, 0xFF), 0xFFFFu },
};

/* And its 5-bit one, by phase and by the five pixels centred on one, the leftmost in bit 4,
 * a bit set where the pixel is white. The first is the blue phase's on even pixels. */
static const uint16_t k_art5[2][32] = {
    {
        RGB565(0x00, 0x00, 0x00), RGB565(0x00, 0x00, 0x00),
        RGB565(0x00, 0x32, 0x78), RGB565(0x00, 0x28, 0x00),
        RGB565(0xFF, 0x8C, 0x64), RGB565(0xFF, 0x8C, 0x64),
        RGB565(0xFF, 0xD2, 0xFF), RGB565(0xFF, 0xF0, 0xC8),
        RGB565(0x00, 0x32, 0x78), RGB565(0x00, 0x00, 0x3C),
        RGB565(0x00, 0x80, 0xFF), RGB565(0x00, 0x80, 0xFF),
        RGB565(0xD2, 0xFF, 0xD2), RGB565(0xFF, 0xFF, 0xFF),
        RGB565(0x64, 0xF0, 0xFF), RGB565(0xFF, 0xFF, 0xFF),
        RGB565(0x3C, 0x00, 0x00), RGB565(0x3C, 0x00, 0x00),
        RGB565(0x00, 0x00, 0x00), RGB565(0x00, 0x28, 0x00),
        RGB565(0xFF, 0x80, 0x00), RGB565(0xFF, 0x80, 0x00),
        RGB565(0xFF, 0xFF, 0xFF), RGB565(0xFF, 0xF0, 0xC8),
        RGB565(0x28, 0x00, 0x28), RGB565(0x28, 0x00, 0x28),
        RGB565(0x00, 0x80, 0xFF), RGB565(0x00, 0x80, 0xFF),
        RGB565(0xFF, 0xF0, 0xC8), RGB565(0xFF, 0xF0, 0xC8),
        RGB565(0xFF, 0xFF, 0xFF), RGB565(0xFF, 0xFF, 0xFF),
    },
    {
        RGB565(0x00, 0x00, 0x00), RGB565(0x00, 0x00, 0x00),
        RGB565(0xB4, 0x3C, 0x1E), RGB565(0x28, 0x00, 0x28),
        RGB565(0x46, 0xC8, 0xFF), RGB565(0x46, 0xC8, 0xFF),
        RGB565(0xD2, 0xFF, 0xD2), RGB565(0x64, 0xF0, 0xFF),
        RGB565(0xB4, 0x3C, 0x1E), RGB565(0x3C, 0x00, 0x00),
        RGB565(0xFF, 0x80, 0x00), RGB565(0xFF, 0x80, 0x00),
        RGB565(0xFF, 0xD2, 0xFF), RGB565(0xFF, 0xFF, 0xFF),
        RGB565(0xFF, 0xF0, 0xC8), RGB565(0xFF, 0xFF, 0xFF),
        RGB565(0x00, 0x00, 0x3C), RGB565(0x00, 0x00, 0x3C),
        RGB565(0x00, 0x00, 0x00), RGB565(0x28, 0x00, 0x28),
        RGB565(0x00, 0x80, 0xFF), RGB565(0x00, 0x80, 0xFF),
        RGB565(0xFF, 0xFF, 0xFF), RGB565(0x64, 0xF0, 0xFF),
        RGB565(0x00, 0x28, 0x00), RGB565(0x00, 0x28, 0x00),
        RGB565(0xFF, 0x80, 0x00), RGB565(0xFF, 0x80, 0x00),
        RGB565(0x64, 0xF0, 0xFF), RGB565(0x64, 0xF0, 0xFF),
        RGB565(0xFF, 0xFF, 0xFF), RGB565(0xFF, 0xFF, 0xFF),
    },
};

/* Bit 1: black or white, and so in it at all. Bit 0: white. */
static unsigned black_white(uint16_t c) {
    return c == 0xFFFFu ? 3u : c == 0u ? 2u : 0u;
}

static void art_simple(bool red, uint16_t px[OS9_VDGFX_W]) {
    for (unsigned x = 0; x < OS9_VDGFX_W; x += 2u) {
        const unsigned a = black_white(px[x]), b = black_white(px[x + 1u]);
        if ((a & b & 2u) != 0u) px[x] = px[x + 1u] = k_art2[red][(a & 1u) << 1 | (b & 1u)];
    }
}

/* What is ahead is read before it is drawn over, so there is no copy of the line: Core 1's
 * stack is small. */
static void art_full(bool red, uint16_t edge, uint16_t px[OS9_VDGFX_W]) {
    const unsigned beside = black_white(edge);
    unsigned       bw = 0u, white = 0u;             /* a bit to each pixel, the last in bit 0 */
    for (unsigned x = 0; x < OS9_VDGFX_W + 4u; x++) { /* from two before the line to two past */
        const unsigned k = (x < 2u || x >= OS9_VDGFX_W + 2u) ? beside : black_white(px[x - 2u]);
        bw    = bw << 1 | k >> 1;
        white = white << 1 | (k & 1u);
        if (x < 4u) continue;
        const unsigned at = x - 4u;                 /* the middle of the last five */
        if ((bw & 0x0Eu) == 0x0Eu) px[at] = k_art5[(at & 1u) ^ (red ? 1u : 0u)][white & 31u];
    }
}

void os9_vdgfx_artifacts(os9_artifacts_t how, bool red, uint16_t edge, uint16_t px[OS9_VDGFX_W]) {
    if (how == OS9_ARTIFACTS_SIMPLE) art_simple(red, px);
    if (how == OS9_ARTIFACTS_FULL) art_full(red, edge, px);
}
