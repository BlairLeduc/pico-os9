/* os9_vdg.h — CoVDG's text screen: the CoCo 2's 32x16, as NitrOS-9 has it on a device
 * that is no window (covdg.asm; design.md §6.1, §8 row 33).
 *
 * The screen is 512 bytes of the 6847's codes, the cursor one of them: a program maps
 * them with SS.AlfaS and writes there itself. The codes $10 to $1D draw on another screen,
 * of graphics, once $0F has made it (os9_vdg_gfx.h). This is the screens alone; what it is in,
 * and what a code does outside it, is os9_win.c's.
 */
#ifndef PICO_OS9_VDG_H
#define PICO_OS9_VDG_H

#include <stdbool.h>
#include <stdint.h>

#include "os9_vdg_gfx.h"

#define OS9_VDG_COLS  32u
#define OS9_VDG_ROWS  16u
#define OS9_VDG_BYTES (OS9_VDG_COLS * OS9_VDG_ROWS)
#define OS9_VDG_W     256u      /* its picture, in pixels */
#define OS9_VDG_H     192u
#define OS9_VDG_ROW_H 12u

typedef struct {
    uint8_t *scr;               /* OS9_VDG_BYTES of them            */
    bool     lower;             /* has lower case (VD.CFlag), not inverse capitals */
    uint16_t cur;               /* the cursor's offset              */
    uint8_t  under;             /* what it is on (VD.CChar)         */
    uint8_t  colour;            /* its code, 0 for none (VD.CColr)  */
    uint8_t  cmd, need, got;    /* a code that waits for parameters */
    uint8_t  arg[2];
    os9_vdgfx_t gfx;            /* gfx.pix is NULL until $0F        */
} os9_vdg_t;

/* What a byte asks for that is not on the screen. */
typedef enum {
    OS9_VDG_DONE,
    OS9_VDG_BELL,
    OS9_VDG_ALPHA,              /* $0E: show this screen, not SS.DScrn's */
    OS9_VDG_SELECT,             /* $1B $21                               */
    OS9_VDG_DEF_PALETTE,        /* $1B $30                               */
    OS9_VDG_PALETTE,            /* $1B $31, its two in arg[]             */
    OS9_VDG_NO_GRAPHICS,        /* $10-$1D, with no graphics screen      */
    OS9_VDG_GRAPHICS,           /* $0F, its two in arg[]                 */
    OS9_VDG_GFX_COLOUR,         /* $11, its one in arg[]                 */
    OS9_VDG_GFX_END,            /* $12                                   */
    OS9_VDG_GFX_FULL            /* $1D had more to do than it could keep */
} os9_vdg_act_t;

extern const uint8_t os9_vdg_pal[16];

void          os9_vdg_init(os9_vdg_t *v, uint8_t *scr, bool lower);
os9_vdg_act_t os9_vdg_put(os9_vdg_t *v, uint8_t ch);

/* The character the cursor is on, in ASCII (SS.Cursr). */
uint8_t os9_vdg_under(const os9_vdg_t *v);

/* Line `y` of the picture, in the palette's colours. */
void os9_vdg_line(const os9_vdg_t *v, uint16_t y, const uint16_t pal[16],
                  uint16_t out[OS9_VDG_W]);

#endif /* PICO_OS9_VDG_H */
