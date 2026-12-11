/* font.h — portable monochrome bitmap fonts for PicoCalc text consoles.
 *
 * Supports all four M4/M6 PicoCalc native text modes (design.md §6.1):
 *   - 4x10 -> 80x32 (STy 19)
 *   - 5x10 -> 64x32 (STy 18)
 *   - 6x10 -> 53x32 (STy 17, recommended default console)
 *   - 8x10 -> 40x32 (STy 16)
 *
 * Pure C11, no SDK headers.
 */
#ifndef PICO_OS9_FONT_H
#define PICO_OS9_FONT_H

#include <stdint.h>

#define OS9_FONT_GLYPH_H 10u

typedef struct {
    uint8_t width;      /* cell width in pixels (4, 5, 6, or 8)             */
    uint8_t height;     /* cell height in pixels (OS9_FONT_GLYPH_H = 10)    */
    uint16_t count;     /* number of glyphs in `glyphs` (height bytes each) */
    const uint8_t *glyphs;
} os9_font_t;

extern const os9_font_t os9_font_4x10;
extern const os9_font_t os9_font_5x10;
extern const os9_font_t os9_font_6x10;
extern const os9_font_t os9_font_8x10;

#endif /* PICO_OS9_FONT_H */
