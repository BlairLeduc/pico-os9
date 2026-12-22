/* os9_overlay.h — Portable PicoCalc F5 System Overlay Menu (M8).
 *
 * Pure C11, zero Pico SDK headers, zero malloc/free (AGENTS.md).
 * Renders a centered modal menu on top of the active 320x320 RGB565 panel
 * scanlines for live /d0../d3 disk mount/swap, VM speed, status bar, view,
 * artifact colours, joystick, LCD/keyboard backlight, and clean soft reboot.
 */
#ifndef PICO_OS9_OVERLAY_H
#define PICO_OS9_OVERLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "os9_keymap.h"
#include "os9_vdg_gfx.h"

#define OS9_OVERLAY_MAX_DRIVES 4u  /* /d0 .. /d3 */
#define OS9_OVERLAY_MAX_IMGS   16u
#define OS9_OVERLAY_PATH_MAX   96u
#define OS9_OVERLAY_COLS       42u
#define OS9_OVERLAY_ROWS       20u

typedef enum {
    OS9_OV_VIEW_MAIN   = 0,
    OS9_OV_VIEW_PICKER = 1,
} os9_ov_view_t;

typedef struct {
    bool     mounted;
    bool     read_only;
    uint32_t total_sectors;
    char     path[OS9_OVERLAY_PATH_MAX];
} os9_ov_drive_info_t;

typedef struct {
    void *ctx;
    /* Populate `drives[0..3]` (/d0../d3) and live display/hardware fields. */
    void (*on_refresh)(void *ctx, os9_ov_drive_info_t drives[OS9_OVERLAY_MAX_DRIVES],
                       bool *status_bar,
                       uint8_t *lcd_bkl, uint8_t *kbd_bkl);
    /* Enumerate candidate `.dsk`/`.vhd` image paths into `paths[0..max-1]`. */
    unsigned (*on_list_imgs)(void *ctx, char paths[][OS9_OVERLAY_PATH_MAX],
                             unsigned max_imgs);
    /* Mount `path` onto drive `drive_idx` (0=/d0..3=/d3). Returns OS-9 err (0=OK). */
    uint8_t (*on_mount)(void *ctx, uint8_t drive_idx, const char *path);
    /* Unmount drive `drive_idx` (0=/d0..3=/d3). Returns OS-9 err (0=OK). */
    uint8_t (*on_unmount)(void *ctx, uint8_t drive_idx);
    /* Display & hardware setters. */
    void (*on_set_bar)(void *ctx, bool on);
    void (*on_set_lcd_bkl)(void *ctx, uint8_t val);
    void (*on_set_kbd_bkl)(void *ctx, uint8_t val);
    /* The keyboard joystick's mode (design.md §7 M10). */
    os9_joy_mode_t (*on_get_joy)(void *ctx);
    void (*on_set_joy)(void *ctx, os9_joy_mode_t mode);
    /* How a 640-wide screen is shown: by sub-pixel (true), or averaged. */
    bool (*on_get_view)(void *ctx);
    void (*on_set_view)(void *ctx, bool subpixel);
    /* A VDG graphics screen's artifact colours. */
    void (*on_get_artifacts)(void *ctx, os9_artifacts_t *how, os9_artifact_phase_t *phase);
    void (*on_set_artifacts)(void *ctx, os9_artifacts_t how, os9_artifact_phase_t phase);
    uint32_t (*on_get_speed_khz)(void *ctx);
    void (*on_set_speed_khz)(void *ctx, uint32_t khz);
    bool (*on_save_ini)(void *ctx);
    void (*on_reboot)(void *ctx);
} os9_overlay_ops_t;

typedef struct {
    volatile bool        open;
    os9_ov_view_t        view;
    uint8_t              sel;         /* selected row in current view        */
    uint8_t              scroll;      /* top visible item in picker          */
    uint8_t              pick_drive;  /* 0..3 when view == OS9_OV_VIEW_PICKER*/

    os9_ov_drive_info_t  drives[OS9_OVERLAY_MAX_DRIVES];
    bool                 status_bar;
    uint8_t              lcd_bkl;     /* 16..240                             */
    uint8_t              kbd_bkl;     /* 0..240                              */
    os9_joy_mode_t       joystick;    /* the keyboard joystick               */
    bool                 subpixel;    /* the view: by sub-pixel, or averaged */
    os9_artifacts_t      artifacts;   /* a VDG graphics screen's             */
    os9_artifact_phase_t artifact_phase;
    uint32_t             speed_khz;   /* 0=Max, 3580, 1790 (CoCo 3), 895     */

    char                 imgs[OS9_OVERLAY_MAX_IMGS][OS9_OVERLAY_PATH_MAX];
    unsigned             img_count;

    char                 msg[44];     /* transient feedback message          */
    volatile uint32_t    dirty_seq;   /* monotonic counter (Core 0 -> Core 1)*/

    /* Pre-formatted render snapshot published under optional lock (M1/L10).
     * Core 1 composites strictly from snap_* without calling snprintf/strrchr.
     * Staging buffers live here (not on Core 0's 4 KB stack, HW §2.3). */
    bool                 snap_open;
    char                 snap_chars[OS9_OVERLAY_ROWS][OS9_OVERLAY_COLS];
    uint16_t             snap_fg[OS9_OVERLAY_ROWS];
    uint16_t             snap_bg[OS9_OVERLAY_ROWS];
    char                 stage_chars[OS9_OVERLAY_ROWS][OS9_OVERLAY_COLS];
    uint16_t             stage_fg[OS9_OVERLAY_ROWS];
    uint16_t             stage_bg[OS9_OVERLAY_ROWS];

    void               (*lock)(void *ctx);
    void               (*unlock)(void *ctx);
    void                *lock_ctx;

    os9_overlay_ops_t    ops;
} os9_overlay_t;

void os9_overlay_init(os9_overlay_t *ov, const os9_overlay_ops_t *ops);
void os9_overlay_set_lock(os9_overlay_t *ov,
                          void (*lock)(void *ctx), void (*unlock)(void *ctx),
                          void *ctx);
void os9_overlay_open(os9_overlay_t *ov);
void os9_overlay_close(os9_overlay_t *ov);
void os9_overlay_toggle(os9_overlay_t *ov);

/* Feed a raw southbridge `[state, code]` key event while `ov->open` is true.
 * Returns true if the overlay consumed the event (always true when open). */
bool os9_overlay_handle_key(os9_overlay_t *ov, uint8_t state, uint8_t code);

/* Composite the modal menu over `row[OS9_PANEL_W]` for scanline `panel_y`.
 * No-op when `!ov->open`. */
void os9_overlay_composite_scanline(const os9_overlay_t *ov, uint16_t panel_y,
                                    uint16_t row[OS9_PANEL_W]);

#endif /* PICO_OS9_OVERLAY_H */
