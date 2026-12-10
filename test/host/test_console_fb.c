/* test_console_fb.c — unit tests for portable RGB565 text console renderer. */

#include <string.h>

#include "console_fb.h"
#include "test_util.h"

int main(void) {
    os9_console_fb_t fb;

    /* 5x10 font -> 64x32 grid on 320x320 panel. */
    os9_cfb_init(&fb, &os9_font_5x10);
    CHECK(fb.cols == 64u && fb.rows == 32u, "5x10 grid must be 64x32, got %ux%u", fb.cols, fb.rows);
    CHECK(fb.dirty_rows == 0xFFFFFFFFu, "clear must dirty all 32 rows");

    fb.dirty_rows = 0u;
    os9_cfb_puts(&fb, "OS9:\n");
    CHECK(fb.ch[0][0] == 'O' && fb.ch[0][3] == ':', "row 0 text mismatch");
    CHECK(fb.cy == 1u && fb.cx == 0u, "cursor after newline must be (0,1)");
    CHECK((fb.dirty_rows & 3u) == 3u, "rows 0 and 1 must be marked dirty");

    /* Render scanline 0 of row 0 and verify non-background pixels for 'O'. */
    uint16_t line[OS9_PANEL_W];
    os9_cfb_render_scanline(&fb, 0u, 1u, line);
    unsigned lit = 0u;
    for (unsigned x = 0; x < 5u; x++) {
        if (line[x] == fb.palette[15]) lit++;
    }
    CHECK(lit > 0u, "glyph 'O' row 1 must have lit foreground pixels");

    /* Backspace erases prior character. */
    os9_cfb_puts(&fb, "AB\bC");
    CHECK(fb.ch[1][0] == 'A' && fb.ch[1][1] == 'C', "backspace overwrite failed");

    /* Scrolling past bottom row shifts lines upward. */
    os9_cfb_clear(&fb);
    for (unsigned i = 0; i < 34u; i++) {
        os9_cfb_putc(&fb, (char)('A' + (i % 26u)));
        os9_cfb_putc(&fb, '\n');
    }
    CHECK(fb.cy == 31u, "cursor must clamp to bottom row after scroll");
    CHECK(fb.ch[0][0] == 'D', "row 0 after 34 newlines should be 'D', got '%c'", fb.ch[0][0]);

    /* 8x10 font -> 40x32 grid. */
    os9_cfb_init(&fb, &os9_font_8x10);
    CHECK(fb.cols == 40u && fb.rows == 32u, "8x10 grid must be 40x32, got %ux%u", fb.cols, fb.rows);

    TEST_DONE();
}
