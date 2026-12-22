/* lock_check.h — the window manager's lock, as a check of who holds it.
 *
 * On the PicoCalc, Core 1 draws the screen from what Core 0's programs change, and
 * the lock is a spinlock that does not nest. Here it remembers, at every unlock,
 * what Core 1 looks things up in; finding that changed at the next lock means that
 * it was changed without it. Pixels, characters and the dirty bits are not in it:
 * those change without the lock, by design.
 */
#ifndef PICO_OS9_LOCK_CHECK_H
#define PICO_OS9_LOCK_CHECK_H

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "os9_win.h"

typedef struct {
    os9_gp_mgr_t gp;
    uint8_t      active_win, joy_mode, artifacts, artifact_red;
    uint16_t     gc_x, gc_y;
    struct {
        bool              defined, is_gfx, is_vdg;
        const uint8_t    *vdg_scr, *vdg_gfx, *vdg_view;
        os9_win_screen_t *scr;
        os9_gfx_surface_t gfx;
        os9_ascrn_t       ascrns[OS9_MAX_ASCRNS];
        uint8_t           ascrn_active, gc_grp, gc_buf, font_grp, font_buf;
        const os9_font_t *font;
        uint8_t           cols, rows;
    } win[OS9_MAX_WINDOWS];
} lock_seen_t;

static struct {
    os9_win_mgr_t *mgr;
    bool           held;
    unsigned       wrong;
    unsigned       taken;
    lock_seen_t    was, now;
} lock_check;

static void lock_check_look(lock_seen_t *s) {
    const os9_win_mgr_t *m = lock_check.mgr;
    memset(s, 0, sizeof(*s));
    memcpy(&s->gp, &m->gp, sizeof(s->gp));
    s->active_win = m->active_win;
    s->joy_mode   = m->joy.mode;
    s->artifacts    = (uint8_t)m->artifacts;
    s->artifact_red = m->artifact_red;
    s->gc_x       = m->gc_x;
    s->gc_y       = m->gc_y;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        const os9_win_t *w = &m->wins[i];
        s->win[i].defined = w->defined;
        s->win[i].is_gfx  = w->is_gfx;
        s->win[i].is_vdg  = w->is_vdg;
        s->win[i].vdg_scr = w->vdg.scr;
        s->win[i].vdg_gfx  = w->vdg.gfx.pix;
        s->win[i].vdg_view = w->vdg_view.pix;
        s->win[i].scr     = w->scr;
        memcpy(&s->win[i].gfx, &w->gfx, sizeof(w->gfx));
        s->win[i].gfx.dirty_bands = 0u;
        memcpy(s->win[i].ascrns, w->ascrns, sizeof(w->ascrns));
        s->win[i].ascrn_active = w->ascrn_active;
        s->win[i].gc_grp       = w->gc_grp;
        s->win[i].gc_buf       = w->gc_buf;
        s->win[i].font_grp     = w->font_grp;
        s->win[i].font_buf     = w->font_buf;
        s->win[i].font         = w->text.font;
        s->win[i].cols         = w->text.cols;
        s->win[i].rows         = w->text.rows;
    }
}

static void lock_check_wrong(const char *what) {
    if (lock_check.wrong++ < 5u) fprintf(stderr, "lock: %s (lock %u)\n", what, lock_check.taken);
}

static void lock_check_compare(void) {
    const lock_seen_t *a = &lock_check.was, *b = &lock_check.now;
    lock_check_look(&lock_check.now);
    if (memcmp(&a->gp, &b->gp, sizeof(a->gp)) != 0) {
        lock_check_wrong("the Get/Put buffers changed without it");
    }
    if (a->active_win != b->active_win || a->gc_x != b->gc_x || a->gc_y != b->gc_y) {
        lock_check_wrong("the window displayed or the pointer's place changed without it");
    }
    if (a->joy_mode != b->joy_mode) {
        lock_check_wrong("the joystick's mode, which the status bar shows, changed without it");
    }
    if (a->artifacts != b->artifacts || a->artifact_red != b->artifact_red) {
        lock_check_wrong("the artifact colours changed without it");
    }
    if (memcmp(a->win, b->win, sizeof(a->win)) != 0) {
        lock_check_wrong("a window changed without it");
    }
}

static void lock_check_lock(void *ctx) {
    (void)ctx;
    lock_check.taken++;
    if (lock_check.held) lock_check_wrong("taken twice: Core 0 would wait for ever");
    lock_check.held = true;
    lock_check_compare();
}

static void lock_check_unlock(void *ctx) {
    (void)ctx;
    if (!lock_check.held) lock_check_wrong("let go when not held");
    lock_check.held = false;
    lock_check_look(&lock_check.was);
}

/* From here on: call after os9_win_mgr_init(). */
static void lock_check_start(os9_win_mgr_t *mgr) {
    memset(&lock_check, 0, sizeof(lock_check));
    lock_check.mgr = mgr;
    lock_check_look(&lock_check.was);
    os9_win_mgr_set_lock(mgr, lock_check_lock, lock_check_unlock, NULL);
}

/* How often the lock was used wrongly. */
static unsigned lock_check_end(void) {
    if (lock_check.held) lock_check_wrong("never let go");
    lock_check_compare();
    os9_win_mgr_set_lock(lock_check.mgr, NULL, NULL, NULL);
    return lock_check.wrong;
}

#endif /* PICO_OS9_LOCK_CHECK_H */
