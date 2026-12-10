/* font.h — portable monochrome bitmap fonts for PicoCalc text consoles.
 *
 * Carried from BlairLeduc/picocalc-text-starter (5x10 and 8x10, 10 rows per
 * glyph, 128 or 256 ASCII/extended glyphs). Pure C11, no SDK headers.
 */
#ifndef PICO_OS9_FONT_H
#define PICO_OS9_FONT_H

#include <stdint.h>

#define OS9_FONT_GLYPH_H 10u

typedef struct {
    uint8_t width;      /* cell width in pixels (5 or 8)                    */
    uint8_t height;     /* cell height in pixels (OS9_FONT_GLYPH_H = 10)    */
    uint16_t count;     /* number of glyphs in `glyphs` (height bytes each) */
    const uint8_t *glyphs;
} os9_font_t;

extern const os9_font_t os9_font_5x10;
extern const os9_font_t os9_font_8x10;

#endif /* PICO_OS9_FONT_H */
