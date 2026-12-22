/* os9_vdg.c — CoVDG's text screen (covdg.asm, NitrOS-9 3.3.0). */

#include "os9_vdg.h"

#include <string.h>

#include "font.h"

#define BLANK      0x60u
#define CURSOR_DEF 0xAFu        /* a blue block */

/* The GIME's palette slots for a VDG screen (XRoar's tcc1014.c). */
#define SLOT_OFF  8u            /* the dark part of a block  */
#define SLOT_INK  12u
#define SLOT_PAGE 13u

const uint8_t os9_vdg_pal[16] = { /* L011A */
    0x12u, 0x36u, 0x09u, 0x24u, 0x3Fu, 0x1Bu, 0x2Du, 0x26u,
    0x00u, 0x12u, 0x00u, 0x3Fu, 0x00u, 0x12u, 0x00u, 0x26u,
};

/* The cursor is a byte of the screen: every move takes it off and puts it back. */
static void hide(os9_vdg_t *v) {
    v->scr[v->cur] = v->under;
}

static void show(os9_vdg_t *v) {
    v->under = v->scr[v->cur];
    if (v->colour != 0u) v->scr[v->cur] = v->colour;
}

static void scroll(os9_vdg_t *v) {
    memmove(v->scr, v->scr + OS9_VDG_COLS, OS9_VDG_BYTES - OS9_VDG_COLS);
    memset(v->scr + OS9_VDG_BYTES - OS9_VDG_COLS, BLANK, OS9_VDG_COLS);
}

static void blank_from(os9_vdg_t *v, uint16_t at, uint16_t n) {
    memset(v->scr + at, BLANK, n);
}

void os9_vdg_init(os9_vdg_t *v, uint8_t *scr, bool lower) {
    memset(v, 0, sizeof(*v));
    v->scr    = scr;
    v->lower  = lower;
    v->under  = BLANK;
    v->colour = CURSOR_DEF;
    blank_from(v, 0u, OS9_VDG_BYTES);
    show(v);
}

/* A character as the VDG has it (L018A, L019A). SS.ComSt is meant to change `lower`,
 * but in this release VTIO never gets it to CoVDG. */
static uint8_t code_of(const os9_vdg_t *v, uint8_t ch) {
    if (ch >= 0x80u) return ch;                         /* a block, as it is */
    if (v->lower) {
        if (ch == '^') return 0x00u;
        if (ch == '_') return 0x1Fu;
        if (ch == '`') return 0x67u;
    } else {
        if (ch == '|') return 0x21u;                    /* inverse ! and - */
        if (ch == '~') return 0x2Du;
    }
    if (ch >= 0x60u) return (uint8_t)(ch - 0x60u);
    return (ch >= 0x40u) ? ch : (uint8_t)(ch ^ 0x40u);
}

uint8_t os9_vdg_under(const os9_vdg_t *v) {
    uint8_t c = v->under;
    if (c >= 0x80u) return c;
    if (c >= 0x60u) return (uint8_t)(c ^ 0x40u);
    if (c >= 0x20u) return (v->lower) ? c : (c == 0x21u) ? '|' : (c == 0x2Du) ? '~' : c;
    if (v->lower && c == 0x00u) return '^';
    if (v->lower && c == 0x1Fu) return '_';
    return (uint8_t)((c | 0x20u) ^ 0x40u);
}

static void put_char(os9_vdg_t *v, uint8_t ch) {
    v->scr[v->cur++] = code_of(v, ch);
    if (v->cur == OS9_VDG_BYTES) {
        scroll(v);
        v->cur = OS9_VDG_BYTES - OS9_VDG_COLS;
    }
    show(v);
}

static os9_vdg_act_t wait_for(os9_vdg_t *v, uint8_t cmd, uint8_t need) {
    v->cmd  = cmd;
    v->need = need;
    v->got  = 0u;
    return OS9_VDG_DONE;
}

static void cur_xy(os9_vdg_t *v) {
    hide(v);
    /* Off the screen is ignored, and leaves the cursor off till the next character or
     * move. A column past 31 is on the next lines. */
    int at = (uint8_t)(v->arg[1] - 0x20u) * (int)OS9_VDG_COLS + v->arg[0] - 0x20;
    if (at < 0 || at >= (int)OS9_VDG_BYTES) return;
    v->cur = (uint16_t)at;
    show(v);
}

static void cursor_switch(os9_vdg_t *v, uint8_t ch) {
    int n = (int8_t)(uint8_t)(ch - 0x20u);
    if (n == 0) {
        v->colour = 0u;
        hide(v);
        return;
    }
    if (n >= 0x0B) return;
    if (n <= 1)      v->colour = CURSOR_DEF;
    else if (n == 2) v->colour = 0xA0u;                 /* black */
    else             v->colour = (uint8_t)(((n - 3) << 4) | 0x8F);
    v->scr[v->cur] = v->colour;
}

static os9_vdg_act_t graphics(os9_vdg_t *v, uint8_t code) {
    if (code == 0x11u) return OS9_VDG_GFX_COLOUR;
    if (code == 0x12u) return OS9_VDG_GFX_END;
    return os9_vdgfx_draw(&v->gfx, code, v->arg[0], v->arg[1]) == OS9_E_OK ? OS9_VDG_DONE
                                                                           : OS9_VDG_GFX_FULL;
}

static os9_vdg_act_t complete(os9_vdg_t *v) {
    const uint8_t cmd = v->cmd;
    v->need = 0u;
    if (cmd >= 0x10u && cmd <= 0x1Du && cmd != 0x1Bu) return graphics(v, cmd);
    switch (cmd) {
    case 0x02u: cur_xy(v);                   return OS9_VDG_DONE;
    case 0x05u: cursor_switch(v, v->arg[0]); return OS9_VDG_DONE;
    case 0x0Fu:                              return OS9_VDG_GRAPHICS;
    case 0x1Fu:                              return OS9_VDG_DONE;
    case 0x31u:                              return OS9_VDG_PALETTE;
    default:                                            /* $1B */
        switch (v->arg[0]) {
        case 0x21u: return OS9_VDG_SELECT;
        case 0x30u: return OS9_VDG_DEF_PALETTE;
        case 0x31u: return wait_for(v, 0x31u, 2u);
        default:    return OS9_VDG_DONE;                /* and what follows is text */
        }
    }
}

os9_vdg_act_t os9_vdg_put(os9_vdg_t *v, uint8_t ch) {
    if (v->need != 0u) {
        v->arg[v->got++] = ch;
        return (v->got == v->need) ? complete(v) : OS9_VDG_DONE;
    }
    if (ch >= 0x20u) {
        put_char(v, ch);
        return OS9_VDG_DONE;
    }
    const uint16_t line = (uint16_t)(v->cur & ~(OS9_VDG_COLS - 1u));
    switch (ch) {
    case 0x01u:                                         /* home */
        hide(v);
        v->cur = 0u;
        show(v);
        break;
    case 0x02u: return wait_for(v, ch, 2u);
    case 0x03u:                                         /* erase the line */
        hide(v);
        v->cur = line;
        blank_from(v, line, OS9_VDG_COLS);
        show(v);
        break;
    case 0x04u:                                         /* to its end */
        hide(v);
        blank_from(v, v->cur, (uint16_t)(line + OS9_VDG_COLS - v->cur));
        show(v);
        break;
    case 0x05u: return wait_for(v, ch, 1u);
    case 0x06u:                                         /* right */
        hide(v);
        if (v->cur + 1u < OS9_VDG_BYTES) v->cur++;
        show(v);
        break;
    case 0x07u: return OS9_VDG_BELL;
    case 0x08u:                                         /* left */
        hide(v);
        if (v->cur > 0u) v->cur--;
        show(v);
        break;
    case 0x09u:                                         /* up */
        hide(v);
        if (v->cur >= OS9_VDG_COLS) v->cur = (uint16_t)(v->cur - OS9_VDG_COLS);
        show(v);
        break;
    case 0x0Au:                                         /* down */
        hide(v);
        if (v->cur + OS9_VDG_COLS < OS9_VDG_BYTES) v->cur = (uint16_t)(v->cur + OS9_VDG_COLS);
        else                                       scroll(v);
        show(v);
        break;
    case 0x0Bu:                                         /* erase to the end */
        hide(v);
        blank_from(v, v->cur, (uint16_t)(OS9_VDG_BYTES - v->cur));
        show(v);
        break;
    case 0x0Cu:                                         /* clear */
        v->cur = 0u;
        blank_from(v, 0u, OS9_VDG_BYTES);
        show(v);
        break;
    case 0x0Du:
        hide(v);
        v->cur = line;
        show(v);
        break;
    case 0x0Eu: return OS9_VDG_ALPHA;
    case 0x0Fu: return wait_for(v, ch, 2u);
    case 0x1Bu:
    case 0x1Fu: return wait_for(v, ch, 1u);             /* VTIO takes it for either */
    case 0x00u:
    case 0x1Eu: break;
    default:                                            /* $10-$1D */
        if (v->gfx.pix == NULL) return OS9_VDG_NO_GRAPHICS;
        os9_vdgfx_begin(&v->gfx, ch);
        if (os9_vdgfx_need(ch) == 0u) return graphics(v, ch);
        return wait_for(v, ch, os9_vdgfx_need(ch));
    }
    return OS9_VDG_DONE;
}

/* ---- Its picture ------------------------------------------------------- */

/* The 6847 has arrows where ASCII has ^ and _. */
static const uint8_t k_up[OS9_FONT_GLYPH_H]   = { 0x10, 0x38, 0x54, 0x10, 0x10, 0x10, 0x10, 0, 0, 0 };
static const uint8_t k_left[OS9_FONT_GLYPH_H] = { 0x00, 0x10, 0x20, 0x7E, 0x20, 0x10, 0x00, 0, 0, 0 };

/* A row of a character that is not a block, its bits those in the ink. */
static uint8_t glyph_row(uint8_t c, uint16_t yin, bool lower) {
    const bool inverse = c < 0x40u && (c >= 0x20u || !lower);
    if (c < 0x20u && !lower) c |= 0x40u;
    uint8_t    bits    = 0u;
    if (yin >= 1u && yin <= OS9_FONT_GLYPH_H) {
        const unsigned g = yin - 1u;
        if (c == 0x5Eu) {
            bits = k_up[g];
        } else if (c == 0x5Fu) {
            bits = k_left[g];
        } else {
            unsigned a;
            if (c == 0x00u)      a = '^';
            else if (c == 0x1Fu) a = '_';
            else if (c < 0x20u)  a = c + 0x60u;         /* $1B-$1E are {|}~ */
            else if (c >= 0x60u) a = c - 0x40u;
            else                 a = c;
            bits = os9_font_8x10.glyphs[a * OS9_FONT_GLYPH_H + g];
        }
    }
    return inverse ? (uint8_t)~bits : bits;
}

void os9_vdg_line(const os9_vdg_t *v, uint16_t y, const uint16_t pal[16],
                  uint16_t out[OS9_VDG_W]) {
    const uint8_t *row = v->scr + (y / OS9_VDG_ROW_H) * OS9_VDG_COLS;
    const uint16_t yin = (uint16_t)(y % OS9_VDG_ROW_H);
    for (unsigned col = 0; col < OS9_VDG_COLS; col++) {
        const uint8_t c = row[col];
        uint16_t      on, off;
        uint8_t       bits;
        if (c >= 0x80u) {                               /* four blocks: 8 4 over 2 1 */
            const unsigned two = (yin < 6u) ? c >> 2 : c;
            bits = (uint8_t)(((two & 2u) ? 0xF0u : 0u) | ((two & 1u) ? 0x0Fu : 0u));
            on   = pal[(c >> 4) & 7u];
            off  = pal[SLOT_OFF];
        } else {
            bits = glyph_row(c, yin, v->lower);
            on   = pal[SLOT_INK];
            off  = pal[SLOT_PAGE];
        }
        for (unsigned m = 0x80u; m != 0u; m >>= 1) *out++ = (bits & m) ? on : off;
    }
}
