/* os9_overlay.c — Portable PicoCalc F5 System Overlay Menu (M8). */

#include "os9_overlay.h"

#include <stdio.h>
#include <string.h>

#include "font.h"
#include "os9_defs.h"

/* Modal box geometry (centered on 320x320 panel using 6x10 font). */
#define OV_COLS     OS9_OVERLAY_COLS
#define OV_ROWS     OS9_OVERLAY_ROWS
#define OV_PAD_X    8u
#define OV_PAD_Y    8u
#define OV_BOX_W    (OV_COLS * 6u + OV_PAD_X * 2u)   /* 268 px */
#define OV_BOX_H    (OV_ROWS * 10u + OV_PAD_Y * 2u)  /* 216 px */
#define OV_BOX_X    ((OS9_PANEL_W - OV_BOX_W) / 2u)  /* 26 px  */
#define OV_BOX_Y    ((OS9_PANEL_H - OV_BOX_H) / 2u)  /* 52 px  */

/* Main menu item indices. */
enum {
    ITEM_D0 = 0,
    ITEM_D1 = 1,
    ITEM_D2 = 2,
    ITEM_D3 = 3,
    ITEM_SPEED = 4,
    ITEM_BAR = 5,
    ITEM_VIEW = 6,
    ITEM_ARTIFACTS = 7,
    ITEM_PHASE = 8,
    ITEM_JOY = 9,
    ITEM_LCD_BKL = 10,
    ITEM_KBD_BKL = 11,
    ITEM_SAVE_INI = 12,
    ITEM_REBOOT = 13,
    ITEM_CLOSE = 14,
    ITEM_COUNT = 15,
};

#define PICKER_VISIBLE 10u

/* RGB565 palette for the overlay modal. */
#define COL_BG       0x0842u /* deep slate navy       */
#define COL_BORDER   0x07FFu /* bright cyan           */
#define COL_TITLE_BG 0x0330u /* teal header bar       */
#define COL_TITLE_FG 0xFFFFu /* crisp white           */
#define COL_TEXT     0xDEFBu /* light gray-white      */
#define COL_DIM      0x8410u /* mid gray              */
#define COL_SEL_BG   0x1C7Fu /* highlight blue        */
#define COL_SEL_FG   0xFFFFu /* bright white          */
#define COL_MSG_FG   0xFFE0u /* yellow status message */

static const char *path_basename(const char *p) {
    if (p == NULL || p[0] == '\0') return "(empty)";
    const char *slash = strrchr(p, '/');
    return (slash != NULL && slash[1] != '\0') ? (slash + 1) : p;
}

static const uint32_t k_speed_presets[4] = { 0u, 3580u, 1790u, 895u };

static uint8_t speed_preset_idx(uint32_t khz) {
    if (khz == 0u)     return 0u;
    if (khz >= 2600u)  return 1u;
    if (khz >= 1300u)  return 2u;
    return 3u;
}

static const char *speed_label(uint32_t khz, char buf[24]) {
    if (khz == 0u)    return "Max (Full)";
    if (khz == 3580u) return "3.58 MHz (2x)";
    if (khz == 1790u) return "1.79 MHz (CoCo 3)";
    if (khz == 895u)  return "0.89 MHz (CoCo 2)";
    snprintf(buf, 24u, "%lu.%02lu MHz",
             (unsigned long)(khz / 1000u),
             (unsigned long)((khz % 1000u) / 10u));
    return buf;
}

static void refresh_state(os9_overlay_t *ov) {
    if (ov->ops.on_refresh != NULL) {
        ov->ops.on_refresh(ov->ops.ctx, ov->drives,
                           &ov->status_bar,
                           &ov->lcd_bkl, &ov->kbd_bkl);
    }
    if (ov->ops.on_get_speed_khz != NULL) {
        ov->speed_khz = ov->ops.on_get_speed_khz(ov->ops.ctx);
    }
    if (ov->ops.on_get_joy != NULL) {
        ov->joystick = ov->ops.on_get_joy(ov->ops.ctx);
    }
    if (ov->ops.on_get_view != NULL) {
        ov->subpixel = ov->ops.on_get_view(ov->ops.ctx);
    }
    if (ov->ops.on_get_artifacts != NULL) {
        ov->ops.on_get_artifacts(ov->ops.ctx, &ov->artifacts, &ov->artifact_phase);
    }
}

static void format_row(const os9_overlay_t *ov, uint8_t r,
                       char buf[OV_COLS + 1u], uint16_t *fg, uint16_t *bg);

static void ov_lock(const os9_overlay_t *ov) {
    if (ov->lock != NULL) ov->lock(ov->lock_ctx);
}

static void ov_unlock(const os9_overlay_t *ov) {
    if (ov->unlock != NULL) ov->unlock(ov->lock_ctx);
}

/* Format all rows on Core 0 outside the lock into ov->stage_*, then publish
 * atomically under ov->lock (M1/L10: zero snprintf/strrchr on Core 1, and
 * keeps ~850 B off Core 0's 4 KB stack per HW §2.3). */
static void publish_snapshot(os9_overlay_t *ov) {
    if (ov->open) {
        char line[OV_COLS + 1u];
        for (uint8_t r = 0u; r < OV_ROWS; r++) {
            format_row(ov, r, line, &ov->stage_fg[r], &ov->stage_bg[r]);
            memcpy(ov->stage_chars[r], line, OV_COLS);
        }
    }
    ov_lock(ov);
    ov->snap_open = ov->open;
    if (ov->open) {
        memcpy(ov->snap_chars, ov->stage_chars, sizeof(ov->snap_chars));
        memcpy(ov->snap_fg, ov->stage_fg, sizeof(ov->snap_fg));
        memcpy(ov->snap_bg, ov->stage_bg, sizeof(ov->snap_bg));
    }
    ov->dirty_seq++;
    ov_unlock(ov);
}

void os9_overlay_init(os9_overlay_t *ov, const os9_overlay_ops_t *ops) {
    if (ov == NULL) return;
    memset(ov, 0, sizeof(*ov));
    ov->lcd_bkl  = 128u;
    ov->joystick = OS9_JOY_OFF;
    ov->subpixel = true;
    if (ops != NULL) {
        ov->ops = *ops;
    }
}

void os9_overlay_set_lock(os9_overlay_t *ov,
                          void (*lock)(void *ctx), void (*unlock)(void *ctx),
                          void *ctx) {
    if (ov == NULL) return;
    ov->lock     = lock;
    ov->unlock   = unlock;
    ov->lock_ctx = ctx;
}

void os9_overlay_open(os9_overlay_t *ov) {
    if (ov == NULL) return;
    refresh_state(ov);
    ov->view   = OS9_OV_VIEW_MAIN;
    ov->sel    = 0u;
    ov->scroll = 0u;
    ov->msg[0] = '\0';
    ov->open   = true;
    publish_snapshot(ov);
}

void os9_overlay_close(os9_overlay_t *ov) {
    if (ov == NULL) return;
    ov->open = false;
    publish_snapshot(ov);
}

void os9_overlay_toggle(os9_overlay_t *ov) {
    if (ov == NULL) return;
    if (ov->open) os9_overlay_close(ov);
    else          os9_overlay_open(ov);
}

static void open_picker(os9_overlay_t *ov, uint8_t drive_idx) {
    ov->pick_drive = drive_idx;
    ov->sel        = 0u;
    ov->scroll     = 0u;
    ov->img_count  = 0u;
    ov->msg[0]     = '\0';
    if (ov->ops.on_list_imgs != NULL) {
        ov->img_count = ov->ops.on_list_imgs(ov->ops.ctx, ov->imgs,
                                             OS9_OVERLAY_MAX_IMGS);
        if (ov->img_count > OS9_OVERLAY_MAX_IMGS) {
            ov->img_count = OS9_OVERLAY_MAX_IMGS;
        }
    }
    ov->view = OS9_OV_VIEW_PICKER;
    publish_snapshot(ov);
}

static void set_artifacts(os9_overlay_t *ov) {
    if (ov->ops.on_set_artifacts != NULL) {
        ov->ops.on_set_artifacts(ov->ops.ctx, ov->artifacts, ov->artifact_phase);
    }
}

static void handle_main_adjust(os9_overlay_t *ov, int dir) {
    ov->msg[0] = '\0';
    switch (ov->sel) {
    case ITEM_SPEED: {
        uint8_t cur  = speed_preset_idx(ov->speed_khz);
        uint8_t next = (uint8_t)((cur + (dir > 0 ? 1u : 3u)) & 3u);
        ov->speed_khz = k_speed_presets[next];
        if (ov->ops.on_set_speed_khz != NULL) {
            ov->ops.on_set_speed_khz(ov->ops.ctx, ov->speed_khz);
        }
        break;
    }
    case ITEM_BAR:
        ov->status_bar = !ov->status_bar;
        if (ov->ops.on_set_bar != NULL) {
            ov->ops.on_set_bar(ov->ops.ctx, ov->status_bar);
        }
        break;
    case ITEM_VIEW:
        ov->subpixel = !ov->subpixel;
        if (ov->ops.on_set_view != NULL) {
            ov->ops.on_set_view(ov->ops.ctx, ov->subpixel);
        }
        break;
    case ITEM_ARTIFACTS:
        ov->artifacts = (os9_artifacts_t)((ov->artifacts + (dir > 0 ? 1u : 2u)) % 3u);
        set_artifacts(ov);
        break;
    case ITEM_PHASE:
        ov->artifact_phase = (os9_artifact_phase_t)((ov->artifact_phase + (dir > 0 ? 1u : 2u)) % 3u);
        set_artifacts(ov);
        break;
    case ITEM_JOY:
        ov->joystick = os9_joy_mode_step(ov->joystick, dir);
        if (ov->ops.on_set_joy != NULL) {
            ov->ops.on_set_joy(ov->ops.ctx, ov->joystick);
        }
        break;
    case ITEM_LCD_BKL: {
        int v = (int)ov->lcd_bkl + dir * 16;
        if (v < 16)  v = 16;
        if (v > 240) v = 240;
        ov->lcd_bkl = (uint8_t)v;
        if (ov->ops.on_set_lcd_bkl != NULL) {
            ov->ops.on_set_lcd_bkl(ov->ops.ctx, ov->lcd_bkl);
        }
        break;
    }
    case ITEM_KBD_BKL: {
        int v = (int)ov->kbd_bkl + dir * 16;
        if (v < 0)   v = 0;
        if (v > 240) v = 240;
        ov->kbd_bkl = (uint8_t)v;
        if (ov->ops.on_set_kbd_bkl != NULL) {
            ov->ops.on_set_kbd_bkl(ov->ops.ctx, ov->kbd_bkl);
        }
        break;
    }
    default:
        break;
    }
    publish_snapshot(ov);
}

bool os9_overlay_handle_key(os9_overlay_t *ov, uint8_t state, uint8_t code) {
    if (ov == NULL || !ov->open) return false;
    if (state != OS9_KBD_PRESS && state != OS9_KBD_HOLD) {
        return true;
    }

    /* F5 closes it from any view, as it opened it. */
    if (code == OS9_PCKEY_F5 && state == OS9_KBD_PRESS) {
        os9_overlay_close(ov);
        return true;
    }

    if (ov->view == OS9_OV_VIEW_MAIN) {
        switch (code) {
        case OS9_PCKEY_ESC:
        case 'q': case 'Q':
            os9_overlay_close(ov);
            return true;
        case OS9_PCKEY_UP:
            ov->sel = (ov->sel == 0u) ? (uint8_t)(ITEM_COUNT - 1u) : (uint8_t)(ov->sel - 1u);
            publish_snapshot(ov);
            return true;
        case OS9_PCKEY_DOWN:
            ov->sel = (uint8_t)((ov->sel + 1u) % ITEM_COUNT);
            publish_snapshot(ov);
            return true;
        case OS9_PCKEY_LEFT:
            handle_main_adjust(ov, -1);
            return true;
        case OS9_PCKEY_RIGHT:
            handle_main_adjust(ov, +1);
            return true;
        case OS9_PCKEY_ENTER:
            if (state != OS9_KBD_PRESS) return true;
            if (ov->sel <= ITEM_D3) {
                open_picker(ov, ov->sel);
            } else if (ov->sel == ITEM_SAVE_INI) {
                bool ok = (ov->ops.on_save_ini != NULL) &&
                          ov->ops.on_save_ini(ov->ops.ctx);
                snprintf(ov->msg, sizeof(ov->msg), "%s",
                         ok ? "Saved /os9/os9.ini" : "Save /os9/os9.ini failed");
                publish_snapshot(ov);
            } else if (ov->sel == ITEM_REBOOT) {
                os9_overlay_close(ov);
                if (ov->ops.on_reboot != NULL) {
                    ov->ops.on_reboot(ov->ops.ctx);
                }
            } else if (ov->sel == ITEM_CLOSE) {
                os9_overlay_close(ov);
            } else {
                handle_main_adjust(ov, +1);
            }
            return true;
        default:
            return true;
        }
    }

    /* Picker view: item 0 = Unmount, items 1..img_count = discovered images. */
    unsigned total = ov->img_count + 1u;
    switch (code) {
    case OS9_PCKEY_ESC:
    case OS9_PCKEY_BS:
        ov->view = OS9_OV_VIEW_MAIN;
        ov->sel  = ov->pick_drive;
        publish_snapshot(ov);
        return true;
    case OS9_PCKEY_UP:
        if (ov->sel > 0u) {
            ov->sel--;
            if (ov->sel < ov->scroll) ov->scroll = ov->sel;
        } else if (total > 0u) {
            ov->sel    = (uint8_t)(total - 1u);
            ov->scroll = (total > PICKER_VISIBLE) ? (uint8_t)(total - PICKER_VISIBLE) : 0u;
        }
        publish_snapshot(ov);
        return true;
    case OS9_PCKEY_DOWN:
        if ((unsigned)ov->sel + 1u < total) {
            ov->sel++;
            if (ov->sel >= (uint8_t)(ov->scroll + PICKER_VISIBLE)) {
                ov->scroll = (uint8_t)(ov->sel - PICKER_VISIBLE + 1u);
            }
        } else {
            ov->sel    = 0u;
            ov->scroll = 0u;
        }
        publish_snapshot(ov);
        return true;
    case OS9_PCKEY_ENTER: {
        if (state != OS9_KBD_PRESS) return true;
        uint8_t err = OS9_E_OK;
        if (ov->sel == 0u) {
            if (ov->ops.on_unmount != NULL) {
                err = ov->ops.on_unmount(ov->ops.ctx, ov->pick_drive);
            }
            if (err == OS9_E_OK) {
                snprintf(ov->msg, sizeof(ov->msg), "Unmounted /d%u",
                         (unsigned)ov->pick_drive);
            } else {
                snprintf(ov->msg, sizeof(ov->msg), "Unmount /d%u failed (#%u)",
                         (unsigned)ov->pick_drive, (unsigned)err);
            }
        } else if ((unsigned)(ov->sel - 1u) < ov->img_count) {
            const char *path = ov->imgs[ov->sel - 1u];
            if (ov->ops.on_mount != NULL) {
                err = ov->ops.on_mount(ov->ops.ctx, ov->pick_drive, path);
            }
            if (err == OS9_E_OK) {
                snprintf(ov->msg, sizeof(ov->msg), "Mounted /d%u -> %.22s",
                         (unsigned)ov->pick_drive, path_basename(path));
            } else if (err == OS9_E_DEVBSY) {
                snprintf(ov->msg, sizeof(ov->msg), "/d%u busy: close open files",
                         (unsigned)ov->pick_drive);
            } else {
                snprintf(ov->msg, sizeof(ov->msg), "Mount /d%u failed (#%u)",
                         (unsigned)ov->pick_drive, (unsigned)err);
            }
        }
        refresh_state(ov);
        ov->view = OS9_OV_VIEW_MAIN;
        ov->sel  = ov->pick_drive;
        publish_snapshot(ov);
        return true;
    }
    default:
        return true;
    }
}

/* Format one text row (`r` = 0..OV_ROWS-1) into `buf` (max OV_COLS chars). */
static void format_row(const os9_overlay_t *ov, uint8_t r,
                       char buf[OV_COLS + 1u], uint16_t *fg, uint16_t *bg) {
    memset(buf, ' ', OV_COLS);
    buf[OV_COLS] = '\0';
    *fg = COL_TEXT;
    *bg = COL_BG;

    char tmp[64];
    tmp[0] = '\0';

    if (r == 0u) {
        *fg = COL_TITLE_FG;
        *bg = COL_TITLE_BG;
        if (ov->view == OS9_OV_VIEW_MAIN) {
            snprintf(tmp, sizeof(tmp), " PicoCalc System Menu       [F5/Esc:Exit]");
        } else {
            snprintf(tmp, sizeof(tmp), " Select Image for /d%u      [Esc:Back]",
                     (unsigned)ov->pick_drive);
        }
    } else if (r == 1u || r == OV_ROWS - 3u) {
        *fg = COL_DIM;
        for (unsigned i = 0; i < OV_COLS; i++) buf[i] = '-';
        return;
    } else if (r == OV_ROWS - 2u) {
        *fg = COL_MSG_FG;
        snprintf(tmp, sizeof(tmp), " %s", ov->msg);
    } else if (r == OV_ROWS - 1u) {
        *fg = COL_DIM;
        if (ov->view == OS9_OV_VIEW_MAIN) {
            snprintf(tmp, sizeof(tmp), " Up/Dn:Move  Lt/Rt:Adj  Enter:Select");
        } else {
            snprintf(tmp, sizeof(tmp), " Up/Dn:Move  Enter:Mount  Esc:Back");
        }
    } else if (ov->view == OS9_OV_VIEW_MAIN) {
        uint8_t idx = (uint8_t)(r - 2u);
        if (idx < ITEM_COUNT) {
            if (idx == ov->sel) {
                *fg = COL_SEL_FG;
                *bg = COL_SEL_BG;
            }
            const char *mark = (idx == ov->sel) ? ">" : " ";
            switch (idx) {
            case ITEM_D0:
            case ITEM_D1:
            case ITEM_D2:
            case ITEM_D3: {
                const os9_ov_drive_info_t *d = &ov->drives[idx];
                const char *lbl = d->mounted ? path_basename(d->path) : "(empty)";
                snprintf(tmp, sizeof(tmp), "%s /d%u       : %.24s%s",
                         mark, (unsigned)idx, lbl,
                         (d->mounted && d->read_only) ? " [RO]" : "");
                break;
            }
            case ITEM_SPEED: {
                char sbuf[24];
                snprintf(tmp, sizeof(tmp), "%s VM Speed  : %s",
                         mark, speed_label(ov->speed_khz, sbuf));
                break;
            }
            case ITEM_BAR:
                snprintf(tmp, sizeof(tmp), "%s Status Bar: %s",
                         mark, ov->status_bar ? "ON" : "OFF");
                break;
            case ITEM_VIEW:
                snprintf(tmp, sizeof(tmp), "%s View      : %s",
                         mark, ov->subpixel ? "Sub-pixel" : "Averaged");
                break;
            case ITEM_ARTIFACTS: {
                static const char *const k[] = { "Off", "Simple", "Full" };
                snprintf(tmp, sizeof(tmp), "%s Artifacts : %s", mark, k[ov->artifacts % 3u]);
                break;
            }
            case ITEM_PHASE: {
                static const char *const k[] = { "Blue", "Red", "Random" };
                snprintf(tmp, sizeof(tmp), "%s Phase     : %s", mark, k[ov->artifact_phase % 3u]);
                break;
            }
            case ITEM_JOY:
                snprintf(tmp, sizeof(tmp), "%s Joystick  : %s",
                         mark, os9_joy_mode_label(ov->joystick));
                break;
            case ITEM_LCD_BKL:
                snprintf(tmp, sizeof(tmp), "%s LCD Bright: %3u / 240",
                         mark, (unsigned)ov->lcd_bkl);
                break;
            case ITEM_KBD_BKL:
                snprintf(tmp, sizeof(tmp), "%s Key Bright: %3u / 240",
                         mark, (unsigned)ov->kbd_bkl);
                break;
            case ITEM_SAVE_INI:
                snprintf(tmp, sizeof(tmp), "%s Save /os9/os9.ini", mark);
                break;
            case ITEM_REBOOT:
                snprintf(tmp, sizeof(tmp), "%s Soft Reboot", mark);
                break;
            case ITEM_CLOSE:
                snprintf(tmp, sizeof(tmp), "%s Close Menu", mark);
                break;
            default:
                break;
            }
        }
    } else {
        /* Picker rows: r = 2..11 -> item = scroll + (r - 2). */
        uint8_t vis = (uint8_t)(r - 2u);
        if (vis < PICKER_VISIBLE) {
            unsigned item = (unsigned)ov->scroll + (unsigned)vis;
            unsigned total = ov->img_count + 1u;
            if (item < total) {
                if (item == ov->sel) {
                    *fg = COL_SEL_FG;
                    *bg = COL_SEL_BG;
                }
                const char *mark = (item == ov->sel) ? ">" : " ";
                if (item == 0u) {
                    snprintf(tmp, sizeof(tmp), "%s <Unmount /d%u>",
                             mark, (unsigned)ov->pick_drive);
                } else {
                    snprintf(tmp, sizeof(tmp), "%s %.38s",
                             mark, ov->imgs[item - 1u]);
                }
            }
        }
    }

    size_t len = strlen(tmp);
    if (len > OV_COLS) len = OV_COLS;
    memcpy(buf, tmp, len);
}

void os9_overlay_composite_scanline(const os9_overlay_t *ov, uint16_t panel_y,
                                    uint16_t row[OS9_PANEL_W]) {
    if (ov == NULL) return;
    if (panel_y < OV_BOX_Y || panel_y >= (uint16_t)(OV_BOX_Y + OV_BOX_H)) {
        return;
    }

    ov_lock(ov);
    if (!ov->snap_open) {
        ov_unlock(ov);
        return;
    }

    uint16_t ly = (uint16_t)(panel_y - OV_BOX_Y);
    /* 2-pixel cyan outer border. */
    if (ly < 2u || ly >= (uint16_t)(OV_BOX_H - 2u)) {
        for (uint16_t x = OV_BOX_X; x < (uint16_t)(OV_BOX_X + OV_BOX_W); x++) {
            row[x] = COL_BORDER;
        }
        ov_unlock(ov);
        return;
    }

    /* Fill interior background and left/right borders. */
    for (uint16_t x = OV_BOX_X; x < (uint16_t)(OV_BOX_X + OV_BOX_W); x++) {
        uint16_t lx = (uint16_t)(x - OV_BOX_X);
        if (lx < 2u || lx >= (uint16_t)(OV_BOX_W - 2u)) {
            row[x] = COL_BORDER;
        } else {
            row[x] = COL_BG;
        }
    }

    /* Text content area inside padding: read ONLY pre-formatted snap_*. */
    if (ly >= OV_PAD_Y && ly < (uint16_t)(OV_PAD_Y + OV_ROWS * 10u)) {
        uint16_t ty  = (uint16_t)(ly - OV_PAD_Y);
        uint8_t  r   = (uint8_t)(ty / 10u);
        uint8_t  yin = (uint8_t)(ty % 10u);
        uint16_t fg  = ov->snap_fg[r];
        uint16_t bg  = ov->snap_bg[r];

        const os9_font_t *f = &os9_font_6x10;
        for (unsigned c = 0; c < OV_COLS; c++) {
            uint8_t ch   = (uint8_t)ov->snap_chars[r][c];
            uint8_t bits = (ch < f->count) ? f->glyphs[(unsigned)ch * f->height + yin] : 0u;
            uint8_t mask = (uint8_t)(1u << (f->width - 1u));
            uint16_t x0  = (uint16_t)(OV_BOX_X + OV_PAD_X + c * f->width);
            for (unsigned px = 0; px < f->width; px++) {
                row[x0 + px] = (bits & mask) ? fg : bg;
                mask >>= 1;
            }
        }
    }
    ov_unlock(ov);
}
