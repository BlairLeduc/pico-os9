/* os9_pcalc.h — PicoCalc-aware OS-9 utilities (`mount`, `pcalc`) & control
 * dispatcher (OS9_SS_PCALC $C0; design.md §7 M8).
 *
 * Pure C11, zero Pico SDK headers, zero malloc/free (AGENTS.md).
 * Embeds two genuine lwasm-assembled 6809 OS-9 program modules (`mount` and
 * `pcalc`) installed into the Module Directory at boot so they work out of the
 * box from Shell+ on any stock NitrOS-9 3.3.0 disk image.
 */
#ifndef PICO_OS9_PCALC_H
#define PICO_OS9_PCALC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_win.h"

#define OS9_PCALC_DRIVES 4u /* /d0 .. /d3 */

typedef struct {
    bool     mounted;
    bool     read_only;
    uint32_t total_sectors;
    char     path[96];
} os9_pcalc_drive_info_t;

typedef struct {
    uint8_t  battery_pct;   /* 0..100, or 0xFF if unknown/host */
    bool     charging;
    uint8_t  lcd_bkl;       /* 16..240                         */
    uint8_t  kbd_bkl;       /* 0..240                          */
    uint16_t clk_mhz;       /* RP2350 clk_sys in MHz (0=host)  */
    uint16_t cfg_clk_mhz;   /* configured os9.ini clock (0/150/300) */
    uint32_t vm_speed_khz;  /* VM cycle limit in kHz (0 = Max) */
    char     net[64];       /* a line about the network, or empty */
} os9_pcalc_hw_info_t;

typedef struct {
    void *ctx;
    /* Query drive info for slot `slot` (0=/h0, 1..4=/d0../d3). */
    void (*get_drive_info)(void *ctx, unsigned slot, os9_pcalc_drive_info_t *out);
    /* Hot-swap/mount SD or host image `path` into drive `drive_idx` (0=/d0..3=/d3).
     * Platform opens the image and populates `out_bdev` (returns OS9_E_OK or err). */
    uint8_t (*mount_drive)(void *ctx, uint8_t drive_idx, const char *path,
                           os9_block_dev_t *out_bdev);
    /* Close backing file for drive `drive_idx` (0=/d0..3=/d3). */
    uint8_t (*unmount_drive)(void *ctx, uint8_t drive_idx);
    /* Create a new blank (zero-filled) `.dsk`/`.vhd` image of `total_sectors`
     * 256-byte sectors without overwriting an existing file (return OS9_E_CEF). */
    uint8_t (*create_disk)(void *ctx, const char *path, uint32_t total_sectors,
                           char *out_norm_path, size_t out_norm_cap);
    /* Hardware status & backlight setters (optional on host). */
    void (*get_hw_info)(void *ctx, os9_pcalc_hw_info_t *out);
    void (*set_lcd_bkl)(void *ctx, uint8_t val);
    void (*set_kbd_bkl)(void *ctx, uint8_t val);
    /* M9 config & benchmark callbacks (optional). */
    bool (*set_clock_mhz)(void *ctx, uint16_t mhz);
    void (*set_vm_speed_khz)(void *ctx, uint32_t khz);
    bool (*save_ini)(void *ctx);
    bool (*run_bench)(void *ctx, char *out, size_t cap, size_t *len);
} os9_pcalc_ops_t;

typedef struct {
    os9_kernel_t   *kernel;
    os9_io_t       *io;
    os9_win_mgr_t  *win_mgr;
    os9_rbf_vol_t  *d_vols[OS9_PCALC_DRIVES]; /* pointers to /d0../d3 os9_rbf_vol_t */
    os9_pcalc_ops_t ops;
} os9_pcalc_t;

/* Initialize controller, attach OS9_SS_PCALC handler to `io`, and store pointers
 * to `/d0`..`/d3` RBF volumes (`d_vols[0..3]`, any entry may be NULL). */
void os9_pcalc_init(os9_pcalc_t *pc, os9_kernel_t *k, os9_io_t *io,
                    os9_win_mgr_t *wm, os9_rbf_vol_t *d_vols[OS9_PCALC_DRIVES],
                    const os9_pcalc_ops_t *ops);

/* Install resident 6809 OS-9 program modules `mount` and `pcalc` into k->moddir. */
bool os9_pcalc_install_modules(os9_kernel_t *k);

/* Shared safe hot-swap/unmount helpers (used by both `mount` cmd and F5 menu).
 * Enforces E$DevBsy when any open path or process CWD/CXD references /dN. */
uint8_t os9_pcalc_mount_drive(os9_pcalc_t *pc, uint8_t drive_idx, const char *path);
uint8_t os9_pcalc_unmount_drive(os9_pcalc_t *pc, uint8_t drive_idx);

#endif /* PICO_OS9_PCALC_H */
