/* os9_win.c — Native ARM OS-9 Level 2 Multi-Window Manager & WindInt/GrfDrv
 * escape interpreter (design.md §6.1, §7 M6, §8 #9).
 */
#include "os9_win.h"

#include <stdio.h>
#include <string.h>

/* ---- Escape Parser States --------------------------------------------- */

enum {
    WESC_IDLE       = 0,
    WESC_CURXY_X    = 1,
    WESC_CURXY_Y    = 2,
    WESC_CURSW      = 3,
    WESC_1F_CMD     = 4,
    WESC_1B_CMD     = 5,
    WESC_1B_ARGS    = 6,
    WESC_DWSET_BDR  = 7,  /* optional 8th byte (Border) when STy != 0/FF */
    WESC_GPLOAD_DAT = 8,  /* raw pixel bytes following GPLoad header     */
};

/* ---- Lock Helpers ----------------------------------------------------- */

static inline void mgr_lock(os9_win_mgr_t *mgr) {
    if (mgr != NULL && mgr->lock != NULL) {
        mgr->lock(mgr->lock_ctx);
    }
}

static inline void mgr_unlock(os9_win_mgr_t *mgr) {
    if (mgr != NULL && mgr->unlock != NULL) {
        mgr->unlock(mgr->lock_ctx);
    }
}

/* ---- Get/Put Buffers -------------------------------------------------- */

/* What is under overlays and the pull-down menu is kept in NitrOS-9's own group
 * for that, which no program may name (cowin.asm). Nor may it name group or buffer
 * 0, but nothing can have those. */
#define GRP_OWN      0xFFu
#define GRP_OWN_MENU 0xFEu /* its buffer for the menu; overlays have 1..32 */

/* The buffer a program names, or NULL. */
static os9_gp_buf_t *gp_named(const os9_win_mgr_t *mgr, uint8_t grp, uint8_t buf) {
    return (grp != GRP_OWN) ? os9_gp_find((os9_gp_mgr_t *)&mgr->gp, grp, buf) : NULL;
}

static uint8_t get_block(os9_win_t *w, uint8_t grp, uint8_t buf,
                         int32_t x, int32_t y, uint16_t ww, uint16_t hh) {
    os9_gp_buf_t *b = NULL;
    mgr_lock(w->mgr);
    uint8_t err = os9_gp_for_block(&w->mgr->gp, w->mgr->mem, &w->gfx, grp, buf, ww, hh, &b);
    mgr_unlock(w->mgr);
    if (err == OS9_E_OK) os9_gp_copy_block(b, &w->gfx, x, y);
    return err;
}

/* ---- Native High-Contrast Default Text Palette ------------------------ */

static const uint16_t k_native_pal16[16] = {
    OS9_RGB565(0x00, 0x00, 0x00), /*  0 black        */
    OS9_RGB565(0x00, 0x44, 0xAA), /*  1 blue         */
    OS9_RGB565(0x00, 0xAA, 0x44), /*  2 green        */
    OS9_RGB565(0x00, 0xAA, 0xAA), /*  3 cyan         */
    OS9_RGB565(0xAA, 0x22, 0x22), /*  4 red          */
    OS9_RGB565(0xAA, 0x22, 0xAA), /*  5 magenta      */
    OS9_RGB565(0xAA, 0x66, 0x00), /*  6 amber/brown  */
    OS9_RGB565(0xCC, 0xCC, 0xCC), /*  7 light gray   */
    OS9_RGB565(0x55, 0x55, 0x55), /*  8 dark gray    */
    OS9_RGB565(0x44, 0x99, 0xFF), /*  9 bright blue  */
    OS9_RGB565(0x44, 0xFF, 0x66), /* 10 bright green */
    OS9_RGB565(0x44, 0xFF, 0xFF), /* 11 bright cyan  */
    OS9_RGB565(0xFF, 0x55, 0x55), /* 12 bright red   */
    OS9_RGB565(0xFF, 0x66, 0xFF), /* 13 bright mag   */
    OS9_RGB565(0xFF, 0xEE, 0x44), /* 14 yellow       */
    OS9_RGB565(0xFF, 0xFF, 0xFF), /* 15 white        */
};

static const os9_font_t *font_for_sty(uint8_t sty) {
    switch (sty) {
    case OS9_STY_TXT_40:
    case OS9_STY_PC_40X32:
        return &os9_font_8x10;
    case OS9_STY_PC_53X32:
        return &os9_font_6x10;
    case OS9_STY_PC_64X32:
        return &os9_font_5x10;
    case OS9_STY_TXT_80:
    case OS9_STY_PC_80X32:
        return &os9_font_4x10;
    default:
        return &os9_font_8x10;
    }
}

static bool is_native_text_sty(uint8_t sty) {
    return sty >= OS9_STY_PC_40X32 && sty <= OS9_STY_PC_80X32;
}

static uint8_t effective_text_rows(const os9_win_mgr_t *mgr, uint8_t sty, uint8_t base_rows) {
    if (mgr != NULL && mgr->status_bar && is_native_text_sty(sty) && base_rows > 31u) {
        return 31u;
    }
    return base_rows;
}

static void sync_scf_geometry(os9_win_t *w) {
    os9_scf_set_size(&w->scf, w->cw_w, w->cw_h);
}

static void update_gfx_y_offset(os9_win_t *w) {
    if (!w->is_gfx || !w->gfx.allocated) return;
    uint16_t avail_h = (w->mgr && w->mgr->status_bar)
                           ? (uint16_t)(OS9_PANEL_H - OS9_STATUS_BAR_H)
                           : (uint16_t)OS9_PANEL_H;
    if (w->gfx.height < avail_h) {
        w->gfx.y_offset = (uint16_t)((avail_h - w->gfx.height) / 2u);
    } else {
        w->gfx.y_offset = 0u;
    }
}

static uint16_t active_fg_color(const os9_win_t *w) {
    if (w->sty == OS9_STY_PC_RGB565) return w->fg_rgb565;
    if (w->sty == OS9_STY_PC_256C)   return w->fg_idx;
    return (uint16_t)(w->fg_idx & 0x0Fu);
}

static uint16_t active_bg_color(const os9_win_t *w) {
    if (w->sty == OS9_STY_PC_RGB565) return w->bg_rgb565;
    if (w->sty == OS9_STY_PC_256C)   return w->bg_idx;
    return (uint16_t)(w->bg_idx & 0x0Fu);
}

static uint16_t active_border_rgb565(const os9_win_t *w) {
    if (w->scr->border_rgb_custom) {
        return w->scr->border_rgb565;
    }
    if (w->sty == OS9_STY_PC_256C) {
        return w->scr->pal256[w->scr->border_idx];
    }
    return w->scr->text.palette[w->scr->border_idx & 0x0Fu];
}

/* ---- Coordinate Scaling (grfdrv.asm L1E2C + working-area origin) ------ */

/* GrfDrv's arithmetic: a product's low byte is dropped, or rounds up from $CD
 * (.8), both for the factor (L05E7) and for a coordinate (L1E3A). */
static int32_t drop_low_byte(int32_t v) {
    return (v >> 8) + ((v & 0xFF) >= 0xCD);
}

static int32_t scale_by(int32_t v, int32_t cells, int32_t per_cell) {
    int32_t factor = drop_low_byte(cells * per_cell) & 0xFF;
    return (factor == 0) ? v : drop_low_byte(v * factor); /* 0 is 256: full size */
}

static bool sty_is_native(const os9_win_t *w) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    return info != NULL && info->is_native;
}

static int32_t scale_x(const os9_win_t *w, int32_t vx) {
    if (!w->scale_on) return vx;
    if (!sty_is_native(w)) {
        /* Virtual 0..639 into the working area's columns (XSclMSB). */
        return scale_by(vx, w->cw_w, 0x0333);
    }
    return (vx * (int32_t)(w->gfx.clip_x1 - w->gfx.clip_x0)) / 640;
}

static int32_t scale_y(const os9_win_t *w, int32_t vy) {
    if (!w->scale_on) return vy;
    bool full25 = (w->cw_h == OS9_COCO3_MAX_ROWS);
    if (!sty_is_native(w)) {
        /* Virtual 0..191 into its rows, or 0..199 at a full 25 (YScl192/200). */
        return scale_by(vy, w->cw_h, full25 ? 0x0A3E : 0x0AAB);
    }
    return (vy * (int32_t)(w->gfx.clip_y1 - w->gfx.clip_y0)) / (full25 ? 200 : 192);
}

static int32_t to_surf_x(const os9_win_t *w, int32_t vx) {
    return (int32_t)w->gfx.clip_x0 + scale_x(w, vx);
}

static int32_t to_surf_y(const os9_win_t *w, int32_t vy) {
    return (int32_t)w->gfx.clip_y0 + scale_y(w, vy);
}

/* A point of the window, scaled: false if it is off it, when nothing may be
 * drawn and the error is E$ICoord (grfdrv.asm L1DF6). */
static bool to_surf(const os9_win_t *w, int32_t vx, int32_t vy, int32_t *x, int32_t *y) {
    int32_t sx = scale_x(w, vx), sy = scale_y(w, vy);
    *x = (int32_t)w->gfx.clip_x0 + sx;
    *y = (int32_t)w->gfx.clip_y0 + sy;
    return sx >= 0 && *x < (int32_t)w->gfx.clip_x1 && sy >= 0 && *y < (int32_t)w->gfx.clip_y1;
}

/* A radius or an arc's clip line, which may be off the window but not off the
 * largest screen, either way (grfdrv.asm L1E07). */
static bool scale_offset(const os9_win_t *w, int32_t vx, int32_t vy, int32_t *x, int32_t *y) {
    int32_t max_y = (sty_is_native(w) ? (int32_t)OS9_PANEL_H
                                      : (int32_t)OS9_COCO3_MAX_ROWS * 8) - 1;
    *x = scale_x(w, vx);
    *y = scale_y(w, vy);
    return *x >= -639 && *x <= 639 && *y >= -max_y && *y <= max_y;
}

static int16_t be_s16(const uint8_t *p) {
    return (int16_t)os9_be16(p);
}

static const os9_gp_buf_t *pattern(os9_win_t *w) {
    return (w->pat_grp != 0u && w->pat_buf != 0u)
        ? os9_gp_find(&w->mgr->gp, w->pat_grp, w->pat_buf) : NULL;
}

/* What FColor, LSet and PSet have left to draw with. */
static os9_gfx_pen_t window_pen(os9_win_t *w) {
    os9_gfx_pen_t pen = { .color = active_fg_color(w), .logic = w->logic, .pat = pattern(w) };
    return pen;
}

/* Point, Line, Box and Bar to (vx, vy), and the forms of them that are relative
 * to the draw pointer or move it. It moves even when the line is refused
 * (cowin.asm L09BC). */
static uint8_t draw_to(os9_win_t *w, uint8_t cmd, int32_t vx, int32_t vy) {
    if (cmd == 0x43u || cmd == 0x45u || cmd == 0x47u || cmd == 0x49u || cmd == 0x4Bu) {
        vx = (int16_t)(w->dp_x + vx);
        vy = (int16_t)(w->dp_y + vy);
    }
    int32_t from_x = w->dp_x, from_y = w->dp_y;
    if (cmd == 0x46u || cmd == 0x47u) {
        w->dp_x = vx;
        w->dp_y = vy;
    }
    if (!w->is_gfx) {
        /* The end is checked before the window is, against its cells (L1654). */
        bool on = vx >= 0 && vx < (int32_t)w->cw_w && vy >= 0 && vy < (int32_t)w->cw_h;
        return (cmd >= 0x44u && !on) ? OS9_E_ICOORD : OS9_E_ILLCMD;
    }

    int32_t x0, y0, x1, y1;
    if (!to_surf(w, vx, vy, &x1, &y1)) return OS9_E_ICOORD;
    os9_gfx_pen_t pen = window_pen(w);
    if (cmd == 0x42u || cmd == 0x43u) {
        os9_gfx_put_pixel(&w->gfx, x1, y1, &pen);
        return OS9_E_OK;
    }
    if (!to_surf(w, from_x, from_y, &x0, &y0)) return OS9_E_ICOORD;
    if (cmd >= 0x4Au)      os9_gfx_bar(&w->gfx, x0, y0, x1, y1, &pen);
    else if (cmd >= 0x48u) os9_gfx_box(&w->gfx, x0, y0, x1, y1, &pen);
    else                   os9_gfx_line(&w->gfx, x0, y0, x1, y1, &pen);
    return OS9_E_OK;
}

/* FFill, Circle, Ellipse, Arc and the filled two, at the draw pointer. */
static uint8_t draw_around(os9_win_t *w, uint8_t cmd, const uint8_t *a) {
    if (!w->is_gfx) return OS9_E_ILLCMD;
    int32_t xo1 = 0, yo1 = 0, xo2 = 0, yo2 = 0, cx, cy, rx, ry;
    if (cmd == 0x52u && (!scale_offset(w, be_s16(&a[4]), be_s16(&a[6]), &xo1, &yo1) ||
                         !scale_offset(w, be_s16(&a[8]), be_s16(&a[10]), &xo2, &yo2))) {
        return OS9_E_ICOORD;
    }
    if (!to_surf(w, w->dp_x, w->dp_y, &cx, &cy)) return OS9_E_ICOORD;
    os9_gfx_pen_t pen = window_pen(w);
    if (cmd == 0x4Fu) return os9_gfx_ffill(&w->gfx, cx, cy, &pen);

    if (cmd == 0x50u || cmd == 0x53u) {
        /* A circle's height is half its radius, then scaled as any Y is, on
         * 320-wide screens too and with scaling off (grfdrv.asm L1856). The
         * native modes' pixels are square. */
        int32_t r = be_s16(&a[0]);
        if (!scale_offset(w, r, (int32_t)(os9_be16(&a[0]) / 2u), &rx, &ry)) return OS9_E_ICOORD;
        if (sty_is_native(w)) ry = rx;
    } else if (!scale_offset(w, be_s16(&a[0]), be_s16(&a[2]), &rx, &ry)) {
        return OS9_E_ICOORD;
    }
    if (cmd == 0x52u) {
        os9_gfx_arc(&w->gfx, cx, cy, rx, ry, xo1, yo1, xo2, yo2, &pen);
    } else {
        os9_gfx_ellipse(&w->gfx, cx, cy, rx, ry, &pen, cmd >= 0x53u);
    }
    return OS9_E_OK;
}

/* Map global mouse (acx, acy) into window surface pixel coordinates.
 * Non-native 320-wide CoCo 3 modes (STy 1/6/8) halve Pt.AcX (cowin.asm L1D24);
 * native PicoCalc modes (STy 20..22) and 640-wide modes use 1:1 coordinates. */
static void mouse_to_surf(const os9_win_t *w, uint16_t acx, uint16_t acy,
                          int32_t *out_mx, int32_t *out_my) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    bool is_native = (info != NULL && info->is_native);
    bool halve_x = !is_native &&
                   ((w->is_gfx && w->gfx.width == 320u) ||
                    (!w->is_gfx && w->full_cols == 40u));
    *out_mx = halve_x ? (int32_t)(acx >> 1) : (int32_t)acx;
    *out_my = (int32_t)acy;
}

/* Largest Pt.AcY on window `w` (cocovtio.d MaxLine: 191, or 198 at 25 rows). */
static int32_t mouse_max_y(const os9_win_t *w) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    if (info != NULL && info->is_native) return (int32_t)(OS9_PANEL_H - 1u);
    return (w->is_gfx && w->gfx.height == 200u) ? 198 : 191;
}

static void mv_dd_finish(os9_win_mgr_t *mgr, uint8_t menu_id, uint8_t item_num,
                         uint8_t err_code);

/* ---- The graphics pointer ($1B $39 GCSet, $1B $4E PutGC) --------------- */

#define OS9_GRP_PTR 0xCAu /* the pointers SYS/stdptrs loads... */
#define OS9_PTR_ARR 1u    /* ...and its arrow                  */

static bool ascrn_shown(const os9_win_t *w) {
    return w->ascrn_active > 0u && w->ascrn_active <= OS9_MAX_ASCRNS &&
           w->ascrns[w->ascrn_active - 1u].in_use;
}

bool os9_win_pointer(const os9_win_mgr_t *mgr, os9_gfx_pointer_t *out) {
    const os9_win_t *w = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    if (!w->defined || !w->is_gfx || ascrn_shown(w)) return false;
    const os9_gp_buf_t *b = os9_gp_find((os9_gp_mgr_t *)&mgr->gp, w->gc_grp, w->gc_buf);
    if (b == NULL) return false;
    out->pic = *b;
    out->x   = mgr->gc_x;
    out->y   = mgr->gc_y;
    return os9_gp_has_picture(&out->pic);
}

/* The lines the pointer is on need drawing again: call before and after a change. */
static void redraw_pointer(os9_win_mgr_t *mgr) {
    os9_gfx_pointer_t p;
    if (os9_win_pointer(mgr, &p)) {
        os9_gfx_surface_mark_rows(&mgr->wins[mgr->active_win % OS9_MAX_WINDOWS].gfx,
                                  p.y, p.y + (int32_t)p.pic.height - 1);
    }
}

/* Is `w`'s screen the one displayed? Its palette and border are then on the panel. */
static bool on_show(const os9_win_t *w) {
    return w->scr == w->mgr->wins[w->mgr->active_win % OS9_MAX_WINDOWS].scr;
}

/* This and the next two change what Core 1 reads: call them with the lock held. */
static void show_pointer(os9_win_t *w, uint8_t grp, uint8_t buf) {
    redraw_pointer(w->mgr);
    w->gc_grp = grp;
    w->gc_buf = buf;
    redraw_pointer(w->mgr);
}

static void move_pointer(os9_win_mgr_t *mgr, uint16_t x, uint16_t y) {
    redraw_pointer(mgr);
    mgr->gc_x = x;
    mgr->gc_y = y;
    redraw_pointer(mgr);
}

/* The pointer goes where the mouse is, if the window displayed has asked for that
 * (SS.Mouse), and is an arrow outside its working area (cowin.asm L1B4D). */
static void follow_mouse(os9_win_mgr_t *mgr) {
    os9_win_t *w = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    if (!w->ms_auto_follow || !w->defined || !w->is_gfx || ascrn_shown(w)) return;
    int32_t x, y;
    mouse_to_surf(w, mgr->mouse.x, mgr->mouse.y, &x, &y);
    move_pointer(mgr, (uint16_t)x, (uint16_t)y);
    if (x < (int32_t)w->gfx.clip_x0 || x >= (int32_t)w->gfx.clip_x1 ||
        y < (int32_t)w->gfx.clip_y0 || y >= (int32_t)w->gfx.clip_y1) {
        if (os9_gp_find(&mgr->gp, OS9_GRP_PTR, OS9_PTR_ARR) != NULL) {
            show_pointer(w, OS9_GRP_PTR, OS9_PTR_ARR);
        }
    } else if (w->gc_own_grp != 0u) {
        show_pointer(w, w->gc_own_grp, w->gc_own_buf);
    } /* with none of its own, a window keeps the arrow (L1BD8) */
}

/* ---- Window Setup / Reset / DWSet / DWEnd ----------------------------- */

static void sync_win_ascrn_pal(os9_win_t *w) {
    uint8_t mon = (w->mgr != NULL) ? w->mgr->monitor_type : 1u;
    for (unsigned i = 0; i < 16u; i++) {
        w->scr->ascrn_pal[i] = os9_coco3_pal_to_rgb565(w->scr->coco_pal[i], mon);
    }
}

static void apply_default_palette(os9_win_t *w, bool is_native) {
    memcpy(w->scr->coco_pal, w->mgr->default_pal, 16u);
    sync_win_ascrn_pal(w);
    if (is_native) {
        memcpy(w->scr->text.palette, k_native_pal16, sizeof(w->scr->text.palette));
    } else {
        memcpy(w->scr->text.palette, w->scr->ascrn_pal, sizeof(w->scr->text.palette));
    }
    os9_gfx_init_pal256(w->scr->pal256);
    if (!is_native) {
        memcpy(w->scr->pal256, w->scr->text.palette, sizeof(w->scr->text.palette));
    }
}

static void vdg_default_palette(os9_win_t *w) {
    memcpy(w->scr->coco_pal, os9_vdg_pal, 16u);
    sync_win_ascrn_pal(w);
}

static os9_win_overlay_t *ov_at(const os9_win_t *w, unsigned depth) {
    return &w->mgr->ov_pool[w->ov_stack[depth]];
}

const os9_win_overlay_t *os9_win_overlay(const os9_win_t *w, unsigned depth) {
    return (depth < w->overlay_depth) ? ov_at(w, depth) : NULL;
}

/* A window table for an overlay, or NULL with none left. Each window in use has
 * one of CoWin's 32 from when it is opened until it goes, and each overlay one
 * more, from any window (cowin.asm L07B0). */
static os9_win_overlay_t *ov_alloc(os9_win_t *w) {
    os9_win_mgr_t *mgr  = w->mgr;
    unsigned       used = 0u;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        const os9_win_t *o = &mgr->wins[i];
        if (o->is_vdg) continue; /* CoVDG's, which has no table */
        if (o->defined || o->open_refs != 0u || o->attach_refs != 0u) used++;
        used += o->overlay_depth;
    }
    if (used >= OS9_WIN_TABLES) return NULL;
    for (unsigned i = 0; i < OS9_MAX_OVERLAYS; i++) {
        if (!mgr->ov_pool[i].active) {
            w->ov_stack[w->overlay_depth] = (uint8_t)i;
            return &mgr->ov_pool[i];
        }
    }
    return NULL;
}

/* The device window itself, under any overlays (Wt.DfCPX, Wt.DfSZX). */
static void root_rect(const os9_win_t *w, uint8_t *x, uint8_t *y, uint8_t *ww, uint8_t *hh) {
    const os9_win_overlay_t *root = os9_win_overlay(w, 0u);
    *x  = (root != NULL) ? root->win_x : w->win_x;
    *y  = (root != NULL) ? root->win_y : w->win_y;
    *ww = (root != NULL) ? root->win_w : w->win_w;
    *hh = (root != NULL) ? root->win_h : w->win_h;
}

/* Take `w` off its screen: to one of its own, blank, if there are others on it,
 * and else the screen's pixels are freed. */
static void leave_screen(os9_win_t *w) {
    if (w->scr->refs > 1u) {
        os9_win_screen_t *own = w->mgr->screens;
        while (own->refs != 0u) own++; /* the one shared leaves one over */
        w->scr->refs--;
        *own      = *w->scr;           /* the palette and border, as they were */
        own->refs = 1u;
        memset(&own->gfx, 0, sizeof(own->gfx));
        own->text.vram = NULL;         /* the others' still */
        w->scr      = own;
        w->text.scr = &own->text;
    }
    os9_gfx_surface_free(&w->scr->gfx, w->mgr->mem);
    w->gfx = w->scr->gfx;
    if (w->scr->text.vram != NULL) {   /* a program may have it mapped yet */
        w->scr->text.vram = NULL;
        os9_mem_release(w->mgr->mem, w->scr->text_blk);
    }
}

static void join_screen(os9_win_t *w, os9_win_screen_t *on) {
    leave_screen(w);
    w->scr->refs = 0u;
    w->scr       = on;
    w->text.scr  = &on->text;
    w->gfx       = on->gfx;
    on->refs++;
    if (on == os9_win_active(w->mgr)->scr) w->has_unread = false;
}

/* A window that goes on a screen may not overlap a protected one there
 * (grfdrv.asm L01FB). Overlays do not count. */
static bool fits_on_screen(const os9_win_t *w, const os9_win_screen_t *on,
                           uint8_t x, uint8_t y, uint8_t ww, uint8_t hh) {
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        const os9_win_t *o = &w->mgr->wins[i];
        if (o == w || o->scr != on || !o->defined || !o->dw_prot) continue;
        uint8_t ox, oy, ow, oh;
        root_rect(o, &ox, &oy, &ow, &oh);
        if (x < ox + ow && ox < x + ww && y < oy + oh && oy < y + hh) return false;
    }
    return true;
}

/* `on` is the screen to share, of type `sty`, or NULL for a new one. */
static uint8_t define_window_locked(os9_win_t *w, uint8_t sty, os9_win_screen_t *on,
                                    uint8_t cpx, uint8_t cpy,
                                    uint8_t szx, uint8_t szy,
                                    uint8_t fcol, uint8_t bcol, uint8_t border,
                                    bool explicit_dw) {
    const os9_sty_info_t *info = os9_sty_lookup(sty);
    if (info == NULL) {
        return OS9_E_IWDEF;
    }

    uint8_t max_cols = info->cols;
    uint8_t max_rows = (on != NULL) ? on->rows
                                    : effective_text_rows(w->mgr, sty, info->rows);
    /* CoCo 3 graphics screens become 25 rows (200 lines) when the window needs
     * them, else 24 (grfdrv.asm L01E0); Multi-Vue's gshell opens 40x25. */
    if (on == NULL && info->is_gfx && !info->is_native &&
        (unsigned)cpy + szy == OS9_COCO3_MAX_ROWS) {
        max_rows = OS9_COCO3_MAX_ROWS;
    }

    if (szx == 0u || szy == 0u) {
        return OS9_E_IWDEF;
    }
    /* Tolerate 25-row CoCo 3 scripts on 24-row CoCo 3 text modes and 32-row scripts
     * when the 10 px status bar trims native text to 31 rows. A graphics screen of 24
     * rows has no 25th (grfdrv.asm L01C8). */
    if (szy == 25u && max_rows == 24u && cpy == 0u && !info->is_gfx) szy = 24u;
    if ((unsigned)cpy + szy == 32u && max_rows == 31u && szy > 1u) szy--;

    if ((unsigned)cpx + szx > max_cols || (unsigned)cpy + szy > max_rows) {
        return OS9_E_ICOORD; /* grfdrv.asm L01C8 */
    }
    if (on != NULL && !fits_on_screen(w, on, cpx, cpy, szx, szy)) {
        return OS9_E_IWDEF;
    }

    /* Release any previous screen & overlays. */
    while (w->overlay_depth > 0u) {
        os9_win_overlay_t *ov = ov_at(w, --w->overlay_depth);
        if (ov->saved) os9_gp_kill(&w->mgr->gp, w->mgr->mem, ov->save_grp, ov->save_buf);
        ov->active = false;
    }

    if (on != NULL) {
        join_screen(w, on);
    } else {
        leave_screen(w);
        if (info->is_gfx) {
            if (!os9_gfx_surface_alloc(&w->scr->gfx, w->mgr->mem, sty, max_rows)) {
                return OS9_E_NORAM;
            }
            w->gfx = w->scr->gfx;
        }
        w->scr->rows              = max_rows;
        w->scr->border_idx        = border;
        w->scr->border_rgb_custom = false;
        w->scr->text.border       = (uint8_t)(border & 0x0Fu);
        apply_default_palette(w, info->is_native);
        w->scr->border_rgb565     = w->scr->pal256[border];
    }

    w->defined           = true;
    w->explicit_dw       = explicit_dw;
    w->sty               = sty;
    w->is_gfx            = info->is_gfx;
    w->scale_on          = info->default_scale;
    w->dw_prot           = true;
    w->tchar_opaque      = true;
    w->bold              = false;
    w->prop              = false;
    w->logic             = OS9_LSET_NONE;
    w->full_cols         = max_cols;
    w->full_rows         = max_rows;
    w->win_x             = cpx;
    w->win_y             = cpy;
    w->win_w             = szx;
    w->win_h             = szy;
    w->cw_x              = cpx;
    w->cw_y              = cpy;
    w->cw_w              = szx;
    w->cw_h              = szy;
    w->win_cut           = false;
    w->cw_cut            = false;
    w->arg_x             = cpx;
    w->arg_y             = cpy;
    w->mv_wtype          = OS9_WT_NBOX;
    w->mv_owner_pid      = 0u;
    w->mv_desc_addr      = 0u;
    w->mv_fg             = fcol;
    w->mv_bg             = bcol;
    w->mv_nmenus         = 0u;
    w->mv_sbar_h         = 0u;
    w->mv_sbar_v         = 0u;
    w->pat_grp           = 0u;
    w->pat_buf           = 0u;
    w->font_grp          = 0u;
    w->font_buf          = 0u;
    w->gc_grp            = 0u;
    w->gc_buf            = 0u;
    w->gc_own_grp        = 0u;
    w->gc_own_buf        = 0u;
    w->kbd_mouse         = os9_win_active(w->mgr)->kbd_mouse; /* cowin.asm L03F9 */
    w->dp_x              = 0;
    w->dp_y              = 0;
    w->gfx_px            = 0u;
    w->gfx_cy            = 0u;
    w->text.reverse      = false;
    w->text.underline    = false;
    w->fg_idx            = fcol;
    w->bg_idx            = bcol;

    w->fg_rgb565     = w->scr->pal256[fcol];
    w->bg_rgb565     = w->scr->pal256[bcol];

    w->text.cursor_on = true;
    if (info->is_gfx) {
        update_gfx_y_offset(w);
        os9_gfx_surface_set_clip(&w->gfx,
                                 (uint16_t)(cpx * info->cell_w),
                                 (uint16_t)(cpy * info->cell_h),
                                 (uint16_t)((cpx + szx) * info->cell_w),
                                 (uint16_t)((cpy + szy) * info->cell_h));
        os9_gfx_surface_clear(&w->gfx, active_bg_color(w), on != NULL);
    } else {
        const os9_font_t *f = font_for_sty(sty);
        if (on != NULL) { /* or the cells new to this window would be cleared */
            w->text.cols = max_cols;
            w->text.rows = max_rows;
        }
        os9_cfb_set_geometry(&w->text, f, max_cols, max_rows);
        w->text.fg        = 0u; /* what no window covers (grfdrv.asm L0335) */
        w->text.bg        = (uint8_t)(bcol & 0x0Fu);
        if (on == NULL) os9_cfb_clear_all(&w->text);
        w->text.fg        = (uint8_t)(fcol & 0x0Fu);
        w->text.reverse   = false;
        w->text.underline = false;
        w->text.blink     = false;
        (void)os9_cfb_set_cwarea(&w->text, cpx, cpy, szx, szy);
        os9_cfb_clear(&w->text);
    }

    sync_scf_geometry(w);
    if (w->win_id == w->mgr->active_win) {
        w->mgr->panel_dirty = true;
    }
    w->mgr->status_dirty = true;
    return OS9_E_OK;
}

/* Take a VDG device's graphics screens from it, for the caller to release. */
static void vdg_take_graphics_locked(os9_win_t *w, uint16_t blk[OS9_VDG_GFX_BUFS]) {
    w->vdg.gfx.pix  = NULL;
    w->vdg_view.pix = NULL;
    for (unsigned i = 0; i < OS9_VDG_GFX_BUFS; i++) {
        blk[i]            = w->is_vdg ? w->vdg_gfx_blk[i] : OS9_DAT_FREE;
        w->vdg_gfx_blk[i] = OS9_DAT_FREE;
    }
}

static void vdg_release(os9_win_mgr_t *mgr, const uint16_t blk[OS9_VDG_GFX_BUFS]) {
    for (unsigned i = 0; i < OS9_VDG_GFX_BUFS; i++) {
        if (blk[i] != OS9_DAT_FREE) os9_mem_release(mgr->mem, blk[i]);
    }
}

/* A VDG screen, in a block of its own that SS.AlfaS can map. To the rest of the manager
 * it is a text window of 32x16; with no memory it stays undefined, and is tried again. */
static void define_vdg(os9_win_t *w) {
    os9_mem_t *mem = w->mgr->mem;
    uint16_t   blk = (mem != NULL) ? os9_mem_alloc(mem, OS9_BLK_VID_RAM, true) : OS9_DAT_FREE;
    if (blk == OS9_DAT_FREE) return;
    mgr_lock(w->mgr);
    w->vdg_blk = blk;
    for (unsigned i = 0; i < OS9_VDG_GFX_BUFS; i++) w->vdg_gfx_blk[i] = OS9_DAT_FREE;
    os9_vdg_init(&w->vdg, os9_mem_ptr(mem, blk),
                 (w->scf.default_opts[OS9_SCF_PAR] & OS9_PAR_LOWER) != 0u);
    (void)define_window_locked(w, OS9_STY_TXT_40, NULL, 0u, 0u, OS9_VDG_COLS, OS9_VDG_ROWS,
                               0u, 0u, 0u, false);
    vdg_default_palette(w);
    mgr_unlock(w->mgr);
}

static void auto_define_if_needed(os9_win_t *w) {
    if (w->defined) return;
    if (w->is_vdg) {
        define_vdg(w);
        return;
    }
    const os9_sty_info_t *info = os9_sty_lookup(w->mgr->default_sty);
    if (info == NULL) {
        info = os9_sty_lookup(OS9_STY_PC_64X32);
    }
    uint8_t rows = effective_text_rows(w->mgr, info->sty, info->rows);
    uint8_t fcol = info->is_native ? 15u : 0u;
    uint8_t bcol = info->is_native ? 0u  : 1u;
    mgr_lock(w->mgr);
    (void)define_window_locked(w, info->sty, NULL, 0u, 0u, info->cols, rows,
                               fcol, bcol, bcol, false);
    mgr_unlock(w->mgr);
}

/* Set the working area in screen cells (no window-relative checks). */
static uint8_t apply_cwarea(os9_win_t *w, uint8_t x, uint8_t y, uint8_t ww, uint8_t hh) {
    if (!w->defined) return OS9_E_WUNDEF;
    if (ww == 0u || hh == 0u) return OS9_E_ICOORD;
    if (!w->is_gfx &&
        ((unsigned)x + ww > w->full_cols || (unsigned)y + hh > w->full_rows)) {
        return OS9_E_ICOORD;
    }
    w->cw_x   = x;
    w->cw_y   = y;
    w->cw_w   = ww;
    w->cw_h   = hh;
    w->cw_cut = false;
    w->arg_x  = (uint8_t)(x - w->win_x);
    w->arg_y  = (uint8_t)(y - w->win_y);
    w->gfx_px = 0u;
    w->gfx_cy = 0u;
    w->dp_x   = 0;
    w->dp_y   = 0;

    if (w->is_gfx) {
        const os9_sty_info_t *info = os9_sty_lookup(w->sty);
        uint8_t cw = info ? info->cell_w : 8u;
        uint8_t ch = info ? info->cell_h : 8u;
        os9_gfx_surface_set_clip(&w->gfx,
                                 (uint16_t)(x * cw),
                                 (uint16_t)(y * ch),
                                 (uint16_t)((x + ww) * cw),
                                 (uint16_t)((y + hh) * ch));
    } else {
        (void)os9_cfb_set_cwarea(&w->text, x, y, ww, hh);
    }
    sync_scf_geometry(w);
    return OS9_E_OK;
}

/* ---- Graphics Surface Text Output ------------------------------------- */

#define GFX_GLYPH_H 8u /* every CoCo 3 gfx font is 8 lines high */

/* Find a user-loaded 6x8/8x8 font GP buffer (grfdrv.asm L064A). */
static const os9_gp_buf_t *gfx_find_font(const os9_win_mgr_t *mgr, uint8_t grp, uint8_t buf) {
    const os9_gp_buf_t *b = gp_named(mgr, grp, buf);
    if (b == NULL || b->data == NULL || b->bpp != 1u || b->stride != 1u ||
        (b->width != 6u && b->width != 8u)) {
        return NULL;
    }
    return b;
}

/* Stand-ins for the two Grp.Fnt 3 gadgets used when SYS/stdfonts is not merged. */
static const uint8_t k_glyph_close[GFX_GLYPH_H] = {
    0x00u, 0x7Eu, 0x42u, 0x5Au, 0x5Au, 0x42u, 0x7Eu, 0x00u
};
static const uint8_t k_glyph_tandy[GFX_GLYPH_H] = {
    0x00u, 0x7Eu, 0x24u, 0x18u, 0x18u, 0x24u, 0x7Eu, 0x00u
};

/* What is shown for a character the font does not have (grfdrv.asm L0FFA). */
static void gfx_no_glyph(uint8_t rows[GFX_GLYPH_H]) {
    memset(rows, 0, GFX_GLYPH_H);
    rows[6] = 0x10u;
}

/* Fetch the MSB-aligned 8-line glyph for `ch`. Fonts merged by the user
 * (SYS/stdfonts) win; otherwise the built-in PicoCalc fonts are cropped. */
static uint8_t gfx_glyph(const os9_win_mgr_t *mgr, uint8_t grp, uint8_t buf,
                         uint8_t ch, uint8_t rows[GFX_GLYPH_H]) {
    const os9_gp_buf_t *b = gfx_find_font(mgr, grp, buf);
    if (b != NULL && b->data_bytes == 0x700u) { /* 224 characters (grfdrv.asm txt.fixa) */
        if (ch >= 0xE0u) ch = (uint8_t)(ch - 0xE0u);
    } else {
        ch = os9_cfb_high_char(ch);
    }
    if (b != NULL) {
        uint32_t off = (uint32_t)ch * GFX_GLYPH_H;
        if (off + GFX_GLYPH_H <= b->data_bytes) {
            memcpy(rows, &b->data[off], GFX_GLYPH_H);
        } else {
            gfx_no_glyph(rows);
        }
        return (uint8_t)b->width;
    }
    if (grp == 0xC8u && buf == 0x03u) {
        memset(rows, 0, GFX_GLYPH_H);
        if (ch == 0x06u) memcpy(rows, k_glyph_close, GFX_GLYPH_H);
        if (ch == 0x0Au) memcpy(rows, k_glyph_tandy, GFX_GLYPH_H);
        return 8u;
    }
    const os9_font_t *f = (grp == 0xC8u && buf == 0x02u) ? &os9_font_6x10 : &os9_font_8x10;
    uint8_t shift = (uint8_t)(8u - f->width);
    memset(rows, 0, GFX_GLYPH_H);
    if (ch < f->count) {
        const uint8_t *g = &f->glyphs[(unsigned)ch * f->height];
        for (unsigned r = 0u; r < GFX_GLYPH_H; r++) {
            rows[r] = (uint8_t)(g[r] << shift);
        }
        if (g[8] != 0u) { /* keep the bottom stroke of descenders */
            rows[7] = (uint8_t)(g[8] << shift);
        }
    } else {
        gfx_no_glyph(rows);
    }
    return f->width;
}

static void gfx_active_font_id(const os9_win_t *w, uint8_t *grp, uint8_t *buf) {
    *grp = (w->font_grp != 0u) ? w->font_grp : 0xC8u; /* Grp.Fnt  */
    *buf = (w->font_grp != 0u) ? w->font_buf : 0x01u; /* Fnt.S8x8 */
}

static bool gfx_is_native(const os9_win_t *w) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    return info == NULL || info->is_native;
}

/* Built-in font for the native PicoCalc gfx modes (8x10 cells). */
static const os9_font_t *gfx_native_font(const os9_win_t *w) {
    /* OS-9 Grp.Fnt ($C8) Buf 2 = Fnt.S6x8 (6x8 small font used by Multi-Vue). */
    if (w->font_grp == 0xC8u && w->font_buf == 0x02u) {
        return &os9_font_6x10;
    }
    return &os9_font_8x10;
}

static uint8_t gfx_font_width(const os9_win_t *w) {
    if (gfx_is_native(w)) {
        return gfx_native_font(w)->width;
    }
    uint8_t grp, buf;
    gfx_active_font_id(w, &grp, &buf);
    const os9_gp_buf_t *b = gfx_find_font(w->mgr, grp, buf);
    if (b != NULL) return (uint8_t)b->width;
    return (grp == 0xC8u && buf == 0x02u) ? 6u : 8u;
}

static uint16_t gfx_clip_w(const os9_win_t *w) {
    return (w->gfx.clip_x1 > w->gfx.clip_x0)
               ? (uint16_t)(w->gfx.clip_x1 - w->gfx.clip_x0) : 0u;
}

static void gfx_text_newline(os9_win_t *w) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    uint8_t ch = info ? info->cell_h : 8u;
    w->gfx_px = 0u;
    if ((uint8_t)(w->gfx_cy + 1u) < w->cw_h) {
        w->gfx_cy++;
    } else {
        os9_gfx_scroll_clip(&w->gfx, 0u, (int16_t)-(int16_t)ch, active_bg_color(w));
    }
}

bool os9_win_gfx_cursor(const os9_win_mgr_t *mgr, os9_gfx_cursor_t *out) {
    const os9_win_t *w = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    if (!w->defined || !w->is_gfx || !w->text.cursor_on || ascrn_shown(w)) return false;
    /* CoWin's menu is an overlay of its own, with no cursor (cowin.asm L181D). */
    if (mgr->mv_dd.active && mgr->mv_dd.win_id == w->win_id) return false;
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    out->w = gfx_font_width(w);
    out->h = info ? info->cell_h : 8u;
    out->x = (int32_t)w->gfx.clip_x0 + (int32_t)w->gfx_px;
    out->y = (int32_t)w->gfx.clip_y0 + (int32_t)w->gfx_cy * out->h;
    return true;
}

/* Advance the text cursor by one `cell_w`-pixel cell (grfdrv.asm L121A). */
static void gfx_advance(os9_win_t *w, uint8_t cell_w) {
    w->gfx_px = (uint16_t)(w->gfx_px + cell_w);
    if ((unsigned)w->gfx_px + cell_w > gfx_clip_w(w)) {
        gfx_text_newline(w);
    }
}

/* PropSw: flush the glyph left and return its width, with a blank column after it
 * (grfdrv.asm L106D). One with a blank column in the middle ends there. */
static uint8_t gfx_make_prop(uint8_t rows[GFX_GLYPH_H], uint8_t cell_w, bool bold) {
    uint8_t merged = 0u;
    for (unsigned r = 0u; r < GFX_GLYPH_H; r++) {
        merged |= rows[r];
        if (bold) rows[r] |= (uint8_t)(rows[r] >> 1); /* before it moves, not counted */
    }
    if (merged == 0u) return (uint8_t)(cell_w / 2u);
    uint8_t lead = 0u;
    while ((merged & 0x80u) == 0u) {
        merged = (uint8_t)(merged << 1);
        lead++;
    }
    if (lead > 6u) lead = 6u; /* it has no more shifts than that (L10C9) */
    for (unsigned r = 0u; r < GFX_GLYPH_H; r++) rows[r] = (uint8_t)(rows[r] << lead);
    uint8_t span = 0u;
    while ((merged & 0x80u) != 0u) {
        merged = (uint8_t)(merged << 1);
        span++;
    }
    return (uint8_t)(span + 1u);
}

static void gfx_put_printable(os9_win_t *w, uint8_t ch) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    uint8_t cell_h = info ? info->cell_h : 8u;
    int32_t px = (int32_t)w->gfx.clip_x0 + (int32_t)w->gfx_px;
    int32_t py = (int32_t)w->gfx.clip_y0 + (int32_t)w->gfx_cy * cell_h;

    uint16_t fg = w->text.reverse ? active_bg_color(w) : active_fg_color(w);
    uint16_t bg = w->text.reverse ? active_fg_color(w) : active_bg_color(w);

    if (gfx_is_native(w)) {
        const os9_font_t *f = gfx_native_font(w);
        ch = os9_cfb_high_char(ch);
        if (ch >= f->count) ch = '.';
        os9_gfx_draw_char(&w->gfx, px, py, f, ch, fg, bg,
                          w->tchar_opaque, w->bold, w->text.underline);
        gfx_advance(w, f->width);
        return;
    }

    uint8_t grp, buf, rows[GFX_GLYPH_H];
    gfx_active_font_id(w, &grp, &buf);
    uint8_t cell_w = gfx_glyph(w->mgr, grp, buf, ch, rows);
    if (w->prop) {
        cell_w = gfx_make_prop(rows, cell_w, w->bold);
    }
    os9_gfx_draw_glyph(&w->gfx, px, py, rows, cell_w, GFX_GLYPH_H, fg, bg,
                       w->tchar_opaque, w->bold && !w->prop, w->text.underline);
    gfx_advance(w, cell_w);
}

static void gfx_ctrl(os9_win_t *w, uint8_t ch) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    uint8_t cell_w = gfx_font_width(w);
    uint8_t cell_h = info ? info->cell_h : 8u;

    switch (ch) {
    case 0x01u: /* Home */
        w->gfx_px = 0u;
        w->gfx_cy = 0u;
        break;
    case 0x03u: /* ErLine: the cursor stays (grfdrv.asm L1352) */
        os9_gfx_bar(&w->gfx,
                    (int32_t)w->gfx.clip_x0,
                    (int32_t)w->gfx.clip_y0 + (int32_t)w->gfx_cy * cell_h,
                    (int32_t)w->gfx.clip_x1 - 1,
                    (int32_t)w->gfx.clip_y0 + (int32_t)(w->gfx_cy + 1u) * cell_h - 1,
                    OS9_GFX_PLAIN(active_bg_color(w)));
        break;
    case 0x04u: /* ErEOLine */
        os9_gfx_bar(&w->gfx,
                    (int32_t)w->gfx.clip_x0 + (int32_t)w->gfx_px,
                    (int32_t)w->gfx.clip_y0 + (int32_t)w->gfx_cy * cell_h,
                    (int32_t)w->gfx.clip_x1 - 1,
                    (int32_t)w->gfx.clip_y0 + (int32_t)(w->gfx_cy + 1u) * cell_h - 1,
                    OS9_GFX_PLAIN(active_bg_color(w)));
        break;
    case 0x06u: /* CurRgt */
        gfx_advance(w, cell_w);
        break;
    case 0x07u: /* Bell */
        if (w->mgr->on_bell != NULL) {
            w->mgr->on_bell(w->mgr->bell_ctx);
        }
        break;
    case 0x08u: /* CurLft */
        if (w->gfx_px >= cell_w) {
            w->gfx_px = (uint16_t)(w->gfx_px - cell_w);
        } else if (w->gfx_cy > 0u) { /* to the end of the line above (L11F9) */
            w->gfx_px = (gfx_clip_w(w) > cell_w) ? (uint16_t)(gfx_clip_w(w) - cell_w) : 0u;
            w->gfx_cy--;
        } else {
            w->gfx_px = 0u;
        }
        break;
    case 0x09u: /* CurUp */
        if (w->gfx_cy > 0u) w->gfx_cy--;
        break;
    case 0x0Au: /* LF */
        if ((uint8_t)(w->gfx_cy + 1u) < w->cw_h) {
            w->gfx_cy++;
        } else {
            os9_gfx_scroll_clip(&w->gfx, 0u, (int16_t)-(int16_t)cell_h, active_bg_color(w));
        }
        break;
    case 0x0Bu: /* ErEOScrn */
        gfx_ctrl(w, 0x04u);
        if ((uint8_t)(w->gfx_cy + 1u) < w->cw_h) {
            os9_gfx_bar(&w->gfx,
                        (int32_t)w->gfx.clip_x0,
                        (int32_t)w->gfx.clip_y0 + (int32_t)(w->gfx_cy + 1u) * cell_h,
                        (int32_t)w->gfx.clip_x1 - 1,
                        (int32_t)w->gfx.clip_y1 - 1,
                        OS9_GFX_PLAIN(active_bg_color(w)));
        }
        break;
    case 0x0Cu: /* Clear */
        os9_gfx_surface_clear(&w->gfx, active_bg_color(w), true);
        w->gfx_px = 0u;
        w->gfx_cy = 0u;
        break;
    case 0x0Du: /* CR */
        w->gfx_px = 0u;
        break;
    default:
        break;
    }
}

/* $1F $30 / $31: insert or delete a line at the cursor, which stays where it
 * is (grfdrv.asm L1291, L12C5). */
static void gfx_insdel_line(os9_win_t *w, bool insert) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    int16_t cell_h = (int16_t)(info ? info->cell_h : 8u);
    os9_gfx_scroll_clip(&w->gfx, (uint16_t)(w->gfx.clip_y0 + w->gfx_cy * cell_h),
                        insert ? cell_h : (int16_t)-cell_h, active_bg_color(w));
}

/* ---- WindInt / GrfDrv $1B Escape Execution ---------------------------- */

static uint8_t exec_dwset(os9_win_t *w, const os9_proc_t *proc, uint8_t sty,
                          uint8_t cpx, uint8_t cpy,
                          uint8_t szx, uint8_t szy,
                          uint8_t fcol, uint8_t bcol, uint8_t border) {
    if (w->explicit_dw) {
        return OS9_E_WADEF;
    }
    os9_win_screen_t *on = NULL;
    if (sty == OS9_STY_CUR_PROC || sty == OS9_STY_CUR_DISP) {
        /* On the screen of the process's selected window, or the one displayed
         * (cowin.asm L075C). */
        os9_win_mgr_t *mgr = w->mgr;
        os9_win_t     *ref = os9_win_active(mgr);
        if (sty == OS9_STY_CUR_PROC && proc != NULL && mgr->selected_win != NULL) {
            ref = mgr->selected_win(mgr->selected_ctx, proc);
        }
        if (ref == NULL || !ref->defined) {
            return (sty == OS9_STY_CUR_PROC) ? OS9_E_IWDEF : OS9_E_WUNDEF;
        }
        if (ref->is_vdg) return OS9_E_IWDEF; /* no screen of CoWin's */
        /* A window that has not had its own DWSet may have it on its own screen. */
        if (ref != w) on = ref->scr;
        sty = ref->sty;
    }
    if (w->mgr->mv_dd.active && w->mgr->mv_dd.win_id == w->win_id) {
        mv_dd_finish(w->mgr, 0u, 0u, OS9_E_OK);
    }
    mgr_lock(w->mgr);
    uint8_t err = define_window_locked(w, sty, on, cpx, cpy, szx, szy,
                                       fcol, bcol, border, true);
    mgr_unlock(w->mgr);
    return err;
}

static uint8_t exec_owset(os9_win_t *w, const uint8_t *a) {
    auto_define_if_needed(w);
    /* CoWin takes a window table before GrfDrv looks at the rest (OWSet). */
    os9_win_overlay_t *ov = ov_alloc(w);
    if (ov == NULL) return OS9_E_TBLFUL;
    uint8_t save_sw = a[0];
    uint8_t cpx     = a[1];
    uint8_t cpy     = a[2];
    uint8_t szx     = a[3];
    uint8_t szy     = a[4];
    uint8_t fcol    = a[5];
    uint8_t bcol    = a[6];

    /* Size is checked against the root device window (grfdrv.asm L049D), but
     * the origin is the root's current working area (L04CC uses Wt.LStrt). */
    const os9_win_overlay_t *root = os9_win_overlay(w, 0u);
    uint8_t root_w = (root != NULL) ? root->win_w : w->win_w;
    uint8_t root_h = (root != NULL) ? root->win_h : w->win_h;
    if (szx == 0u || szy == 0u ||
        (unsigned)cpx + szx > root_w || (unsigned)cpy + szy > root_h) {
        return OS9_E_ICOORD;
    }
    cpx = (uint8_t)(cpx + ((root != NULL) ? root->cw_x : w->cw_x));
    cpy = (uint8_t)(cpy + ((root != NULL) ? root->cw_y : w->cw_y));
    if (cpx >= w->full_cols || cpy >= w->full_rows) {
        return OS9_E_ICOORD;
    }
    if (!w->is_gfx) {
        if ((unsigned)cpx + szx > w->full_cols) szx = (uint8_t)(w->full_cols - cpx);
        if ((unsigned)cpy + szy > w->full_rows) szy = (uint8_t)(w->full_rows - cpy);
    }

    memset(ov, 0, sizeof(*ov));
    ov->saved        = (save_sw != 0u);
    ov->ov_x         = cpx;
    ov->ov_y         = cpy;
    ov->win_x        = w->win_x;
    ov->win_y        = w->win_y;
    ov->win_w        = w->win_w;
    ov->win_h        = w->win_h;
    ov->cw_x         = w->cw_x;
    ov->cw_y         = w->cw_y;
    ov->cw_w         = w->cw_w;
    ov->cw_h         = w->cw_h;
    ov->win_cut      = w->win_cut;
    ov->cw_cut       = w->cw_cut;
    ov->arg_x        = w->arg_x;
    ov->arg_y        = w->arg_y;
    ov->cx           = w->is_gfx ? w->gfx_px : (uint16_t)(w->text.cx - w->text.cw_x);
    ov->cy           = w->is_gfx ? w->gfx_cy : (uint8_t)(w->text.cy - w->text.cw_y);
    ov->fg           = w->fg_idx;
    ov->bg           = w->bg_idx;
    ov->font_grp     = w->font_grp;
    ov->font_buf     = w->font_buf;
    ov->pat_grp      = w->pat_grp;
    ov->pat_buf      = w->pat_buf;
    ov->gc_grp       = w->gc_grp;
    ov->gc_buf       = w->gc_buf;
    ov->logic        = w->logic;
    ov->scale_on     = w->scale_on;
    ov->tchar_opaque = w->tchar_opaque;
    ov->bold         = w->bold;
    ov->prop         = w->prop;
    ov->reverse      = w->text.reverse;
    ov->underline    = w->text.underline;
    ov->blink        = w->text.blink;
    ov->cursor_on    = w->text.cursor_on;
    ov->dp_x         = w->dp_x;
    ov->dp_y         = w->dp_y;
    ov->mv_wtype     = w->mv_wtype;
    ov->mv_owner_pid = w->mv_owner_pid;
    ov->mv_fg        = w->mv_fg;
    ov->mv_bg        = w->mv_bg;
    ov->mv_sbar_h    = w->mv_sbar_h;
    ov->mv_sbar_v    = w->mv_sbar_v;
    ov->mv_desc_addr = w->mv_desc_addr;
    ov->mv_nmenus    = w->mv_nmenus;
    memcpy(ov->mv_menus, w->mv_menus, sizeof(w->mv_menus));

    if (ov->saved) {
        /* Without room for what is underneath there is no overlay (L046A). */
        uint8_t err;
        ov->save_grp = GRP_OWN;
        ov->save_buf = (uint8_t)(ov - w->mgr->ov_pool + 1);
        if (w->is_gfx) {
            const os9_sty_info_t *info = os9_sty_lookup(w->sty);
            uint8_t cw = info ? info->cell_w : 8u;
            uint8_t ch = info ? info->cell_h : 8u;
            err = get_block(w, ov->save_grp, ov->save_buf,
                            (int32_t)cpx * cw, (int32_t)cpy * ch,
                            (uint16_t)(szx * cw), (uint16_t)(szy * ch));
        } else {
            os9_gp_buf_t *b = NULL;
            mgr_lock(w->mgr);
            err = os9_gp_def(&w->mgr->gp, w->mgr->mem, ov->save_grp, ov->save_buf,
                             os9_cfb_rect_bytes(szx, szy), &b);
            if (err == OS9_E_OK) {
                b->width  = szx;
                b->height = szy;
            }
            mgr_unlock(w->mgr);
            if (err == OS9_E_OK) {
                os9_cfb_take_vram(&w->text);
                os9_cfb_save_rect(&w->text, cpx, cpy, szx, szy, b->data);
            }
        }
        if (err != OS9_E_OK) {
            return err;
        }
    }

    mgr_lock(w->mgr);
    w->overlay_depth++;
    w->win_x        = cpx;
    w->win_y        = cpy;
    w->win_w        = szx;
    w->win_h        = szy;
    w->win_cut      = false;
    w->mv_wtype     = OS9_WT_NBOX;
    w->mv_owner_pid = 0u;
    w->mv_fg        = fcol;
    w->mv_bg        = bcol;
    w->mv_sbar_h    = 0u;
    w->mv_sbar_v    = 0u;
    w->mv_desc_addr = 0u;
    w->mv_nmenus    = 0u;
    w->fg_idx = fcol;
    w->bg_idx = bcol;
    w->fg_rgb565 = w->scr->pal256[fcol];
    w->bg_rgb565 = w->scr->pal256[bcol];
    if (!w->is_gfx) {
        w->text.fg = (uint8_t)(fcol & 0x0Fu);
        w->text.bg = (uint8_t)(bcol & 0x0Fu);
    }

    uint8_t err = apply_cwarea(w, cpx, cpy, szx, szy);
    if (err != OS9_E_OK) w->overlay_depth--;
    else                 ov->active = true;
    w->arg_x = a[1];
    w->arg_y = a[2];
    mgr_unlock(w->mgr);
    if (err != OS9_E_OK) return err;
    /* The overlay is only cleared when its save switch is on (L046A). */
    if (save_sw != 0u) {
        if (w->is_gfx) {
            os9_gfx_surface_clear(&w->gfx, active_bg_color(w), true);
        } else {
            os9_cfb_clear(&w->text);
        }
    }
    return OS9_E_OK;
}

static uint8_t exec_owend(os9_win_t *w) {
    if (!w->defined) return OS9_E_WUNDEF;
    if (w->overlay_depth == 0u) return OS9_E_IWDEF;

    w->overlay_depth--;
    os9_win_overlay_t *ov = ov_at(w, w->overlay_depth);

    if (ov->saved && w->is_gfx && w->gfx.allocated && ov->save_grp != 0u) {
        const os9_sty_info_t *info = os9_sty_lookup(w->sty);
        uint8_t cw = info ? info->cell_w : 8u;
        uint8_t ch = info ? info->cell_h : 8u;
        uint16_t rx = (uint16_t)(ov->ov_x * cw);
        uint16_t ry = (uint16_t)(ov->ov_y * ch);
        /* Through the whole surface, so that all of it goes back. */
        os9_gfx_surface_t whole = w->gfx;
        whole.dirty_bands = 0u;
        os9_gfx_surface_set_clip(&whole, 0u, 0u, whole.width, whole.height);
        (void)os9_gp_putblk(&w->mgr->gp, &whole,
                            ov->save_grp, ov->save_buf,
                            (int32_t)rx, (int32_t)ry, NULL, OS9_LSET_NONE);
        os9_gfx_surface_mark_rows(&w->gfx, ry, (int32_t)ry + w->win_h * ch - 1);
    }
    if (ov->saved && !w->is_gfx) {
        const os9_gp_buf_t *b = os9_gp_find(&w->mgr->gp, ov->save_grp, ov->save_buf);
        if (b != NULL) {
            os9_cfb_restore_rect(&w->text, ov->ov_x, ov->ov_y,
                                 (uint8_t)b->width, (uint8_t)b->height, b->data);
        }
    }
    mgr_lock(w->mgr);
    if (ov->saved) (void)os9_gp_kill(&w->mgr->gp, w->mgr->mem, ov->save_grp, ov->save_buf);
    w->win_x        = ov->win_x;
    w->win_y        = ov->win_y;
    w->win_w        = ov->win_w;
    w->win_h        = ov->win_h;
    w->win_cut      = ov->win_cut;
    w->font_grp     = ov->font_grp;
    w->font_buf     = ov->font_buf;
    w->pat_grp      = ov->pat_grp;
    w->pat_buf      = ov->pat_buf;
    show_pointer(w, ov->gc_grp, ov->gc_buf);
    w->logic        = ov->logic;
    w->scale_on     = ov->scale_on;
    w->tchar_opaque = ov->tchar_opaque;
    w->bold         = ov->bold;
    w->prop         = ov->prop;
    w->text.reverse   = ov->reverse;
    w->text.underline = ov->underline;
    w->text.blink     = ov->blink;
    w->text.cursor_on = ov->cursor_on;
    w->dp_x         = ov->dp_x;
    w->dp_y         = ov->dp_y;
    w->mv_wtype     = ov->mv_wtype;
    w->mv_owner_pid = ov->mv_owner_pid;
    w->mv_fg        = ov->mv_fg;
    w->mv_bg        = ov->mv_bg;
    w->mv_sbar_h    = ov->mv_sbar_h;
    w->mv_sbar_v    = ov->mv_sbar_v;
    w->mv_desc_addr = ov->mv_desc_addr;
    w->mv_nmenus    = ov->mv_nmenus;
    memcpy(w->mv_menus, ov->mv_menus, sizeof(w->mv_menus));
    (void)apply_cwarea(w, ov->cw_x, ov->cw_y, ov->cw_w, ov->cw_h);
    w->cw_cut = ov->cw_cut;
    w->arg_x = ov->arg_x;
    w->arg_y = ov->arg_y;

    w->fg_idx = ov->fg;
    w->bg_idx = ov->bg;
    w->fg_rgb565 = w->scr->pal256[ov->fg];
    w->bg_rgb565 = w->scr->pal256[ov->bg];
    if (w->is_gfx) {
        w->gfx_px = ov->cx;
        w->gfx_cy = ov->cy;
    } else {
        w->text.fg = (uint8_t)(ov->fg & 0x0Fu);
        w->text.bg = (uint8_t)(ov->bg & 0x0Fu);
        os9_cfb_goto(&w->text, (uint8_t)ov->cx, ov->cy);
    }
    ov->active = false;
    mgr_unlock(w->mgr);
    return OS9_E_OK;
}

/* CWArea ($1B $25): coordinates are relative to the current device or overlay
 * window and limited by its Multi-Vue frame (cowin.asm CWArea, L05CB-L0606). */
static uint8_t exec_cwarea(os9_win_t *w, uint8_t x, uint8_t y, uint8_t ww, uint8_t hh) {
    unsigned min_x = 0u, min_y = 0u;
    unsigned max_w = w->win_w, max_h = w->win_h;
    switch (w->mv_wtype) {
    case OS9_WT_NBOX:
        break;
    case OS9_WT_FWIN:
        min_y = 1u;
        max_h = (max_h > 1u) ? max_h - 1u : 0u;
        break;
    case OS9_WT_FSWIN:
        min_y = 1u;
        max_w = (max_w > 1u) ? max_w - 1u : 0u;
        max_h = (max_h > 2u) ? max_h - 2u : 0u;
        break;
    default:
        min_x = 1u;
        min_y = 1u;
        max_w = (max_w > 2u) ? max_w - 2u : 0u;
        max_h = (max_h > 2u) ? max_h - 2u : 0u;
        break;
    }
    if (ww == 0u || hh == 0u || x < min_x || y < min_y || ww > max_w || hh > max_h ||
        (unsigned)x + ww > w->win_w || (unsigned)y + hh > w->win_h) {
        return OS9_E_ICOORD;
    }
    mgr_lock(w->mgr);
    uint8_t err = apply_cwarea(w, (uint8_t)(w->win_x + x), (uint8_t)(w->win_y + y), ww, hh);
    mgr_unlock(w->mgr);
    return err;
}

static uint8_t exec_dwend(os9_win_t *w) {
    if (!w->defined) return OS9_E_WUNDEF;
    if (w->mgr->mv_dd.active && w->mgr->mv_dd.win_id == w->win_id) {
        mv_dd_finish(w->mgr, 0u, 0u, OS9_E_OK);
    }
    while (w->overlay_depth > 0u) {
        (void)exec_owend(w);
    }
    const os9_win_screen_t *old = w->scr;
    mgr_lock(w->mgr);
    if (old->refs > 1u) {
        /* What is left behind is blank, in colour 0: GrfDrv means the screen's
         * background, St.Back, but never sets it (grfdrv.asm L03F4). */
        w->bg_idx    = 0u;
        w->bg_rgb565 = w->scr->pal256[0];
        w->text.bg   = 0u;
        (void)apply_cwarea(w, w->win_x, w->win_y, w->win_w, w->win_h);
        if (w->is_gfx) os9_gfx_surface_clear(&w->gfx, active_bg_color(w), true);
        else           os9_cfb_clear(&w->text);
    }
    leave_screen(w);
    const uint16_t vdg_blk = w->is_vdg ? w->vdg_blk : OS9_DAT_FREE;
    uint16_t       gfx_blk[OS9_VDG_GFX_BUFS];
    vdg_take_graphics_locked(w, gfx_blk);
    w->is_vdg      = false;
    w->vdg.scr     = NULL;
    w->defined     = false;
    w->explicit_dw = false;
    w->is_gfx      = false;
    w->has_unread  = false;
    w->esc_state   = WESC_IDLE;
    w->gpload_buf  = NULL;
    w->gpload_rem  = 0u;
    w->gpload_pos  = 0u;
    /* /term (window 0) falls back to default text mode if DWEnd'd while active. */
    if (w->win_id == 0u) {
        const os9_sty_info_t *info = os9_sty_lookup(w->mgr->default_sty);
        if (info != NULL) {
            uint8_t rows = effective_text_rows(w->mgr, info->sty, info->rows);
            (void)define_window_locked(w, info->sty, NULL, 0u, 0u, info->cols, rows,
                                       15u, 0u, 0u, false);
        }
    }
    w->mgr->panel_dirty  = true;
    w->mgr->status_dirty = true;
    mgr_unlock(w->mgr);
    if (vdg_blk != OS9_DAT_FREE) os9_mem_release(w->mgr->mem, vdg_blk);
    vdg_release(w->mgr, gfx_blk);
    /* The screen goes on being displayed while there are windows on it. */
    for (uint8_t i = 0u; i < OS9_MAX_WINDOWS && !w->defined; i++) {
        if (w->win_id == w->mgr->active_win && w->mgr->wins[i].defined &&
            w->mgr->wins[i].scr == old) {
            (void)os9_win_select(w->mgr, i);
        }
    }
    return OS9_E_OK;
}

static uint8_t exec_1b_complete(os9_win_t *w, os9_proc_t *proc) {
    const uint8_t *a = w->esc_args;
    uint8_t cmd = w->esc_cmd;

    /* Commands valid even before auto-define. */
    if (cmd == 0x20u) { /* DWSet (7 bytes arrived; check if 8th Border needed) */
        uint8_t sty = a[0];
        if (sty != OS9_STY_CUR_PROC && sty != OS9_STY_CUR_DISP) {
            w->esc_state = WESC_DWSET_BDR;
            return OS9_E_OK;
        }
        return exec_dwset(w, proc, sty, a[1], a[2], a[3], a[4], a[5], a[6], a[6]);
    }
    if (cmd == 0x24u) { /* DWEnd */
        return exec_dwend(w);
    }
    if (cmd == 0x21u) { /* Select */
        auto_define_if_needed(w);
        (void)os9_win_select(w->mgr, w->win_id);
        if (proc != NULL) {
            proc->sel_path = proc->vm.cpu.a;
        }
        return OS9_E_OK;
    }

    auto_define_if_needed(w);

    switch (cmd) {
    case 0x22u: /* OWSet */
        return exec_owset(w, a);
    case 0x23u: /* OWEnd */
        return exec_owend(w);
    case 0x25u: /* CWArea */
        return exec_cwarea(w, a[0], a[1], a[2], a[3]);

    case 0x29u: { /* DefGPB: grp, buf, len(2B BE) */
        uint16_t len = os9_be16(&a[2]);
        /* Not one there already (grfdrv.asm L08E1). */
        if (a[0] == GRP_OWN || gp_named(w->mgr, a[0], a[1]) != NULL) return OS9_E_BADBUF;
        mgr_lock(w->mgr);
        uint8_t err = os9_gp_def(&w->mgr->gp, w->mgr->mem, a[0], a[1], len, NULL);
        mgr_unlock(w->mgr);
        return err;
    }
    case 0x2Au: { /* KillBuf: grp, buf, or 0 for all of the group */
        if (a[0] == GRP_OWN) return OS9_E_BADBUF;
        mgr_lock(w->mgr);
        redraw_pointer(w->mgr); /* it may be the pointer's picture */
        uint8_t err = os9_gp_kill(&w->mgr->gp, w->mgr->mem, a[0], a[1]);
        mgr_unlock(w->mgr);
        return err; /* E$BadBuf if there was none (grfdrv.asm L0A3A) */
    }
    case 0x2Bu: { /* GPLoad: grp, buf, STy, XSz(2), YSz(2), Len(2) + Len payload bytes */
        uint8_t  grp = a[0];
        uint8_t  bid = a[1];
        uint8_t  sty = a[2];
        uint16_t xsz = os9_be16(&a[3]);
        uint16_t ysz = os9_be16(&a[5]);
        uint16_t len = os9_be16(&a[7]);
        const os9_sty_info_t *info = os9_sty_lookup(sty);
        if (info == NULL || !info->is_gfx) {
            return OS9_E_IWDEF;
        }
        if (xsz == 0u || ysz == 0u) {
            return OS9_E_BUFSIZ;
        }
        uint32_t stride32 = ((uint32_t)xsz * info->bpp + 7u) / 8u;
        uint32_t need     = stride32 * (uint32_t)ysz;
        if (stride32 == 0u || stride32 > 0xFFFFu || need > (uint32_t)len) {
            return OS9_E_BUFSIZ;
        }
        if (grp == GRP_OWN) return OS9_E_BADBUF;
        os9_gp_buf_t *b = NULL;
        mgr_lock(w->mgr);
        redraw_pointer(w->mgr); /* it may be the pointer's picture */
        uint8_t err = os9_gp_def(&w->mgr->gp, w->mgr->mem, grp, bid, len, &b);
        if (err == OS9_E_OK) {
            b->sty    = sty;
            b->bpp    = info->bpp;
            b->width  = xsz;
            b->height = ysz;
            b->stride = (uint16_t)stride32;
            redraw_pointer(w->mgr);
        }
        mgr_unlock(w->mgr);
        if (err != OS9_E_OK) {
            /* Match real GrfDrv: abort without arming payload drain (I$Write aborts on error). */
            return err;
        }
        if (len > 0u) {
            w->gpload_buf    = b;
            w->gpload_serial = b->serial;
            w->gpload_pos    = 0u;
            w->gpload_rem    = len;
            w->esc_state     = WESC_GPLOAD_DAT;
        }
        return OS9_E_OK;
    }
    case 0x2Cu: { /* GetBlk: grp, buf, X(2), Y(2), XSz(2), YSz(2) */
        if (!w->is_gfx) return OS9_E_IWDEF;
        if (os9_be16(&a[6]) == 0u || os9_be16(&a[8]) == 0u) return OS9_E_BUFSIZ;
        int32_t x, y, bx, by;
        if (!to_surf(w, be_s16(&a[2]), be_s16(&a[4]), &x, &y) ||
            !to_surf(w, be_s16(&a[6]) - 1, be_s16(&a[8]) - 1, &bx, &by)) {
            return OS9_E_ICOORD;
        }
        if (a[0] == GRP_OWN) return OS9_E_BADBUF;
        return get_block(w, a[0], a[1], x, y,
                         (uint16_t)(bx - (int32_t)w->gfx.clip_x0 + 1),
                         (uint16_t)(by - (int32_t)w->gfx.clip_y0 + 1));
    }
    case 0x2Du: { /* PutBlk: grp, buf, X(2), Y(2) */
        if (!w->is_gfx) return OS9_E_IWDEF;
        const os9_gp_buf_t *b = gp_named(w->mgr, a[0], a[1]);
        if (b == NULL) return OS9_E_BADBUF;
        int32_t x, y, bx, by;
        if (!to_surf(w, be_s16(&a[2]), be_s16(&a[4]), &x, &y) ||
            !to_surf(w, (int32_t)b->width - 1, (int32_t)b->height - 1, &bx, &by)) {
            return OS9_E_ICOORD;
        }
        return os9_gp_putblk(&w->mgr->gp, &w->gfx, a[0], a[1], x, y, pattern(w), w->logic);
    }
    case 0x2Eu: /* PSet: grp, buf; group 0 is no pattern, whatever the buffer */
        if (a[0] == 0u) {
            w->pat_grp = 0u;
            w->pat_buf = 0u;
            return OS9_E_OK;
        }
        if (gp_named(w->mgr, a[0], a[1]) == NULL) {
            return OS9_E_BADBUF;
        }
        w->pat_grp = a[0];
        w->pat_buf = a[1];
        return OS9_E_OK;
    case 0x2Fu: /* LSet: logic */
        w->logic = (uint8_t)(a[0] & 0x03u);
        return OS9_E_OK;

    case 0x30u: { /* DefPal / DefColr */
        const os9_sty_info_t *info = os9_sty_lookup(w->sty);
        bool is_native = info ? info->is_native : true;
        apply_default_palette(w, is_native);
        w->scr->border_rgb_custom = false;
        if (on_show(w)) {
            w->mgr->panel_dirty = true; /* the border too */
        } else if (w->is_gfx) {
            os9_gfx_surface_mark_all_dirty(&w->gfx);
        } else {
            os9_cfb_mark_all_dirty(&w->text);
        }
        return OS9_E_OK;
    }
    case 0x31u: { /* Palette: reg (0..15), CoCo3 6-bit color */
        uint8_t reg = (uint8_t)(a[0] & 0x0Fu);
        uint8_t val = (uint8_t)(a[1] & 0x3Fu);
        w->scr->coco_pal[reg]     = val;
        uint16_t rgb              = os9_coco3_pal_to_rgb565(val, w->mgr->monitor_type);
        w->scr->ascrn_pal[reg]    = rgb;
        w->scr->text.palette[reg] = rgb;
        w->scr->pal256[reg]       = rgb;
        if (w->ascrn_active != 0u || on_show(w)) {
            w->mgr->panel_dirty = true; /* the border too */
        } else if (w->is_gfx) {
            os9_gfx_surface_mark_all_dirty(&w->gfx);
        } else {
            os9_cfb_mark_all_dirty(&w->text);
        }
        return OS9_E_OK;
    }
    case 0x32u: /* FColor */
        w->fg_idx    = a[0];
        w->fg_rgb565 = w->scr->pal256[a[0]];
        w->text.fg   = (uint8_t)(a[0] & 0x0Fu);
        return OS9_E_OK;
    case 0x33u: /* BColor */
        w->bg_idx    = a[0];
        w->bg_rgb565 = w->scr->pal256[a[0]];
        w->text.bg   = (uint8_t)(a[0] & 0x0Fu);
        return OS9_E_OK;
    case 0x34u: /* Border */
        w->scr->border_idx        = a[0];
        w->scr->border_rgb565     = w->scr->pal256[a[0]];
        w->scr->border_rgb_custom = false;
        w->scr->text.border       = (uint8_t)(a[0] & 0x0Fu);
        if (on_show(w)) {
            w->mgr->panel_dirty = true;
        }
        return OS9_E_OK;
    case 0x35u: /* ScaleSw */
        w->scale_on = (a[0] != 0u);
        return OS9_E_OK;
    case 0x36u: /* DWProtSw */
        w->dw_prot = (a[0] != 0u);
        return OS9_E_OK;
    case 0x39u: { /* GCSet: grp, buf; group 0 hides it */
        if (a[0] != 0u && gp_named(w->mgr, a[0], a[1]) == NULL) {
            return OS9_E_OK; /* it stays as it was: CoWin loses the error (L060C) */
        }
        mgr_lock(w->mgr);
        show_pointer(w, a[0], (a[0] != 0u) ? a[1] : 0u);
        w->gc_own_grp = w->gc_grp;
        w->gc_own_buf = w->gc_buf;
        mgr_unlock(w->mgr);
        return OS9_E_OK;
    }
    case 0x3Au: /* Font: grp, buf */
    {
        uint8_t old_w = gfx_font_width(w);
        mgr_lock(w->mgr);
        w->font_grp = a[0];
        w->font_buf = a[1];
        if (w->is_gfx && gfx_font_width(w) != old_w) {
            w->gfx_px = 0u; /* grfdrv.asm L0662: CR when the cell width changes */
        }
        mgr_unlock(w->mgr);
    }
        return OS9_E_OK;
    case 0x3Cu: /* TCharSw: on is transparent (grfdrv.asm ChkTChr) */
        w->tchar_opaque = (a[0] == 0u);
        return OS9_E_OK;
    case 0x3Du: /* BoldSw */
        w->bold = (a[0] != 0u);
        return OS9_E_OK;
    case 0x3Fu: /* PropSw */
        w->prop = (a[0] != 0u);
        return OS9_E_OK;

    /* ---- 2D Graphics Primitives ($40..$54) ---- */
    case 0x40u: /* SetDPtr */
        w->dp_x = be_s16(&a[0]);
        w->dp_y = be_s16(&a[2]);
        return OS9_E_OK;
    case 0x41u: /* RSetDPtr */
        w->dp_x = (int16_t)(w->dp_x + be_s16(&a[0]));
        w->dp_y = (int16_t)(w->dp_y + be_s16(&a[2]));
        return OS9_E_OK;
    case 0x42u: /* Point */
    case 0x43u: /* RPoint */
    case 0x44u: /* Line */
    case 0x45u: /* RLine */
    case 0x46u: /* LineM */
    case 0x47u: /* RLineM */
    case 0x48u: /* Box */
    case 0x49u: /* RBox */
    case 0x4Au: /* Bar */
    case 0x4Bu: /* RBar */
        return draw_to(w, cmd, be_s16(&a[0]), be_s16(&a[2]));
    case 0x4Eu: /* PutGC */
        /* Only the window displayed moves it (grfdrv.asm L151B). */
        if (w->win_id == w->mgr->active_win) {
            mgr_lock(w->mgr);
            move_pointer(w->mgr, os9_be16(&a[0]), os9_be16(&a[2]));
            mgr_unlock(w->mgr);
        }
        return OS9_E_OK;
    case 0x4Fu: /* FFill */
    case 0x50u: /* Circle */
    case 0x51u: /* Ellipse */
    case 0x52u: /* Arc: Rx, Ry, Xo1, Yo1, Xo2, Yo2 (12 B BE) */
    case 0x53u: /* Filled Circle */
    case 0x54u: /* Filled Ellipse */
        return draw_around(w, cmd, a);

    /* ---- PicoCalc Native Extended Escapes ($60..$63) ---- */
    case 0x60u: { /* Pal256: idx, R8, G8, B8 */
        uint8_t  idx = a[0];
        uint16_t rgb = OS9_RGB565(a[1], a[2], a[3]);
        w->scr->pal256[idx] = rgb;
        if (idx < 16u) {
            w->scr->text.palette[idx] = rgb;
        }
        if (on_show(w))     w->mgr->panel_dirty = true; /* the border too */
        else if (w->is_gfx) os9_gfx_surface_mark_all_dirty(&w->gfx);
        else                os9_cfb_mark_all_dirty(&w->text);
        return OS9_E_OK;
    }
    case 0x61u: /* FColor16: RGB565 (2B BE) */
        w->fg_rgb565 = os9_be16(&a[0]);
        return OS9_E_OK;
    case 0x62u: /* BColor16: RGB565 (2B BE) */
        w->bg_rgb565 = os9_be16(&a[0]);
        return OS9_E_OK;
    case 0x63u: /* Border16: RGB565 (2B BE) */
        w->scr->border_rgb565     = os9_be16(&a[0]);
        w->scr->border_rgb_custom = true;
        if (on_show(w)) {
            w->mgr->panel_dirty = true;
        }
        return OS9_E_OK;

    default:
        return OS9_E_OK;
    }
}

/* Parameter byte count for $1B <cmd> (verified from cowin.asm L0027).
 * Returns -1 for unknown/blank command, 0 for zero-argument command. */
static int esc_1b_arg_count(uint8_t cmd) {
    switch (cmd) {
    case 0x20u: return 7;  /* DWSet (7 if STy=0/FF, +1 Border if STy!=0/FF) */
    case 0x21u: return 0;  /* Select   */
    case 0x22u: return 7;  /* OWSet    */
    case 0x23u: return 0;  /* OWEnd    */
    case 0x24u: return 0;  /* DWEnd    */
    case 0x25u: return 4;  /* CWArea   */
    case 0x29u: return 4;  /* DefGPB   */
    case 0x2Au: return 2;  /* KillBuf  */
    case 0x2Bu: return 9;  /* GPLoad   */
    case 0x2Cu: return 10; /* GetBlk   */
    case 0x2Du: return 6;  /* PutBlk   */
    case 0x2Eu: return 2;  /* PSet     */
    case 0x2Fu: return 1;  /* LSet     */
    case 0x30u: return 0;  /* DefPal   */
    case 0x31u: return 2;  /* Palette  */
    case 0x32u: return 1;  /* FColor   */
    case 0x33u: return 1;  /* BColor   */
    case 0x34u: return 1;  /* Border   */
    case 0x35u: return 1;  /* ScaleSw  */
    case 0x36u: return 1;  /* DWProtSw */
    case 0x39u: return 2;  /* GCSet    */
    case 0x3Au: return 2;  /* Font     */
    case 0x3Cu: return 1;  /* TCharSw  */
    case 0x3Du: return 1;  /* BoldSw   */
    case 0x3Fu: return 1;  /* PropSw   */
    case 0x40u: return 4;  /* SetDPtr  */
    case 0x41u: return 4;  /* RSetDPtr */
    case 0x42u: return 4;  /* Point    */
    case 0x43u: return 4;  /* RPoint   */
    case 0x44u: return 4;  /* Line     */
    case 0x45u: return 4;  /* RLine    */
    case 0x46u: return 4;  /* LineM    */
    case 0x47u: return 4;  /* RLineM   */
    case 0x48u: return 4;  /* Box      */
    case 0x49u: return 4;  /* RBox     */
    case 0x4Au: return 4;  /* Bar      */
    case 0x4Bu: return 4;  /* RBar     */
    case 0x4Eu: return 4;  /* PutGC    */
    case 0x4Fu: return 0;  /* FFill    */
    case 0x50u: return 2;  /* Circle   */
    case 0x51u: return 4;  /* Ellipse  */
    case 0x52u: return 12; /* Arc      */
    case 0x53u: return 2;  /* FCircle  */
    case 0x54u: return 4;  /* FEllipse */
    /* PicoCalc native extensions */
    case 0x60u: return 4;  /* Pal256   */
    case 0x61u: return 2;  /* FColor16 */
    case 0x62u: return 2;  /* BColor16 */
    case 0x63u: return 2;  /* Border16 */
    default:    return -1;
    }
}

/* Display a VDG device's graphics screen, or with no view its text. */
static void vdg_show_locked(os9_win_t *w, const os9_vdgfx_view_t *view) {
    w->ascrn_active = 0u;
    if (view != NULL) {
        w->vdg_view     = *view;
        w->vdg_view_blk = w->vdg_gfx_blk[w->vdg_gfx_at];
    } else {
        w->vdg_view.pix = NULL;
    }
    if (on_show(w)) {
        w->mgr->panel_dirty  = true;
        w->mgr->status_dirty = true;
    }
}

/* $0F, and $11 which is the same in the mode it has. */
static uint8_t vdg_graphics(os9_win_t *w, uint8_t mode, uint8_t colour) {
    os9_vdgfx_t *g = &w->vdg.gfx;
    uint16_t     blk = OS9_DAT_FREE;
    if (g->pix == NULL) {
        blk = os9_mem_alloc(w->mgr->mem, OS9_BLK_VID_RAM, true);
        if (blk == OS9_DAT_FREE) return OS9_E_NORAM;
    }
    mgr_lock(w->mgr);
    if (blk != OS9_DAT_FREE) {
        memset(g, 0, sizeof(*g));
        g->pix            = os9_mem_ptr(w->mgr->mem, blk);
        w->vdg_gfx_blk[0] = blk;
        w->vdg_gfx_at     = 0u;
    }
    const uint8_t err = os9_vdgfx_mode(g, mode, colour);
    if (err == OS9_E_OK) {
        const os9_vdgfx_view_t view = os9_vdgfx_view(g);
        vdg_show_locked(w, &view);
    }
    mgr_unlock(w->mgr);
    return err;
}

static uint8_t vdg_put_byte(os9_win_t *w, os9_proc_t *proc, uint8_t ch) {
    auto_define_if_needed(w);
    if (!w->defined) return OS9_E_NORAM;
    switch (os9_vdg_put(&w->vdg, ch)) {
    case OS9_VDG_DONE:
        return OS9_E_OK;
    case OS9_VDG_BELL:
        if (w->mgr->on_bell != NULL) w->mgr->on_bell(w->mgr->bell_ctx);
        return OS9_E_OK;
    case OS9_VDG_ALPHA:
        mgr_lock(w->mgr);
        vdg_show_locked(w, NULL);
        mgr_unlock(w->mgr);
        return OS9_E_OK;
    case OS9_VDG_SELECT:
        w->esc_cmd = 0x21u;
        return exec_1b_complete(w, proc);
    case OS9_VDG_DEF_PALETTE:
        mgr_lock(w->mgr);
        vdg_default_palette(w);
        if (on_show(w)) w->mgr->panel_dirty = true;
        mgr_unlock(w->mgr);
        return OS9_E_OK;
    case OS9_VDG_PALETTE:
        if (w->vdg.arg[0] > 16u || w->vdg.arg[1] > 63u) return OS9_E_ILLARG;
        if (w->vdg.arg[0] == 16u) return OS9_E_OK; /* past the table, in CoVDG too */
        w->esc_cmd     = 0x31u;
        w->esc_args[0] = w->vdg.arg[0];
        w->esc_args[1] = w->vdg.arg[1];
        return exec_1b_complete(w, proc);
    case OS9_VDG_NO_GRAPHICS:
        return OS9_E_NOTRDY;
    case OS9_VDG_GRAPHICS:
        return vdg_graphics(w, w->vdg.arg[0], w->vdg.arg[1]);
    case OS9_VDG_GFX_COLOUR:
        return vdg_graphics(w, w->vdg.gfx.two ? 0u : 1u, w->vdg.arg[0]);
    case OS9_VDG_GFX_END: {
        uint16_t blk[OS9_VDG_GFX_BUFS];
        mgr_lock(w->mgr);
        vdg_take_graphics_locked(w, blk);
        vdg_show_locked(w, NULL);
        mgr_unlock(w->mgr);
        vdg_release(w->mgr, blk);
        return OS9_E_OK;
    }
    case OS9_VDG_GFX_FULL:
        return OS9_E_WRITE;
    default:
        return OS9_E_UNKSVC;
    }
}

uint8_t os9_win_put_byte(os9_win_t *w, os9_proc_t *proc, uint8_t ch) {
    if (w == NULL || w->mgr == NULL) return OS9_E_BPNUM;

    if (w->raw_tx != NULL) {
        w->raw_tx(w->raw_tx_ctx, ch);
    }

    if (w->scr != os9_win_active(w->mgr)->scr) {
        if (!w->has_unread) {
            w->has_unread        = true;
            w->mgr->status_dirty = true;
        }
    }

    if (w->is_vdg) return vdg_put_byte(w, proc, ch);

    /* Multi-byte streaming states. */
    switch (w->esc_state) {
    case WESC_GPLOAD_DAT:
        /* The buffer may have been killed since, and its place be another's. */
        if (w->gpload_buf != NULL && w->gpload_buf->serial == w->gpload_serial &&
            w->gpload_pos < w->gpload_buf->data_bytes) {
            w->gpload_buf->data[w->gpload_pos] = ch;
        }
        w->gpload_pos++;
        if (w->gpload_rem > 0u) w->gpload_rem--;
        if (w->gpload_rem == 0u) {
            w->gpload_buf = NULL;
            w->esc_state  = WESC_IDLE;
            redraw_pointer(w->mgr); /* the picture it loaded may be the pointer's */
        }
        return OS9_E_OK;

    case WESC_DWSET_BDR:
        w->esc_state = WESC_IDLE;
        return exec_dwset(w, proc, w->esc_args[0],
                          w->esc_args[1], w->esc_args[2],
                          w->esc_args[3], w->esc_args[4],
                          w->esc_args[5], w->esc_args[6], ch);

    case WESC_CURXY_X:
        w->esc_args[0] = ch;
        w->esc_state   = WESC_CURXY_Y;
        return OS9_E_OK;

    case WESC_CURXY_Y: {
        /* CurXY off the window is ignored (grfdrv.asm L1186). A byte below $20
         * wraps, and so is off it. */
        uint8_t col = (uint8_t)(w->esc_args[0] - 0x20u);
        uint8_t row = (uint8_t)(ch - 0x20u);
        w->esc_state = WESC_IDLE;
        auto_define_if_needed(w);
        if (w->is_gfx) {
            uint16_t fw = gfx_font_width(w);
            if ((unsigned)(col + 1u) * fw <= gfx_clip_w(w) && row < w->cw_h) {
                w->gfx_px = (uint16_t)(col * fw);
                w->gfx_cy = row;
            }
        } else if (col < w->text.cw_w && row < w->text.cw_h) {
            os9_cfb_goto(&w->text, col, row);
        }
        return OS9_E_OK;
    }

    case WESC_CURSW:
        w->esc_state = WESC_IDLE;
        auto_define_if_needed(w);
        w->text.cursor_on = (ch != 0x20u);
        if (!w->is_gfx) {
            os9_cfb_mark_all_dirty(&w->text);
        }
        return OS9_E_OK;

    case WESC_1F_CMD:
        w->esc_state = WESC_IDLE;
        auto_define_if_needed(w);
        if (w->is_gfx && (ch == 0x30u || ch == 0x31u)) {
            gfx_insdel_line(w, ch == 0x30u);
        } else {
            os9_cfb_ctrl_1f(&w->text, ch);
        }
        return OS9_E_OK;

    case WESC_1B_CMD: {
        int need = esc_1b_arg_count(ch);
        if (need < 0) {
            w->esc_state = WESC_IDLE;
            return OS9_E_UNKSVC; /* which ends the write (cowin.asm L0A96) */
        }
        w->esc_cmd = ch;
        if (need == 0) {
            w->esc_state = WESC_IDLE;
            return exec_1b_complete(w, proc);
        }
        w->esc_need  = (uint8_t)need;
        w->esc_got   = 0u;
        w->esc_state = WESC_1B_ARGS;
        return OS9_E_OK;
    }

    case WESC_1B_ARGS:
        if (w->esc_got < sizeof(w->esc_args)) {
            w->esc_args[w->esc_got] = ch;
        }
        w->esc_got++;
        if (w->esc_got >= w->esc_need) {
            w->esc_state = WESC_IDLE;
            return exec_1b_complete(w, proc);
        }
        return OS9_E_OK;

    case WESC_IDLE:
    default:
        break;
    }

    /* Idle state: printable or control byte. */
    if (ch >= 0x20u) {
        auto_define_if_needed(w);
        if (w->is_gfx) {
            gfx_put_printable(w, ch);
        } else {
            os9_cfb_put_printable(&w->text, ch);
        }
        return OS9_E_OK;
    }

    switch (ch) {
    case 0x02u: w->esc_state = WESC_CURXY_X; return OS9_E_OK;
    case 0x05u: w->esc_state = WESC_CURSW;   return OS9_E_OK;
    case 0x1Bu: w->esc_state = WESC_1B_CMD;  return OS9_E_OK;
    case 0x1Fu: w->esc_state = WESC_1F_CMD;  return OS9_E_OK;
    default:
        auto_define_if_needed(w);
        if (w->is_gfx) {
            gfx_ctrl(w, ch);
        } else {
            os9_cfb_ctrl(&w->text, ch);
        }
        return OS9_E_OK;
    }
}

/* ---- Windowing GetStat / SetStat (cowin.asm, covdg.asm, defs/os9.d) --- */

static uint8_t handle_mv_mnsel(os9_win_t *w, os9_proc_t *proc);
static uint8_t ascrn_map_blocks(os9_win_mgr_t *mgr, os9_proc_t *proc,
                                uint16_t first_blk, uint8_t num_blks,
                                uint16_t *out_addr);

/* SS.ScInf (cowin.asm SS.SInf): the screen's blocks, for F$MapBlk, and where in
 * them the working area is (X); its start in Y and U is as the program gave it, from
 * the window's corner for CWArea and the working area's for OWSet. A text screen's
 * cells are not in program memory, so it is given a block with a copy of them, and
 * what a program writes there is taken back before the driver next reads a cell, and
 * at each tick while it is mapped. Not copied: text screens have a block each, where
 * NitrOS-9 puts four in one; and the text cursor is not in it, as it is only put on
 * the display. */
static uint8_t handle_scinf(os9_win_t *w, os9_proc_t *proc) {
    uint32_t x;
    uint16_t first, n;
    if (w->is_gfx) {
        const os9_sty_info_t *info = os9_sty_lookup(w->sty);
        first = w->gfx.first_blk;
        n     = w->gfx.num_blks;
        x     = (uint32_t)w->cw_y * info->cell_h * w->gfx.stride +
                (uint32_t)w->cw_x * info->cell_w * w->gfx.bpp / 8u;
    } else {
        os9_mem_t *mem = w->mgr->mem;
        if (w->scr->text.vram == NULL) {
            uint16_t blk = (mem != NULL) ? os9_mem_alloc(mem, OS9_BLK_VID_RAM, true) : OS9_DAT_FREE;
            if (blk == OS9_DAT_FREE) return OS9_E_NORAM;
            if (blk > 255u) {
                os9_mem_release(mem, blk);
                return OS9_E_NORAM;
            }
            w->scr->text_blk   = blk;
            w->scr->text_epoch = mem->vid_epoch;
            os9_cfb_set_vram(&w->text, os9_mem_ptr(mem, blk));
        }
        first = w->scr->text_blk;
        n     = 1u;
        x     = ((uint32_t)w->cw_y * w->full_cols + w->cw_x) * 2u;
    }
    if ((uint32_t)first + n > 256u) return OS9_E_NORAM; /* B cannot say where it is */
    proc->vm.cpu.a = (uint8_t)n;
    proc->vm.cpu.b = (uint8_t)first;
    proc->vm.cpu.x = (uint16_t)x;
    proc->vm.cpu.y = (uint16_t)(((uint16_t)w->arg_x << 8) | w->cw_w);
    proc->vm.cpu.u = (uint16_t)(((uint16_t)w->arg_y << 8) | w->cw_h);
    return OS9_E_OK;
}

/* Take in what programs have written to text screens they have mapped, or had
 * since the last tick. */
static void take_mapped_text(os9_win_mgr_t *mgr) {
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_win_t        *w   = &mgr->wins[i];
        os9_win_screen_t *scr = w->scr;
        if (!w->defined || w->is_gfx || scr->text.vram == NULL) continue;
        if (mgr->mem->refcnt[scr->text_blk] > 1u || scr->text_epoch != mgr->mem->vid_epoch) {
            os9_cfb_take_vram(&w->text);
        }
    }
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        if (mgr->mem != NULL) mgr->screens[i].text_epoch = mgr->mem->vid_epoch;
    }
}

/* Map a VDG screen in, held as F$MapBlk holds a block: a program may close the path and
 * go on using it. */
static uint8_t vdg_map(os9_win_t *w, os9_proc_t *proc, uint16_t blk, uint16_t *at) {
    uint8_t err = ascrn_map_blocks(w->mgr, proc, blk, 1u, at);
    if (err != OS9_E_OK) return err;
    const uint8_t bit = (uint8_t)(1u << (*at / OS9_BLOCK_SIZE));
    if ((proc->held_slots & bit) == 0u) {
        (void)os9_mem_hold(w->mgr->mem, blk);
        proc->held_slots |= bit;
    }
    return OS9_E_OK;
}

static uint8_t vdg_alfas(os9_win_t *w, os9_proc_t *proc) {
    uint16_t at  = 0u;
    uint8_t  err = vdg_map(w, proc, w->vdg_blk, &at);
    if (err != OS9_E_OK) return err;
    proc->vm.cpu.a = 0u; /* the shift lock's state */
    proc->vm.cpu.x = at;
    proc->vm.cpu.y = (uint16_t)(at + w->vdg.cur);
    return OS9_E_OK;
}

/* SS.DStat: the graphics screen drawn on, the pixel at its cursor, and where that is. */
static uint8_t vdg_dstat(os9_win_t *w, os9_proc_t *proc) {
    const os9_vdgfx_t *g = &w->vdg.gfx;
    if (g->pix == NULL) return OS9_E_NOTRDY;
    uint16_t at  = 0u;
    uint8_t  err = vdg_map(w, proc, w->vdg_gfx_blk[w->vdg_gfx_at], &at);
    if (err != OS9_E_OK) return err;
    proc->vm.cpu.a = os9_vdgfx_at_cursor(g);
    proc->vm.cpu.x = at;
    proc->vm.cpu.y = (uint16_t)((g->x << 8) | g->y);
    return OS9_E_OK;
}

/* SS.AAGBf: another graphics screen, mapped in, and its number for SS.SLGBf. It is not
 * cleared for a program, but is here, as new memory is. */
static uint8_t vdg_add_buffer(os9_win_t *w, os9_proc_t *proc) {
    if (w->vdg.gfx.pix == NULL) return OS9_E_NOTRDY;
    unsigned n = 1u;
    while (n < OS9_VDG_GFX_BUFS && w->vdg_gfx_blk[n] != OS9_DAT_FREE) n++;
    if (n == OS9_VDG_GFX_BUFS) return OS9_E_BMODE;
    const uint16_t blk = os9_mem_alloc(w->mgr->mem, OS9_BLK_VID_RAM, true);
    if (blk == OS9_DAT_FREE) return OS9_E_NORAM;
    uint16_t at  = 0u;
    uint8_t  err = vdg_map(w, proc, blk, &at);
    if (err != OS9_E_OK) {
        os9_mem_release(w->mgr->mem, blk);
        return err;
    }
    w->vdg_gfx_blk[n] = blk;
    proc->vm.cpu.x    = at;
    proc->vm.cpu.y    = (uint16_t)n;
    return OS9_E_OK;
}

/* SS.SLGBf: draw on another, and if X is not 0 and graphics are displayed, display it. */
static uint8_t vdg_select_buffer(os9_win_t *w, const os9_proc_t *proc) {
    if (w->vdg.gfx.pix == NULL) return OS9_E_NOTRDY;
    const uint16_t n = proc->vm.cpu.y;
    if (n >= OS9_VDG_GFX_BUFS || w->vdg_gfx_blk[n] == OS9_DAT_FREE) return OS9_E_ILLARG;
    mgr_lock(w->mgr);
    w->vdg_gfx_at  = (uint8_t)n;
    w->vdg.gfx.pix = os9_mem_ptr(w->mgr->mem, w->vdg_gfx_blk[n]);
    if (proc->vm.cpu.x != 0u && w->vdg_view.pix != NULL) {
        w->vdg_view.pix = w->vdg.gfx.pix;
        w->vdg_view_blk = w->vdg_gfx_blk[n];
        if (on_show(w)) w->mgr->panel_dirty = true;
    }
    mgr_unlock(w->mgr);
    return OS9_E_OK;
}

/* CoVDG's GetStat, and VTIO's before it, which are any window's. */
static uint8_t vdg_getstt(os9_win_t *w, os9_proc_t *proc, uint8_t code, bool *as_window) {
    auto_define_if_needed(w);
    if (!w->defined) return OS9_E_NORAM;
    switch (code) {
    case OS9_SS_SCSIZ:
    case OS9_SS_PALET:
    case OS9_SS_MONTR:
    case OS9_SS_JOY:
    case OS9_SS_MOUSE:
        *as_window = true;
        return OS9_E_OK;
    case OS9_SS_CURSR:
        proc->vm.cpu.a = os9_vdg_under(&w->vdg);
        proc->vm.cpu.x = (uint16_t)(w->vdg.cur % OS9_VDG_COLS + 0x20u);
        proc->vm.cpu.y = (uint16_t)(w->vdg.cur / OS9_VDG_COLS + 0x20u);
        return OS9_E_OK;
    case OS9_SS_ALFAS:
        return vdg_alfas(w, proc);
    case OS9_SS_DSTAT:
        return vdg_dstat(w, proc);
    default:
        return OS9_E_UNKSVC;
    }
}

uint8_t os9_win_getstt(os9_win_t *w, os9_proc_t *proc, uint8_t code) {
    if (w == NULL || w->mgr == NULL) return OS9_E_BPNUM;

    if (w->is_vdg) {
        bool    as_window = false;
        uint8_t err       = vdg_getstt(w, proc, code, &as_window);
        if (!as_window) return err;
    }

    switch (code) {
    case OS9_SS_SCSIZ:
        auto_define_if_needed(w);
        proc->vm.cpu.x = w->cw_w;
        proc->vm.cpu.y = w->cw_h;
        return OS9_E_OK;

    case OS9_SS_SCTYP:
        auto_define_if_needed(w);
        proc->vm.cpu.a = w->sty;
        return OS9_E_OK;

    case OS9_SS_PALET: {
        auto_define_if_needed(w);
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < 16u; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), w->scr->coco_pal[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_DFPAL: {
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < 16u; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), w->mgr->default_pal[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_FBRGS:
        auto_define_if_needed(w);
        proc->vm.cpu.a = w->fg_idx;
        proc->vm.cpu.b = w->bg_idx;
        proc->vm.cpu.x = w->scr->border_idx;
        return OS9_E_OK;

    case OS9_SS_MONTR:
        /* Exact vtio.asm L1255-1258: return monitor type (0..2) in X. */
        proc->vm.cpu.x = w->mgr->monitor_type;
        return OS9_E_OK;

    case OS9_SS_ASCRN:
        /* Exact cowin.asm L2179/L2350 -> co3hires.asm L89-93:
         * non-allocating ABI capability query returns X = 2. */
        proc->vm.cpu.x = 2u;
        return OS9_E_OK;

    case OS9_SS_JOY: {
        /* vtio.asm GSJoy (design.md §8 row 30): a window not displayed has A=0 (no
         * button), X=0, Y=0; the one displayed reads the ports, where the keyboard
         * joystick is plugged into one or none. */
        if (w->win_id != w->mgr->active_win) {
            proc->vm.cpu.a = 0u;
            proc->vm.cpu.x = 0u;
            proc->vm.cpu.y = 0u;
            return OS9_E_OK;
        }
        uint8_t  a;
        uint16_t jx, jy;
        os9_joy_read(&w->mgr->joy, (uint8_t)(proc->vm.cpu.x & 0xFFu), &a, &jx, &jy);
        proc->vm.cpu.a = a;
        proc->vm.cpu.x = jx;
        proc->vm.cpu.y = jy;
        return OS9_E_OK;
    }

    case OS9_SS_CURSR: {
        auto_define_if_needed(w);
        uint8_t rx = w->is_gfx ? (uint8_t)(w->gfx_px / gfx_font_width(w)) : (uint8_t)(w->text.cx - w->text.cw_x);
        uint8_t ry = w->is_gfx ? w->gfx_cy : (uint8_t)(w->text.cy - w->text.cw_y);
        proc->vm.cpu.x = (uint16_t)(rx + 0x20u);
        proc->vm.cpu.y = (uint16_t)(ry + 0x20u);
        if (!w->is_gfx && w->text.cy < w->text.rows && w->text.cx < w->text.cols) {
            os9_cfb_take_vram(&w->text);
            proc->vm.cpu.a = w->scr->text.ch[w->text.cy][w->text.cx];
        } else {
            proc->vm.cpu.a = ' ';
        }
        return OS9_E_OK;
    }

    case OS9_SS_DSTAT: {
        auto_define_if_needed(w);
        uint8_t px = 0u;
        if (w->is_gfx) {
            px = (uint8_t)os9_gfx_get_pixel(&w->gfx,
                                            to_surf_x(w, w->dp_x),
                                            to_surf_y(w, w->dp_y));
        }
        proc->vm.cpu.a = px;
        proc->vm.cpu.x = 0u;
        proc->vm.cpu.y = (uint16_t)(((uint16_t)(w->dp_x & 0xFF) << 8) |
                                    (uint16_t)(w->dp_y & 0xFF));
        return OS9_E_OK;
    }

    case OS9_SS_ALFAS:
        proc->vm.cpu.a = 0u;
        proc->vm.cpu.x = 0u;
        proc->vm.cpu.y = 0u;
        return OS9_E_OK;

    case OS9_SS_SCINF:
        auto_define_if_needed(w);
        return handle_scinf(w, proc);

    case OS9_SS_MNSEL:
        return handle_mv_mnsel(w, proc);

    case OS9_SS_MOUSE: {
        /* Exact 32-byte Pt.* packet (cocovtio.d:246-269, vtio.asm:1330-1378). */
        uint8_t pkt[32];
        memset(pkt, 0, sizeof(pkt));
        if (w->win_id == w->mgr->active_win) {
            const os9_mouse_state_t *m = &w->mgr->mouse;
            auto_define_if_needed(w);
            const os9_sty_info_t *info = os9_sty_lookup(w->sty);
            bool is_native = (info != NULL && info->is_native);
            uint16_t max_x = is_native ? (OS9_PANEL_W - 1u) : 639u;
            uint16_t max_y = (uint16_t)mouse_max_y(w);
            uint16_t acx   = (m->x > max_x) ? max_x : m->x;
            uint16_t acy   = (m->y > max_y) ? max_y : m->y;

            /* Exact cowin.asm L1CC8 / L1CFA / L1D24:
             * Non-native 320-wide modes (STy 1/6/8) halve Pt.AcX before
             * subtracting Wt.CPX * 8; native modes use 1:1 coordinates. */
            int32_t  sx_i = 0, sy_i = 0;
            mouse_to_surf(w, acx, acy, &sx_i, &sy_i);
            uint16_t sx    = (uint16_t)sx_i;
            uint16_t col_u = is_native
                                 ? (w->is_gfx
                                        ? (uint16_t)(info ? info->cell_w : 8u)
                                        : (uint16_t)(w->text.font ? w->text.font->width : 6u))
                                 : 8u;
            uint16_t row_u = is_native
                                 ? (w->is_gfx
                                        ? (uint16_t)(info ? info->cell_h : 8u)
                                        : (uint16_t)(w->text.font ? w->text.font->height : 10u))
                                 : 8u;
            uint16_t cw_px_x = (uint16_t)w->cw_x * col_u;
            uint16_t cw_px_y = (uint16_t)w->cw_y * row_u;
            uint16_t cw_px_w = (uint16_t)w->cw_w * col_u;
            uint16_t cw_px_h = (uint16_t)w->cw_h * row_u;
            uint8_t  stat    = 2u; /* WR.OfWin */
            uint16_t wrx     = 0u;
            uint16_t wry     = 0u;
            if (sx >= cw_px_x && sx < (uint16_t)(cw_px_x + cw_px_w) &&
                acy >= cw_px_y && acy < (uint16_t)(cw_px_y + cw_px_h)) {
                wrx  = (uint16_t)(sx - cw_px_x);
                wry  = (uint16_t)(acy - cw_px_y);
                stat = 0u; /* WR.Cntnt */
            } else {
                uint16_t ox0 = (uint16_t)w->win_x * col_u;
                uint16_t oy0 = (uint16_t)w->win_y * row_u;
                uint16_t ox1 = (uint16_t)(w->win_x + w->win_w) * col_u;
                uint16_t oy1 = (uint16_t)(w->win_y + w->win_h) * row_u;
                if (sx >= ox0 && sx < ox1 && acy >= oy0 && acy < oy1) {
                    stat = 1u; /* WR.Cntrl */
                }
            }

            if (w->is_vdg) { /* where the mouse is, as it is (covdg.asm L003B) */
                wrx  = acx;
                wry  = acy;
                stat = 0u;
            }

            pkt[0]  = 1u;                              /* Pt.Valid */
            pkt[1]  = m->actv;                         /* Pt.Actv  */
            pkt[2]  = m->to_tm;                        /* Pt.ToTm  */
            pkt[5]  = m->tt_to;                        /* Pt.TTTo  */
            pkt[6]  = (uint8_t)(m->ts_st >> 8);        /* Pt.TSSt  */
            pkt[7]  = (uint8_t)(m->ts_st & 0xFFu);
            pkt[8]  = m->btn_a;                        /* Pt.CBSA  */
            pkt[9]  = m->btn_b;                        /* Pt.CBSB  */
            pkt[10] = m->ccta;                         /* Pt.CCtA  */
            pkt[11] = m->cctb;                         /* Pt.CCtB  */
            pkt[12] = m->ttsa;                         /* Pt.TTSA  */
            pkt[13] = m->ttsb;                         /* Pt.TTSB  */
            pkt[14] = m->tlsa;                         /* Pt.TLSA  */
            pkt[15] = m->tlsb;                         /* Pt.TLSB  */
            pkt[18] = (uint8_t)(m->bdx >> 8);          /* Pt.BDX   */
            pkt[19] = (uint8_t)(m->bdx & 0xFFu);
            pkt[20] = (uint8_t)(m->bdy >> 8);          /* Pt.BDY   */
            pkt[21] = (uint8_t)(m->bdy & 0xFFu);
            pkt[22] = stat;                            /* Pt.Stat  */
            pkt[23] = m->res;                          /* Pt.Res   */
            pkt[24] = (uint8_t)(acx >> 8);             /* Pt.AcX   */
            pkt[25] = (uint8_t)(acx & 0xFFu);
            pkt[26] = (uint8_t)(acy >> 8);             /* Pt.AcY   */
            pkt[27] = (uint8_t)(acy & 0xFFu);
            pkt[28] = (uint8_t)(wrx >> 8);             /* Pt.WRX   */
            pkt[29] = (uint8_t)(wrx & 0xFFu);
            pkt[30] = (uint8_t)(wry >> 8);             /* Pt.WRY   */
            pkt[31] = (uint8_t)(wry & 0xFFu);
        }
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < 32u; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), pkt[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    default:
        return OS9_E_UNKSVC;
    }
}

/* Helper to map/unmap a GP buffer's contiguous blocks into caller's DAT. A small
 * buffer shares its block, so X adds its offset (cowin.asm MapGPBReturn). */
static uint8_t handle_mpgpb(os9_win_t *w, os9_proc_t *proc) {
    uint8_t grp = (uint8_t)(proc->vm.cpu.x >> 8);
    uint8_t bid = (uint8_t)(proc->vm.cpu.x & 0xFFu);
    bool    do_map = (proc->vm.cpu.y != 0u);

    os9_gp_buf_t *b = gp_named(w->mgr, grp, bid);
    if (b == NULL || b->num_blks == 0u || b->num_blks > OS9_DAT_SLOTS) {
        return OS9_E_BADBUF;
    }

    if (do_map) {
        /* Check if already mapped. */
        for (unsigned s = 0; s + b->num_blks <= OS9_DAT_SLOTS; s++) {
            bool match = true;
            for (unsigned j = 0; j < b->num_blks; j++) {
                if (proc->vm.dat.block[s + j] != (uint16_t)(b->first_blk + j)) {
                    match = false;
                    break;
                }
            }
            if (match) {
                proc->vm.cpu.x = (uint16_t)(s * OS9_BLOCK_SIZE + b->blk_off);
                proc->vm.cpu.y = (uint16_t)(b->data_bytes > 0xFFFFu ? 0xFFFFu : b->data_bytes);
                return OS9_E_OK;
            }
        }
        /* Find free contiguous DAT slots (prefer top slots below $E000/$FFFF). */
        int found = -1;
        for (int s = (int)OS9_DAT_SLOTS - (int)b->num_blks; s >= 0; s--) {
            bool ok = true;
            for (unsigned j = 0; j < b->num_blks; j++) {
                if (proc->vm.dat.block[(unsigned)s + j] != OS9_DAT_FREE) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                found = s;
                break;
            }
        }
        if (found < 0) {
            return OS9_E_MEMFUL;
        }
        for (unsigned j = 0; j < b->num_blks; j++) {
            uint16_t blk = (uint16_t)(b->first_blk + j);
            os9_vm_map_slot(&proc->vm, (unsigned)found + j, blk,
                            os9_mem_ptr(w->mgr->mem, blk), OS9_DAT_PROT_RW);
            /* Still the process's if the buffer is killed, until it lets go. */
            os9_mem_retain(w->mgr->mem, blk);
            proc->held_slots |= (uint8_t)(1u << ((unsigned)found + j));
        }
        proc->vm.cpu.x = (uint16_t)((unsigned)found * OS9_BLOCK_SIZE + b->blk_off);
        proc->vm.cpu.y = (uint16_t)(b->data_bytes > 0xFFFFu ? 0xFFFFu : b->data_bytes);
        return OS9_E_OK;
    }

    /* Unmap: clear matching DAT slots. */
    for (unsigned s = 0; s + b->num_blks <= OS9_DAT_SLOTS; s++) {
        bool match = true;
        for (unsigned j = 0; j < b->num_blks; j++) {
            if (proc->vm.dat.block[s + j] != (uint16_t)(b->first_blk + j)) {
                match = false;
                break;
            }
        }
        if (match) {
            for (unsigned j = 0; j < b->num_blks; j++) {
                os9_vm_unmap_slot(&proc->vm, s + j);
                os9_mem_release(w->mgr->mem, (uint16_t)(b->first_blk + j));
                proc->held_slots &= (uint8_t)~(1u << (s + j));
            }
            return OS9_E_OK;
        }
    }
    return OS9_E_BPADDR;
}

/* ---- Direct CoCo 3 Application Screens (co3hires.asm, SS.AScrn..ScInf) -- */

static uint8_t ascrn_blocks_for_type(uint16_t stype) {
    /* co3hires.asm DTabl (lines 96-100):
     *   0: 640x192x2  (2 blks)  1: 320x192x4  (2 blks)  2: 160x192x16 (2 blks)
     *   3: 640x192x4  (4 blks)  4: 320x192x16 (4 blks) */
    switch (stype) {
    case OS9_ASCRN_640_2:
    case OS9_ASCRN_320_4:
    case OS9_ASCRN_160_16:
        return 2u;
    case OS9_ASCRN_640_4:
    case OS9_ASCRN_320_16:
        return 4u;
    default:
        return 0u;
    }
}

static uint16_t ascrn_y_offset(const os9_win_mgr_t *mgr) {
    uint16_t avail_h = mgr->status_bar
                           ? (uint16_t)(OS9_PANEL_H - OS9_STATUS_BAR_H)
                           : (uint16_t)OS9_PANEL_H;
    return (avail_h > 192u) ? (uint16_t)((avail_h - 192u) / 2u) : 0u;
}

static uint8_t ascrn_map_blocks(os9_win_mgr_t *mgr, os9_proc_t *proc,
                                uint16_t first_blk, uint8_t num_blks,
                                uint16_t *out_addr) {
    /* Already mapped contiguously in caller's DAT? (co3hires.asm MapBlocks) */
    for (unsigned s = 0; s + num_blks <= OS9_DAT_SLOTS; s++) {
        bool match = true;
        for (unsigned j = 0; j < num_blks; j++) {
            if (proc->vm.dat.block[s + j] != (uint16_t)(first_blk + j)) {
                match = false;
                break;
            }
        }
        if (match) {
            *out_addr = (uint16_t)(s * OS9_BLOCK_SIZE);
            return OS9_E_OK;
        }
    }

    /* Find contiguous free DAT slots (top-down, leaving low slots for F$Mem). */
    int found = -1;
    for (int s = (int)OS9_DAT_SLOTS - (int)num_blks; s >= 0; s--) {
        bool ok = true;
        for (unsigned j = 0; j < num_blks; j++) {
            if (proc->vm.dat.block[(unsigned)s + j] != OS9_DAT_FREE) {
                ok = false;
                break;
            }
        }
        if (ok) {
            found = s;
            break;
        }
    }
    if (found < 0) {
        return OS9_E_MEMFUL;
    }
    for (unsigned j = 0; j < num_blks; j++) {
        uint16_t blk = (uint16_t)(first_blk + j);
        os9_vm_map_slot(&proc->vm, (unsigned)found + j, blk,
                        os9_mem_ptr(mgr->mem, blk), OS9_DAT_PROT_RW);
    }
    *out_addr = (uint16_t)((unsigned)found * OS9_BLOCK_SIZE);
    return OS9_E_OK;
}

/* Unmap the screen's blocks from the caller's DAT: the first run of them, or
 * with `every`, each run (SS.FScrn, so none is left mapped when it is freed;
 * F$MapBlk may have mapped them again elsewhere). */
static bool ascrn_unmap_blocks(os9_win_mgr_t *mgr, os9_proc_t *proc,
                               uint16_t first_blk, uint8_t num_blks, bool every) {
    bool any = false;
    for (unsigned s = 0; s + num_blks <= OS9_DAT_SLOTS; s++) {
        bool match = true;
        for (unsigned j = 0; j < num_blks; j++) {
            if (proc->vm.dat.block[s + j] != (uint16_t)(first_blk + j)) {
                match = false;
                break;
            }
        }
        if (match) {
            for (unsigned j = 0; j < num_blks; j++) {
                /* A slot F$MapBlk filled with the screen's block holds it. */
                uint8_t bit = (uint8_t)(1u << (s + j));
                if ((proc->held_slots & bit) != 0u) {
                    if (mgr->mem != NULL) {
                        os9_mem_release(mgr->mem, (uint16_t)(first_blk + j));
                    }
                    proc->held_slots &= (uint8_t)~bit;
                }
                os9_vm_unmap_slot(&proc->vm, s + j);
            }
            if (!every) return true;
            any = true;
        }
    }
    return any;
}

static uint8_t handle_ascrn_setstt(os9_win_t *w, os9_proc_t *proc, uint8_t code) {
    if (code == OS9_SS_ASCRN && proc->vm.cpu.x == 0xFFFFu) {
        /* co3hires.asm L63-65/L89-93: non-allocating capability query. */
        proc->vm.cpu.x = 2u;
        return OS9_E_OK;
    }

    if (w->ascrn_owner != 0u && w->ascrn_owner != proc->pid) {
        return OS9_E_DEVBSY;
    }

    switch (code) {
    case OS9_SS_ASCRN: {
        uint16_t stype = proc->vm.cpu.x;
        uint8_t  nblks = ascrn_blocks_for_type(stype);
        if (nblks == 0u) {
            return OS9_E_ILLARG;
        }
        int free_idx = -1;
        for (unsigned i = 0; i < OS9_MAX_ASCRNS; i++) {
            if (!w->ascrns[i].in_use) {
                free_idx = (int)i;
                break;
            }
        }
        if (free_idx < 0) {
            return OS9_E_BMODE;
        }
        if (w->mgr->mem == NULL) {
            return OS9_E_MEMFUL;
        }
        uint16_t first_blk = os9_mem_alloc_contig(w->mgr->mem, nblks,
                                                  OS9_BLK_VID_RAM, true);
        if (first_blk == OS9_DAT_FREE) {
            return OS9_E_MEMFUL;
        }
        uint8_t *pixels = os9_mem_ptr(w->mgr->mem, first_blk);
        memset(pixels, 0, (size_t)nblks * OS9_BLOCK_SIZE);

        uint16_t mapped_addr = 0u;
        uint8_t  merr = ascrn_map_blocks(w->mgr, proc, first_blk, nblks,
                                         &mapped_addr);
        if (merr != OS9_E_OK) {
            for (unsigned j = 0; j < nblks; j++) {
                os9_mem_release(w->mgr->mem, (uint16_t)(first_blk + j));
            }
            return merr;
        }

        mgr_lock(w->mgr);
        os9_ascrn_t *sc = &w->ascrns[free_idx];
        sc->in_use      = true;
        sc->type        = (uint8_t)stype;
        sc->first_blk   = first_blk;
        sc->num_blks    = nblks;
        sc->pixels      = pixels;
        w->ascrn_owner  = proc->pid;
        mgr_unlock(w->mgr);

        proc->vm.cpu.x = mapped_addr;
        proc->vm.cpu.y = (uint16_t)(free_idx + 1);
        return OS9_E_OK;
    }

    case OS9_SS_DSCRN: {
        uint16_t scrn = proc->vm.cpu.y;
        if (scrn == 0u) {
            mgr_lock(w->mgr);
            w->ascrn_active = 0u;
            if (w->win_id == w->mgr->active_win) {
                w->mgr->panel_dirty  = true;
                w->mgr->status_dirty = true;
            }
            mgr_unlock(w->mgr);
            return OS9_E_OK;
        }
        if (scrn > OS9_MAX_ASCRNS || !w->ascrns[scrn - 1u].in_use) {
            return OS9_E_ILLARG;
        }
        mgr_lock(w->mgr);
        w->ascrn_active = (uint8_t)scrn;
        if (w->win_id == w->mgr->active_win) {
            w->mgr->panel_dirty  = true;
            w->mgr->status_dirty = true;
        }
        mgr_unlock(w->mgr);
        return OS9_E_OK;
    }

    case OS9_SS_FSCRN: {
        uint16_t scrn = proc->vm.cpu.y;
        if (scrn == 0u || scrn > OS9_MAX_ASCRNS || !w->ascrns[scrn - 1u].in_use) {
            return OS9_E_ILLARG;
        }
        if ((uint8_t)scrn == w->ascrn_active) {
            return OS9_E_ILLARG;
        }

        uint16_t first_blk = OS9_DAT_FREE;
        uint8_t  num_blks  = 0u;
        mgr_lock(w->mgr);
        os9_ascrn_t *sc = &w->ascrns[scrn - 1u];
        first_blk       = sc->first_blk;
        num_blks        = sc->num_blks;
        sc->in_use      = false;
        sc->type        = 0u;
        sc->first_blk   = OS9_DAT_FREE;
        sc->num_blks    = 0u;
        sc->pixels      = NULL;
        bool any_left   = false;
        for (unsigned i = 0; i < OS9_MAX_ASCRNS; i++) {
            if (w->ascrns[i].in_use) {
                any_left = true;
                break;
            }
        }
        if (!any_left) {
            w->ascrn_owner = 0u;
        }
        mgr_unlock(w->mgr);

        if (first_blk != OS9_DAT_FREE && num_blks > 0u) {
            (void)ascrn_unmap_blocks(w->mgr, proc, first_blk, num_blks, true);
            if (w->mgr->mem != NULL) {
                for (unsigned j = 0; j < num_blks; j++) {
                    os9_mem_release(w->mgr->mem, (uint16_t)(first_blk + j));
                }
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_PSCRN: {
        uint16_t stype = proc->vm.cpu.x;
        uint16_t scrn  = proc->vm.cpu.y;
        uint8_t  need  = ascrn_blocks_for_type(stype);
        if (need == 0u || scrn == 0u || scrn > OS9_MAX_ASCRNS ||
            !w->ascrns[scrn - 1u].in_use || w->ascrns[scrn - 1u].num_blks < need) {
            return OS9_E_ILLARG;
        }
        mgr_lock(w->mgr);
        w->ascrns[scrn - 1u].type = (uint8_t)stype;
        w->ascrn_active           = (uint8_t)scrn;
        if (w->win_id == w->mgr->active_win) {
            w->mgr->panel_dirty  = true;
            w->mgr->status_dirty = true;
        }
        mgr_unlock(w->mgr);
        return OS9_E_OK;
    }

    case OS9_SS_SCINF: {
        /* co3hires.asm L190-207: Y MSB = screen to unmap (if < 0x80),
         * Y LSB = screen to map (if < 0x80; returns mapped address in X). */
        uint8_t unmap_id = (uint8_t)(proc->vm.cpu.y >> 8);
        uint8_t map_id   = (uint8_t)(proc->vm.cpu.y & 0xFFu);
        if ((unmap_id & 0x80u) == 0u) {
            if (unmap_id == 0u || unmap_id > OS9_MAX_ASCRNS ||
                !w->ascrns[unmap_id - 1u].in_use) {
                return OS9_E_ILLARG;
            }
            const os9_ascrn_t *sc = &w->ascrns[unmap_id - 1u];
            if (!ascrn_unmap_blocks(w->mgr, proc, sc->first_blk, sc->num_blks, false)) {
                return OS9_E_BPADDR;
            }
        }
        if ((map_id & 0x80u) == 0u) {
            if (map_id == 0u || map_id > OS9_MAX_ASCRNS ||
                !w->ascrns[map_id - 1u].in_use) {
                return OS9_E_ILLARG;
            }
            const os9_ascrn_t *sc = &w->ascrns[map_id - 1u];
            uint16_t mapped_addr  = 0u;
            uint8_t  merr = ascrn_map_blocks(w->mgr, proc, sc->first_blk,
                                             sc->num_blks, &mapped_addr);
            if (merr != OS9_E_OK) {
                return merr;
            }
            proc->vm.cpu.x = mapped_addr;
        }
        return OS9_E_OK;
    }

    default:
        return OS9_E_UNKSVC;
    }
}

/* ---- Multi-Vue WindInt Framed Windows, Menus & Scroll Bars (cowin.asm) */

/* Fixed 3D-look palette slots, darkest to lightest (cowin.asm WColor0..3). */
enum { MV_C1 = 1u, MV_C2 = 2u, MV_C3 = 3u };

enum { MV_BAR, MV_BOX, MV_LINE };

#define MV_MAX INT16_MIN /* $8000: last pixel of the window */

/* DrawBar table entry: coordinates >= 0 count from the window's top-left
 * pixel, negative ones back from its last pixel (cowin.asm CalCord). */
typedef struct {
    uint8_t color;
    int16_t x0, y0, x1, y1;
    uint8_t op;
} mv_draw_t;

static const mv_draw_t k_mv_topbar[] = { /* TopBar */
    { MV_C2, 1,      1, -1,     6, MV_BAR  },
    { MV_C3, 0,      0, MV_MAX, 7, MV_BOX  },
    { MV_C1, 0,      7, MV_MAX, 7, MV_LINE },
    { MV_C1, MV_MAX, 0, MV_MAX, 7, MV_LINE },
};
static const mv_draw_t k_mv_fswin[] = { /* FSWinTbl */
    { MV_C2, 0,       8, 7,      MV_MAX, MV_BAR  },
    { MV_C2, 8,      -7, -8,     MV_MAX, MV_BAR  },
    { MV_C2, -7,      8, MV_MAX, MV_MAX, MV_BAR  },
    { MV_C3, 0,       8, 7,      8,      MV_LINE },
    { MV_C3, 0,       8, 0,      -1,     MV_LINE },
    { MV_C1, 7,       9, 7,      -7,     MV_LINE },
    { MV_C3, 9,      -7, -7,     -7,     MV_LINE },
    { MV_C1, 1,      -1, MV_MAX, -1,     MV_LINE },
    { MV_C3, -7,      8, MV_MAX, 8,      MV_LINE },
    { MV_C3, -7,      9, -7,     -8,     MV_LINE },
    { MV_C1, MV_MAX,  9, MV_MAX, -1,     MV_LINE },
};
static const mv_draw_t k_mv_scbar[] = { /* ScBar */
    { MV_C3, -7,  16,  MV_MAX, 16,  MV_LINE },
    { MV_C1, -7,  -16, MV_MAX, -16, MV_LINE },
    { MV_C3, 8,   -7,  8,      -1,  MV_LINE },
    { MV_C1, -16, -7,  -16,    -1,  MV_LINE },
    { MV_C1, 0,   -8,  7,      -8,  MV_LINE },
    { MV_C3, -7,  -7,  MV_MAX, -7,  MV_LINE },
    { MV_C3, -7,  -7,  -7,     -1,  MV_LINE },
};
static const mv_draw_t k_mv_sbar_erase[] = { /* SBarErs */
    { MV_C2, 9,  -6, -17, -2,  MV_BAR },
    { MV_C2, -6, 17, -1,  -17, MV_BAR },
};
static const mv_draw_t k_mv_sbox640[] = { /* SBox1 */
    { MV_C2, 0,  0,      -3,     -1,     MV_BOX  },
    { MV_C1, -2, 2,      MV_MAX, MV_MAX, MV_BAR  },
    { MV_C1, 2,  MV_MAX, MV_MAX, MV_MAX, MV_LINE },
};
static const mv_draw_t k_mv_sbox320[] = { /* SBox2 */
    { MV_C2, 0,      0,      -1,     -1,     MV_BOX  },
    { MV_C1, MV_MAX, 2,      MV_MAX, MV_MAX, MV_LINE },
    { MV_C1, 2,      MV_MAX, MV_MAX, MV_MAX, MV_LINE },
};
static const mv_draw_t k_mv_dbox[] = { /* DBox */
    { MV_C1, 0, 0, MV_MAX, MV_MAX, MV_BOX },
    { MV_C1, 2, 2, -2,     -2,     MV_BOX },
    { MV_C1, 3, 3, -3,     -3,     MV_BOX },
};
static const mv_draw_t k_mv_pbox[] = { /* L0FFC */
    { MV_C1, 0, 0, MV_MAX, MV_MAX, MV_BOX },
};

#define MV_DRAW(w, r, tbl) \
    mv_draw((w), (r), (tbl), (unsigned)(sizeof(tbl) / sizeof((tbl)[0])))

typedef struct {
    int32_t x0, y0, x1, y1; /* inclusive surface pixels */
} mv_rect_t;

typedef struct {
    uint16_t x0, y0, x1, y1;
} mv_clip_t;

static uint8_t mv_cell_h(const os9_win_t *w) {
    const os9_sty_info_t *info = os9_sty_lookup(w->sty);
    return info ? info->cell_h : 8u;
}

static mv_rect_t mv_cells_to_px(const os9_win_t *w, unsigned col, unsigned row,
                                unsigned cols, unsigned rows) {
    uint8_t ch = mv_cell_h(w);
    mv_rect_t r = { (int32_t)(col * 8u), (int32_t)(row * ch),
                    (int32_t)((col + cols) * 8u) - 1, (int32_t)((row + rows) * ch) - 1 };
    return r;
}

static mv_rect_t mv_frame_px(const os9_win_t *w) {
    return mv_cells_to_px(w, w->win_x, w->win_y, w->win_w, w->win_h);
}

static mv_clip_t mv_open_clip(os9_win_t *w, mv_rect_t r) {
    mv_clip_t c = { w->gfx.clip_x0, w->gfx.clip_y0, w->gfx.clip_x1, w->gfx.clip_y1 };
    os9_gfx_surface_set_clip(&w->gfx, (uint16_t)r.x0, (uint16_t)r.y0,
                             (uint16_t)(r.x1 + 1), (uint16_t)(r.y1 + 1));
    return c;
}

static void mv_close_clip(os9_win_t *w, mv_clip_t c) {
    w->gfx.clip_x0 = c.x0;
    w->gfx.clip_y0 = c.y0;
    w->gfx.clip_x1 = c.x1;
    w->gfx.clip_y1 = c.y1;
}

static uint16_t mv_color(const os9_win_t *w, uint8_t c) {
    /* 2-color screens: every non-zero slot is the foreground bit (GetColr). */
    if (w->gfx.bpp == 1u) return (c != 0u) ? 1u : 0u;
    if (w->gfx.bpp == 16u) return w->scr->pal256[c];
    return c;
}

/* Resolve one DrawBar coordinate against `lo`..`hi`. `extra` is the number of
 * pixels a native 10-line cell adds to the 8-line cell the tables assume. */
static int32_t mv_coord(int16_t v, int32_t lo, int32_t hi, int32_t extra) {
    if (v == MV_MAX) return hi;
    int32_t n = (v < 0) ? -(int32_t)v : (int32_t)v;
    n += (n >= 15) ? 2 * extra : ((n >= 6) ? extra : 0);
    return (v < 0) ? hi - n : lo + n;
}

static void mv_draw(os9_win_t *w, mv_rect_t r, const mv_draw_t *t, unsigned n) {
    int32_t extra = (int32_t)mv_cell_h(w) - 8;
    for (; n > 0u; n--, t++) {
        int32_t  x0 = mv_coord(t->x0, r.x0, r.x1, 0);
        int32_t  y0 = mv_coord(t->y0, r.y0, r.y1, extra);
        int32_t  x1 = mv_coord(t->x1, r.x0, r.x1, 0);
        int32_t  y1 = mv_coord(t->y1, r.y0, r.y1, extra);
        uint16_t c  = mv_color(w, t->color);
        if (t->op == MV_BAR)      os9_gfx_bar(&w->gfx, x0, y0, x1, y1, OS9_GFX_PLAIN(c));
        else if (t->op == MV_BOX) os9_gfx_box(&w->gfx, x0, y0, x1, y1, OS9_GFX_PLAIN(c));
        else                      os9_gfx_line(&w->gfx, x0, y0, x1, y1, OS9_GFX_PLAIN(c));
    }
}

static size_t mv_text_len(const uint8_t *buf, size_t max_len) {
    size_t n = 0u;
    while (n < max_len && buf[n] != 0u) {
        n++;
    }
    return n;
}

/* Draw one 8-pixel chrome cell from the menu text font or the gadget font. */
static void mv_put_char(os9_win_t *w, int32_t x, int32_t y, bool gadget, uint8_t ch,
                        uint16_t fg, uint16_t bg, bool opaque, bool bold) {
    uint8_t rows[GFX_GLYPH_H];
    uint8_t buf = 0x03u; /* Fnt.G8x8 */
    if (!gadget) {
        /* Menu text uses font $C8:$27 (cowin.asm L12D7), else Fnt.S8x8. */
        buf = (gfx_find_font(w->mgr, 0xC8u, 0x27u) != NULL) ? 0x27u : 0x01u;
    }
    uint8_t cell = gfx_glyph(w->mgr, 0xC8u, buf, ch, rows);
    if (opaque) {
        os9_gfx_bar(&w->gfx, x, y, x + 7, y + (int32_t)mv_cell_h(w) - 1, OS9_GFX_PLAIN(bg));
    }
    os9_gfx_draw_glyph(&w->gfx, x, y, rows, cell, GFX_GLYPH_H, fg, bg, false, bold, false);
}

/* Draw the active menu bar from the caller's WN.* / MN.* descriptors
 * (cowin.asm L13FA/L1404). Text is inverse, so it uses the saved BColor. */
static uint8_t mv_draw_menubar(os9_win_t *w, os9_proc_t *proc, uint16_t desc_addr) {
    if (!w->is_gfx || !w->gfx.allocated) return OS9_E_OK;
    if (desc_addr == 0u) return OS9_E_ILLARG;
    /* Descriptors live in the process that issued SS.WnSet (Gt.Proc). */
    if (proc->pid != w->mv_owner_pid && w->mgr->kernel != NULL) {
        proc = os9_kernel_find_proc(w->mgr->kernel, w->mv_owner_pid);
        if (proc == NULL) return OS9_E_OK;
    }

    uint8_t wn[OS9_MV_WN_SIZ];
    if (!os9_vm_copy_from_guest(&proc->vm, desc_addr, wn, sizeof(wn))) {
        return OS9_E_READ;
    }
    if (os9_be16(&wn[23]) != OS9_MV_WINSYNC) {
        return OS9_E_ILLARG;
    }
    uint8_t nmenus = wn[20];
    if (nmenus > OS9_MV_MAX_MENUS) nmenus = 0u; /* cowin.asm: >10 prints none */
    uint16_t bar_ptr = os9_be16(&wn[32]);

    mv_rect_t r    = mv_frame_px(w);
    mv_clip_t clip = mv_open_clip(w, r);
    uint16_t  ink  = mv_color(w, w->mv_bg);

    MV_DRAW(w, r, k_mv_topbar);
    mv_put_char(w, r.x0 + 8, r.y0, true, 0xC7u, ink, 0u, false, false);

    w->mv_nmenus = 0u;
    if (nmenus > 0u && bar_ptr != 0u) {
        unsigned col  = 2u;
        int      left = (int)w->win_w - 2; /* columns still free on the bar */
        for (uint8_t i = 0u; i < nmenus && left > 1; i++) {
            uint8_t mn[OS9_MV_MN_SIZ];
            uint16_t maddr = (uint16_t)(bar_ptr + (uint16_t)i * OS9_MV_MN_SIZ);
            if (!os9_vm_copy_from_guest(&proc->vm, maddr, mn, sizeof(mn))) {
                break;
            }
            bool   tandy = (mn[15] == OS9_MID_TDY);
            size_t tlen  = tandy ? 1u : mv_text_len(mn, 15u);
            if ((int)tlen > left - 1) tlen = (size_t)(left - 1);

            /* Each title owns a leading and a trailing space column. */
            for (size_t c = 0u; c < tlen; c++) {
                mv_put_char(w, r.x0 + (int32_t)(col + 1u + c) * 8, r.y0, tandy,
                            tandy ? 0xCBu : mn[c], ink, 0u, false, mn[18] != 0u);
            }
            os9_mv_menu_t *m = &w->mv_menus[w->mv_nmenus++];
            m->id        = mn[15];
            m->start_col = (uint8_t)col;
            m->end_col   = (uint8_t)(col + tlen + 1u);
            m->xsiz      = mn[16];
            m->nitems    = mn[17];
            m->enabled   = mn[18];
            m->items_ptr = os9_be16(&mn[21]);
            m->title_ptr = maddr;
            col  += (unsigned)tlen + 2u;
            left -= (int)tlen + 2;
        }
    } else {
        /* No menus: show the window title (WN.TTL). CoWin leaves the active bar
         * blank here and only titles inactive windows; the title is kept since
         * every pico-os9 window owns the whole panel. */
        size_t tlen = mv_text_len(wn, 20u);
        for (size_t c = 0u; c < tlen && c + 4u < w->win_w; c++) {
            mv_put_char(w, r.x0 + (int32_t)(3u + c) * 8, r.y0, false, wn[c],
                        ink, 0u, false, true);
        }
    }
    mv_close_clip(w, clip);
    return OS9_E_OK;
}

/* PutBlk one Grp $CE scroll gadget (SYS/stdwnd), or draw a stand-in for it. */
static void mv_put_gadget(os9_win_t *w, uint8_t buf, int32_t x, int32_t y) {
    static const uint8_t k_arrow[4][GFX_GLYPH_H] = {
        { 0x00u, 0x10u, 0x38u, 0x7Cu, 0x10u, 0x10u, 0x10u, 0x00u }, /* up    */
        { 0x00u, 0x10u, 0x10u, 0x10u, 0x7Cu, 0x38u, 0x10u, 0x00u }, /* down  */
        { 0x00u, 0x10u, 0x30u, 0x7Eu, 0x30u, 0x10u, 0x00u, 0x00u }, /* left  */
        { 0x00u, 0x08u, 0x0Cu, 0x7Eu, 0x0Cu, 0x08u, 0x00u, 0x00u }, /* right */
    };
    const os9_gp_buf_t *b = os9_gp_find(&w->mgr->gp, 0xCEu, buf);
    if (b != NULL && b->bpp == w->gfx.bpp &&
        os9_gp_putblk(&w->mgr->gp, &w->gfx, 0xCEu, buf, x, y, NULL, OS9_LSET_NONE) == OS9_E_OK) {
        return;
    }
    if (buf <= 4u) {
        os9_gfx_draw_glyph(&w->gfx, x, y, k_arrow[buf - 1u], 8u, GFX_GLYPH_H,
                           mv_color(w, 0u), mv_color(w, MV_C2), true, false, false);
        return;
    }
    int32_t x1 = x + ((buf == 5u) ? 5 : 7);
    int32_t y1 = y + ((buf == 5u) ? 6 : 4);
    os9_gfx_bar(&w->gfx, x, y, x1, y1, OS9_GFX_PLAIN(mv_color(w, MV_C3)));
    os9_gfx_line(&w->gfx, x, y1, x1, y1, OS9_GFX_PLAIN(mv_color(w, MV_C1)));
    os9_gfx_line(&w->gfx, x1, y, x1, y1, OS9_GFX_PLAIN(mv_color(w, MV_C1)));
}

/* SS.SBar: erase and redraw both scroll markers (cowin.asm DfltBar). */
static void mv_draw_sbars(os9_win_t *w, uint8_t hpos, uint8_t vpos) {
    if (!w->is_gfx || !w->gfx.allocated || w->mv_wtype != OS9_WT_FSWIN) return;
    w->mv_sbar_h = hpos;
    w->mv_sbar_v = vpos;
    if (w->win_w < 5u || w->win_h < 6u) return;

    mv_rect_t r    = mv_frame_px(w);
    mv_clip_t clip = mv_open_clip(w, r);
    uint8_t   ch   = mv_cell_h(w);
    MV_DRAW(w, r, k_mv_sbar_erase);

    int32_t hc = ((unsigned)hpos + 5u <= w->win_w) ? (int32_t)hpos + 1 : (int32_t)w->win_w - 3;
    mv_put_gadget(w, 6u, r.x0 + hc * 8, r.y1 - (int32_t)ch + 2);
    int32_t vc = ((unsigned)vpos + 6u <= w->win_h) ? (int32_t)vpos + 2 : (int32_t)w->win_h - 3;
    mv_put_gadget(w, 5u, r.x1 - 6, r.y0 + vc * ch);
    mv_close_clip(w, clip);
}

/* Draw a framed scroll-barred window's side bars (cowin.asm FSWin + L108C). */
static void mv_draw_fswin(os9_win_t *w, mv_rect_t r) {
    MV_DRAW(w, r, k_mv_fswin);
    mv_draw_sbars(w, 0u, 0u);
    int32_t extra = (int32_t)mv_cell_h(w) - 8;
    mv_put_gadget(w, 1u, r.x1 - 7, r.y0 + 8 + extra);
    mv_put_gadget(w, 2u, r.x1 - 7, r.y1 - 15 - 2 * extra);
    mv_put_gadget(w, 3u, r.x0, r.y1 - 7 - extra);
    mv_put_gadget(w, 4u, r.x1 - 15, r.y1 - 7 - extra);
    MV_DRAW(w, r, k_mv_scbar);
}

/* SS.WnSet ($86): frame the whole device/overlay window (cowin.asm L0D23). */
static uint8_t handle_mv_wnset(os9_win_t *w, os9_proc_t *proc) {
    uint8_t wtype = (uint8_t)(proc->vm.cpu.y & 0xFFu);
    if (wtype > OS9_WT_PBOX) {
        return OS9_E_ILLARG;
    }
    auto_define_if_needed(w);
    if (!w->is_gfx || !w->gfx.allocated) {
        if (wtype == OS9_WT_NBOX) {
            w->mv_wtype = OS9_WT_NBOX;
            return OS9_E_OK;
        }
        return OS9_E_IWDEF;
    }

    /* Validate WN.* descriptor BEFORE mutating window state or drawing (M7). */
    uint16_t desc_addr = proc->vm.cpu.x;
    bool     framed    = (wtype == OS9_WT_FWIN || wtype == OS9_WT_FSWIN);
    if (framed) {
        uint8_t wn[OS9_MV_WN_SIZ];
        if (!os9_vm_copy_from_guest(&proc->vm, desc_addr, wn, sizeof(wn))) {
            return OS9_E_READ;
        }
        if (os9_be16(&wn[23]) != OS9_MV_WINSYNC) {
            return OS9_E_ILLARG;
        }
        /* WN.XMIN / WN.YMIN must fit the window (cowin.asm L0D80). */
        if (w->win_w < wn[21] || w->win_h < wn[22]) {
            return OS9_E_ICOORD;
        }
    }

    w->mv_wtype     = wtype;
    w->mv_owner_pid = framed ? proc->pid : 0u;
    w->mv_desc_addr = framed ? desc_addr : 0u;
    w->mv_nmenus    = 0u;
    w->mv_fg        = w->fg_idx;
    w->mv_bg        = w->bg_idx;

    /* Clear the full window in BColor, then draw the frame over it. */
    mgr_lock(w->mgr);
    (void)apply_cwarea(w, w->win_x, w->win_y, w->win_w, w->win_h);
    mgr_unlock(w->mgr);
    os9_gfx_surface_clear(&w->gfx, active_bg_color(w), true);
    if (wtype == OS9_WT_NBOX) {
        return OS9_E_OK;
    }

    mv_rect_t r    = mv_frame_px(w);
    mv_clip_t clip = mv_open_clip(w, r);
    switch (wtype) {
    case OS9_WT_FSWIN: mv_draw_fswin(w, r);       break;
    case OS9_WT_SBOX:
        if (w->gfx.width == 640u) MV_DRAW(w, r, k_mv_sbox640);
        else                      MV_DRAW(w, r, k_mv_sbox320);
        break;
    case OS9_WT_DBOX:  MV_DRAW(w, r, k_mv_dbox);  break;
    default:           MV_DRAW(w, r, k_mv_pbox);  break; /* FWin, PBox */
    }
    mv_close_clip(w, clip);
    if (framed) {
        (void)mv_draw_menubar(w, proc, desc_addr);
    }

    /* Leave a 1-cell margin on every side (cowin.asm L11F3); PBox keeps all. */
    if (wtype != OS9_WT_PBOX && w->win_w > 2u && w->win_h > 2u) {
        mgr_lock(w->mgr);
        (void)apply_cwarea(w, (uint8_t)(w->win_x + 1u), (uint8_t)(w->win_y + 1u),
                           (uint8_t)(w->win_w - 2u), (uint8_t)(w->win_h - 2u));
        mgr_unlock(w->mgr);
    }
    return OS9_E_OK;
}

/* Draw the open menu's title: opaque FColor on BColor while its pull-down is
 * up (cowin.asm L1728), or back on the bar once it closes (L19F3/FixMenu). */
static void mv_dd_draw_title(os9_win_t *w, const os9_mv_dropdown_t *dd, bool open) {
    mv_rect_t r    = mv_frame_px(w);
    uint8_t   ch   = dd->ch;
    mv_rect_t t    = { r.x0 + (int32_t)dd->title_col * 8, r.y0,
                       r.x0 + (int32_t)(dd->title_col + dd->title_len + 2u) * 8 - 1,
                       r.y0 + (int32_t)ch - 1 };
    if (t.x1 > r.x1) t.x1 = r.x1;
    mv_clip_t clip = mv_open_clip(w, t);
    bool      tandy = (dd->menu_id == OS9_MID_TDY);
    uint16_t  fg = mv_color(w, open ? w->mv_fg : w->mv_bg);
    if (open) {
        os9_gfx_bar(&w->gfx, t.x0, t.y0, t.x1, t.y1, OS9_GFX_PLAIN(mv_color(w, w->mv_bg)));
    } else {
        MV_DRAW(w, r, k_mv_topbar);
    }
    for (uint8_t c = 0u; c < dd->title_len; c++) {
        mv_put_char(w, t.x0 + (int32_t)(c + 1u) * 8, t.y0, tandy,
                    tandy ? 0xCBu : dd->title[c], fg, 0u, false, true);
    }
    mv_close_clip(w, clip);
}

static void mv_dd_redraw(os9_win_mgr_t *mgr) {
    os9_mv_dropdown_t *dd = &mgr->mv_dd;
    if (!dd->active) return;
    os9_win_t *w = &mgr->wins[dd->win_id % OS9_MAX_WINDOWS];
    if (!w->is_gfx || !w->gfx.allocated) return;

    /* A WT.SBox overlay in the colors saved by SS.WnSet (cowin.asm L17E9). */
    uint16_t  fg = mv_color(w, w->mv_fg);
    uint16_t  bg = mv_color(w, w->mv_bg);
    mv_rect_t r  = { (int32_t)dd->box_x, (int32_t)dd->box_y,
                     (int32_t)dd->box_x + (int32_t)dd->box_w - 1,
                     (int32_t)dd->box_y + (int32_t)dd->box_h - 1 };
    mv_clip_t clip = mv_open_clip(w, r);
    os9_gfx_bar(&w->gfx, r.x0, r.y0, r.x1, r.y1, OS9_GFX_PLAIN(bg));
    if (w->gfx.width == 640u) MV_DRAW(w, r, k_mv_sbox640);
    else                      MV_DRAW(w, r, k_mv_sbox320);

    /* Items fill the inner cells; enabled ones are bold, the current inverse. */
    mv_rect_t in = { r.x0 + dd->cw, r.y0 + dd->ch, r.x1 - dd->cw, r.y1 - dd->ch };
    os9_gfx_surface_set_clip(&w->gfx, (uint16_t)in.x0, (uint16_t)in.y0,
                             (uint16_t)(in.x1 + 1), (uint16_t)(in.y1 + 1));
    for (uint8_t i = 0u; i < dd->nitems; i++) {
        int32_t y   = in.y0 + (int32_t)i * dd->ch;
        bool    en  = (dd->enabled[i] != 0u);
        bool    sel = en && (i == dd->sel);
        if (sel) {
            os9_gfx_bar(&w->gfx, in.x0, y, in.x1, y + (int32_t)dd->ch - 1, OS9_GFX_PLAIN(fg));
        }
        for (size_t k = 0u; dd->items[i][k] != '\0'; k++) {
            mv_put_char(w, in.x0 + (int32_t)k * dd->cw, y, false, (uint8_t)dd->items[i][k],
                        sel ? bg : fg, 0u, false, en);
        }
    }
    mv_close_clip(w, clip);
    mgr->panel_dirty = true;
}

static void mv_dd_finish(os9_win_mgr_t *mgr, uint8_t menu_id, uint8_t item_num,
                         uint8_t err_code) {
    os9_mv_dropdown_t *dd = &mgr->mv_dd;
    mgr_lock(mgr);
    if (!dd->active) {
        mgr_unlock(mgr);
        return;
    }

    os9_win_t *w = &mgr->wins[dd->win_id % OS9_MAX_WINDOWS];
    if (dd->saved_bg && w->is_gfx && w->gfx.allocated) {
        uint16_t sx0 = w->gfx.clip_x0, sy0 = w->gfx.clip_y0;
        uint16_t sx1 = w->gfx.clip_x1, sy1 = w->gfx.clip_y1;
        w->gfx.clip_x0 = 0u;
        w->gfx.clip_y0 = 0u;
        w->gfx.clip_x1 = w->gfx.width;
        w->gfx.clip_y1 = w->gfx.height;
        (void)os9_gp_putblk(&mgr->gp, &w->gfx, GRP_OWN, GRP_OWN_MENU,
                            (int32_t)dd->box_x, (int32_t)dd->box_y, NULL, OS9_LSET_NONE);
        w->gfx.clip_x0 = sx0;
        w->gfx.clip_y0 = sy0;
        w->gfx.clip_x1 = sx1;
        w->gfx.clip_y1 = sy1;
        mgr->panel_dirty = true;
    }
    if (w->is_gfx && w->gfx.allocated) {
        mv_dd_draw_title(w, dd, false);
    }
    if (dd->saved_bg) {
        (void)os9_gp_kill(&mgr->gp, mgr->mem, GRP_OWN, GRP_OWN_MENU);
    }

    uint8_t wpid = dd->wait_pid;
    dd->active   = false;
    dd->saved_bg = false;
    dd->wait_pid = 0u;
    mgr_unlock(mgr);

    if (mgr->kernel != NULL && wpid != 0u) {
        os9_proc_t *p = os9_kernel_find_proc(mgr->kernel, wpid);
        if (p != NULL && p->state == OS9_PROC_WAIT_IO) {
            if (err_code != OS9_E_OK) {
                os9_sys_err(p, err_code);
            } else {
                p->vm.cpu.a = menu_id;
                p->vm.cpu.b = item_num;
                os9_sys_ok(p);
            }
            p->state = OS9_PROC_READY;
        }
    }
}

bool os9_win_mv_dd_cancel_pid(os9_win_mgr_t *mgr, uint8_t pid, uint8_t err_code) {
    if (mgr == NULL || pid == 0u || !mgr->mv_dd.active || mgr->mv_dd.wait_pid != pid) {
        return false;
    }
    mv_dd_finish(mgr, 0u, 0u, err_code);
    return true;
}

bool os9_win_mv_dd_key(os9_win_mgr_t *mgr, const os9_scf_dev_t *dev, uint8_t ch) {
    if (mgr == NULL || !mgr->mv_dd.active) return false;
    os9_mv_dropdown_t *dd = &mgr->mv_dd;
    /* Only intercept keys from the active window that owns this dropdown (H3). */
    if (dd->win_id != mgr->active_win) return false;
    if (dev != NULL && dev != &mgr->wins[dd->win_id % OS9_MAX_WINDOWS].scf) return false;

    if (ch == 0x1Bu || ch == OS9_C_INTR || ch == OS9_C_QUIT) {
        mv_dd_finish(mgr, 0u, 0u, OS9_E_OK);
        return true;
    }
    if (ch == OS9_C_CR || ch == ' ') {
        if (dd->sel < dd->nitems && dd->enabled[dd->sel] != 0u) {
            mv_dd_finish(mgr, dd->menu_id, (uint8_t)(dd->sel + 1u), OS9_E_OK);
        } else {
            mv_dd_finish(mgr, 0u, 0u, OS9_E_OK);
        }
        return true;
    }
    if (ch == 0x0Cu || ch == 'k' || ch == 'K') { /* Up (skip disabled items, L5) */
        if (dd->nitems > 0u) {
            mgr_lock(mgr);
            uint8_t cand = dd->sel;
            for (uint8_t step = 0u; step < dd->nitems; step++) {
                cand = (cand == 0u) ? (uint8_t)(dd->nitems - 1u) : (uint8_t)(cand - 1u);
                if (dd->enabled[cand] != 0u) {
                    dd->sel = cand;
                    break;
                }
            }
            mv_dd_redraw(mgr);
            mgr_unlock(mgr);
        }
        return true;
    }
    if (ch == 0x0Au || ch == 'j' || ch == 'J') { /* Down (skip disabled items, L5) */
        if (dd->nitems > 0u) {
            mgr_lock(mgr);
            uint8_t cand = dd->sel;
            for (uint8_t step = 0u; step < dd->nitems; step++) {
                cand = (uint8_t)((cand + 1u) % dd->nitems);
                if (dd->enabled[cand] != 0u) {
                    dd->sel = cand;
                    break;
                }
            }
            mv_dd_redraw(mgr);
            mgr_unlock(mgr);
        }
        return true;
    }
    return true; /* Consume other keys while pull-down menu is open */
}

static uint8_t handle_mv_mnsel(os9_win_t *w, os9_proc_t *proc) {
    proc->vm.cpu.a = 0u;
    proc->vm.cpu.b = 0u;
    if (w->mgr == NULL || w->win_id != w->mgr->active_win ||
        !w->is_gfx || !w->gfx.allocated ||
        (w->mv_wtype != OS9_WT_FWIN && w->mv_wtype != OS9_WT_FSWIN)) {
        return OS9_E_OK;
    }

    const uint8_t cw = 8u;
    const uint8_t ch = mv_cell_h(w);
    const mv_rect_t fr = mv_frame_px(w);
    const int32_t fx0 = fr.x0, fy0 = fr.y0, fx1 = fr.x1, fy1 = fr.y1;

    const os9_mouse_state_t *m = &w->mgr->mouse;
    int32_t mx = 0, my = 0;
    mouse_to_surf(w, m->x, m->y, &mx, &my);

    if (mx < fx0 || mx > fx1 || my < fy0 || my > fy1) {
        return OS9_E_OK;
    }

    uint8_t col = (uint8_t)((mx - fx0) / cw);
    if (my < fy0 + (int32_t)ch) {
        /* Top menu bar */
        if (col <= 1u) {
            proc->vm.cpu.a = OS9_MID_CLS;
            return OS9_E_OK;
        }
        for (uint8_t i = 0u; i < w->mv_nmenus; i++) {
            if (col >= w->mv_menus[i].start_col && col <= w->mv_menus[i].end_col) {
                if (w->mv_menus[i].enabled == 0u) {
                    return OS9_E_OK;
                }
                uint8_t nits = w->mv_menus[i].nitems;
                if (nits > 20u) nits = 20u;
                if (nits == 0u || w->mv_menus[i].items_ptr == 0u ||
                    w->mgr->kernel == NULL) {
                    proc->vm.cpu.a = w->mv_menus[i].id;
                    proc->vm.cpu.b = (nits > 0u) ? 1u : 0u;
                    return OS9_E_OK;
                }
                /* Cancel any stale dropdown before building a new one (M1). */
                if (w->mgr->mv_dd.active) {
                    mv_dd_finish(w->mgr, 0u, 0u, OS9_E_OK);
                }
                os9_mv_dropdown_t tmp;
                memset(&tmp, 0, sizeof(tmp));
                uint8_t first_en = 0u;
                bool found_en = false;
                for (uint8_t j = 0u; j < nits; j++) {
                    uint8_t mi[OS9_MV_MI_SIZ];
                    uint16_t iaddr = (uint16_t)(w->mv_menus[i].items_ptr + (uint16_t)j * OS9_MV_MI_SIZ);
                    if (!os9_vm_copy_from_guest(&proc->vm, iaddr, mi, sizeof(mi))) {
                        nits = j;
                        break;
                    }
                    size_t tl = mv_text_len(mi, 15u);
                    memcpy(tmp.items[j], mi, tl);
                    tmp.items[j][tl] = '\0';
                    tmp.enabled[j] = mi[15];
                    if (!found_en && tmp.enabled[j] != 0u) {
                        first_en = j;
                        found_en = true;
                    }
                }
                /* Pull-down cells: MN.XSIZ + 2 wide, items + 2 tall, from the
                 * row below the bar, flushed right if it would overrun the
                 * window and shortened if too tall (cowin.asm L1772-L17E5). */
                unsigned cells_w = (unsigned)w->mv_menus[i].xsiz + 2u;
                unsigned cells_h = (unsigned)nits + 2u;
                if (cells_w > w->win_w) cells_w = w->win_w;
                if (cells_h >= w->win_h) cells_h = (w->win_h > 0u) ? w->win_h - 1u : 0u;
                if (nits == 0u || cells_w < 3u || cells_h < 3u) {
                    return OS9_E_OK;
                }
                nits = (uint8_t)(cells_h - 2u);
                if (first_en >= nits) {
                    first_en = 0u;
                }
                unsigned bcol = w->mv_menus[i].start_col;
                if (bcol + cells_w >= w->win_w) {
                    bcol = w->win_w - cells_w;
                }
                uint16_t bx = (uint16_t)(fx0 + (int32_t)bcol * cw);
                uint16_t by = (uint16_t)(fy0 + ch);
                uint16_t bw = (uint16_t)(cells_w * cw);
                uint16_t bh = (uint16_t)(cells_h * ch);
                tmp.title_col = w->mv_menus[i].start_col;
                tmp.title_len = (uint8_t)(w->mv_menus[i].end_col - w->mv_menus[i].start_col - 1u);
                if (w->mv_menus[i].id != OS9_MID_TDY) {
                    uint16_t taddr = (uint16_t)(w->mv_menus[i].title_ptr);
                    if (!os9_vm_copy_from_guest(&proc->vm, taddr, tmp.title, 15u)) {
                        return OS9_E_READ;
                    }
                }
                tmp.active   = true;
                tmp.win_id   = w->win_id;
                tmp.wait_pid = proc->pid;
                tmp.menu_id  = w->mv_menus[i].id;
                tmp.nitems   = nits;
                tmp.sel      = first_en;
                tmp.box_x    = bx;
                tmp.box_y    = by;
                tmp.box_w    = bw;
                tmp.box_h    = bh;
                tmp.cw       = cw;
                tmp.ch       = ch;

                /* Save pixels outside spinlock (Core 0 is sole writer, reduces Core 1 stall). */
                uint8_t gerr = get_block(w, GRP_OWN, GRP_OWN_MENU,
                                         (int32_t)bx, (int32_t)by, bw, bh);
                tmp.saved_bg = (gerr == OS9_E_OK);

                mgr_lock(w->mgr);
                w->mgr->mv_dd = tmp;
                mv_dd_draw_title(w, &w->mgr->mv_dd, true);
                mv_dd_redraw(w->mgr);
                mgr_unlock(w->mgr);
                proc->state = OS9_PROC_WAIT_IO;
                return OS9_E_OK;
            }
        }
        return OS9_E_OK;
    }

    if (w->mv_wtype == OS9_WT_FSWIN) {
        int32_t vx0 = fx1 - (int32_t)cw + 1;
        int32_t hy0 = fy1 - (int32_t)ch + 1;
        if (mx >= vx0 && my >= hy0) {
            proc->vm.cpu.a = OS9_MID_GRW;
        } else if (mx >= vx0) {
            if (my < fy0 + 2 * (int32_t)ch)       proc->vm.cpu.a = OS9_MID_SUP;
            else if (my >= hy0 - (int32_t)ch)     proc->vm.cpu.a = OS9_MID_SDN;
        } else if (my >= hy0) {
            if (mx < fx0 + (int32_t)cw)           proc->vm.cpu.a = OS9_MID_SLT;
            else if (mx >= vx0 - (int32_t)cw)     proc->vm.cpu.a = OS9_MID_SRT;
        }
    }
    return OS9_E_OK;
}

uint8_t os9_win_setstt(os9_win_t *w, os9_proc_t *proc, uint8_t code,
                       os9_kernel_t *k) {
    (void)k;
    if (w == NULL || w->mgr == NULL) return OS9_E_BPNUM;

    if (w->is_vdg) {
        auto_define_if_needed(w);
        if (!w->defined) return OS9_E_NORAM;
        switch (code) {
        case OS9_SS_AAGBF:
            return vdg_add_buffer(w, proc);
        case OS9_SS_SLGBF:
            return vdg_select_buffer(w, proc);
        case OS9_SS_MPGPB:
        case OS9_SS_DFPAL:
        case OS9_SS_WNSET:
        case OS9_SS_SBAR:
        case OS9_SS_UMBAR:
            return OS9_E_UNKSVC;
        case OS9_SS_PSCRN: /* screen 0 is this one, whatever the type (L061B) */
            if (proc->vm.cpu.y == 0u && proc->vm.cpu.x <= 4u) code = OS9_SS_DSCRN;
            break;
        default:
            break;
        }
    }

    switch (code) {
    case OS9_SS_DFPAL: {
        uint16_t src = proc->vm.cpu.x;
        for (uint16_t i = 0; i < 16u; i++) {
            uint8_t b = 0u;
            if (!os9_vm_read8(&proc->vm, (uint16_t)(src + i), &b)) {
                return OS9_E_READ;
            }
            w->mgr->default_pal[i] = (uint8_t)(b & 0x3Fu);
        }
        return OS9_E_OK;
    }

    case OS9_SS_MONTR: {
        /* Exact vtio.asm L1649-1661: X = 0 (CMP), 1 (RGB), 2 (Mono), else E$IllArg. */
        if (proc->vm.cpu.x > 2u) {
            return OS9_E_ILLARG;
        }
        uint8_t new_mon = (uint8_t)proc->vm.cpu.x;
        mgr_lock(w->mgr);
        w->mgr->monitor_type = new_mon;
        for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
            os9_win_t *wi = &w->mgr->wins[i];
            sync_win_ascrn_pal(wi);
            const os9_sty_info_t *info = os9_sty_lookup(wi->sty);
            if (info != NULL && !info->is_native) {
                memcpy(wi->scr->text.palette, wi->scr->ascrn_pal, sizeof(wi->scr->text.palette));
                memcpy(wi->scr->pal256, wi->scr->ascrn_pal, sizeof(wi->scr->text.palette));
            }
        }
        w->mgr->panel_dirty = true;
        mgr_unlock(w->mgr);
        return OS9_E_OK;
    }

    case OS9_SS_ASCRN:
    case OS9_SS_DSCRN:
    case OS9_SS_FSCRN:
    case OS9_SS_PSCRN:
    case OS9_SS_SCINF:
        return handle_ascrn_setstt(w, proc, code);

    case OS9_SS_MPGPB:
        return handle_mpgpb(w, proc);

    case OS9_SS_MSSIG: {
        /* Exact vtio.asm:1470-1490: if active and button already pending, fire
         * immediately and clear pending; otherwise arm (PID, sig). */
        uint8_t sig = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        if (w->win_id == w->mgr->active_win && w->mgr->mouse.sig_pending) {
            w->mgr->mouse.sig_pending = false;
            if (k != NULL) {
                (void)os9_kernel_send_signal(k, proc->pid, sig);
            }
            return OS9_E_OK;
        }
        w->ms_sig_pid  = proc->pid;
        w->ms_sig_code = sig;
        return OS9_E_OK;
    }

    case OS9_SS_RELEA:
        if (w->ms_sig_pid == proc->pid) {
            w->ms_sig_pid  = 0u;
            w->ms_sig_code = 0u;
        }
        return OS9_E_OK;

    case OS9_SS_MOUSE: {
        /* Exact vtio.asm:1514-1532:
         *   R$X MSB = sample rate ($FF = leave unchanged)
         *   R$X LSB = button timeout ($FF = leave unchanged)
         *   R$Y LSB = auto-follow flag (0 = OFF, else = ON) */
        uint8_t smpl = (uint8_t)(proc->vm.cpu.x >> 8);
        uint8_t to   = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        uint8_t af   = (uint8_t)(proc->vm.cpu.y & 0xFFu);
        if (smpl != 0xFFu) w->ms_sample_rate = smpl;
        if (to != 0xFFu)   w->ms_timeout     = to;
        w->ms_auto_follow = (af != 0u);
        if (w->win_id == w->mgr->active_win) {
            if (to != 0xFFu) w->mgr->mouse.to_tm = to;
            mgr_lock(w->mgr);
            follow_mouse(w->mgr);
            mgr_unlock(w->mgr);
        }
        return OS9_E_OK;
    }

    case OS9_SS_GIP:
    case OS9_SS_GIP2: {
        /* vtio.asm:1540-1565 + M6: R$X MSB = Pt.Res (0/1, $FF unchanged),
         * R$X LSB = Pt.Actv (0/1/2, $FF unchanged). Apply to global mouse state. */
        uint8_t res  = (uint8_t)(proc->vm.cpu.x >> 8);
        uint8_t port = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        if (res != 0xFFu) {
            if (res > 1u) return OS9_E_ILLARG;
            w->mgr->mouse.res = res;
        }
        if (port != 0xFFu) {
            if (port > 2u) return OS9_E_ILLARG;
            w->mgr->mouse.actv = port;
        }
        return OS9_E_OK;
    }

    case OS9_SS_TONE: {
        /* Exact CoCo 3 snddrv_cc3.asm:68-83:
         *   Y = pitch (1..4095, else E$IllArg)
         *   X MSB = volume (0..63, masked & 0x3F; 0 = silent immediate OK)
         *   X LSB = duration in 1/60 s ticks (0 = silent immediate OK) */
        uint16_t pitch = proc->vm.cpu.y;
        if (pitch == 0u || pitch >= 0x1000u) {
            return OS9_E_ILLARG;
        }
        uint8_t vol = (uint8_t)((proc->vm.cpu.x >> 8) & 0x3Fu);
        uint8_t dur = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        if (vol > 0u && dur > 0u) {
            if (w->mgr->on_tone != NULL) {
                w->mgr->on_tone(w->mgr->tone_ctx, vol, dur, pitch);
            }
            if (k != NULL && proc->pending_sig == 0u) {
                proc->sleep_timed      = true;
                proc->sleep_preserve_x = true;
                proc->sleep_ticks      = dur;
                proc->p_state_flags   |= OS9_PS_TIMSLEEP;
                proc->state            = OS9_PROC_SLEEP;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_OPEN:
    case OS9_SS_CLOSE:
        return OS9_E_OK;

    case OS9_SS_WNSET:
        return handle_mv_wnset(w, proc);

    case OS9_SS_SBAR:
        mv_draw_sbars(w, (uint8_t)(proc->vm.cpu.x & 0xFFu),
                      (uint8_t)(proc->vm.cpu.y & 0xFFu));
        return OS9_E_OK;

    case OS9_SS_UMBAR:
        if (w->mv_wtype == OS9_WT_FWIN || w->mv_wtype == OS9_WT_FSWIN) {
            return mv_draw_menubar(w, proc, w->mv_desc_addr);
        }
        return OS9_E_OK;

    default:
        return OS9_E_UNKSVC;
    }
}

/* ---- SCF Driver Hook Thunks ------------------------------------------- */

static uint8_t win_scf_tx_ex(void *ctx, os9_proc_t *proc, uint8_t ch) {
    return os9_win_put_byte((os9_win_t *)ctx, proc, ch);
}

static void win_scf_tx_raw(void *ctx, uint8_t ch) {
    (void)os9_win_put_byte((os9_win_t *)ctx, NULL, ch);
}

static uint8_t win_scf_getstt(void *ctx, os9_proc_t *proc, uint8_t code) {
    return os9_win_getstt((os9_win_t *)ctx, proc, code);
}

static uint8_t win_scf_setstt(void *ctx, os9_proc_t *proc, uint8_t code,
                              os9_kernel_t *k) {
    return os9_win_setstt((os9_win_t *)ctx, proc, code, k);
}

/* ---- Window Manager Lifecycle & Switching ----------------------------- */

void os9_win_mgr_init(os9_win_mgr_t *mgr, os9_mem_t *mem, os9_kernel_t *k,
                      uint8_t default_sty) {
    memset(mgr, 0, sizeof(*mgr));
    mgr->mem          = mem;
    mgr->kernel       = k;
    mgr->default_sty  = os9_sty_lookup(default_sty) ? default_sty : OS9_STY_PC_64X32;
    mgr->active_win   = 0u;
    mgr->status_bar   = false;
    mgr->subpixel     = false;
    mgr->artifacts      = OS9_ARTIFACTS_OFF;
    mgr->artifact_phase = OS9_PHASE_BLUE;
    mgr->artifact_red   = false;
    mgr->panel_dirty  = true;
    mgr->status_dirty = true;
    mgr->monitor_type = 1u; /* RGB */
    memcpy(mgr->default_pal, os9_coco3_default_pal, 16u);
    os9_joy_init(&mgr->joy);
    mgr->mouse.actv   = 1u;   /* Right mouse port active by default (vtio.asm) */
    mgr->mouse.res    = 1u;   /* Hi-res 1-pixel steps                          */
    mgr->mouse.to_tm  = 120u; /* Default 2-second button timeout               */
    mgr->mouse.x      = 160u;
    mgr->mouse.y      = 96u;
    os9_gp_init(&mgr->gp);

    const os9_sty_info_t *def_info = os9_sty_lookup(mgr->default_sty);
    uint8_t def_cols = def_info ? def_info->cols : 53u;
    uint8_t def_rows = def_info ? def_info->rows : 32u;

    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_win_t *w = &mgr->wins[i];
        w->mgr           = mgr;
        w->win_id        = (uint8_t)i;
        w->scr           = &mgr->screens[i];
        w->scr->refs     = 1u;
        w->scr->gfx.first_blk = OS9_DAT_FREE;
        w->gfx           = w->scr->gfx;
        for (unsigned j = 0; j < OS9_MAX_ASCRNS; j++) {
            w->ascrns[j].first_blk = OS9_DAT_FREE;
        }
        os9_cfb_init(&w->text, &w->scr->text, font_for_sty(mgr->default_sty));
        os9_scf_dev_init(&w->scf, win_scf_tx_raw, w, def_cols, def_rows, false);
        w->scf.tx_byte_ex = win_scf_tx_ex;
        w->scf.on_getstt  = win_scf_getstt;
        w->scf.on_setstt  = win_scf_setstt;
        w->scf.drv_ctx    = w;
        w->scf.default_opts[OS9_SCF_PAR] = OS9_PAR_WINDOW;
    }

    /* Pre-define Window 0 (/term) so console output works immediately at boot. */
    uint8_t fcol = (def_info && def_info->is_native) ? 15u : 0u;
    uint8_t bcol = (def_info && def_info->is_native) ? 0u  : 1u;
    (void)define_window_locked(&mgr->wins[0], mgr->default_sty, NULL,
                               0u, 0u, def_cols, def_rows,
                               fcol, bcol, bcol, false);
}

void os9_win_mgr_set_lock(os9_win_mgr_t *mgr,
                          void (*lock)(void *ctx), void (*unlock)(void *ctx),
                          void *ctx) {
    mgr->lock     = lock;
    mgr->unlock   = unlock;
    mgr->lock_ctx = ctx;
}

void os9_win_mgr_set_bell(os9_win_mgr_t *mgr, void (*on_bell)(void *ctx), void *ctx) {
    mgr->on_bell  = on_bell;
    mgr->bell_ctx = ctx;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_cfb_set_bell(&mgr->wins[i].text, on_bell, ctx);
    }
}

void os9_win_mgr_set_tone(os9_win_mgr_t *mgr,
                          void (*on_tone)(void *ctx, uint8_t vol,
                                          uint8_t dur_ticks, uint16_t pitch),
                          void *ctx) {
    if (mgr == NULL) return;
    mgr->on_tone  = on_tone;
    mgr->tone_ctx = ctx;
}

os9_win_t *os9_win_get(os9_win_mgr_t *mgr, uint8_t win_id) {
    if (mgr == NULL || win_id >= OS9_MAX_WINDOWS) return NULL;
    return &mgr->wins[win_id];
}

os9_win_t *os9_win_active(os9_win_mgr_t *mgr) {
    if (mgr == NULL) return NULL;
    return &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
}

bool os9_win_select(os9_win_mgr_t *mgr, uint8_t win_id) {
    if (mgr == NULL || win_id >= OS9_MAX_WINDOWS) return false;
    os9_win_t *target = &mgr->wins[win_id];
    /* Auto-define window if user switches directly to it. */
    if (!target->defined) {
        auto_define_if_needed(target);
    }
    bool changed = (mgr->active_win != win_id);
    if (changed && mgr->mv_dd.active) {
        mv_dd_finish(mgr, 0u, 0u, OS9_E_OK);
    }
    mgr_lock(mgr);
    mgr->active_win   = win_id;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        if (mgr->wins[i].scr == target->scr) mgr->wins[i].has_unread = false;
    }
    mgr->panel_dirty  = true;
    mgr->status_dirty = true;
    if (changed) {
        /* L4/M6: clear stale pending mouse click and sync window timeout. */
        mgr->mouse.sig_pending = false;
        if (target->ms_timeout != 0u) {
            mgr->mouse.to_tm = target->ms_timeout;
        }
        follow_mouse(mgr);
    }
    mgr_unlock(mgr);

    if (changed && mgr->kernel != NULL && target->win_sig_pid != 0u) {
        (void)os9_kernel_send_signal(mgr->kernel, target->win_sig_pid, OS9_S_WINDOW);
    }
    return changed;
}

static uint8_t win_cycle(os9_win_mgr_t *mgr, unsigned dir) {
    if (mgr == NULL) return 0u;
    uint8_t cur = mgr->active_win;
    for (unsigned step = 1u; step < OS9_MAX_WINDOWS; step++) {
        uint8_t cand = (uint8_t)((cur + step * dir) % OS9_MAX_WINDOWS);
        if (mgr->wins[cand].defined || mgr->wins[cand].open_refs > 0u) {
            (void)os9_win_select(mgr, cand);
            return cand;
        }
    }
    return cur;
}

uint8_t os9_win_cycle(os9_win_mgr_t *mgr) {
    return win_cycle(mgr, 1u);
}

uint8_t os9_win_cycle_back(os9_win_mgr_t *mgr) {
    return win_cycle(mgr, OS9_MAX_WINDOWS - 1u);
}

/* Rows `*y`..`*y + *h` of a screen that goes from `old` rows to `rows`: one of
 * full height stays so, another is cut to fit. */

void os9_win_set_subpixel(os9_win_mgr_t *mgr, bool enabled) {
    if (mgr == NULL || mgr->subpixel == enabled) return;
    mgr_lock(mgr);
    mgr->subpixel    = enabled;
    mgr->panel_dirty = true;
    mgr_unlock(mgr);
}

void os9_win_set_artifacts(os9_win_mgr_t *mgr, os9_artifacts_t how, os9_artifact_phase_t phase,
                           bool coin) {
    if (mgr == NULL || (mgr->artifacts == how && mgr->artifact_phase == phase)) return;
    mgr_lock(mgr);
    if (mgr->artifact_phase != phase) {
        mgr->artifact_red = phase == OS9_PHASE_RANDOM ? coin : phase == OS9_PHASE_RED;
    }
    mgr->artifacts      = how;
    mgr->artifact_phase = phase;
    mgr->panel_dirty    = true;
    mgr_unlock(mgr);
}

/* Rows y to y + h of a native text screen, as the status bar takes its last row or
 * gives it back. What the bar cut gets its row again, and so does a device window
 * (`full`) that has all the rows there are. An overlay opened under the bar does
 * not: what it saved has no such row for OWEnd to put back. */
static void fit_rows(uint8_t *y, uint8_t *h, bool *cut, uint8_t old, uint8_t rows, bool full) {
    if (rows > old) {
        if ((unsigned)*y + *h == old && (*cut || (full && *y == 0u))) *h = (uint8_t)(rows - *y);
        *cut = false;
        return;
    }
    if (*y >= rows) *y = (uint8_t)(rows - 1u);
    *cut = (unsigned)*y + *h > rows;
    if (*cut) *h = (uint8_t)(rows - *y);
}

/* Blank a row the bar gave back, for the window and then each overlay on it, in
 * their own colours. One without its save switch is not cleared as it opens, nor here. */
static void blank_row(os9_win_t *w, uint8_t row) {
    for (unsigned i = 0; i <= w->overlay_depth; i++) {
        /* An overlay's place and colours are in the one above it, or in the window. */
        const os9_win_overlay_t *up = os9_win_overlay(w, i);
        uint8_t x  = (up != NULL) ? up->win_x : w->win_x;
        uint8_t y  = (up != NULL) ? up->win_y : w->win_y;
        uint8_t ww = (up != NULL) ? up->win_w : w->win_w;
        uint8_t hh = (up != NULL) ? up->win_h : w->win_h;
        uint8_t fg = (up != NULL) ? up->fg : w->text.fg;
        uint8_t bg = (up != NULL) ? up->bg : w->text.bg;
        if (row < y || row >= (unsigned)y + hh || (i > 0u && !ov_at(w, i - 1u)->saved)) continue;
        const uint8_t cell[3] = { ' ', (uint8_t)((fg & 0x0Fu) | ((bg & 0x0Fu) << 4)), 0u };
        for (unsigned c = x; c < (unsigned)x + ww; c++) {
            os9_cfb_restore_rect(&w->text, (uint8_t)c, row, 1u, 1u, cell);
        }
    }
}

void os9_win_set_status_bar(os9_win_mgr_t *mgr, bool enabled) {
    if (mgr == NULL || mgr->status_bar == enabled) return;
    mgr_lock(mgr);
    mgr->status_bar = enabled;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_win_t *w = &mgr->wins[i];
        if (!w->defined) continue;
        if (w->is_gfx) {
            update_gfx_y_offset(w);
            os9_gfx_surface_mark_all_dirty(&w->gfx);
        } else if (is_native_text_sty(w->sty)) {
            uint8_t new_rows = enabled ? 31u : 32u;
            uint8_t saved_cx = w->text.cx;
            uint8_t saved_cy = w->text.cy;
            /* If shrinking from 32 -> 31 rows while cursor is on row 31, scroll
             * up 1 line so the active prompt stays visible above the status bar. */
            if (new_rows < w->full_rows && saved_cy >= new_rows) {
                uint8_t rx, ry, rw, rh;
                root_rect(w, &rx, &ry, &rw, &rh);
                (void)os9_cfb_set_cwarea(&w->text, rx, ry, rw, rh);
                os9_cfb_delete_line(&w->text);
                saved_cy = (uint8_t)(new_rows - 1u);
            }
            /* One on the last row goes up one, not under the bar. */
            const uint8_t old_rows = w->full_rows;
            const bool    root     = w->overlay_depth == 0u;
            fit_rows(&w->win_y, &w->win_h, &w->win_cut, old_rows, new_rows, root);
            fit_rows(&w->cw_y, &w->cw_h, &w->cw_cut, old_rows, new_rows, root);
            for (unsigned o = 0; o < w->overlay_depth; o++) {
                os9_win_overlay_t *ov = ov_at(w, o);
                fit_rows(&ov->win_y, &ov->win_h, &ov->win_cut, old_rows, new_rows, o == 0u);
                fit_rows(&ov->cw_y, &ov->cw_h, &ov->cw_cut, old_rows, new_rows, o == 0u);
            }
            w->full_rows = new_rows;
            w->scr->rows = new_rows;
            /* Outside every window, a row the bar gives back is blank in the device
             * window's colours, not those of an overlay open on it. */
            const uint8_t fg = w->text.fg, bg = w->text.bg;
            const os9_win_overlay_t *first = os9_win_overlay(w, 0u);
            if (first != NULL) {
                w->text.fg = (uint8_t)(first->fg & 0x0Fu);
                w->text.bg = (uint8_t)(first->bg & 0x0Fu);
            }
            os9_cfb_set_geometry(&w->text, w->text.font, w->full_cols, new_rows);
            w->text.fg = fg;
            w->text.bg = bg;
            w->text.cw_x = w->cw_x;
            w->text.cw_y = w->cw_y;
            w->text.cw_w = w->cw_w;
            w->text.cw_h = w->cw_h;
            if (saved_cx >= (uint8_t)(w->text.cw_x + w->text.cw_w)) {
                saved_cx = (uint8_t)(w->text.cw_x + w->text.cw_w - 1u);
            }
            if (saved_cy >= (uint8_t)(w->text.cw_y + w->text.cw_h)) {
                saved_cy = (uint8_t)(w->text.cw_y + w->text.cw_h - 1u);
            }
            w->text.cx = saved_cx;
            w->text.cy = saved_cy;
            sync_scf_geometry(w);
        }
    }
    /* After all of them, as windows that share a screen share the row. */
    for (unsigned i = 0; i < OS9_MAX_WINDOWS && !enabled; i++) {
        os9_win_t *w = &mgr->wins[i];
        if (w->defined && !w->is_gfx && is_native_text_sty(w->sty)) blank_row(w, 31u);
    }
    mgr->panel_dirty  = true;
    mgr->status_dirty = true;
    mgr_unlock(mgr);
}

uint8_t os9_win_alloc_dynamic(os9_win_mgr_t *mgr) {
    if (mgr == NULL) return 0u;
    for (uint8_t i = 1u; i < OS9_MAX_WINDOWS; i++) {
        if (!mgr->wins[i].defined && mgr->wins[i].open_refs == 0u) {
            mgr->wins[i].by_w = true;
            return i;
        }
    }
    return 0u;
}

/* The first use of a device makes it what its descriptor says (VTIO's Init, by IT.PAR).
 * /term, which is always there, is a window. */
static void first_use(os9_win_t *w) {
    const bool by_w = w->by_w;
    w->by_w         = false;
    if (w->open_refs != 0u || w->attach_refs != 0u || w->win_id == 0u || by_w ||
        (w->scf.default_opts[OS9_SCF_PAR] & OS9_PAR_WINDOW) != 0u) {
        return;
    }
    if (w->defined) (void)exec_dwend(w); /* no one's: F3 may have made it */
    mgr_lock(w->mgr);
    w->is_vdg = true;
    mgr_unlock(w->mgr);
    auto_define_if_needed(w);
}

void os9_win_on_open(os9_win_t *w) {
    if (w != NULL) {
        first_use(w);
        w->open_refs++;
    }
}

/* Nothing uses the window any more (cowin.asm Term). */
static void win_unused(os9_win_t *w) {
    if (w->open_refs != 0u || w->attach_refs != 0u || w->win_id == 0u) return;
    if (!w->defined) { /* there was no memory for it, or it was never written to */
        mgr_lock(w->mgr);
        w->is_vdg = false;
        mgr_unlock(w->mgr);
        return;
    }
    os9_win_mgr_t *mgr = w->mgr;
    (void)exec_dwend(w);
    if (!mgr->wins[mgr->active_win % OS9_MAX_WINDOWS].defined) {
        (void)os9_win_cycle(mgr);
    }
}

void os9_win_on_close(os9_win_t *w) {
    if (w != NULL && w->open_refs > 0u) {
        w->open_refs--;
        if (w->open_refs == 0u) {
            w->esc_state  = WESC_IDLE;
            w->gpload_buf = NULL;
            w->gpload_rem = 0u;
            w->gpload_pos = 0u;
            win_unused(w);
        }
    }
}

void os9_win_on_attach(os9_win_t *w) {
    if (w == NULL) return;
    first_use(w);
    if (w->attach_refs < 0xFFFFu) w->attach_refs++;
}

void os9_win_on_detach(os9_win_t *w) {
    if (w != NULL && w->attach_refs > 0u) {
        w->attach_refs--;
        win_unused(w);
    }
}

void os9_win_on_proc_exit(os9_win_mgr_t *mgr, uint8_t pid) {
    if (mgr == NULL || pid == 0u) return;
    if (mgr->mv_dd.active && mgr->mv_dd.wait_pid == pid) {
        mv_dd_finish(mgr, 0u, 0u, OS9_E_OK);
    }
    uint16_t free_first[OS9_MAX_WINDOWS * OS9_MAX_ASCRNS];
    uint8_t  free_cnt[OS9_MAX_WINDOWS * OS9_MAX_ASCRNS];
    unsigned nfree = 0u;

    mgr_lock(mgr);
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_win_t *w = &mgr->wins[i];
        if (w->ms_sig_pid == pid) {
            w->ms_sig_pid  = 0u;
            w->ms_sig_code = 0u;
        }
        if (w->win_sig_pid == pid) {
            w->win_sig_pid = 0u;
        }
        if (w->ascrn_owner == pid) {
            if (w->ascrn_active != 0u && i == mgr->active_win) {
                mgr->panel_dirty  = true;
                mgr->status_dirty = true;
            }
            w->ascrn_active = 0u;
            w->ascrn_owner  = 0u;
            for (unsigned j = 0; j < OS9_MAX_ASCRNS; j++) {
                os9_ascrn_t *sc = &w->ascrns[j];
                if (sc->in_use) {
                    free_first[nfree] = sc->first_blk;
                    free_cnt[nfree]   = sc->num_blks;
                    nfree++;
                    sc->in_use    = false;
                    sc->type      = 0u;
                    sc->first_blk = OS9_DAT_FREE;
                    sc->num_blks  = 0u;
                    sc->pixels    = NULL;
                }
            }
        }
    }
    mgr_unlock(mgr);

    if (mgr->mem != NULL) {
        for (unsigned k = 0; k < nfree; k++) {
            for (unsigned j = 0; j < free_cnt[k]; j++) {
                os9_mem_release(mgr->mem, (uint16_t)(free_first[k] + j));
            }
        }
    }
}

void os9_win_on_proc_chain(os9_win_mgr_t *mgr, uint8_t pid) {
    if (mgr == NULL || pid == 0u) return;
    if (mgr->mv_dd.active && mgr->mv_dd.wait_pid == pid) {
        mv_dd_finish(mgr, 0u, 0u, OS9_E_OK);
    }
    mgr_lock(mgr);
    bool changed = false;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_win_t *w = &mgr->wins[i];
        if (w->ascrn_owner == pid && w->ascrn_active != 0u) {
            w->ascrn_active = 0u;
            if (i == mgr->active_win) {
                changed = true;
            }
        }
    }
    if (changed) {
        mgr->panel_dirty  = true;
        mgr->status_dirty = true;
    }
    mgr_unlock(mgr);
}

void os9_win_mouse_set_enabled(os9_win_mgr_t *mgr, bool enabled) {
    if (mgr == NULL) return;
    mgr_lock(mgr);
    os9_win_active(mgr)->kbd_mouse = enabled;
    if (!enabled) {
        mgr->mouse.btn_a = 0u;
        mgr->mouse.btn_b = 0u;
    }
    mgr->status_dirty = true;
    mgr_unlock(mgr);
}

bool os9_win_mouse_is_enabled(const os9_win_mgr_t *mgr) {
    return mgr != NULL && mgr->wins[mgr->active_win % OS9_MAX_WINDOWS].kbd_mouse;
}

bool os9_win_mouse_hotkey(os9_win_mgr_t *mgr, os9_hotkey_t hk, uint8_t step) {
    /* vtio.asm L0160; a move is kept on the screen. */
    int16_t by = (step == OS9_MOUSE_EDGE) ? 1000 : (step == OS9_MOUSE_FINE) ? 1 : 8;
    switch (hk) {
    case OS9_HOTKEY_MOUSE_TOGGLE:
        os9_win_mouse_set_enabled(mgr, !os9_win_mouse_is_enabled(mgr));
        return true;
    case OS9_HOTKEY_MOUSE_UP:       os9_win_mouse_move(mgr, 0, (int16_t)-by); return true;
    case OS9_HOTKEY_MOUSE_DOWN:     os9_win_mouse_move(mgr, 0, by);           return true;
    case OS9_HOTKEY_MOUSE_LEFT:     os9_win_mouse_move(mgr, (int16_t)-by, 0); return true;
    case OS9_HOTKEY_MOUSE_RIGHT:    os9_win_mouse_move(mgr, by, 0);           return true;
    case OS9_HOTKEY_MOUSE_BTN_A_DN: os9_win_mouse_button(mgr, 0u, true);      return true;
    case OS9_HOTKEY_MOUSE_BTN_A_UP: os9_win_mouse_button(mgr, 0u, false);     return true;
    case OS9_HOTKEY_MOUSE_BTN_B_DN: os9_win_mouse_button(mgr, 1u, true);      return true;
    case OS9_HOTKEY_MOUSE_BTN_B_UP: os9_win_mouse_button(mgr, 1u, false);     return true;
    default:                                                                  return false;
    }
}

void os9_win_mouse_move(os9_win_mgr_t *mgr, int16_t dx, int16_t dy) {
    if (mgr == NULL) return;
    mgr_lock(mgr);
    const os9_win_t *aw = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    const os9_sty_info_t *info = os9_sty_lookup(aw->sty);
    bool is_native = (info != NULL && info->is_native);
    int32_t max_x  = is_native ? (int32_t)(OS9_PANEL_W - 1u) : 639;
    int32_t max_y  = mouse_max_y(aw);

    int32_t nx = (int32_t)mgr->mouse.x + (int32_t)dx;
    int32_t ny = (int32_t)mgr->mouse.y + (int32_t)dy;
    if (nx < 0) nx = 0;
    if (nx > max_x) nx = max_x;
    if (ny < 0) ny = 0;
    if (ny > max_y) ny = max_y;

    if ((uint16_t)nx != mgr->mouse.x || (uint16_t)ny != mgr->mouse.y) {
        mgr->mouse.x    = (uint16_t)nx;
        mgr->mouse.y    = (uint16_t)ny;
        follow_mouse(mgr);
        if (mgr->mv_dd.active && mgr->mv_dd.win_id == mgr->active_win && mgr->mv_dd.ch > 0u) {
            os9_mv_dropdown_t *dd = &mgr->mv_dd;
            const os9_win_t *dw = &mgr->wins[dd->win_id % OS9_MAX_WINDOWS];
            int32_t mx = 0, my = 0;
            mouse_to_surf(dw, (uint16_t)nx, (uint16_t)ny, &mx, &my);
            int32_t iy0 = (int32_t)dd->box_y + dd->ch;
            int32_t iy1 = iy0 + (int32_t)dd->nitems * dd->ch;
            if (mx >= (int32_t)(dd->box_x + dd->cw) &&
                mx < (int32_t)(dd->box_x + dd->box_w - dd->cw) &&
                my >= iy0 && my < iy1) {
                uint8_t row = (uint8_t)((my - iy0) / dd->ch);
                if (row < dd->nitems && row != dd->sel) {
                    dd->sel = row;
                    mv_dd_redraw(mgr);
                }
            }
        }
    }
    mgr_unlock(mgr);
}

void os9_win_mouse_button(os9_win_mgr_t *mgr, uint8_t btn_idx, bool down) {
    if (mgr == NULL || btn_idx > 1u) return;
    uint8_t sig_pid  = 0u;
    uint8_t sig_code = 0u;

    mgr_lock(mgr);
    os9_mouse_state_t *m = &mgr->mouse;
    uint8_t val = down ? 1u : 0u;
    bool pressed_edge = false;

    if (btn_idx == 0u) {
        if (m->btn_a != val) {
            m->tlsa  = m->ttsa;
            m->ttsa  = 0u;
            m->btn_a = val;
            if (down) {
                pressed_edge = true;
                m->ccta = (uint8_t)(m->ccta + 1u);
                m->bdx  = m->x;
                m->bdy  = m->y;
                m->tt_to = m->to_tm;
            }
        }
    } else {
        if (m->btn_b != val) {
            m->tlsb  = m->ttsb;
            m->ttsb  = 0u;
            m->btn_b = val;
            if (down) {
                pressed_edge = true;
                m->cctb = (uint8_t)(m->cctb + 1u);
                m->bdx  = m->x;
                m->bdy  = m->y;
                m->tt_to = m->to_tm;
            }
        }
    }

    if (pressed_edge && mgr->mv_dd.active && mgr->mv_dd.win_id == mgr->active_win) {
        uint8_t chosen_menu = 0u;
        uint8_t chosen_item = 0u;
        if (btn_idx == 0u && mgr->mv_dd.ch > 0u) {
            const os9_mv_dropdown_t *dd = &mgr->mv_dd;
            const os9_win_t *dw = &mgr->wins[dd->win_id % OS9_MAX_WINDOWS];
            int32_t mx = 0, my = 0;
            mouse_to_surf(dw, m->x, m->y, &mx, &my);
            int32_t iy0 = (int32_t)dd->box_y + dd->ch;
            int32_t iy1 = iy0 + (int32_t)dd->nitems * dd->ch;
            if (mx >= (int32_t)(dd->box_x + dd->cw) &&
                mx < (int32_t)(dd->box_x + dd->box_w - dd->cw) &&
                my >= iy0 && my < iy1) {
                uint8_t row = (uint8_t)((my - iy0) / dd->ch);
                if (row < dd->nitems && dd->enabled[row] != 0u) {
                    chosen_menu = dd->menu_id;
                    chosen_item = (uint8_t)(row + 1u);
                }
            }
        }
        mgr_unlock(mgr);
        mv_dd_finish(mgr, chosen_menu, chosen_item, OS9_E_OK);
        return;
    }

    if (pressed_edge) {
        os9_win_t *aw = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
        if (aw->ms_sig_pid != 0u) {
            sig_pid         = aw->ms_sig_pid;
            sig_code        = aw->ms_sig_code;
            aw->ms_sig_pid  = 0u;
            aw->ms_sig_code = 0u;
            m->sig_pending  = false;
        } else {
            m->sig_pending = true;
        }
    }
    mgr_unlock(mgr);

    if (sig_pid != 0u && mgr->kernel != NULL) {
        (void)os9_kernel_send_signal(mgr->kernel, sig_pid, sig_code);
    }
}

void os9_win_mouse_tick(os9_win_mgr_t *mgr) {
    if (mgr == NULL) return;
    take_mapped_text(mgr);
    os9_mouse_state_t *m = &mgr->mouse;
    /* The keyboard mouse may have taken the arrows from the stick since the keys
     * last changed: Ctrl+Tab, or a window that has it displayed. */
    if (os9_win_mouse_is_enabled(mgr)) os9_joy_keys(&mgr->joy, 0u);
    os9_joy_tick(&mgr->joy);
    m->ts_st++;
    if (m->ttsa < 0xFFu) m->ttsa++;
    if (m->ttsb < 0xFFu) m->ttsb++;
    if (m->tt_to > 0u) {
        m->tt_to--;
        if (m->tt_to == 0u) {
            m->ccta = 0u;
            m->cctb = 0u;
        }
    }
}

void os9_win_set_joystick(os9_win_mgr_t *mgr, os9_joy_mode_t mode) {
    if (mgr == NULL) return;
    mgr_lock(mgr);
    os9_joy_set_mode(&mgr->joy, mode);
    mgr->status_dirty = true;
    mgr_unlock(mgr);
}

/* The keys the stick has: none where the keyboard mouse has the arrows. */
void os9_win_joy_keys(os9_win_mgr_t *mgr, uint8_t keys) {
    if (mgr == NULL) return;
    os9_joy_keys(&mgr->joy, os9_win_mouse_is_enabled(mgr) ? 0u : keys);
}

/* ---- Panel + Status Bar Scanline Renderer ----------------------------- */

static void render_status_bar_line(const os9_win_mgr_t *mgr,
                                   const os9_win_status_info_t *st,
                                   uint8_t bar_y,
                                   uint16_t out[OS9_PANEL_W]) {
    /* 64-char status bar using 5x10 font across 320 px. */
    const uint16_t bg_bar    = OS9_RGB565(0x10, 0x24, 0x48);
    const uint16_t fg_normal = OS9_RGB565(0xDD, 0xEE, 0xFF);
    const uint16_t fg_active = OS9_RGB565(0x00, 0x00, 0x00);
    const uint16_t bg_active = OS9_RGB565(0x44, 0xEE, 0xFF);
    const uint16_t fg_unread = OS9_RGB565(0xFF, 0xEE, 0x33);
    const uint16_t fg_dim    = OS9_RGB565(0x66, 0x77, 0x99);

    const os9_win_t *aw = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    const char *wname = (aw->win_id == 0u) ? "/term" : "/w?";
    char wnbuf[6];
    if (aw->win_id != 0u) {
        wnbuf[0] = '/'; wnbuf[1] = 'w'; wnbuf[2] = (char)('0' + aw->win_id); wnbuf[3] = '\0';
        wname = wnbuf;
    }

    char mode_tag[12];
    if (aw->ascrn_active > 0u && aw->ascrn_active <= OS9_MAX_ASCRNS &&
        aw->ascrns[aw->ascrn_active - 1u].in_use) {
        switch (aw->ascrns[aw->ascrn_active - 1u].type) {
        case OS9_ASCRN_640_2:  snprintf(mode_tag, sizeof(mode_tag), "640x192x2"); break;
        case OS9_ASCRN_320_4:  snprintf(mode_tag, sizeof(mode_tag), "320x192x4"); break;
        case OS9_ASCRN_160_16: snprintf(mode_tag, sizeof(mode_tag), "160x192x16"); break;
        case OS9_ASCRN_640_4:  snprintf(mode_tag, sizeof(mode_tag), "640x192x4"); break;
        case OS9_ASCRN_320_16: snprintf(mode_tag, sizeof(mode_tag), "320x192x16"); break;
        default:               snprintf(mode_tag, sizeof(mode_tag), "AScrn"); break;
        }
    } else if (aw->is_vdg && aw->vdg_view.pix != NULL) {
        snprintf(mode_tag, sizeof(mode_tag), aw->vdg_view.two ? "256x192x2" : "128x192x4");
    } else switch (aw->sty) {
    case OS9_STY_PC_16C:    snprintf(mode_tag, sizeof(mode_tag), "320x320x16"); break;
    case OS9_STY_PC_256C:   snprintf(mode_tag, sizeof(mode_tag), "320x320x256"); break;
    case OS9_STY_PC_RGB565: snprintf(mode_tag, sizeof(mode_tag), "RGB565"); break;
    case OS9_STY_GFX_640_2:
    case OS9_STY_GFX_320_4:
    case OS9_STY_GFX_640_4:
    case OS9_STY_GFX_320_16: /* 192 or 200 lines (24 or 25 rows) */
        snprintf(mode_tag, sizeof(mode_tag), "%ux%ux%u", (unsigned)(aw->gfx.width % 1000u),
                 (unsigned)(aw->gfx.height % 1000u), 1u << (aw->gfx.bpp & 7u));
        break;
    default:
        snprintf(mode_tag, sizeof(mode_tag), "%ux%u",
                 (unsigned)aw->cw_w, (unsigned)aw->cw_h);
        break;
    }

    char left[24];
    snprintf(left, sizeof(left), " %-5s %-11s", wname, mode_tag);

    char right[28];
    if (st != NULL && st->battery_pct <= 100u) {
        snprintf(right, sizeof(right), "%4uK %3u%%%c %02u:%02u ",
                 (unsigned)st->free_kb, (unsigned)st->battery_pct,
                 st->charging ? '+' : ' ',
                 (unsigned)st->hour, (unsigned)st->minute);
    } else if (st != NULL) {
        snprintf(right, sizeof(right), "    %4uK %02u:%02u ",
                 (unsigned)st->free_kb, (unsigned)st->hour, (unsigned)st->minute);
    } else {
        snprintf(right, sizeof(right), "   pico-os9 ");
    }

    /* Assemble 64 cells with per-cell fg/bg. */
    char     chars[64];
    uint16_t fgs[64];
    uint16_t bgs[64];
    for (unsigned i = 0; i < 64u; i++) {
        chars[i] = ' ';
        fgs[i]   = fg_normal;
        bgs[i]   = bg_bar;
    }

    for (unsigned i = 0; left[i] != '\0' && i < 20u; i++) {
        chars[i] = left[i];
    }

    /* 'M' at column 20 when the keyboard mouse is on in this window. */
    if (aw->kbd_mouse) {
        chars[20] = 'M';
        fgs[20]   = 0x07E0u; /* bright green */
    }

    /* The keyboard joystick at columns 39..41, JLA, JLD, JRD or JRA, dim where the
     * keyboard mouse has the arrows. The mode is read once: Core 0 may change it. */
    uint8_t mode = __atomic_load_n(&mgr->joy.mode, __ATOMIC_ACQUIRE);
    if (mode != OS9_JOY_OFF && mode < OS9_JOY_MODES) {
        bool    l    = mode == OS9_JOY_L_ANALOG || mode == OS9_JOY_L_DIGITAL;
        bool    an   = mode == OS9_JOY_L_ANALOG || mode == OS9_JOY_R_ANALOG;
        chars[39] = 'J';
        chars[40] = l ? 'L' : 'R';
        chars[41] = an ? 'A' : 'D';
        for (unsigned c = 39u; c <= 41u; c++) fgs[c] = aw->kbd_mouse ? fg_dim : 0x07E0u;
    }

    /* Window indicators 0..7 at columns 22..37. */
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        unsigned col = 22u + i * 2u;
        const os9_win_t *wi = &mgr->wins[i];
        chars[col] = (char)('0' + i);
        if (i == mgr->active_win) {
            fgs[col] = fg_active;
            bgs[col] = bg_active;
        } else if (wi->has_unread) {
            fgs[col] = fg_unread;
            chars[col + 1u] = '*';
            fgs[col + 1u] = fg_unread;
        } else if (wi->defined || wi->open_refs > 0u) {
            fgs[col] = fg_normal;
        } else {
            fgs[col] = fg_dim;
        }
    }

    size_t rlen = strlen(right);
    if (rlen > 24u) rlen = 24u;
    unsigned rstart = (unsigned)(64u - rlen);
    for (unsigned i = 0; i < rlen; i++) {
        chars[rstart + i] = right[i];
    }

    /* Rasterize 64 cells * 5px = 320px. */
    const os9_font_t *f = &os9_font_5x10;
    for (unsigned c = 0; c < 64u; c++) {
        uint8_t ch   = (uint8_t)chars[c];
        uint8_t bits = (ch < f->count) ? f->glyphs[(unsigned)ch * f->height + bar_y] : 0u;
        uint8_t mask = (uint8_t)(1u << (f->width - 1u));
        unsigned x0  = c * f->width;
        for (unsigned px = 0; px < f->width; px++) {
            out[x0 + px] = (bits & mask) ? fgs[c] : bgs[c];
            mask >>= 1;
        }
    }
}

void os9_win_render_panel_scanline(os9_win_mgr_t *mgr,
                                   const os9_win_status_info_t *status,
                                   uint16_t panel_y,
                                   uint16_t out[OS9_PANEL_W]) {
    if (mgr == NULL || panel_y >= OS9_PANEL_H) {
        memset(out, 0, OS9_PANEL_W * sizeof(uint16_t));
        return;
    }

    if (mgr->status_bar && panel_y >= OS9_PANEL_H - OS9_STATUS_BAR_H) {
        render_status_bar_line(mgr, status,
                               (uint8_t)(panel_y - (OS9_PANEL_H - OS9_STATUS_BAR_H)),
                               out);
        return;
    }

    mgr_lock(mgr);
    const os9_win_t *w = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    uint16_t bdr = active_border_rgb565(w);

    if (w->ascrn_active > 0u && w->ascrn_active <= OS9_MAX_ASCRNS &&
        w->ascrns[w->ascrn_active - 1u].in_use) {
        const os9_ascrn_t *sc = &w->ascrns[w->ascrn_active - 1u];
        uint16_t y0  = ascrn_y_offset(mgr);
        uint8_t  bpp = (sc->type == OS9_ASCRN_640_2) ? 1u : (sc->type == OS9_ASCRN_640_4) ? 2u : 0u;
        if (mgr->subpixel && bpp != 0u && sc->pixels != NULL && panel_y >= y0 && panel_y < y0 + 192u) {
            os9_gfx_widen(sc->pixels + (size_t)(panel_y - y0) * 80u * bpp, bpp, mgr->wide);
            os9_gfx_subpixel_row(mgr->wide, w->scr->ascrn_pal, out);
        } else {
            os9_gfx_render_ascrn_scanline(sc->type, sc->pixels, w->scr->ascrn_pal,
                                          0x0000u, y0, panel_y, out);
        }
    } else if (!w->defined) {
        for (unsigned x = 0; x < OS9_PANEL_W; x++) out[x] = bdr;
    } else if (w->is_vdg) {
        const uint16_t y0 = ascrn_y_offset(mgr), x0 = (OS9_PANEL_W - OS9_VDG_W) / 2u;
        const bool     gfx = w->vdg_view.pix != NULL;
        const uint16_t edge = gfx ? os9_vdgfx_border(&w->vdg_view, w->scr->ascrn_pal) : 0u;
        for (unsigned x = 0; x < OS9_PANEL_W; x++) out[x] = edge; /* black round text */
        if (panel_y < y0 || panel_y >= y0 + OS9_VDG_H) {
            /* above it or below */
        } else if (gfx) {
            os9_vdgfx_line(&w->vdg_view, (uint16_t)(panel_y - y0), w->scr->ascrn_pal, out + x0);
            if (mgr->monitor_type != 2u) { /* a monochrome one has no colours */
                os9_vdgfx_artifacts(mgr->artifacts, mgr->artifact_red, edge, out + x0);
            }
        } else {
            os9_vdg_line(&w->vdg, (uint16_t)(panel_y - y0), w->scr->ascrn_pal, out + x0);
        }
    } else if (w->is_gfx) {
        os9_gfx_pointer_t ptr;
        os9_gfx_cursor_t  cur;
        bool has_ptr = os9_win_pointer(mgr, &ptr), has_cur = os9_win_gfx_cursor(mgr, &cur);
        if (mgr->subpixel && os9_gfx_wide_line(&w->gfx, has_cur ? &cur : NULL, has_ptr ? &ptr : NULL,
                                               panel_y, mgr->wide)) {
            os9_gfx_subpixel_row(mgr->wide, w->scr->text.palette, out);
        } else {
            os9_gfx_render_scanline(&w->gfx, w->scr->text.palette, w->scr->pal256,
                                    bdr, panel_y, out);
            os9_gfx_render_marks(&w->gfx, has_cur ? &cur : NULL, has_ptr ? &ptr : NULL,
                                 w->scr->text.palette, w->scr->pal256, panel_y, out);
        }
    } else {
        const os9_console_fb_t *t = (mgr->frozen && mgr->frozen_win == w->win_id) ? &mgr->frozen_text
                                                                                 : &w->text;
        uint16_t gh      = t->font->height;
        uint16_t text_h  = (uint16_t)t->rows * gh;
        uint16_t avail_h = mgr->status_bar
                               ? (uint16_t)(OS9_PANEL_H - OS9_STATUS_BAR_H)
                               : (uint16_t)OS9_PANEL_H;
        uint16_t y_off   = (text_h < avail_h) ? (uint16_t)((avail_h - text_h) / 2u) : 0u;
        if (panel_y < y_off || panel_y >= (uint16_t)(y_off + text_h)) {
            for (unsigned x = 0; x < OS9_PANEL_W; x++) out[x] = bdr;
        } else {
            uint16_t ty  = (uint16_t)(panel_y - y_off);
            uint8_t  row = (uint8_t)(ty / gh);
            uint8_t  yin = (uint8_t)(ty % gh);
            if (mgr->subpixel && os9_cfb_wide_line(t, row, yin, mgr->wide)) {
                os9_gfx_subpixel_row(mgr->wide, t->scr->palette, out);
            } else {
                os9_cfb_render_scanline(t, row, yin, out);
            }
        }
    }
    mgr_unlock(mgr);
}

/* Long enough to outlast any scroll; the window is drawn live if not. */
#define FREEZE_TRIES 10000u

uint32_t os9_win_freeze(os9_win_mgr_t *mgr) {
    uint32_t rows = 0u;
    if (mgr == NULL) return rows;
    mgr->frozen = false;
    for (unsigned i = 0; i < FREEZE_TRIES && !mgr->frozen; i++) {
        mgr_lock(mgr);
        const os9_win_t *w = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
        if (w->is_gfx || !w->defined) {
            mgr_unlock(mgr);
            break;
        }
        /* The cursor is taken first, so that a move that comes after it, while the
         * copy is made, has the copy made again. */
        uint32_t before  = __atomic_load_n(&w->scr->text.moves, __ATOMIC_ACQUIRE);
        mgr->frozen_text = w->text;
        if (os9_cfb_snapshot(&w->scr->text, &mgr->frozen_scr) && mgr->frozen_scr.moves == before) {
            mgr->frozen_text.scr = &mgr->frozen_scr;
            mgr->frozen_win      = w->win_id;
            mgr->frozen          = true;
            rows                 = mgr->frozen_scr.dirty_rows;
        }
        mgr_unlock(mgr);
    }
    return rows;
}

void os9_win_thaw(os9_win_mgr_t *mgr) {
    if (mgr != NULL) mgr->frozen = false;
}

void os9_win_blink_tick(os9_win_mgr_t *mgr, uint64_t now_us) {
    if (mgr == NULL) return;
    mgr->blink_off = ((now_us / OS9_BLINK_US) & 1u) != 0u;
}

/* Whether a program has mapped the screen's memory with F$MapBlk, which holds
 * its blocks (nothing else holds a screen's): it then draws without a write
 * call, as Thexder does, and nothing marks what changed. */
static bool is_mapped(const os9_win_mgr_t *mgr, uint16_t first_blk, uint16_t num_blks) {
    if (mgr->mem == NULL) return false;
    for (uint16_t j = 0; j < num_blks; j++) {
        uint16_t blk = (uint16_t)(first_blk + j);
        if (blk < mgr->mem->num_blocks &&
            __atomic_load_n(&mgr->mem->refcnt[blk], __ATOMIC_RELAXED) > 1u) {
            return true;
        }
    }
    return false;
}

/* That, or it was when it was last asked: what was drawn just before F$ClrBlk let it go
 * is drawn too, even if no frame saw it held. */
static bool written_directly(os9_win_mgr_t *mgr, uint16_t first_blk, uint16_t num_blks) {
    uint32_t epoch = mgr->mem != NULL ? __atomic_load_n(&mgr->mem->vid_epoch, __ATOMIC_ACQUIRE)
                                      : mgr->vid_epoch_seen;
    if (epoch == mgr->vid_epoch_seen && !is_mapped(mgr, first_blk, num_blks)) return false;
    mgr->vid_epoch_seen = epoch;
    return true;
}

uint32_t os9_win_consume_dirty(os9_win_mgr_t *mgr, bool *out_is_text,
                               bool *out_full, bool *out_status) {
    if (mgr == NULL) {
        if (out_is_text) *out_is_text = false;
        if (out_full)    *out_full    = false;
        if (out_status)  *out_status  = false;
        return 0u;
    }

    mgr_lock(mgr);
    /* Core 0 sets these, and the rows and bands, without the lock: take each and
     * clear it in one go, or what it adds between the two is never drawn. */
    bool full = __atomic_exchange_n(&mgr->panel_dirty, false, __ATOMIC_ACQUIRE);
    bool st   = __atomic_exchange_n(&mgr->status_dirty, false, __ATOMIC_ACQUIRE);

    os9_win_t *w = &mgr->wins[mgr->active_win % OS9_MAX_WINDOWS];
    uint32_t mask = 0u;
    bool is_text = false;
    if (w->ascrn_active > 0u && w->ascrn_active <= OS9_MAX_ASCRNS &&
        w->ascrns[w->ascrn_active - 1u].in_use) {
        /* Direct-mapped SS.AScrn memory is written directly by the guest CPU
         * without OS-9 write calls, so mark the 192-line viewport bands dirty
         * each frame tick for live DMA refresh on Core 1 (~29 FPS at 208 rows). */
        uint16_t y0 = ascrn_y_offset(mgr);
        uint16_t y1 = (uint16_t)(y0 + 191u);
        if (y1 >= OS9_PANEL_H) y1 = OS9_PANEL_H - 1u;
        for (uint16_t b = (uint16_t)(y0 >> 4); b <= (uint16_t)(y1 >> 4); b++) {
            mask |= (1u << b);
        }
        is_text = false;
    } else if (w->is_vdg && w->defined && w->vdg_view.pix != NULL) {
        /* What was drawn, if it was on the screen displayed. */
        uint32_t drawn = __atomic_exchange_n(&w->vdg.gfx.dirty, 0u, __ATOMIC_ACQUIRE);
        if (w->vdg.gfx.pix != w->vdg_view.pix) drawn = 0u;
        if (written_directly(mgr, w->vdg_view_blk, 1u)) drawn = 0xFFFu;
        const uint16_t y0 = ascrn_y_offset(mgr);
        for (unsigned b = 0; b < OS9_VDG_H / 16u; b++) {
            if ((drawn & (1u << b)) != 0u) {
                mask |= 1u << ((y0 + b * 16u) >> 4);
                mask |= 1u << ((y0 + b * 16u + 15u) >> 4);
            }
        }
    } else if (w->is_vdg && w->defined) {
        /* The driver marks nothing: a program may write here too, so what is there is
         * held against what was drawn. */
        const uint16_t y0 = ascrn_y_offset(mgr);
        for (unsigned r = 0; r < OS9_VDG_ROWS; r++) {
            const uint8_t *now = w->vdg.scr + r * OS9_VDG_COLS;
            uint8_t       *was = mgr->vdg_shown + r * OS9_VDG_COLS;
            if (memcmp(now, was, OS9_VDG_COLS) == 0) continue;
            memcpy(was, now, OS9_VDG_COLS);
            const unsigned y = y0 + r * OS9_VDG_ROW_H;
            mask |= 1u << (y >> 4);
            mask |= 1u << ((y + OS9_VDG_ROW_H - 1u) >> 4);
        }
    } else if (!w->is_gfx) {
        is_text = true;
        mask = __atomic_exchange_n(&w->scr->text.dirty_rows, 0u, __ATOMIC_ACQUIRE);
        mask |= os9_cfb_set_blink_off(&w->scr->text, mgr->blink_off);
    } else {
        is_text = false;
        /* Whatever moved the cursor, it goes from where it was drawn last. */
        os9_gfx_cursor_t cur = { 0 }, *was = &mgr->cursor_shown;
        (void)os9_win_gfx_cursor(mgr, &cur);
        if (cur.x != was->x || cur.y != was->y || cur.w != was->w || cur.h != was->h) {
            if (was->h != 0u) os9_gfx_surface_mark_rows(&w->gfx, was->y, was->y + was->h - 1);
            if (cur.h != 0u) os9_gfx_surface_mark_rows(&w->gfx, cur.y, cur.y + cur.h - 1);
            *was = cur;
        }
        for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
            os9_win_t *on = &mgr->wins[i];
            if (on->scr == w->scr) {
                mask |= __atomic_exchange_n(&on->gfx.dirty_bands, 0u, __ATOMIC_ACQUIRE);
            }
        }
        /* A screen a program writes to directly is drawn whole each time, as
         * an SS.AScrn screen is, and once more after a hold on one is taken or
         * let go. */
        if (written_directly(mgr, w->gfx.first_blk, w->gfx.allocated ? w->gfx.num_blks : 0u)) {
            mask |= 0x000FFFFFu;
        }
    }
    mgr_unlock(mgr);

    if (out_is_text) *out_is_text = is_text;
    if (out_full)    *out_full    = full;
    if (out_status)  *out_status  = st;
    return mask;
}
