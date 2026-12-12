/* os9_pcalc.c — PicoCalc-aware OS-9 utilities (`mount`, `pcalc`) & control
 * dispatcher (OS9_SS_PCALC $C0; design.md §7 M8).
 */
#include "os9_pcalc.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os9_ini.h"

/* ---- Embedded 6809 OS-9 Program Modules (src/core/mods) --------------- */

/* Concatenated mount (149 B) + pcalc (149 B) assembled with `lwasm --format=os9`
 * from src/core/mods/mount.asm and src/core/mods/pcalc.asm. Loaded in one
 * os9_mod_load_buffer(..., resident=true) call sharing a single 8 KB block. */
static const uint8_t s_pcalc_bundle[298] = {
    0x87u, 0xCDu, 0x00u, 0x95u, 0x00u, 0x0Du, 0x11u, 0x81u, 0xBDu, 0x00u, 0x19u, 0x06u,
    0x00u, 0x6Du, 0x6Fu, 0x75u, 0x6Eu, 0xF4u, 0x01u, 0x6Du, 0x6Fu, 0x75u, 0x6Eu, 0x74u,
    0x20u, 0x31u, 0xC4u, 0x34u, 0x16u, 0x30u, 0x8Cu, 0xF3u, 0xC6u, 0x06u, 0xA6u, 0x80u,
    0xA7u, 0xA0u, 0x5Au, 0x26u, 0xF9u, 0x35u, 0x16u, 0x10u, 0x83u, 0x00u, 0x96u, 0x23u,
    0x03u, 0xCCu, 0x00u, 0x96u, 0x4Du, 0x26u, 0x03u, 0x5Du, 0x27u, 0x0Du, 0xA6u, 0x80u,
    0x81u, 0x0Du, 0x27u, 0x07u, 0xA7u, 0xA0u, 0x83u, 0x00u, 0x01u, 0x26u, 0xF3u, 0x86u,
    0x0Du, 0xA7u, 0xA4u, 0x30u, 0xC4u, 0x33u, 0xC9u, 0x00u, 0xA0u, 0x10u, 0x8Eu, 0x02u,
    0x00u, 0x86u, 0x01u, 0xC6u, 0xC0u, 0x10u, 0x3Fu, 0x8Du, 0x34u, 0x05u, 0x10u, 0x8Cu,
    0x00u, 0x00u, 0x27u, 0x23u, 0x34u, 0x20u, 0x30u, 0xC4u, 0x86u, 0x01u, 0x10u, 0x3Fu,
    0x8Cu, 0x25u, 0x16u, 0x10u, 0x8Cu, 0x00u, 0x00u, 0x27u, 0x10u, 0x1Fu, 0x20u, 0x33u,
    0xCBu, 0x35u, 0x06u, 0x34u, 0x20u, 0xA3u, 0xE1u, 0x23u, 0x06u, 0x1Fu, 0x02u, 0x20u,
    0xD9u, 0x32u, 0x62u, 0x35u, 0x05u, 0x24u, 0x03u, 0x10u, 0x3Fu, 0x06u, 0x5Fu, 0x10u,
    0x3Fu, 0x06u, 0xD4u, 0xE1u, 0x47u, 0x87u, 0xCDu, 0x00u, 0x95u, 0x00u, 0x0Du, 0x11u,
    0x81u, 0xBDu, 0x00u, 0x19u, 0x06u, 0x00u, 0x70u, 0x63u, 0x61u, 0x6Cu, 0xE3u, 0x01u,
    0x70u, 0x63u, 0x61u, 0x6Cu, 0x63u, 0x20u, 0x31u, 0xC4u, 0x34u, 0x16u, 0x30u, 0x8Cu,
    0xF3u, 0xC6u, 0x06u, 0xA6u, 0x80u, 0xA7u, 0xA0u, 0x5Au, 0x26u, 0xF9u, 0x35u, 0x16u,
    0x10u, 0x83u, 0x00u, 0x96u, 0x23u, 0x03u, 0xCCu, 0x00u, 0x96u, 0x4Du, 0x26u, 0x03u,
    0x5Du, 0x27u, 0x0Du, 0xA6u, 0x80u, 0x81u, 0x0Du, 0x27u, 0x07u, 0xA7u, 0xA0u, 0x83u,
    0x00u, 0x01u, 0x26u, 0xF3u, 0x86u, 0x0Du, 0xA7u, 0xA4u, 0x30u, 0xC4u, 0x33u, 0xC9u,
    0x00u, 0xA0u, 0x10u, 0x8Eu, 0x02u, 0x00u, 0x86u, 0x01u, 0xC6u, 0xC0u, 0x10u, 0x3Fu,
    0x8Du, 0x34u, 0x05u, 0x10u, 0x8Cu, 0x00u, 0x00u, 0x27u, 0x23u, 0x34u, 0x20u, 0x30u,
    0xC4u, 0x86u, 0x01u, 0x10u, 0x3Fu, 0x8Cu, 0x25u, 0x16u, 0x10u, 0x8Cu, 0x00u, 0x00u,
    0x27u, 0x10u, 0x1Fu, 0x20u, 0x33u, 0xCBu, 0x35u, 0x06u, 0x34u, 0x20u, 0xA3u, 0xE1u,
    0x23u, 0x06u, 0x1Fu, 0x02u, 0x20u, 0xD9u, 0x32u, 0x62u, 0x35u, 0x05u, 0x24u, 0x03u,
    0x10u, 0x3Fu, 0x06u, 0x5Fu, 0x10u, 0x3Fu, 0x06u, 0x4Eu, 0xF9u, 0x63u,
};

/* ---- String & Output Helpers ------------------------------------------ */

static bool streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool ends_with_ci(const char *s, const char *suf) {
    size_t slen = strlen(s);
    size_t flen = strlen(suf);
    if (slen < flen) return false;
    const char *p = s + (slen - flen);
    for (size_t i = 0; i < flen; i++) {
        if (tolower((unsigned char)p[i]) != tolower((unsigned char)suf[i])) {
            return false;
        }
    }
    return true;
}

static bool parse_disk_size_kb(const char *tok, uint32_t *out_kb) {
    if (tok == NULL || tok[0] == '\0') {
        *out_kb = 720u; /* Default: 80-track DS floppy (720 KB = 2880 sectors) */
        return true;
    }
    char *end = NULL;
    unsigned long val = strtoul(tok, &end, 10);
    if (end == tok || val == 0ul) {
        return false;
    }
    uint32_t mult = 1u;
    if (*end == '\0' || streq_ci(end, "k") || streq_ci(end, "kb")) {
        mult = 1u;
    } else if (streq_ci(end, "m") || streq_ci(end, "mb")) {
        mult = 1024u;
    } else {
        return false;
    }
    if (val > 32768ul / mult) {
        return false;
    }
    uint32_t kb = (uint32_t)val * mult;
    if (kb < 16u || kb > 32768u) {
        return false;
    }
    *out_kb = kb;
    return true;
}

static void out_append(char *out, size_t cap, size_t *len, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static void out_append(char *out, size_t cap, size_t *len, const char *fmt, ...) {
    if (*len >= cap) return;
    char tmp[160];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    for (int i = 0; i < n && tmp[i] != '\0' && *len < cap; i++) {
        char c = (tmp[i] == '\n') ? '\r' : tmp[i];
        out[(*len)++] = c;
    }
}

static const char *next_tok(const char *s, char *tok, size_t cap) {
    while (*s == ' ' || *s == '\t') s++;
    size_t n = 0u;
    while (*s != '\0' && *s != ' ' && *s != '\t') {
        if (n + 1u < cap) tok[n++] = *s;
        s++;
    }
    tok[n] = '\0';
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static int parse_drive_arg(const char *tok) {
    if (tok == NULL || tok[0] == '\0') return -1;
    if (tok[0] == '/') tok++;
    if ((tok[0] == 'd' || tok[0] == 'D') &&
        tok[1] >= '0' && tok[1] <= '3' && tok[2] == '\0') {
        return (int)(tok[1] - '0');
    }
    return -1;
}

/* ---- Safe Live Mount / Unmount ---------------------------------------- */

uint8_t os9_pcalc_unmount_drive(os9_pcalc_t *pc, uint8_t drive_idx) {
    if (pc == NULL || pc->io == NULL || drive_idx >= OS9_PCALC_DRIVES) {
        return OS9_E_ILLARG;
    }
    os9_rbf_vol_t *vol = pc->d_vols[drive_idx];
    if (vol == NULL || pc->ops.unmount_drive == NULL) {
        return OS9_E_NOTRDY;
    }

    char dname[4] = { 'd', (char)('0' + drive_idx), '\0', '\0' };
    if (os9_io_dev_is_busy(pc->io, pc->kernel, dname)) {
        return OS9_E_DEVBSY;
    }

    if (vol->mounted) {
        (void)os9_rbf_cache_flush_vol(vol);
        os9_rbf_unmount(vol);
    }
    return pc->ops.unmount_drive(pc->ops.ctx, drive_idx);
}

uint8_t os9_pcalc_mount_drive(os9_pcalc_t *pc, uint8_t drive_idx, const char *path) {
    if (pc == NULL || pc->io == NULL || drive_idx >= OS9_PCALC_DRIVES ||
        path == NULL || path[0] == '\0') {
        return OS9_E_ILLARG;
    }
    os9_rbf_vol_t *vol = pc->d_vols[drive_idx];
    if (vol == NULL || pc->ops.mount_drive == NULL) {
        return OS9_E_NOTRDY;
    }

    char dname[4] = { 'd', (char)('0' + drive_idx), '\0', '\0' };
    if (os9_io_dev_is_busy(pc->io, pc->kernel, dname)) {
        return OS9_E_DEVBSY;
    }

    /* Flush old volume before swapping, but keep it mounted until the platform
     * atomically opens the new image (H2: failed mount leaves old drive intact). */
    if (vol->mounted) {
        (void)os9_rbf_cache_flush_vol(vol);
    }

    os9_block_dev_t bdev;
    memset(&bdev, 0, sizeof(bdev));
    uint8_t err = pc->ops.mount_drive(pc->ops.ctx, drive_idx, path, &bdev);
    if (err != OS9_E_OK) {
        return err;
    }

    if (vol->mounted) {
        os9_rbf_unmount(vol);
    }

    uint8_t vol_id = (uint8_t)(drive_idx + 1u); /* slot 0=/h0, 1..4=/d0../d3 */
    err = os9_rbf_mount(vol, &pc->io->rbf_cache, vol_id, drive_idx, &bdev);
    if (err != OS9_E_OK && err != OS9_E_BTYP) {
        /* Clean up both Core 0 and platform backing slot on real I/O errors.
         * OS9_E_BTYP (blank/unformatted image) stays mounted for raw `@` format. */
        os9_rbf_unmount(vol);
        if (pc->ops.unmount_drive != NULL) {
            (void)pc->ops.unmount_drive(pc->ops.ctx, drive_idx);
        }
        return err;
    }
    return OS9_E_OK;
}

/* ---- `mount` Command Handler ------------------------------------------ */

static uint8_t exec_mount(os9_pcalc_t *pc, const char *args,
                          char *out, size_t cap, size_t *len) {
    char tok1[96], tok2[96];
    const char *rest = next_tok(args, tok1, sizeof(tok1));
    (void)next_tok(rest, tok2, sizeof(tok2));

    if (tok1[0] == '\0') {
        /* List /h0, /d0../d3, plus /r0 and /sd if registered, tagging [/dd]. */
        static const char *const k_names[5] = { "/h0", "/d0", "/d1", "/d2", "/d3" };
        const char *dd_tgt = (pc->io != NULL) ? os9_io_get_dd_target_name(pc->io) : NULL;
        for (unsigned slot = 0; slot < 5u; slot++) {
            os9_pcalc_drive_info_t info;
            memset(&info, 0, sizeof(info));
            if (pc->ops.get_drive_info != NULL) {
                pc->ops.get_drive_info(pc->ops.ctx, slot, &info);
            }
            bool is_dd = (dd_tgt != NULL && streq_ci(dd_tgt, k_names[slot] + 1));
            bool is_raw = (slot >= 1u && slot <= OS9_PCALC_DRIVES &&
                           pc->d_vols[slot - 1u] != NULL &&
                           pc->d_vols[slot - 1u]->mounted &&
                           pc->d_vols[slot - 1u]->dd_dir == 0u);
            if (info.mounted) {
                out_append(out, cap, len, "%-4s %-24s %luKB%s%s%s\n",
                           k_names[slot], info.path,
                           (unsigned long)(info.total_sectors / 4u),
                           info.read_only ? " [RO]" : "",
                           is_raw ? " [RAW]" : "",
                           is_dd ? " [/dd]" : "");
            } else {
                out_append(out, cap, len, "%-4s (empty)\n", k_names[slot]);
            }
        }
        if (pc->io != NULL) {
            for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
                const os9_dev_entry_t *d = &pc->io->devs[i];
                if (!d->in_use) continue;
                if (d->dt_type == OS9_DT_RBF && streq_ci(d->name, "r0") &&
                    d->fm.rbf != NULL && d->fm.rbf->mounted) {
                    bool is_dd = (dd_tgt != NULL && streq_ci(dd_tgt, "r0"));
                    out_append(out, cap, len, "/r0  RAMDISK (PSRAM)          %luKB%s\n",
                               (unsigned long)(d->fm.rbf->dev.total_sectors / 4u),
                               is_dd ? " [/dd]" : "");
                } else if (d->dt_type == OS9_DT_PCF && streq_ci(d->name, "sd") &&
                           d->fm.pcf != NULL && d->fm.pcf->mounted) {
                    bool is_dd = (dd_tgt != NULL && streq_ci(dd_tgt, "sd"));
                    out_append(out, cap, len, "/sd  FAT32 (native SD card)%s\n",
                               is_dd ? " [/dd]" : "");
                }
            }
        }
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "-?") || streq_ci(tok1, "help")) {
        out_append(out, cap, len,
                   "Usage: mount                  list drives\n"
                   "       mount /d0..3 <path>    mount/swap image\n"
                   "       mount -u /d0..3        unmount drive\n");
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "-u")) {
        int drv = parse_drive_arg(tok2);
        if (drv < 0) {
            out_append(out, cap, len, "mount: specify /d0../d3\n");
            return OS9_E_ILLARG;
        }
        uint8_t err = os9_pcalc_unmount_drive(pc, (uint8_t)drv);
        if (err == OS9_E_OK) {
            out_append(out, cap, len, "Unmounted /d%d\n", drv);
        } else if (err == OS9_E_DEVBSY) {
            out_append(out, cap, len, "mount: /d%d busy (open files or CWD)\n", drv);
        }
        return err;
    }

    int drv = parse_drive_arg(tok1);
    if (drv < 0 || tok2[0] == '\0') {
        out_append(out, cap, len, "Usage: mount /d0..3 <path> | mount -u /d0..3\n");
        return OS9_E_ILLARG;
    }
    if (streq_ci(tok2, "-u")) {
        uint8_t err = os9_pcalc_unmount_drive(pc, (uint8_t)drv);
        if (err == OS9_E_OK) {
            out_append(out, cap, len, "Unmounted /d%d\n", drv);
        } else if (err == OS9_E_DEVBSY) {
            out_append(out, cap, len, "mount: /d%d busy (open files or CWD)\n", drv);
        }
        return err;
    }

    uint8_t err = os9_pcalc_mount_drive(pc, (uint8_t)drv, tok2);
    if (err == OS9_E_OK) {
        os9_pcalc_drive_info_t info;
        memset(&info, 0, sizeof(info));
        if (pc->ops.get_drive_info != NULL) {
            pc->ops.get_drive_info(pc->ops.ctx, (unsigned)(drv + 1), &info);
        }
        bool is_raw = (pc->d_vols[drv] != NULL && pc->d_vols[drv]->dd_dir == 0u);
        if (is_raw && info.read_only) {
            out_append(out, cap, len, "Mounted /d%d -> %s (%luKB, RO, raw)\n",
                       drv, info.path[0] ? info.path : tok2,
                       (unsigned long)(info.total_sectors / 4u));
        } else if (is_raw) {
            out_append(out, cap, len, "Mounted /d%d -> %s (%luKB, raw - run format /d%d)\n",
                       drv, info.path[0] ? info.path : tok2,
                       (unsigned long)(info.total_sectors / 4u), drv);
        } else {
            out_append(out, cap, len, "Mounted /d%d -> %s (%luKB%s)\n",
                       drv, info.path[0] ? info.path : tok2,
                       (unsigned long)(info.total_sectors / 4u),
                       info.read_only ? ", RO" : "");
        }
    } else if (err == OS9_E_DEVBSY) {
        out_append(out, cap, len, "mount: /d%d busy (open files or CWD)\n", drv);
    } else {
        out_append(out, cap, len, "mount: failed to open %s\n", tok2);
    }
    return err;
}

/* ---- `pcalc` Command Handler ------------------------------------------ */

static uint8_t exec_pcalc(os9_pcalc_t *pc, const char *args,
                          char *out, size_t cap, size_t *len) {
    char tok1[32], tok2[96], tok3[32];
    const char *rest = next_tok(args, tok1, sizeof(tok1));
    rest = next_tok(rest, tok2, sizeof(tok2));
    (void)next_tok(rest, tok3, sizeof(tok3));

    os9_pcalc_hw_info_t hw;
    memset(&hw, 0, sizeof(hw));
    hw.battery_pct = 0xFFu;
    if (pc->ops.get_hw_info != NULL) {
        pc->ops.get_hw_info(pc->ops.ctx, &hw);
    }

    if (tok1[0] == '\0') {
        os9_win_t *aw = pc->win_mgr ? os9_win_active(pc->win_mgr) : NULL;
        uint32_t free_kb = pc->kernel
                               ? (uint32_t)pc->kernel->mem.free_blocks * (OS9_BLOCK_SIZE / 1024u)
                               : 0u;
        if (aw != NULL) {
            char wname[8];
            if (aw->win_id == 0u) snprintf(wname, sizeof(wname), "/term");
            else                  snprintf(wname, sizeof(wname), "/w%u", (unsigned)aw->win_id);
            out_append(out, cap, len, "Win: %s STy=%u (%ux%u) Bar=%s Mouse=%s\n",
                       wname,
                       (unsigned)aw->sty, (unsigned)aw->cw_w, (unsigned)aw->cw_h,
                       pc->win_mgr->status_bar ? "ON" : "OFF",
                       os9_win_mouse_is_enabled(pc->win_mgr) ? "ON" : "OFF");
        }
        out_append(out, cap, len, "RAM: %luKB free  BKL:%u  KBKL:%u",
                   (unsigned long)free_kb,
                   (unsigned)hw.lcd_bkl, (unsigned)hw.kbd_bkl);
        if (hw.battery_pct <= 100u) {
            out_append(out, cap, len, "  Bat:%u%%%s",
                       (unsigned)hw.battery_pct, hw.charging ? "+" : "");
        }
        if (hw.clk_mhz > 0u) {
            out_append(out, cap, len, "  CPU:%uMHz", (unsigned)hw.clk_mhz);
        }
        if (pc->kernel != NULL) {
            out_append(out, cap, len, " (%s)", os9_ini_cpu_name(pc->kernel->default_cpu_mode));
        }
        if (hw.vm_speed_khz > 0u) {
            out_append(out, cap, len, " Lim:%lu.%02luMHz",
                       (unsigned long)(hw.vm_speed_khz / 1000u),
                       (unsigned long)((hw.vm_speed_khz % 1000u) / 10u));
        }
        out_append(out, cap, len, "\n");
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "-?") || streq_ci(tok1, "help")) {
        out_append(out, cap, len, "Usage: pcalc                 status\n");
        out_append(out, cap, len, "  mode 40|53|64|80           font\n");
        out_append(out, cap, len, "  bar|mouse on|off           toggles\n");
        out_append(out, cap, len, "  bkl 16..240 | kbkl 0..240  lights\n");
        out_append(out, cap, len, "  cpu 6809|6309              CPU\n");
        out_append(out, cap, len, "  speed max|3.58|1.79|0.89   VM speed\n");
        out_append(out, cap, len, "  clock 150|300              next MHz\n");
        out_append(out, cap, len, "  mkdisk <path> [KB|M]       blank disk\n");
        out_append(out, cap, len, "  save | bench | fault       tools\n");
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "mode")) {
        if (pc->win_mgr == NULL) return OS9_E_NOTRDY;
        os9_win_t *aw = os9_win_active(pc->win_mgr);
        os9_cfb_mode_t m;
        if (strcmp(tok2, "40") == 0)      m = OS9_CFB_40X32;
        else if (strcmp(tok2, "53") == 0) m = OS9_CFB_53X32;
        else if (strcmp(tok2, "64") == 0) m = OS9_CFB_64X32;
        else if (strcmp(tok2, "80") == 0) m = OS9_CFB_80X32;
        else {
            out_append(out, cap, len, "pcalc mode: use 40, 53, 64, or 80\n");
            return OS9_E_ILLARG;
        }
        os9_win_set_native_text_mode(aw, m);
        out_append(out, cap, len, "Mode set to %ux%u\n",
                   (unsigned)aw->cw_w, (unsigned)aw->cw_h);
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "bar")) {
        if (pc->win_mgr == NULL) return OS9_E_NOTRDY;
        bool on;
        if (streq_ci(tok2, "on") || strcmp(tok2, "1") == 0)       on = true;
        else if (streq_ci(tok2, "off") || strcmp(tok2, "0") == 0) on = false;
        else {
            out_append(out, cap, len, "pcalc bar: use on or off\n");
            return OS9_E_ILLARG;
        }
        os9_win_set_status_bar(pc->win_mgr, on);
        out_append(out, cap, len, "Status bar %s\n", on ? "ON" : "OFF");
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "mouse")) {
        if (pc->win_mgr == NULL) return OS9_E_NOTRDY;
        bool on;
        if (streq_ci(tok2, "on") || strcmp(tok2, "1") == 0)       on = true;
        else if (streq_ci(tok2, "off") || strcmp(tok2, "0") == 0) on = false;
        else {
            out_append(out, cap, len, "pcalc mouse: use on or off\n");
            return OS9_E_ILLARG;
        }
        os9_win_mouse_set_enabled(pc->win_mgr, on);
        out_append(out, cap, len, "Mouse mode %s\n", on ? "ON" : "OFF");
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "bkl") || streq_ci(tok1, "kbkl")) {
        if (tok2[0] == '\0') {
            out_append(out, cap, len, "pcalc %s: missing value\n", tok1);
            return OS9_E_ILLARG;
        }
        char *endp = NULL;
        long  val  = strtol(tok2, &endp, 10);
        if (endp == tok2 || *endp != '\0' || val < 0 || val > 255) {
            out_append(out, cap, len, "pcalc %s: value out of range (0..240)\n", tok1);
            return OS9_E_ILLARG;
        }
        if (streq_ci(tok1, "bkl")) {
            if (val < 16) val = 16;
            if (val > 240) val = 240;
            if (pc->ops.set_lcd_bkl != NULL) {
                pc->ops.set_lcd_bkl(pc->ops.ctx, (uint8_t)val);
            }
            out_append(out, cap, len, "LCD backlight=%ld\n", val);
        } else {
            if (val > 240) val = 240;
            if (pc->ops.set_kbd_bkl != NULL) {
                pc->ops.set_kbd_bkl(pc->ops.ctx, (uint8_t)val);
            }
            out_append(out, cap, len, "Key backlight=%ld\n", val);
        }
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "cpu")) {
        if (pc->kernel == NULL) return OS9_E_NOTRDY;
        if (tok2[0] == '\0') {
            out_append(out, cap, len, "CPU default: %s\n",
                       os9_ini_cpu_name(pc->kernel->default_cpu_mode));
            return OS9_E_OK;
        }
        if (streq_ci(tok2, "6809")) {
            pc->kernel->default_cpu_mode = OS9_VM_CPU_6809;
        } else if (streq_ci(tok2, "6309_emu") || streq_ci(tok2, "6309e")) {
            pc->kernel->default_cpu_mode = OS9_VM_CPU_6309_EMU;
        } else if (streq_ci(tok2, "6309") || streq_ci(tok2, "6309_nat")) {
            pc->kernel->default_cpu_mode = OS9_VM_CPU_6309_NAT;
        } else {
            out_append(out, cap, len, "pcalc cpu: use 6809, 6309, or 6309_emu\n");
            return OS9_E_ILLARG;
        }
        out_append(out, cap, len, "CPU default=%s (pcalc save to persist)\n",
                   os9_ini_cpu_name(pc->kernel->default_cpu_mode));
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "speed")) {
        if (tok2[0] == '\0') {
            if (hw.vm_speed_khz == 0u) {
                out_append(out, cap, len, "VM speed: Max (unthrottled)\n");
            } else {
                out_append(out, cap, len, "VM speed: %lu.%02lu MHz (%lu kHz)\n",
                           (unsigned long)(hw.vm_speed_khz / 1000u),
                           (unsigned long)((hw.vm_speed_khz % 1000u) / 10u),
                           (unsigned long)hw.vm_speed_khz);
            }
            return OS9_E_OK;
        }
        uint32_t khz = 0u;
        bool ok = true;
        if (streq_ci(tok2, "max") || streq_ci(tok2, "full") ||
            streq_ci(tok2, "off") || strcmp(tok2, "0") == 0) {
            khz = 0u;
        } else if (streq_ci(tok2, "coco") || streq_ci(tok2, "coco3") ||
                   strcmp(tok2, "1.79") == 0 || strcmp(tok2, "1.78") == 0) {
            khz = 1790u;
        } else if (streq_ci(tok2, "coco2") || streq_ci(tok2, "coco1") ||
                   strcmp(tok2, "0.89") == 0 || strcmp(tok2, "0.9") == 0) {
            khz = 895u;
        } else if (strcmp(tok2, "3.58") == 0 || streq_ci(tok2, "2x")) {
            khz = 3580u;
        } else {
            char *endp = NULL;
            long  val  = strtol(tok2, &endp, 10);
            if (endp == tok2 || *endp != '\0' || val < 100 || val > 20000) {
                ok = false;
            } else {
                khz = (uint32_t)val;
            }
        }
        if (!ok) {
            out_append(out, cap, len,
                       "pcalc speed: use max, 3.58, 1.79 (coco), 0.89, or 100..20000 kHz\n");
            return OS9_E_ILLARG;
        }
        if (pc->ops.set_vm_speed_khz != NULL) {
            pc->ops.set_vm_speed_khz(pc->ops.ctx, khz);
        }
        if (khz == 0u) {
            out_append(out, cap, len, "VM speed=Max (unthrottled)\n");
        } else {
            out_append(out, cap, len, "VM speed=%lu.%02lu MHz (%lu kHz)\n",
                       (unsigned long)(khz / 1000u),
                       (unsigned long)((khz % 1000u) / 10u),
                       (unsigned long)khz);
        }
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "clock")) {
        if (tok2[0] == '\0') {
            out_append(out, cap, len, "Clock: now=%uMHz cfg=%uMHz\n",
                       (unsigned)hw.clk_mhz,
                       (unsigned)(hw.cfg_clk_mhz ? hw.cfg_clk_mhz : hw.clk_mhz));
            return OS9_E_OK;
        }
        uint16_t mhz = 0u;
        if (strcmp(tok2, "150") == 0)      mhz = 150u;
        else if (strcmp(tok2, "300") == 0) mhz = 300u;
        else {
            out_append(out, cap, len, "pcalc clock: use 150 or 300\n");
            return OS9_E_ILLARG;
        }
        if (pc->ops.set_clock_mhz == NULL || !pc->ops.set_clock_mhz(pc->ops.ctx, mhz)) {
            out_append(out, cap, len, "pcalc clock: unsupported on this target\n");
            return OS9_E_NOTRDY;
        }
        out_append(out, cap, len, "Clock=%uMHz (pcalc save + reboot to apply)\n",
                   (unsigned)mhz);
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "save")) {
        if (pc->ops.save_ini == NULL) {
            out_append(out, cap, len, "pcalc save: unavailable on this target\n");
            return OS9_E_NOTRDY;
        }
        if (pc->ops.save_ini(pc->ops.ctx)) {
            out_append(out, cap, len, "Saved /os9/os9.ini\n");
            return OS9_E_OK;
        }
        out_append(out, cap, len, "pcalc save: write failed\n");
        return OS9_E_WRITE;
    }

    if (streq_ci(tok1, "mkdisk")) {
        if (tok2[0] == '\0') {
            out_append(out, cap, len,
                       "Usage: pcalc mkdisk <path.dsk|.vhd> [sizeKB|N M]\n"
                       "       default size: 720KB (range 16KB..32MB)\n");
            return OS9_E_ILLARG;
        }
        if (!ends_with_ci(tok2, ".dsk") && !ends_with_ci(tok2, ".vhd")) {
            out_append(out, cap, len, "pcalc mkdisk: path must end in .dsk or .vhd\n");
            return OS9_E_ILLARG;
        }
        uint32_t size_kb = 0u;
        if (!parse_disk_size_kb(tok3, &size_kb)) {
            out_append(out, cap, len, "pcalc mkdisk: size must be 16..32768 (KB) or 1M..32M\n");
            return OS9_E_ILLARG;
        }
        if (pc->ops.create_disk == NULL) {
            out_append(out, cap, len, "pcalc mkdisk: unavailable on this target\n");
            return OS9_E_NOTRDY;
        }
        uint32_t sectors = size_kb * 4u; /* 4 x 256-byte sectors per KB */
        char norm[96];
        norm[0] = '\0';
        uint8_t err = pc->ops.create_disk(pc->ops.ctx, tok2, sectors, norm, sizeof(norm));
        if (err == OS9_E_OK) {
            const char *shown = norm[0] ? norm : tok2;
            out_append(out, cap, len, "Created %s (%luKB, %lu sectors)\n",
                       shown, (unsigned long)size_kb, (unsigned long)sectors);
            out_append(out, cap, len, "Run: mount /d1 %s  then  format /d1\n", shown);
            return OS9_E_OK;
        }
        if (err == OS9_E_CEF) {
            out_append(out, cap, len, "pcalc mkdisk: file already exists: %s\n", tok2);
        } else if (err == OS9_E_FULL) {
            out_append(out, cap, len, "pcalc mkdisk: SD card full\n");
        } else {
            out_append(out, cap, len, "pcalc mkdisk: failed to create %s\n", tok2);
        }
        return err;
    }

    if (streq_ci(tok1, "fault")) {
        if (pc->kernel == NULL || pc->kernel->last_fault_seq == 0u) {
            out_append(out, cap, len, "No VM faults recorded\n");
            return OS9_E_OK;
        }
        const os9_kernel_t *k = pc->kernel;
        const char *rsn = "OTHER";
        switch (k->last_fault_reason) {
        case OS9_VM_STOP_FAULT_RD:  rsn = "FAULT_RD";  break;
        case OS9_VM_STOP_FAULT_WR:  rsn = "FAULT_WR";  break;
        case OS9_VM_STOP_TRAP_ILL:  rsn = "TRAP_ILL";  break;
        case OS9_VM_STOP_TRAP_DIV0: rsn = "TRAP_DIV0"; break;
        case OS9_VM_STOP_SWI_UNSET: rsn = "SWI_UNSET"; break;
        default: break;
        }
        if (k->last_fault_mod[0] != '\0' && k->last_fault_mod_base != 0xFFFFu &&
            k->last_fault_pc >= k->last_fault_mod_base) {
            out_append(out, cap, len, "Fault #%lu: pid=%u mod=%s+$%04X %s\n",
                       (unsigned long)k->last_fault_seq,
                       (unsigned)k->last_fault_pid,
                       k->last_fault_mod,
                       (unsigned)((uint16_t)(k->last_fault_pc - k->last_fault_mod_base)),
                       rsn);
        } else {
            out_append(out, cap, len, "Fault #%lu: pid=%u mod=? %s\n",
                       (unsigned long)k->last_fault_seq,
                       (unsigned)k->last_fault_pid,
                       rsn);
        }
        out_append(out, cap, len, "PC=$%04X addr=$%04X S=$%04X U=$%04X X=$%04X Y=$%04X DP=$%02X\n",
                   (unsigned)k->last_fault_pc, (unsigned)k->last_fault_addr,
                   (unsigned)k->last_fault_s, (unsigned)k->last_fault_u,
                   (unsigned)k->last_fault_x, (unsigned)k->last_fault_y,
                   (unsigned)k->last_fault_dp);
        out_append(out, cap, len, "DAT:");
        for (unsigned s = 0; s < OS9_DAT_SLOTS; s++) {
            const char *pr = (k->last_fault_dat_prot[s] == OS9_DAT_PROT_RW) ? "RW" :
                             (k->last_fault_dat_prot[s] == OS9_DAT_PROT_RO) ? "RO" : "--";
            out_append(out, cap, len, " %u:%s", s, pr);
        }
        out_append(out, cap, len, "\n");
        return OS9_E_OK;
    }

    if (streq_ci(tok1, "bench")) {
        if (pc->ops.run_bench == NULL) {
            out_append(out, cap, len, "pcalc bench: unavailable on this target\n");
            return OS9_E_NOTRDY;
        }
        if (pc->ops.run_bench(pc->ops.ctx, out, cap, len)) {
            return OS9_E_OK;
        }
        out_append(out, cap, len, "pcalc bench: failed\n");
        return OS9_E_NOTRDY;
    }

    out_append(out, cap, len, "pcalc: unknown subcommand '%s' (try pcalc -?)\n", tok1);
    return OS9_E_ILLARG;
}

static uint8_t pcalc_ctl_exec(void *ctx, const char *cmd, const char *args,
                              char *out, size_t out_cap, size_t *out_len) {
    os9_pcalc_t *pc = (os9_pcalc_t *)ctx;
    *out_len = 0u;
    if (streq_ci(cmd, "mount")) {
        return exec_mount(pc, args, out, out_cap, out_len);
    }
    if (streq_ci(cmd, "pcalc")) {
        return exec_pcalc(pc, args, out, out_cap, out_len);
    }
    return OS9_E_UNKSVC;
}

void os9_pcalc_init(os9_pcalc_t *pc, os9_kernel_t *k, os9_io_t *io,
                    os9_win_mgr_t *wm, os9_rbf_vol_t *d_vols[OS9_PCALC_DRIVES],
                    const os9_pcalc_ops_t *ops) {
    if (pc == NULL) return;
    memset(pc, 0, sizeof(*pc));
    pc->kernel  = k;
    pc->io      = io;
    pc->win_mgr = wm;
    if (d_vols != NULL) {
        for (unsigned i = 0; i < OS9_PCALC_DRIVES; i++) {
            pc->d_vols[i] = d_vols[i];
        }
    }
    if (ops != NULL) {
        pc->ops = *ops;
    }
    if (io != NULL) {
        os9_pcalc_ctl_t ctl = { pc, pcalc_ctl_exec };
        os9_io_set_pcalc_ctl(io, &ctl);
    }
}

bool os9_pcalc_install_modules(os9_kernel_t *k) {
    if (k == NULL) return false;
    int primary = OS9_MOD_INVALID;
    /* Load concatenated mount + pcalc into one shared 8 KB block as resident
     * modules (L1: survives `unlink`, shows normal link_cnt in `mdir`). */
    uint8_t err = os9_mod_load_buffer(&k->moddir, &k->mem, s_pcalc_bundle,
                                      sizeof(s_pcalc_bundle), true, &primary);
    return (err == OS9_E_OK && primary != OS9_MOD_INVALID);
}
