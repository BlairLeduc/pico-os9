/* sd_blk.h — Core 1 FatFs SD image block service for OS-9 RBF volumes (M4).
 *
 * Core 1 owns spi0 + FatFs exclusively (design.md §3.2, HW §10).
 * Core 0 performs OS-9 256-byte logical sector read/write/flush calls through
 * an os9_block_dev_t wrapper backed by a single-slot lock-free RPC served by
 * Core 1's main loop.
 */
#ifndef PICO_OS9_SD_BLK_H
#define PICO_OS9_SD_BLK_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "fm_rbf.h"

#define SD_BLK_MAX_SLOTS 5u /* 0 = /h0, 1..4 = /d0../d3 */

typedef struct {
    bool     mounted;
    bool     read_only;
    uint32_t total_sectors;
    char     path[96];
} sd_blk_slot_info_t;

typedef struct {
    bool               card_present;
    int                sd_status;
    int                fat_rc;
    bool               sd_hc;
    uint32_t           sd_hz;
    sd_blk_slot_info_t slots[SD_BLK_MAX_SLOTS];
} sd_blk_boot_t;

/* Core 1: initialize SD card, mount FatFs, discover and open /h0 and /d0../d3
 * disk images. Populates `out` with status and discovered paths. */
void sd_blk_core1_init(sd_blk_boot_t *out);

/* Core 1: service one pending block RPC from Core 0 if present.
 * Returns true if an RPC was handled. */
bool sd_blk_core1_poll(void);

/* Core 1: sync & close all open image files (e.g. before clean reboot). */
void sd_blk_core1_shutdown(void);

/* Core 1: returns true when the SD card FatFs volume is mounted. */
bool sd_blk_is_fat_mounted(void);

/* Core 0: build an os9_block_dev_t bound to slot `slot` (0=/h0, 1..4=/d0../d3).
 * Returns false if `slot` is not mounted. */
bool sd_blk_make_bdev(unsigned slot, os9_block_dev_t *out);

/* Core 0: query current live metadata for `slot` (0=/h0, 1..4=/d0../d3). */
void sd_blk_get_slot_info(unsigned slot, sd_blk_slot_info_t *out);

/* Core 0: live mount/swap `.dsk`/`.vhd` image `path` into slot `slot` (1..4).
 * Accepts `/os9/...`, `/sd/os9/...`, or bare filename (resolved under `/os9/`).
 * Populates `out_bdev` on success. */
bool sd_blk_mount_slot(unsigned slot, const char *path, os9_block_dev_t *out_bdev);

/* Core 0: sync & close image file in slot `slot` (1..4). */
bool sd_blk_unmount_slot(unsigned slot);

/* Core 0: enumerate candidate `.dsk`/`.vhd` images from `/os9` and `/` on SD.
 * Returns count written to `paths[0..max_imgs-1]`. */
unsigned sd_blk_list_images(char paths[][96], unsigned max_imgs);

#endif /* PICO_OS9_SD_BLK_H */
