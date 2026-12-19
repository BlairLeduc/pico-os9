/* test_console_fb.c — unit tests for portable RGB565 text console renderer
 * and OS-9 Level 2 VTIO / CoVDG control-code interpreter. */

#include <string.h>

#include "console_fb.h"
#include "test_util.h"

static unsigned g_bell_count = 0u;
static void on_test_bell(void *ctx) {
    (void)ctx;
    g_bell_count++;
}

static void put_os9_str(os9_console_fb_t *fb, const char *s) {
    while (*s) {
        os9_cfb_put_os9(fb, (uint8_t)*s++);
    }
}

/* Each font's own drawings of the international characters, which are the GIME's 0-31:
 * all there, inside the font's width, and different from each other and from every
 * character from $20 to $7F. */
static int test_international(void) {
    static const os9_font_t *const k_fonts[] = { &os9_font_4x10, &os9_font_5x10, &os9_font_6x10,
                                                 &os9_font_8x10 };
    for (unsigned f = 0; f < 4u; f++) {
        const os9_font_t *font = k_fonts[f];
        for (unsigned a = 0; a < 32u; a++) {
            const uint8_t *g = &font->glyphs[a * font->height];
            uint8_t        ink = 0u;
            for (unsigned y = 0; y < font->height; y++) ink |= g[y];
            CHECK(ink != 0u && (ink >> font->width) == 0u, "%ux10 $%02X", font->width, a);
            for (unsigned b = 0; b < 0x80u; b++) {
                if (b >= a && b < 0x20u) continue;
                CHECK(memcmp(g, &font->glyphs[b * font->height], font->height) != 0,
                      "%ux10 $%02X is as $%02X", font->width, a, b);
            }
        }
    }

    /* "E acute" of GrfDrv's $C3 on the panel, beside a plain "e". */
    os9_console_fb_t fb;
    static os9_cfb_screen_t screen;
    uint16_t line[OS9_PANEL_W];
    os9_cfb_init(&fb, &screen, &os9_font_8x10);
    os9_cfb_put_os9(&fb, 0xC3u);
    os9_cfb_put_os9(&fb, 'e');
    os9_cfb_put_os9(&fb, '`');
    fb.cursor_on = false;
    unsigned same = 0u, accent = 0u;
    for (uint8_t y = 0; y < 10u; y++) {
        os9_cfb_render_scanline(&fb, 0u, y, line);
        if (memcmp(&line[0], &line[8], 8u * sizeof(line[0])) == 0) same++;
        for (unsigned x = 0; x < 8u; x++) accent += y < 2u && line[x] != line[15];
    }
    CHECK(same == 8u && accent == 2u, "e acute: %u lines as e, %u pixels of accent", same, accent);
    CHECK(screen.ch[0][2] == '`', "a grave accent is kept, where the GIME has none");
    return 0;
}

/* The cells as a program may map them: kept up by everything that changes one, and
 * what is written there goes where the rows go. */
static int test_vram(void) {
    static os9_cfb_screen_t scr;
    static uint8_t          v[2u * 40u * 32u];
    os9_console_fb_t        fb;
    os9_cfb_init(&fb, &scr, &os9_font_8x10);
    os9_cfb_set_vram(&fb, v);
    CHECK(v[0] == ' ' && v[1] == 0x38u && v[sizeof(v) - 2u] == ' ', "a blank screen is not there");
    os9_cfb_puts(&fb, "ab\b");
    CHECK(v[0] == 'a' && v[2] == ' ', "what a backspace rubs out is still there");
    v[80] = 'r';
    os9_cfb_goto(&fb, 0u, 1u);
    os9_cfb_insert_line(&fb);
    CHECK(scr.ch[2][0] == 'r' && v[160] == 'r' && v[80] == ' ', "an inserted line lost a write");
    v[160] = 's';
    os9_cfb_delete_line(&fb);
    CHECK(scr.ch[1][0] == 's' && v[80] == 's' && v[160] == ' ', "a deleted line lost a write");
    os9_cfb_clear_all(&fb);
    CHECK(v[0] == ' ' && v[80] == ' ', "the clear screen is not there");
    return 0;
}

int main(void) {
    if (test_vram() != 0) return 1;
    if (test_international() != 0) return 1;
    os9_console_fb_t fb;
    static os9_cfb_screen_t screen;

    /* 5x10 font -> 64x32 grid on 320x320 panel. */
    os9_cfb_init(&fb, &screen, &os9_font_5x10);
    CHECK(fb.cols == 64u && fb.rows == 32u, "5x10 grid must be 64x32, got %ux%u", fb.cols, fb.rows);
    CHECK(screen.dirty_rows == 0xFFFFFFFFu, "clear must dirty all 32 rows");

    screen.dirty_rows = 0u;
    os9_cfb_puts(&fb, "OS9:\n");
    CHECK(screen.ch[0][0] == 'O' && screen.ch[0][3] == ':', "row 0 text mismatch");
    CHECK(fb.cy == 1u && fb.cx == 0u, "cursor after newline must be (0,1)");
    CHECK((screen.dirty_rows & 3u) == 3u, "rows 0 and 1 must be marked dirty");

    /* Render scanline 1 of row 0 and verify non-background pixels for 'O'. */
    uint16_t line[OS9_PANEL_W];
    os9_cfb_render_scanline(&fb, 0u, 1u, line);
    unsigned lit = 0u;
    for (unsigned x = 0; x < 5u; x++) {
        if (line[x] == screen.palette[15]) lit++;
    }
    CHECK(lit > 0u, "glyph 'O' row 1 must have lit foreground pixels");

    /* Backspace erases prior character in diagnostic os9_cfb_putc(). */
    os9_cfb_puts(&fb, "AB\bC");
    CHECK(screen.ch[1][0] == 'A' && screen.ch[1][1] == 'C', "backspace overwrite failed");

    /* Scrolling past bottom row shifts lines upward. */
    os9_cfb_clear(&fb);
    for (unsigned i = 0; i < 34u; i++) {
        os9_cfb_putc(&fb, (char)('A' + (i % 26u)));
        os9_cfb_putc(&fb, '\n');
    }
    CHECK(fb.cy == 31u, "cursor must clamp to bottom row after scroll");
    CHECK(screen.ch[0][0] == 'D', "row 0 after 34 newlines should be 'D', got '%c'", screen.ch[0][0]);

    /* Verify all 4 PicoCalc native console modes (M4). */
    os9_cfb_init(&fb, &screen, &os9_font_6x10);
    CHECK(fb.cols == 53u && fb.rows == 32u && fb.mode == OS9_CFB_53X32,
          "6x10 grid must be 53x32, got %ux%u", fb.cols, fb.rows);
    os9_cfb_set_mode(&fb, OS9_CFB_40X32);
    CHECK(fb.cols == 40u && fb.rows == 32u, "8x10 grid must be 40x32, got %ux%u", fb.cols, fb.rows);
    os9_cfb_set_mode(&fb, OS9_CFB_64X32);
    CHECK(fb.cols == 64u && fb.rows == 32u, "5x10 grid must be 64x32, got %ux%u", fb.cols, fb.rows);
    os9_cfb_set_mode(&fb, OS9_CFB_80X32);
    CHECK(fb.cols == 80u && fb.rows == 32u, "4x10 grid must be 80x32, got %ux%u", fb.cols, fb.rows);
    /* Verify 4x10 renders visible pixels for 'A'. */
    os9_cfb_clear(&fb);
    os9_cfb_put_os9(&fb, 'A');
    os9_cfb_render_scanline(&fb, 0u, 2u, line);
    lit = 0u;
    for (unsigned x = 0; x < 4u; x++) {
        if (line[x] == screen.palette[15]) lit++;
    }
    CHECK(lit > 0u, "4x10 glyph 'A' must render lit pixels");

    /* Verify OS-9 VTIO / CoVDG control codes. */
    os9_cfb_set_mode(&fb, OS9_CFB_53X32);
    os9_cfb_clear(&fb);
    os9_cfb_set_bell(&fb, on_test_bell, NULL);

    /* NUL ignored; CR + LF advances line and resets column. */
    os9_cfb_put_os9(&fb, 0x00u);
    put_os9_str(&fb, "HELLO");
    CHECK(fb.cx == 5u && fb.cy == 0u, "HELLO cursor mismatch (%u,%u)", fb.cx, fb.cy);

    /* $0A (LF) moves down keeping column; $0D (CR) moves to col 0. */
    os9_cfb_put_os9(&fb, 0x0Au);
    CHECK(fb.cx == 5u && fb.cy == 1u, "LF must keep column, got (%u,%u)", fb.cx, fb.cy);
    os9_cfb_put_os9(&fb, 0x0Du);
    CHECK(fb.cx == 0u && fb.cy == 1u, "CR must reset col to 0, got (%u,%u)", fb.cx, fb.cy);

    /* $08 left (non-destructive), $06 right, $09 up, $01 home. */
    put_os9_str(&fb, "XY");
    os9_cfb_put_os9(&fb, 0x08u);
    CHECK(fb.cx == 1u && screen.ch[1][1] == 'Y', "OS-9 $08 must be non-destructive");
    os9_cfb_put_os9(&fb, 0x06u);
    CHECK(fb.cx == 2u, "OS-9 $06 must move right");
    os9_cfb_put_os9(&fb, 0x09u);
    CHECK(fb.cy == 0u && fb.cx == 2u, "OS-9 $09 must move up");
    os9_cfb_put_os9(&fb, 0x01u);
    CHECK(fb.cx == 0u && fb.cy == 0u, "OS-9 $01 must home cursor");

    /* $02 x y cursor positioning (offset by $20). */
    os9_cfb_put_os9(&fb, 0x02u);
    os9_cfb_put_os9(&fb, 0x20u + 10u);
    os9_cfb_put_os9(&fb, 0x20u + 5u);
    CHECK(fb.cx == 10u && fb.cy == 5u, "$02 x y failed: (%u,%u)", fb.cx, fb.cy);

    /* $04 erase EOL and $03 erase line. */
    put_os9_str(&fb, "ABCDEF");
    os9_cfb_put_os9(&fb, 0x02u);
    os9_cfb_put_os9(&fb, 0x20u + 12u);
    os9_cfb_put_os9(&fb, 0x20u + 5u);
    os9_cfb_put_os9(&fb, 0x04u);
    CHECK(screen.ch[5][10] == 'A' && screen.ch[5][11] == 'B' && screen.ch[5][12] == ' ' && screen.ch[5][15] == ' ',
          "$04 erase EOL failed");
    os9_cfb_put_os9(&fb, 0x03u);
    CHECK(fb.cx == 12u && screen.ch[5][10] == ' ', "$03 must erase the line and leave the cursor");

    /* $05 cursor off/on & $07 bell. */
    os9_cfb_put_os9(&fb, 0x05u);
    os9_cfb_put_os9(&fb, 0x20u);
    CHECK(!fb.cursor_on, "$05 $20 must hide cursor");
    os9_cfb_put_os9(&fb, 0x05u);
    os9_cfb_put_os9(&fb, 0x21u);
    CHECK(fb.cursor_on, "$05 $21 must show cursor");
    os9_cfb_put_os9(&fb, 0x07u);
    CHECK(g_bell_count == 1u, "$07 must invoke bell callback");

    /* $1B color / reverse / underline / default escapes. */
    os9_cfb_put_os9(&fb, 0x1Bu); os9_cfb_put_os9(&fb, 0x32u); os9_cfb_put_os9(&fb, 10u); /* FColor=10 */
    os9_cfb_put_os9(&fb, 0x1Bu); os9_cfb_put_os9(&fb, 0x33u); os9_cfb_put_os9(&fb, 1u);  /* BColor=1  */
    os9_cfb_put_os9(&fb, 0x1Bu); os9_cfb_put_os9(&fb, 0x3Au);                            /* RevOn     */
    os9_cfb_put_os9(&fb, 0x1Bu); os9_cfb_put_os9(&fb, 0x3Cu);                            /* UndLnOn   */
    os9_cfb_put_os9(&fb, 'Z');
    CHECK(screen.attr[5][12] == ((10u << 4) | 1u), "reverse attr mismatch: 0x%02X", screen.attr[5][12]);
    CHECK((screen.ul[5][1] & 0x10u) != 0u, "underline bit not set");
    os9_cfb_put_os9(&fb, 0x1Bu); os9_cfb_put_os9(&fb, 0x30u);                            /* DefColr   */
    CHECK(fb.fg == 15u && fb.bg == 0u && !fb.reverse && !fb.underline, "DefColr failed");

    /* $0C clear screen & $0B erase EOS. */
    os9_cfb_put_os9(&fb, 0x0Cu);
    CHECK(fb.cx == 0u && fb.cy == 0u && screen.ch[0][0] == ' ' && screen.ch[5][0] == ' ', "$0C clear failed");

    TEST_DONE();
}
