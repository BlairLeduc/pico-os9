/* os9_vdg_gfx.h — CoVDG's CoCo 2 graphics: a 256x192 screen of 2 colours or a 128x192 one
 * of 4, drawn on with the codes $10 to $1D (covdg.asm; design.md §6.1, §8 row 34).
 *
 * Y goes up from the bottom, and X is 0 to 255 in either mode. Each routine does what
 * CoVDG's does step for step, as which pixels a line or a fill takes depends on it.
 */
#ifndef PICO_OS9_VDG_GFX_H
#define PICO_OS9_VDG_GFX_H

#include <stdbool.h>
#include <stdint.h>

#include "os9_defs.h"

#define OS9_VDGFX_STRIDE 32u
#define OS9_VDGFX_W      256u
#define OS9_VDGFX_H      192u
#define OS9_VDGFX_BYTES  (OS9_VDGFX_STRIDE * OS9_VDGFX_H)

typedef struct {
    uint8_t *pix;               /* the screen drawn on, a block of memory; NULL for none */
    bool     two;               /* 256 across in 2 colours (VD.Mode), not 128 in 4 */
    uint8_t  colour;            /* as it was given (VD.PMask)              */
    uint8_t  ink;               /* the colour in all of a byte (VD.Msk2)   */
    uint8_t  pen;               /* what draws: ink, or 0 to erase (VD.Msk1) */
    uint8_t  x, y;              /* the graphics cursor                     */
    uint32_t dirty;             /* rows drawn on, a bit to each 16         */
} os9_vdgfx_t;

/* How a screen is shown, which is not always as it is drawn on: a 128x192 one may be
 * shown as 256x192, for the colours a television makes of that. */
typedef struct {
    const uint8_t *pix;         /* NULL: the text screen is shown          */
    bool           two;
    bool           css;         /* the other set of colours                */
} os9_vdgfx_view_t;

/* The colours an NTSC television makes of black and white pixels, as pico-coco has them:
 * none, a pair of pixels at a time, or each pixel by the two either side of it. */
typedef enum {
    OS9_ARTIFACTS_OFF,
    OS9_ARTIFACTS_SIMPLE,
    OS9_ARTIFACTS_FULL,
    OS9_ARTIFACTS_COUNT
} os9_artifacts_t;

/* Which colour a black pixel and then a white one make: the other way round is the other. */
typedef enum {
    OS9_PHASE_BLUE,
    OS9_PHASE_RED,
    OS9_PHASE_RANDOM,           /* one of the two, chosen at boot */
    OS9_PHASE_COUNT
} os9_artifact_phase_t;

/* As os9.ini has them. */
const char *os9_artifacts_key(os9_artifacts_t how);
const char *os9_artifact_phase_key(os9_artifact_phase_t phase);

/* $0F's two parameters: E$BMode, with the colour changed, for a mode there is none of. */
uint8_t os9_vdgfx_mode(os9_vdgfx_t *g, uint8_t mode, uint8_t colour);
os9_vdgfx_view_t os9_vdgfx_view(const os9_vdgfx_t *g);

/* How many parameters a code from $10 to $1D has, and the code itself; $11 and $12 change
 * what is shown too, and are not here. */
uint8_t os9_vdgfx_need(uint8_t code);
void    os9_vdgfx_begin(os9_vdgfx_t *g, uint8_t code);
uint8_t os9_vdgfx_draw(os9_vdgfx_t *g, uint8_t code, uint8_t a, uint8_t b);

/* SS.DStat's A: the colour given, with the low bits those of the pixel at the cursor. */
uint8_t os9_vdgfx_at_cursor(const os9_vdgfx_t *g);

/* Line `line` from the top, and the border's colour. */
void     os9_vdgfx_line(const os9_vdgfx_view_t *v, uint16_t line, const uint16_t pal[16],
                        uint16_t out[OS9_VDGFX_W]);
uint16_t os9_vdgfx_border(const os9_vdgfx_view_t *v, const uint16_t pal[16]);

/* The artifact colours of a line already drawn, with `edge` the border's colour. Only what
 * is drawn in black ($0000) or white ($FFFF) has any. */
void os9_vdgfx_artifacts(os9_artifacts_t how, bool red, uint16_t edge, uint16_t px[OS9_VDGFX_W]);

#endif /* PICO_OS9_VDG_GFX_H */
