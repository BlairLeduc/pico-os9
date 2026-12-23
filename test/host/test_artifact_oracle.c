/* test_artifact_oracle.c — the artifact colours of a VDG graphics screen (design.md §6.1,
 * §8 #36) against XRoar's own composite renderers, its 2-bit and its 5-bit, linked into this
 * test alone (xroar_render.c). Every line is drawn by os9_vdgfx_line() from bytes and palette
 * slots at random. The colours are this project's own, so XRoar says which pixels have one,
 * and which of a steady blue and orange it is; ours() says what the colour must be.
 */
#include "test_util.h"

#include <string.h>

#include "os9_vdg_gfx.h"
#include "xroar_render.h"

#define XR_COLOURS 12u          /* the VDG's: 4 is its white, and 8 its black */
#define XR_WHITE   4u
#define XR_BLACK   8u

static uint32_t rng(void) {
    static uint32_t s = 0x6847u;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static uint16_t colour_of(unsigned index) {
    if (index == XR_WHITE) return 0xFFFFu;
    if (index == XR_BLACK) return 0x0000u;
    return (uint16_t)(0x1081u + index); /* in neither of the tables */
}

static uint16_t rgb565(const xr_pixel_t *p) {
    return (uint16_t)((p->r & 0xF8u) << 8 | (p->g & 0xFCu) << 3 | p->b >> 3);
}

/* The colour of pixel x by our own rule, worked out here in floating point from a white
 * pixel's place on the line: odd ones are blue in the blue phase, even ones orange. */
static uint16_t ours(const uint8_t half[], uint8_t border, unsigned x, bool full, bool red) {
    static const double orange[3] = { 255.0, 96.0, 0.0 }, weight[5] = { 1.0, 4.0, 6.0, 4.0, 1.0 };
    double rgb[3] = { 0.0, 0.0, 0.0 };
    for (int k = full ? -2 : -(int)(x & 1u); k <= (full ? 2 : 1 - (int)(x & 1u)); k++) {
        const int     at = (int)x + k;
        const uint8_t c  = at < 0 || at >= (int)OS9_VDGFX_W ? border : half[2 * at];
        if (c != XR_WHITE) continue;
        const bool   blue  = ((at & 1) != 0) != red;
        const double share = full ? weight[k + 2] / 8.0 : 1.0;
        for (unsigned i = 0; i < 3u; i++) {
            rgb[i] += share * (blue ? 255.0 - orange[i] : orange[i]);
        }
    }
    unsigned v[3];
    for (unsigned i = 0; i < 3u; i++) v[i] = rgb[i] >= 255.0 ? 255u : (unsigned)(rgb[i] + 0.5);
    return (uint16_t)((v[0] & 0xF8u) << 8 | (v[1] & 0xFCu) << 3 | v[2] >> 3);
}

static unsigned coloured; /* pixels that were changed */
static unsigned steady;   /* and those XRoar has its plain blue or orange for */

static int compare(const os9_vdgfx_view_t *v, const uint8_t slots[16], bool full, bool red) {
    uint16_t   pal[16], plain[OS9_VDGFX_W], got[OS9_VDGFX_W];
    uint8_t    half[2u * OS9_VDGFX_W], border = 0u;
    xr_pixel_t want[OS9_VDGFX_W];

    for (unsigned i = 0; i < 16u; i++) pal[i] = colour_of(slots[i]);
    os9_vdgfx_line(v, 0u, pal, plain);
    const uint16_t edge = os9_vdgfx_border(v, pal);
    for (unsigned c = 0; c < XR_COLOURS; c++) {
        if (colour_of(c) == edge) border = (uint8_t)c;
        for (unsigned x = 0; x < OS9_VDGFX_W; x++) {
            if (colour_of(c) == plain[x]) half[2u * x] = half[2u * x + 1u] = (uint8_t)c;
        }
    }
    memcpy(got, plain, sizeof(got));
    os9_vdgfx_artifacts(full ? OS9_ARTIFACTS_FULL : OS9_ARTIFACTS_SIMPLE, red, edge, got);
    xr_render_line(full ? XR_CCR_5BIT : XR_CCR_SIMPLE, red, half, border, want);
    for (unsigned x = 0; x < OS9_VDGFX_W; x++) {
        CHECK(want[x].from_palette != 2u, "XRoar split pixel %u", x);
        const uint16_t w = want[x].from_palette ? colour_of(want[x].index)
                                                : ours(half, border, x, full, red);
        CHECK(got[x] == w, "%s, %s, two %d css %d, pixel %u: $%04X, and not $%04X",
              full ? "full" : "simple", red ? "red" : "blue", v->two, v->css, x, got[x], w);
        coloured += got[x] != plain[x];
        if (want[x].from_palette) continue;
        /* XRoar's blue and orange, where the pixels beside it make them steady. */
        const uint16_t xr = rgb565(&want[x]);
        const bool     alone = !full || (x >= 2u && x < OS9_VDGFX_W - 2u && plain[x - 1u] == plain[x + 1u] &&
                                         plain[x - 2u] == plain[x] && plain[x + 2u] == plain[x]);
        if (alone && (xr == 0x041Fu || xr == 0xFC00u)) {
            CHECK(got[x] == (xr == 0x041Fu ? 0x04FFu : 0xFB00u), "%s, %s, pixel %u is $%04X, and XRoar's $%04X",
                  full ? "full" : "simple", red ? "red" : "blue", x, got[x], xr);
            steady++;
        }
    }
    return 0;
}

int main(void) {
    /* CoVDG's palette (os9_vdg_pal) in XRoar's colours: green, yellow, blue, red, white, cyan,
     * magenta, orange; black and green; black and white. The last four are not a graphics
     * screen's. */
    static const uint8_t covdg[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 0, 8, 4, 8, 0, 8, 7 };
    static const uint8_t runs[4]   = { 0x00u, 0xFFu, 0x55u, 0xAAu };
    uint8_t row[OS9_VDGFX_STRIDE], slots[16];

    for (unsigned c = 0; c < XR_COLOURS; c++) {
        CHECK(xr_black_or_white((uint8_t)c) == (c == XR_WHITE ? 3 : c == XR_BLACK ? 2 : 0),
              "XRoar takes colour %u for %d", c, xr_black_or_white((uint8_t)c));
    }
    for (unsigned n = 0; n < 16000u; n++) {
        const os9_vdgfx_view_t v = { .pix = row, .two = (n & 1u) != 0u, .css = (n & 2u) != 0u };
        for (unsigned i = 0; i < sizeof(row); i++) {
            row[i] = (rng() & 1u) ? (uint8_t)(rng() >> 8) : runs[(rng() >> 8) & 3u];
        }
        memcpy(slots, covdg, sizeof(slots));
        if ((n & 16u) != 0u) { /* or a program's own, with black and white in any of them */
            for (unsigned i = 0; i < 16u; i++) {
                const unsigned r = rng() >> 8;
                slots[i] = (uint8_t)(r % 4u == 0u ? r / 4u % XR_COLOURS
                                                  : (r % 4u == 1u ? XR_BLACK : XR_WHITE));
            }
        }
        if (compare(&v, slots, (n & 4u) != 0u, (n & 8u) != 0u) != 0) return 1;
    }
    CHECK(coloured > 100000u, "only %u pixels had a colour", coloured);
    CHECK(steady > 100000u, "only %u pixels were steady", steady);
    printf("16000 lines, %u pixels coloured where XRoar does, %u of them its blue or orange\n",
           coloured, steady);
    TEST_DONE();
}
