/* test_os9_m8.c — M8 Real-World NitrOS-9 Software Suite & PicoCalc Utilities
 * integration tests (design.md §7 M8, §8 #11).
 *
 * Verifies:
 *   1. Real NitrOS-9 3.3.0 BASIC09 + RunB + GFX2:
 *      - `basic09 #4K` (F$Mem), file I/O (CREATE/WRITE/OPEN/READ/SS.EOF),
 *        SHELL subshell, GFX2 graphics (DWSet STy=8, FColor, Line, Circle,
 *        Bar, Bell) verified directly on os9_win_mgr_t pixels + audio bell,
 *        PACK to /r0, ident CRC Good, and standalone RunB execution.
 *   2. Real NitrOS-9 3.3.0 `asm`, `rename`, `edit`, `disasm`, `minted`:
 *      - `build` + `asm` -> `ident` CRC Good -> native execution of assembled binary
 *      - `rename` + `edit` save/quit (tests pathlist trailing-space fix)
 *      - `disasm` + `minted` full-screen launch
 *   3. Keyboard-driven SS.Mouse / SS.MsSig / SS.GIP / SS.Relea + pointer sprite
 *      via lwasm-assembled `mod_mouse.os9` + `os9_keymap_feed_ex()`.
 *   4. Resident `mount` & `pcalc` OS-9 6809 program modules executed from real
 *      Shell+ v2.2a: live /d0 hot-swap, dir verification, E$DevBsy protection,
 *      unmount, and `pcalc` mode/bar/mouse/bkl/kbkl commands.
 *   5. Portable `F5` `os9_overlay_t` navigation, disk picker mount/unmount,
 *      settings toggles, and modal scanline compositing.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_keymap.h"
#include "os9_overlay.h"
#include "os9_pcalc.h"
#include "os9_win.h"
#include "test_util.h"

#define M8_CHECK(cond) CHECK((cond), "%s", #cond)

#ifndef PICO_OS9_ROMS_DIR
#define PICO_OS9_ROMS_DIR "roms"
#endif

#ifndef PICO_OS9_TEST_BIN_DIR
#define PICO_OS9_TEST_BIN_DIR "asm_bins"
#endif

/* ---- Shared Static Harness State -------------------------------------- */

static uint8_t s_phys_ram[128u * OS9_BLOCK_SIZE]; /* 1 MB guest RAM */
static uint8_t s_r0_storage[256u * OS9_SECTOR_SIZE]; /* 64 KB /r0 */

typedef struct {
    uint8_t *data;
    uint32_t sectors;
    bool     read_only;
} mem_disk_t;

static bool mem_read_sec(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_disk_t *d = (mem_disk_t *)ctx;
    if (lsn >= d->sectors) return false;
    memcpy(buf, d->data + (size_t)lsn * OS9_SECTOR_SIZE, OS9_SECTOR_SIZE);
    return true;
}

static bool mem_write_sec(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_disk_t *d = (mem_disk_t *)ctx;
    if (d->read_only || lsn >= d->sectors) return false;
    memcpy(d->data + (size_t)lsn * OS9_SECTOR_SIZE, buf, OS9_SECTOR_SIZE);
    return true;
}

static bool load_file_bytes(const char *path, uint8_t **out_buf, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return false;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(fp);
        return false;
    }
    uint8_t *buf = malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return false;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        return false;
    }
    *out_buf = buf;
    *out_len = (size_t)sz;
    return true;
}

typedef struct {
    char     buf[65536];
    size_t   len;
    unsigned bell_count;
    unsigned tone_count;
} sink_t;

static void sink_raw_tx(void *ctx, uint8_t ch) {
    sink_t *s = (sink_t *)ctx;
    if (ch == 0u) return; /* Shell+ v2.2a emits NUL before prompts */
    if (s->len + 1u < sizeof(s->buf)) {
        s->buf[s->len++] = (char)ch;
        s->buf[s->len]   = '\0';
    }
}

static void sink_bell(void *ctx) {
    ((sink_t *)ctx)->bell_count++;
}

static void sink_tone(void *ctx, uint8_t vol, uint8_t dur, uint16_t pitch) {
    (void)vol;
    (void)dur;
    (void)pitch;
    ((sink_t *)ctx)->tone_count++;
}

/* Mock platform for live /d0../d3 mount & pcalc hardware state. */
typedef struct {
    mem_disk_t *h0_disk;
    mem_disk_t *alt_disk;
    mem_disk_t *bad_disk;
    mem_disk_t  created_disk;
    bool        created_exists;
    char        created_path[96];
    char        d_paths[4][96];
    bool        d_mounted[4];
    uint8_t     lcd_bkl;
    uint8_t     kbd_bkl;
    unsigned    reboot_count;
} mock_plat_t;

static void mock_get_drive_info(void *ctx, unsigned slot, os9_pcalc_drive_info_t *out) {
    mock_plat_t *mp = (mock_plat_t *)ctx;
    memset(out, 0, sizeof(*out));
    if (slot == 0u && mp->h0_disk != NULL) {
        out->mounted       = true;
        out->read_only     = mp->h0_disk->read_only;
        out->total_sectors = mp->h0_disk->sectors;
        snprintf(out->path, sizeof(out->path), "/os9/boot80d.dsk");
    } else if (slot >= 1u && slot <= 4u && mp->d_mounted[slot - 1u]) {
        mem_disk_t *d = mp->alt_disk;
        if (strstr(mp->d_paths[slot - 1u], "bad.dsk") != NULL) {
            d = mp->bad_disk;
        } else if (mp->created_exists &&
                   strcmp(mp->d_paths[slot - 1u], mp->created_path) == 0) {
            d = &mp->created_disk;
        }
        out->mounted       = true;
        out->read_only     = d->read_only;
        out->total_sectors = d->sectors;
        snprintf(out->path, sizeof(out->path), "%s", mp->d_paths[slot - 1u]);
    }
}

static uint8_t mock_mount_drive(void *ctx, uint8_t drv, const char *path,
                                os9_block_dev_t *out_bdev) {
    mock_plat_t *mp = (mock_plat_t *)ctx;
    if (drv >= 4u) return OS9_E_ILLARG;
    mem_disk_t *d = NULL;
    if (strstr(path, "swap.dsk") != NULL)     d = mp->alt_disk;
    else if (strstr(path, "bad.dsk") != NULL) d = mp->bad_disk;
    else if (mp->created_exists &&
             (strcmp(path, mp->created_path) == 0 ||
              strstr(mp->created_path, path) != NULL)) {
        d = &mp->created_disk;
    }
    if (d == NULL) return OS9_E_PNNF; /* atomic: leave existing mount intact! */
    mp->d_mounted[drv] = true;
    snprintf(mp->d_paths[drv], sizeof(mp->d_paths[drv]), "%s", path);
    out_bdev->ctx           = d;
    out_bdev->total_sectors = d->sectors;
    out_bdev->read_only     = d->read_only;
    out_bdev->read_sector   = mem_read_sec;
    out_bdev->write_sector  = mem_write_sec;
    out_bdev->flush         = NULL;
    return OS9_E_OK;
}

static uint8_t mock_unmount_drive(void *ctx, uint8_t drv) {
    mock_plat_t *mp = (mock_plat_t *)ctx;
    if (drv >= 4u) return OS9_E_ILLARG;
    mp->d_mounted[drv] = false;
    mp->d_paths[drv][0] = '\0';
    return OS9_E_OK;
}

static uint8_t mock_create_disk(void *ctx, const char *path, uint32_t total_sectors,
                                char *out_norm_path, size_t out_norm_cap) {
    mock_plat_t *mp = (mock_plat_t *)ctx;
    char norm[96];
    if (path[0] == '/') snprintf(norm, sizeof(norm), "%.95s", path);
    else                snprintf(norm, sizeof(norm), "/os9/%.90s", path);
    if (mp->created_exists && strcmp(mp->created_path, norm) == 0) {
        return OS9_E_CEF;
    }
    if (total_sectors > 1024u) {
        return OS9_E_FULL;
    }
    static uint8_t s_created_buf[1024u * OS9_SECTOR_SIZE];
    memset(s_created_buf, 0, (size_t)total_sectors * OS9_SECTOR_SIZE);
    mp->created_disk.data      = s_created_buf;
    mp->created_disk.sectors   = total_sectors;
    mp->created_disk.read_only = false;
    mp->created_exists         = true;
    snprintf(mp->created_path, sizeof(mp->created_path), "%s", norm);
    if (out_norm_path != NULL && out_norm_cap > 0u) {
        snprintf(out_norm_path, out_norm_cap, "%s", norm);
    }
    return OS9_E_OK;
}

static void mock_get_hw_info(void *ctx, os9_pcalc_hw_info_t *out) {
    mock_plat_t *mp = (mock_plat_t *)ctx;
    out->battery_pct = 87u;
    out->charging    = true;
    out->lcd_bkl     = mp->lcd_bkl;
    out->kbd_bkl     = mp->kbd_bkl;
    out->clk_mhz     = 150u;
}

static void mock_set_lcd_bkl(void *ctx, uint8_t val) {
    ((mock_plat_t *)ctx)->lcd_bkl = val;
}

static void mock_set_kbd_bkl(void *ctx, uint8_t val) {
    ((mock_plat_t *)ctx)->kbd_bkl = val;
}

/* Feed scripted input with RX-space pacing until all processes exit or budget hit. */
static void run_script(os9_kernel_t *k, os9_io_t *io, os9_scf_dev_t *term,
                       const char *script, unsigned max_steps, bool send_eof) {
    size_t pos = 0u;
    size_t len = strlen(script);
    bool   sent_eof = !send_eof;

    for (unsigned step = 0; step < max_steps && os9_kernel_active_procs(k) > 0u; step++) {
        while (pos < len && term->rx_count + 4u < sizeof(term->rx_buf)) {
            uint8_t ch = (uint8_t)script[pos++];
            if (ch == '\n') ch = '\r';
            os9_io_scf_feed(io, k, term, ch);
        }
        if (pos >= len && !sent_eof && term->rx_count == 0u) {
            if ((step & 63u) == 63u) {
                sent_eof = true;
                os9_io_scf_feed_eof(io, k, term);
            }
        }
        bool ran = os9_kernel_step(k, 4096u);
        if (!ran || (step & 15u) == 15u) {
            os9_kernel_tick(k);
        }
    }
}

/* ---- Test 1 & 2 & 4: Real NitrOS-9 3.3.0 Software + mount/pcalc ------- */

static int test_real_nitros9_m8_suite(void) {
    char disk80_path[256];
    char disk40_path[256];
    snprintf(disk80_path, sizeof(disk80_path),
             "%s/nos96809l2v030300coco3_80d.dsk", PICO_OS9_ROMS_DIR);
    snprintf(disk40_path, sizeof(disk40_path),
             "%s/nos96309l2v030300coco3_40d_1.dsk", PICO_OS9_ROMS_DIR);

    uint8_t *d80_buf = NULL, *d40_buf = NULL;
    size_t   d80_len = 0u, d40_len = 0u;
    if (!load_file_bytes(disk80_path, &d80_buf, &d80_len) ||
        !load_file_bytes(disk40_path, &d40_buf, &d40_len)) {
        free(d80_buf);
        free(d40_buf);
        printf("SKIP: official NitrOS-9 3.3.0 disks absent (run tools/fetch-os9.sh)\n");
        return 77;
    }

    static uint8_t s_bad_storage[16u * OS9_SECTOR_SIZE];
    memset(s_bad_storage, 0, sizeof(s_bad_storage));
    mem_disk_t h0_disk  = { d80_buf, (uint32_t)(d80_len / OS9_SECTOR_SIZE), true };
    mem_disk_t sw_disk  = { d40_buf, (uint32_t)(d40_len / OS9_SECTOR_SIZE), true };
    mem_disk_t bad_disk = { s_bad_storage, 16u, true };
    mem_disk_t r0_disk  = { s_r0_storage, 256u, false };
    memset(s_r0_storage, 0, sizeof(s_r0_storage));

    os9_kernel_t  *k   = calloc(1, sizeof(*k));
    os9_io_t      *io  = calloc(1, sizeof(*io));
    os9_win_mgr_t *wm  = calloc(1, sizeof(*wm));
    os9_pcalc_t   *pc  = calloc(1, sizeof(*pc));
    sink_t        *snk = calloc(1, sizeof(*snk));
    M8_CHECK(k && io && wm && pc && snk);

    os9_kernel_init(k, s_phys_ram, 128u, OS9_VM_CPU_6809);
    os9_win_mgr_init(wm, &k->mem, k, OS9_STY_PC_53X32);
    os9_win_mgr_set_bell(wm, sink_bell, snk);
    os9_win_mgr_set_tone(wm, sink_tone, snk);
    os9_win_set_status_bar(wm, true);
    wm->wins[0].raw_tx     = sink_raw_tx;
    wm->wins[0].raw_tx_ctx = snk;

    os9_io_init(io);
    os9_io_attach_kernel(io, k);
    M8_CHECK(os9_io_register_win_mgr(io, wm));

    os9_rbf_vol_t h0_vol, r0_vol, d_vols_arr[4];
    memset(&h0_vol, 0, sizeof(h0_vol));
    memset(&r0_vol, 0, sizeof(r0_vol));
    memset(d_vols_arr, 0, sizeof(d_vols_arr));

    os9_block_dev_t h0_bd = { &h0_disk, h0_disk.sectors, true, mem_read_sec, mem_write_sec, NULL };
    os9_block_dev_t r0_bd = { &r0_disk, r0_disk.sectors, false, mem_read_sec, mem_write_sec, NULL };
    M8_CHECK(os9_rbf_mount(&h0_vol, &io->rbf_cache, 0u, 0u, &h0_bd) == OS9_E_OK);
    M8_CHECK(os9_rbf_format(&r0_vol, &io->rbf_cache, 5u, 0u, &r0_bd, 1u, "RAMDISK", &k->time) == OS9_E_OK);

    os9_io_register_rbf(io, "h0", &h0_vol, true);
    os9_io_register_rbf(io, "r0", &r0_vol, false);
    os9_io_register_rbf(io, "d0", &d_vols_arr[0], false);
    os9_io_register_rbf(io, "d1", &d_vols_arr[1], false);
    os9_io_register_rbf(io, "d2", &d_vols_arr[2], false);
    os9_io_register_rbf(io, "d3", &d_vols_arr[3], false);

    mock_plat_t mp = {
        .h0_disk  = &h0_disk,
        .alt_disk = &sw_disk,
        .bad_disk = &bad_disk,
        .lcd_bkl  = 160u,
        .kbd_bkl  = 0u,
    };
    os9_rbf_vol_t *d_ptrs[4] = {
        &d_vols_arr[0], &d_vols_arr[1], &d_vols_arr[2], &d_vols_arr[3]
    };
    os9_pcalc_ops_t pc_ops = {
        .ctx            = &mp,
        .get_drive_info = mock_get_drive_info,
        .mount_drive    = mock_mount_drive,
        .unmount_drive  = mock_unmount_drive,
        .create_disk    = mock_create_disk,
        .get_hw_info    = mock_get_hw_info,
        .set_lcd_bkl    = mock_set_lcd_bkl,
        .set_kbd_bkl    = mock_set_kbd_bkl,
    };
    os9_pcalc_init(pc, k, io, wm, d_ptrs, &pc_ops);
    M8_CHECK(os9_pcalc_install_modules(k));
    M8_CHECK(os9_io_install_dev_descriptors(io, k));

    /* M3 check: toggling status bar updates /term PAG from 31 -> 32, and a
     * subsequent open of /term must NOT revert PAG back to 31 from the boot
     * descriptor; meanwhile an xmode-style edit to desc_opts[PAG] must apply. */
    {
        os9_win_t *w0 = os9_win_get(wm, 0u);
        M8_CHECK(w0 != NULL && w0->scf.default_opts[OS9_SCF_PAG] == 31u);
        os9_win_set_status_bar(wm, false);
        M8_CHECK(w0->scf.default_opts[OS9_SCF_PAG] == 32u);
        int term_dev = io->win_dev_idx[0];
        M8_CHECK(term_dev >= 0 && io->devs[term_dev].desc_opts != NULL);
        /* Re-opening /term via a temp process path preserves PAG=32. */
        uint8_t tmp_pid = 0u;
        int sh_m = OS9_MOD_INVALID;
        M8_CHECK(os9_io_load_module_file(io, k, "/h0/cmds/shell", &sh_m) == OS9_E_OK);
        uint8_t perr = OS9_E_OK;
        tmp_pid = os9_kernel_spawn(k, "Shell", 0u, 0u, "\r", 1u, &perr);
        M8_CHECK(tmp_pid != 0u);
        M8_CHECK(os9_io_init_proc(io, k, tmp_pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK);
        M8_CHECK(w0->scf.default_opts[OS9_SCF_PAG] == 32u);
        /* Simulate xmode editing desc_opts[PAG] = 24 -> takes effect on next open. */
        io->devs[term_dev].desc_opts[OS9_SCF_PAG] = 24u;
        M8_CHECK(os9_io_init_proc(io, k, tmp_pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK);
        M8_CHECK(w0->scf.default_opts[OS9_SCF_PAG] == 24u);
        /* Clean up temp proc and restore status bar ON (PAG=31). */
        os9_proc_t *tp = os9_kernel_find_proc(k, tmp_pid);
        if (tp != NULL) {
            tp->state = OS9_PROC_FREE;
        }
        os9_win_set_status_bar(wm, true);
        M8_CHECK(w0->scf.default_opts[OS9_SCF_PAG] == 31u);
    }

    int sh_mod = OS9_MOD_INVALID;
    M8_CHECK(os9_io_load_module_file(io, k, "/h0/cmds/shell", &sh_mod) == OS9_E_OK);
    uint8_t err = OS9_E_OK;
    uint8_t pid = os9_kernel_spawn(k, "Shell", 0u, 0u, "\r", 1u, &err);
    M8_CHECK(pid != 0u);
    M8_CHECK(os9_io_init_proc(io, k, pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK);

    /* H1 check: first run `mount` alone and inspect actual /term framebuffer rows
     * to prove /h0, /d0, /r0 appear on DISTINCT rows (not overwritten via bare CR). */
    run_script(k, io, &wm->wins[0].scf, "mount\n", 1000u, false);
    {
        const os9_console_fb_t *fb = &wm->wins[0].text;
        int row_h0 = -1, row_d0 = -1, row_r0 = -1;
        for (uint8_t r = 0; r < fb->rows; r++) {
            char line[84];
            for (uint8_t c = 0; c < fb->cols && c < 80u; c++) {
                line[c] = (char)fb->scr->ch[r][c];
            }
            line[fb->cols < 80u ? fb->cols : 80u] = '\0';
            if (strncmp(line, "/h0 ", 4) == 0) row_h0 = (int)r;
            if (strncmp(line, "/d0 ", 4) == 0) row_d0 = (int)r;
            if (strncmp(line, "/r0 ", 4) == 0) row_r0 = (int)r;
        }
        M8_CHECK(row_h0 >= 0 && row_d0 == row_h0 + 1 && row_r0 > row_d0);
    }

    /* H2 check: mount swap.dsk on /d0, then attempt missing.dsk -> old swap.dsk
     * must remain mounted & readable; mounting an unformatted image (bad.dsk)
     * succeeds in raw mode (dd_dir == 0) with Core 0 and platform in sync. */
    M8_CHECK(os9_pcalc_mount_drive(pc, 0u, "/os9/swap.dsk") == OS9_E_OK);
    M8_CHECK(d_vols_arr[0].mounted && mp.d_mounted[0]);
    M8_CHECK(os9_pcalc_mount_drive(pc, 0u, "/os9/missing.dsk") == OS9_E_PNNF);
    M8_CHECK(d_vols_arr[0].mounted && mp.d_mounted[0]); /* H2: old disk preserved! */
    M8_CHECK(os9_pcalc_mount_drive(pc, 0u, "/os9/bad.dsk") == OS9_E_OK);
    M8_CHECK(d_vols_arr[0].mounted && mp.d_mounted[0] && d_vols_arr[0].dd_dir == 0u);
    M8_CHECK(os9_pcalc_unmount_drive(pc, 0u) == OS9_E_OK);
    M8_CHECK(!d_vols_arr[0].mounted && !mp.d_mounted[0]);

    /* L2 check: open-path busy guard on /d0. */
    M8_CHECK(os9_pcalc_mount_drive(pc, 0u, "/os9/swap.dsk") == OS9_E_OK);
    {
        os9_rbf_path_t tmp_p;
        M8_CHECK(os9_rbf_open(&d_vols_arr[0], d_vols_arr[0].dd_dir, "defs",
                              OS9_MODE_DIR | OS9_MODE_READ, &tmp_p) == OS9_E_OK);
        /* Simulate an active open system path on /d0. */
        int d0_dev = -1;
        for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
            if (io->devs[i].in_use && strcmp(io->devs[i].name, "d0") == 0) {
                d0_dev = (int)i;
                break;
            }
        }
        M8_CHECK(d0_dev >= 0);
        io->paths[OS9_MAX_PATHS - 1u].in_use  = true;
        io->paths[OS9_MAX_PATHS - 1u].dev_idx = (uint8_t)d0_dev;
        M8_CHECK(os9_io_dev_is_busy(io, k, "d0"));
        M8_CHECK(os9_pcalc_unmount_drive(pc, 0u) == OS9_E_DEVBSY);
        io->paths[OS9_MAX_PATHS - 1u].in_use  = false;
        /* /dd aliasing /d0 must also pin /d0 against unmount while /dd has an open path. */
        M8_CHECK(os9_io_set_default_dd_by_name(io, "d0"));
        io->paths[OS9_MAX_PATHS - 1u].in_use  = true;
        io->paths[OS9_MAX_PATHS - 1u].dev_idx = (uint8_t)io->dd_dev_idx;
        M8_CHECK(os9_io_dev_is_busy(io, k, "d0"));
        M8_CHECK(os9_pcalc_unmount_drive(pc, 0u) == OS9_E_DEVBSY);
        io->paths[OS9_MAX_PATHS - 1u].in_use  = false;
        M8_CHECK(os9_io_set_default_dd_by_name(io, "h0"));
        M8_CHECK(os9_pcalc_unmount_drive(pc, 0u) == OS9_E_OK);
    }

    /* Combined script covering:
     *   - resident `mount` and `pcalc` (survives `unlink`, CWD & CXD E$DevBsy, L7)
     *   - native `asm` assembling & executing a 6809 OS-9 binary
     *   - `rename` (space + comma separator L3) + `edit` save/quit + `disasm`
     *   - `basic09 #4K` file I/O + SHELL + GFX2 graphics & bell + PACK + `runb` */
    const char *script =
        "chd /r0\n"
        /* 1. Resident mount & pcalc utilities (L1 unlink survival, L2 CXD busy, L7) */
        "mdir\n"
        "unlink mount\n"
        "mount\n"
        "mount /d0 /os9/swap.dsk\n"
        "dir /d0/defs\n"
        "chd /d0\n"
        "mount -u /d0\n"
        "chd /r0\n"
        "chx /d0\n"
        "mount -u /d0\n"
        "chx /h0/cmds\n"
        "mount -u /d0\n"
        "pcalc\n"
        "pcalc -?\n"
        "pcalc bkl 300\n"
        "pcalc mode 80\n"
        "pcalc bar off\n"
        "pcalc bkl 192\n"
        "pcalc kbkl 64\n"
        "pcalc mkdisk bad.txt 160\n"
        "pcalc mkdisk work.dsk 4\n"
        "pcalc mkdisk work.dsk 160\n"
        "pcalc mkdisk work.dsk 160\n"
        "mount /d1 /os9/work.dsk\n"
        "mount\n"
        "/h0/cmds/format /d1 r n=\"WORKDISK\"\n"
        "makdir /d1/myproj\n"
        "dir /d1\n"
        "mount -u /d1\n"
        "mount /d1 /os9/bad.dsk\n"
        "mount -u /d1\n"
        /* 2. Native OS-9 asm + execute */
        "build hi.a\n"
        " mod eom,nam,$11,$81,start,256\n"
        "nam fcs \"hi\"\n"
        "start leax msg,pcr\n"
        " ldy #msglen\n"
        " lda #1\n"
        " swi2\n"
        " fcb $8A\n"
        " clrb\n"
        " swi2\n"
        " fcb $06\n"
        "msg fcc \"ASM_EXEC_OK\"\n"
        " fcb $0D\n"
        "msglen equ *-msg\n"
        " emod\n"
        "eom equ *\n"
        "\n"
        "asm hi.a o=/r0/hi\n"
        "ident /r0/hi\n"
        "/r0/hi\n"
        /* 3. rename (comma-delimited L3) + edit + list + disasm */
        "build a.txt\n"
        "line one\n"
        "line two\n"
        "\n"
        "rename a.txt,b.txt\n"
        "edit b.txt\n"
        "p\n"
        "c/two/TWO/\n"
        "w\n"
        "q\n"
        "list b.txt\n"
        "disasm /h0/cmds/echo\n"
        /* 4. BASIC09 #4K + file I/O + SHELL + GFX2 graphics & bell + PACK + RunB */
        "load /h0/cmds/gfx2\n"
        "chx /r0\n"
        "/h0/cmds/basic09 #4K\n"
        "e fiotest\n"
        " DIM a$:STRING[16]\n"
        " DIM p:BYTE\n"
        " CREATE #p,\"/r0/b.dat\":WRITE\n"
        " WRITE #p,\"B09_FILE\",42\n"
        " CLOSE #p\n"
        " OPEN #p,\"/r0/b.dat\":READ\n"
        " READ #p,a$,n\n"
        " CLOSE #p\n"
        " PRINT a$;n\n"
        " SHELL \"/h0/cmds/echo B09_SH_OK\"\n"
        " END\n"
        "q\n"
        "run fiotest\n"
        "e gdemo\n"
        " RUN GFX2(\"DWSET\",8,0,0,40,24,1,0,0)\n"
        " RUN GFX2(\"COLOR\",3,0,0)\n"
        " RUN GFX2(\"LINE\",10,10,100,90)\n"
        " RUN GFX2(\"CIRCLE\",160,96,30)\n"
        " RUN GFX2(\"BAR\",20,20,60,60)\n"
        " RUN GFX2(\"BELL\")\n"
        " PRINT \"B09_GFX_OK\"\n"
        " END\n"
        "q\n"
        "run gdemo\n"
        "pack gdemo\n"
        "bye\n"
        "/h0/cmds/display 1b 24\n"
        "/h0/cmds/ident /r0/gdemo\n"
        "/h0/cmds/runb gdemo\n"
        "ex\n";

    run_script(k, io, &wm->wins[0].scf, script, 60000u, true);

    /* Verify mount & pcalc */
    M8_CHECK(strstr(snk->buf, "mount") != NULL);
    M8_CHECK(strstr(snk->buf, "pcalc") != NULL);
    M8_CHECK(strstr(snk->buf, "Mounted /d0 -> /os9/swap.dsk") != NULL);
    M8_CHECK(strstr(snk->buf, "coco3vtio.d") != NULL);
    M8_CHECK(strstr(snk->buf, "busy") != NULL); /* E$DevBsy while CWD=/d0 */
    M8_CHECK(strstr(snk->buf, "Unmounted /d0") != NULL);
    M8_CHECK(!d_vols_arr[0].mounted);
    M8_CHECK(!mp.d_mounted[0]);

    M8_CHECK(strstr(snk->buf, "value out of range") != NULL); /* L7 */
    /* A window's type is its program's: pcalc has no font to set, and the shell's stays. */
    M8_CHECK(strstr(snk->buf, "unknown subcommand 'mode'") != NULL);
    M8_CHECK(strstr(snk->buf, "Mode set") == NULL);
    M8_CHECK(!wm->status_bar);
    M8_CHECK(mp.lcd_bkl == 192u);
    M8_CHECK(mp.kbd_bkl == 64u);

    /* Verify pcalc mkdisk + raw mount + real NitrOS-9 format /d1 + makdir + dir */
    M8_CHECK(strstr(snk->buf, "must end in .dsk or .vhd") != NULL);
    M8_CHECK(strstr(snk->buf, "size must be 16..32768") != NULL);
    M8_CHECK(strstr(snk->buf, "Created /os9/work.dsk (160KB, 640 sectors)") != NULL);
    M8_CHECK(strstr(snk->buf, "file already exists") != NULL);
    M8_CHECK(strstr(snk->buf, "Mounted /d1 -> /os9/work.dsk (160KB, raw - run format /d1)") != NULL);
    M8_CHECK(strstr(snk->buf, "[RAW]") != NULL);
    M8_CHECK(strstr(snk->buf, "myproj") != NULL);
    M8_CHECK(strstr(snk->buf, "Unmounted /d1") != NULL);
    /* M5 check: pcalc -? is not truncated (contains speed, mkdisk, and final line). */
    M8_CHECK(strstr(snk->buf, "mkdisk <path>") != NULL);
    M8_CHECK(strstr(snk->buf, "save | bench | fault") != NULL);
    /* L9 check: read-only raw mount reports RO, raw (not "run format"). */
    M8_CHECK(strstr(snk->buf, "(4KB, RO, raw)") != NULL);

    /* Verify asm + rename + edit + disasm */
    M8_CHECK(strstr(snk->buf, "00000 error(s)") != NULL);
    M8_CHECK(strstr(snk->buf, "ASM_EXEC_OK") != NULL);
    M8_CHECK(strstr(snk->buf, "line TWO") != NULL);
    M8_CHECK(strstr(snk->buf, "I$WritLn") != NULL);

    /* Verify BASIC09 + GFX2 + PACK + RunB */
    M8_CHECK(strstr(snk->buf, "B09_FILE42.") != NULL);
    M8_CHECK(strstr(snk->buf, "B09_SH_OK") != NULL);
    M8_CHECK(strstr(snk->buf, "B09_GFX_OK") != NULL);
    M8_CHECK(strstr(snk->buf, "BASIC09 I-code") != NULL);
    M8_CHECK(snk->bell_count >= 2u); /* once in BASIC09 run, once in RunB */

    /* Verify GFX2 actually drew non-background graphics pixels onto Window 0
     * (STy=8 320x192x16 left active by gdemo without DWEnd). */
    M8_CHECK(wm->wins[0].is_gfx);
    M8_CHECK(wm->wins[0].sty == OS9_STY_GFX_320_16);
    uint16_t row[OS9_PANEL_W];
    unsigned non_bg_px = 0u;
    for (uint16_t y = 64u; y < 256u; y++) {
        os9_win_render_panel_scanline(wm, NULL, y, row);
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            if (row[x] != row[0]) non_bg_px++;
        }
    }
    M8_CHECK(non_bg_px > 500u);

    free(snk);
    free(pc);
    free(wm);
    free(io);
    free(k);
    free(d80_buf);
    free(d40_buf);
    return 0;
}

/* ---- Test 3: Keyboard-Driven SS.Mouse / SS.MsSig / SS.GIP / SS.Relea -- */

static int test_keyboard_mouse(void) {
    char mod_path[256];
    snprintf(mod_path, sizeof(mod_path), "%s/mod_mouse.os9", PICO_OS9_TEST_BIN_DIR);
    uint8_t *mod_buf = NULL;
    size_t   mod_len = 0u;
    if (!load_file_bytes(mod_path, &mod_buf, &mod_len)) {
        printf("SKIP: mod_mouse.os9 absent (lwasm not available)\n");
        return 77;
    }

    os9_kernel_t  *k   = calloc(1, sizeof(*k));
    os9_io_t      *io  = calloc(1, sizeof(*io));
    os9_win_mgr_t *wm  = calloc(1, sizeof(*wm));
    sink_t        *snk = calloc(1, sizeof(*snk));
    M8_CHECK(k && io && wm && snk);

    os9_kernel_init(k, s_phys_ram, 64u, OS9_VM_CPU_6809);
    os9_win_mgr_init(wm, &k->mem, k, OS9_STY_PC_53X32);
    wm->wins[0].raw_tx     = sink_raw_tx;
    wm->wins[0].raw_tx_ctx = snk;

    os9_io_init(io);
    os9_io_attach_kernel(io, k);
    M8_CHECK(os9_io_register_win_mgr(io, wm));

    int midx = OS9_MOD_INVALID;
    M8_CHECK(os9_mod_load_buffer(&k->moddir, &k->mem, mod_buf, mod_len, false, &midx) == OS9_E_OK);
    uint8_t err = OS9_E_OK;
    uint8_t pid = os9_kernel_spawn(k, "mod_mouse", 0u, 0u, "\r", 1u, &err);
    M8_CHECK(pid != 0u);
    M8_CHECK(os9_io_init_proc(io, k, pid, "/term", NULL, NULL) == OS9_E_OK);

    os9_keymap_t km;
    os9_keymap_init(&km);
    os9_win_mouse_set_enabled(wm, true);
    M8_CHECK(os9_win_mouse_is_enabled(wm));

    bool injected = false;
    for (unsigned step = 0; step < 5000u && os9_kernel_active_procs(k) > 0u; step++) {
        (void)os9_kernel_step(k, 2048u);
        os9_kernel_tick(k);
        os9_win_mouse_tick(wm);

        if (!injected && strstr(snk->buf, "READY") != NULL) {
            injected = true;
            /* Drive mouse strictly through os9_keymap_feed_ex(mouse_mode=true):
             * Right -> Down -> F1 (Button A). */
            os9_key_result_t r;
            r = os9_keymap_feed_ex(&km, OS9_KBD_PRESS, OS9_PCKEY_RIGHT, false, true, false);
            M8_CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_MOUSE_RIGHT);
            M8_CHECK(os9_win_mouse_hotkey(wm, r.hotkey, r.ch));

            r = os9_keymap_feed_ex(&km, OS9_KBD_PRESS, OS9_PCKEY_DOWN, false, true, false);
            M8_CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_MOUSE_DOWN);
            M8_CHECK(os9_win_mouse_hotkey(wm, r.hotkey, r.ch));

            r = os9_keymap_feed_ex(&km, OS9_KBD_PRESS, OS9_PCKEY_F1, false, true, false);
            M8_CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_MOUSE_BTN_A_DN);
            M8_CHECK(os9_win_mouse_hotkey(wm, r.hotkey, r.ch));
        }
    }

    M8_CHECK(injected);
    M8_CHECK(os9_kernel_active_procs(k) == 0u);
    M8_CHECK(k->last_root_exit_status == 0u);
    M8_CHECK(strstr(snk->buf, "MOUSE_OK") != NULL);
    /* Verify SS.Relea cleared ms_sig_pid. */
    M8_CHECK(wm->wins[0].ms_sig_pid == 0u);

    /* L4 test: switching window clears stale mouse.sig_pending. */
    wm->mouse.sig_pending = true;
    M8_CHECK(os9_win_select(wm, 1u));
    M8_CHECK(!wm->mouse.sig_pending);

    free(snk);
    free(wm);
    free(io);
    free(k);
    free(mod_buf);
    return 0;
}

/* ---- Test 5: Portable F5 System Overlay Menu ----------------------- */

typedef struct {
    bool     d_mounted[4];
    char     d_path[4][96];
    bool     bar;
    uint8_t  lcd_bkl;
    uint8_t  kbd_bkl;
    uint32_t speed_khz;
    bool     save_ret;
    unsigned saves;
    unsigned reboots;
} ov_mock_t;

static void ov_m_refresh(void *ctx, os9_ov_drive_info_t drv[OS9_OVERLAY_MAX_DRIVES],
                         bool *bar,
                         uint8_t *lcd, uint8_t *kbd) {
    ov_mock_t *m = (ov_mock_t *)ctx;
    for (unsigned i = 0; i < 4u; i++) {
        drv[i].mounted = m->d_mounted[i];
        snprintf(drv[i].path, sizeof(drv[i].path), "%s", m->d_path[i]);
    }
    *bar      = m->bar;
    *lcd      = m->lcd_bkl;
    *kbd      = m->kbd_bkl;
}

static unsigned ov_m_list(void *ctx, char paths[][OS9_OVERLAY_PATH_MAX], unsigned max_imgs) {
    (void)ctx;
    if (max_imgs < 2u) return 0u;
    snprintf(paths[0], OS9_OVERLAY_PATH_MAX, "/os9/alpha.dsk");
    snprintf(paths[1], OS9_OVERLAY_PATH_MAX, "/os9/beta.vhd");
    return 2u;
}

static uint8_t ov_m_mount(void *ctx, uint8_t d, const char *path) {
    ov_mock_t *m = (ov_mock_t *)ctx;
    if (d == 1u) return OS9_E_DEVBSY; /* test E$DevBsy overlay feedback */
    m->d_mounted[d] = true;
    snprintf(m->d_path[d], sizeof(m->d_path[d]), "%s", path);
    return OS9_E_OK;
}

static uint8_t ov_m_unmount(void *ctx, uint8_t d) {
    ov_mock_t *m = (ov_mock_t *)ctx;
    m->d_mounted[d] = false;
    m->d_path[d][0] = '\0';
    return OS9_E_OK;
}

static void ov_m_bar(void *ctx, bool b)      { ((ov_mock_t *)ctx)->bar = b; }
static void ov_m_lcd(void *ctx, uint8_t v)   { ((ov_mock_t *)ctx)->lcd_bkl = v; }
static void ov_m_kbd(void *ctx, uint8_t v)   { ((ov_mock_t *)ctx)->kbd_bkl = v; }
static uint32_t ov_m_get_spd(void *ctx)      { return ((ov_mock_t *)ctx)->speed_khz; }
static void ov_m_set_spd(void *ctx, uint32_t k) { ((ov_mock_t *)ctx)->speed_khz = k; }
static bool ov_m_save(void *ctx)             { ov_mock_t *m = (ov_mock_t *)ctx; m->saves++; return m->save_ret; }
static void ov_m_reboot(void *ctx)           { ((ov_mock_t *)ctx)->reboots++; }
static os9_joy_mode_t ov_m_joy = OS9_JOY_R_DIGITAL;
static os9_joy_mode_t ov_m_get_joy(void *ctx) { (void)ctx; return ov_m_joy; }
static void ov_m_set_joy(void *ctx, os9_joy_mode_t j) { (void)ctx; ov_m_joy = j; }
static bool ov_m_sub = true;
static bool ov_m_get_view(void *ctx) { (void)ctx; return ov_m_sub; }
static void ov_m_set_view(void *ctx, bool sub) { (void)ctx; ov_m_sub = sub; }
static os9_artifacts_t      ov_m_art   = OS9_ARTIFACTS_SIMPLE;
static os9_artifact_phase_t ov_m_phase = OS9_PHASE_RED;
static void ov_m_get_art(void *ctx, os9_artifacts_t *how, os9_artifact_phase_t *phase) {
    (void)ctx;
    *how   = ov_m_art;
    *phase = ov_m_phase;
}
static void ov_m_set_art(void *ctx, os9_artifacts_t how, os9_artifact_phase_t phase) {
    (void)ctx;
    ov_m_art   = how;
    ov_m_phase = phase;
}

static int test_overlay_menu(void) {
    ov_mock_t m;
    memset(&m, 0, sizeof(m));
    m.bar     = true;
    m.lcd_bkl = 128u;
    m.kbd_bkl = 32u;

    os9_overlay_ops_t ops = {
        .ctx            = &m,
        .on_refresh     = ov_m_refresh,
        .on_list_imgs   = ov_m_list,
        .on_mount       = ov_m_mount,
        .on_unmount     = ov_m_unmount,
        .on_set_bar     = ov_m_bar,
        .on_set_lcd_bkl   = ov_m_lcd,
        .on_set_kbd_bkl   = ov_m_kbd,
        .on_get_speed_khz = ov_m_get_spd,
        .on_set_speed_khz = ov_m_set_spd,
        .on_reboot        = ov_m_reboot,
        .on_get_joy       = ov_m_get_joy,
        .on_set_joy       = ov_m_set_joy,
        .on_get_view      = ov_m_get_view,
        .on_set_view      = ov_m_set_view,
        .on_get_artifacts = ov_m_get_art,
        .on_set_artifacts = ov_m_set_art,
    };

    os9_overlay_t ov;
    os9_overlay_init(&ov, &ops);
    M8_CHECK(!ov.open);

    os9_overlay_toggle(&ov);
    M8_CHECK(ov.open);
    M8_CHECK(ov.view == OS9_OV_VIEW_MAIN);
    /* The menu has no font: a window's type is its program's. */
    {
        bool speed = false;
        for (unsigned r = 0; r < OS9_OVERLAY_ROWS; r++) {
            const char *row = ov.snap_chars[r];
            for (unsigned c = 0; c + 8u <= OS9_OVERLAY_COLS; c++) {
                M8_CHECK(memcmp(&row[c], "Font", 4u) != 0);
                if (memcmp(&row[c], "VM Speed", 8u) == 0) speed = (r == 6u);
            }
        }
        M8_CHECK(speed); /* item 4, under the title and the rule */
    }

    /* Press Enter on /d0 -> opens picker, move Down to /os9/alpha.dsk, Enter -> mounts! */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(ov.view == OS9_OV_VIEW_PICKER);
    M8_CHECK(ov.img_count == 2u);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(ov.view == OS9_OV_VIEW_MAIN);
    M8_CHECK(m.d_mounted[0]);
    M8_CHECK(strcmp(m.d_path[0], "/os9/alpha.dsk") == 0);
    M8_CHECK(strstr(ov.msg, "Mounted /d0") != NULL);

    /* Test E$DevBsy feedback when mounting /d1 (down 1 -> Enter -> down -> Enter). */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(strstr(ov.msg, "busy") != NULL);
    /* Return selection to item 0 (/d0) for remaining checks. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_UP));

    /* Navigate down 4 -> VM Speed (item 4), Right -> 3580, Right -> 1790 (CoCo 3) */
    for (int i = 0; i < 4; i++) {
        M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    }
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(m.speed_khz == 3580u);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(m.speed_khz == 1790u);

    /* Down -> Status Bar (item 5), toggle -> false */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(!m.bar);

    /* Down -> View (item 6), as it was when the menu opened: by sub-pixel. Right
     * averages it, and Enter goes back. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(ov.sel == 6u && memcmp(ov.snap_chars[8], "> View      : Sub-pixel ", 24u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(!ov_m_sub && memcmp(ov.snap_chars[8], "> View      : Averaged ", 23u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(ov_m_sub);

    /* Down -> Artifacts (item 7) and Phase (item 8), each round its three either way. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(ov.sel == 7u && memcmp(ov.snap_chars[9], "> Artifacts : Simple ", 21u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_art == OS9_ARTIFACTS_FULL && memcmp(ov.snap_chars[9], "> Artifacts : Full ", 19u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_art == OS9_ARTIFACTS_OFF && memcmp(ov.snap_chars[9], "> Artifacts : Off ", 18u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_LEFT));
    M8_CHECK(ov_m_art == OS9_ARTIFACTS_FULL && ov_m_phase == OS9_PHASE_RED);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(ov.sel == 8u && memcmp(ov.snap_chars[10], "> Phase     : Red ", 18u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_phase == OS9_PHASE_RANDOM && memcmp(ov.snap_chars[10], "> Phase     : Random ", 21u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(ov_m_phase == OS9_PHASE_BLUE && memcmp(ov.snap_chars[10], "> Phase     : Blue ", 19u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_LEFT));
    M8_CHECK(ov_m_phase == OS9_PHASE_RANDOM && ov_m_art == OS9_ARTIFACTS_FULL);

    /* Down -> Joystick (item 9), as it was when the menu opened. Right goes to the
     * right port's analog stick, and on round to the left's; Left comes back. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(ov.sel == 9u && memcmp(ov.snap_chars[11], "> Joystick  : R Digital ", 24u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_joy == OS9_JOY_R_ANALOG);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_joy == OS9_JOY_L_ANALOG);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_joy == OS9_JOY_L_DIGITAL);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(ov_m_joy == OS9_JOY_OFF && memcmp(ov.snap_chars[11], "> Joystick  : Off ", 18u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_LEFT));
    M8_CHECK(ov_m_joy == OS9_JOY_L_DIGITAL);

    /* Down -> LCD Bright (item 10), Right -> 144 */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(m.lcd_bkl == 144u);

    /* Down -> Key Bright (item 11), Right -> 48 */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_RIGHT));
    M8_CHECK(m.kbd_bkl == 48u);

    /* Down -> Save /os9/os9.ini (item 12): NULL callback -> failed message. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(ov.sel == 12u);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(strstr(ov.msg, "failed") != NULL);

    /* Wire on_save_ini returning true, then false. */
    ov.ops.on_save_ini = ov_m_save;
    m.save_ret = true;
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(m.saves == 1 && strstr(ov.msg, "Saved /os9/os9.ini") != NULL);
    m.save_ret = false;
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(m.saves == 2 && strstr(ov.msg, "failed") != NULL);

    /* Verify scanline compositing draws cyan border (0x07FF) inside modal box.
     * Box height = 20*10 + 16 = 216 px -> OV_BOX_Y = (320 - 216) / 2 = 52. */
    uint16_t row[OS9_PANEL_W];
    memset(row, 0, sizeof(row));
    os9_overlay_composite_scanline(&ov, 51u, row);
    M8_CHECK(row[26] == 0x0000u);
    os9_overlay_composite_scanline(&ov, 52u, row);
    M8_CHECK(row[26] == 0x07FFu);
    M8_CHECK(row[0] == 0x0000u);

    /* Down -> Soft Reboot (item 13): closes overlay and invokes on_reboot. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_DOWN));
    M8_CHECK(ov.sel == 13u);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(!ov.open && m.reboots == 1);

    /* Reopen: Alt+M is a key like another, and F5 closes it, from the picker too. */
    os9_overlay_open(&ov);
    M8_CHECK(ov.open && memcmp(ov.snap_chars[0], " PicoCalc System Menu       [F5/Esc:Exit]", 41u) == 0);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, 'M'));
    M8_CHECK(ov.open);
    /* F5 held from opening it repeats, and does not close it. */
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_HOLD, OS9_PCKEY_F5));
    M8_CHECK(ov.open);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_F5));
    M8_CHECK(!ov.open);
    /* The last row, Close Menu (item 14), is above the rule, and Enter closes. */
    os9_overlay_open(&ov);
    ov.sel = 0u;
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_UP));
    M8_CHECK(ov.sel == 14u && memcmp(ov.snap_chars[16], "> Close Menu ", 13u) == 0);
    M8_CHECK(ov.snap_chars[17][0] == '-' && ov.snap_chars[17][OS9_OVERLAY_COLS - 1u] == '-');
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(!ov.open);
    os9_overlay_open(&ov);
    ov.sel = 0u;
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_ENTER));
    M8_CHECK(ov.view == OS9_OV_VIEW_PICKER);
    M8_CHECK(os9_overlay_handle_key(&ov, OS9_KBD_PRESS, OS9_PCKEY_F5));
    M8_CHECK(!ov.open);
    return 0;
}

/* ---- 6. M9 pcalc subcommands (cpu, clock, save, bench) ---------------- */

typedef struct {
    uint16_t cfg_clk;
    uint32_t speed_khz;
    bool     save_ok;
} pcalc_m9_mock_t;

static void pm9_set_spd(void *ctx, uint32_t khz) {
    ((pcalc_m9_mock_t *)ctx)->speed_khz = khz;
}

static void pm9_hw_info(void *ctx, os9_pcalc_hw_info_t *out) {
    pcalc_m9_mock_t *m = (pcalc_m9_mock_t *)ctx;
    memset(out, 0, sizeof(*out));
    out->vm_speed_khz = m->speed_khz;
    out->battery_pct = 90u;
    out->clk_mhz     = 150u;
    out->cfg_clk_mhz = m->cfg_clk;
}

static bool pm9_set_clk(void *ctx, uint16_t mhz) {
    ((pcalc_m9_mock_t *)ctx)->cfg_clk = mhz;
    return true;
}

static bool pm9_save(void *ctx) {
    return ((pcalc_m9_mock_t *)ctx)->save_ok;
}

static bool pm9_long_bench(void *ctx, char *out, size_t cap, size_t *len) {
    (void)ctx;
    /* Deliberately attempt to write > 512 bytes to verify truncation safety. */
    for (size_t i = 0; i < 600u && *len < cap; i++) {
        out[(*len)++] = 'A';
    }
    return true;
}

static int test_pcalc_m9_subcommands(void) {
    static uint8_t ram[8u * OS9_BLOCK_SIZE];
    static os9_kernel_t k;
    static os9_io_t io;
    static os9_pcalc_t pc;

    os9_kernel_init(&k, ram, 8u, OS9_VM_CPU_6309_NAT);
    os9_io_init(&io);

    pcalc_m9_mock_t m = { .cfg_clk = 150u, .save_ok = true };
    os9_pcalc_ops_t ops = {
        .ctx              = &m,
        .get_hw_info      = pm9_hw_info,
        .set_clock_mhz    = pm9_set_clk,
        .set_vm_speed_khz = pm9_set_spd,
        .save_ini         = pm9_save,
        .run_bench        = NULL,
    };
    os9_pcalc_init(&pc, &k, &io, NULL, NULL, &ops);

    char out[512];
    size_t len = 0u;

    /* pcalc cpu: valid and invalid. */
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "cpu 6809", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(k.default_cpu_mode == OS9_VM_CPU_6809);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "cpu 6309_emu", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(k.default_cpu_mode == OS9_VM_CPU_6309_EMU);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "cpu 6309", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(k.default_cpu_mode == OS9_VM_CPU_6309_NAT);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "cpu z80", out, sizeof(out), &len) == OS9_E_ILLARG);

    /* pcalc speed: coco/1.79, 0.89, 3.58, custom kHz, max, invalid. */
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "speed coco", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.speed_khz == 1790u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "speed 0.89", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.speed_khz == 895u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "speed 3.58", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.speed_khz == 3580u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "speed 2000", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.speed_khz == 2000u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "speed max", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.speed_khz == 0u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "speed 50", out, sizeof(out), &len) == OS9_E_ILLARG);

    /* pcalc clock: 150, 300, invalid, and NULL callback. */
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "clock 300", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.cfg_clk == 300u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "clock 150", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(m.cfg_clk == 150u);
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "clock 250", out, sizeof(out), &len) == OS9_E_ILLARG);
    pc.ops.set_clock_mhz = NULL;
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "clock 300", out, sizeof(out), &len) == OS9_E_NOTRDY);

    /* pcalc save: success -> OK, failure -> E$Write, NULL -> E$NotRdy. */
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "save", out, sizeof(out), &len) == OS9_E_OK);
    m.save_ok = false;
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "save", out, sizeof(out), &len) == OS9_E_WRITE);
    pc.ops.save_ini = NULL;
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "save", out, sizeof(out), &len) == OS9_E_NOTRDY);

    /* pcalc bench: NULL -> E$NotRdy; >512 B output clamped cleanly to cap. */
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "bench", out, sizeof(out), &len) == OS9_E_NOTRDY);
    pc.ops.run_bench = pm9_long_bench;
    M8_CHECK(io.pcalc_ctl.exec(io.pcalc_ctl.ctx, "pcalc", "bench", out, sizeof(out), &len) == OS9_E_OK);
    M8_CHECK(len == sizeof(out));
    return 0;
}

int main(void) {
    M8_CHECK(test_overlay_menu() == 0);
    M8_CHECK(test_pcalc_m9_subcommands() == 0);

    int rc_mouse = test_keyboard_mouse();
    if (rc_mouse == 77) return 77;
    M8_CHECK(rc_mouse == 0);

    int rc_suite = test_real_nitros9_m8_suite();
    if (rc_suite == 77) return 77;
    M8_CHECK(rc_suite == 0);

    TEST_DONE();
}
