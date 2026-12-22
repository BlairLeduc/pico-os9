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
#include "os9_ini.h"

#define SD_BLK_MAX_SLOTS      5u  /* 0 = /h0, 1..4 = /d0../d3 */
#define SD_BLK_MAX_PIECES   255u  /* of a disk image on the card, to read it fast */
#define SD_BLK_PRELOAD_CHUNK  16u /* 16 x 256 B = 4 KB per preload RPC (L7) */

typedef struct {
    bool     mounted;
    bool     read_only;
    uint32_t total_sectors;
    uint32_t pieces;        /* the image is in on the card (SD_BLK_MAX_PIECES) */
    char     path[OS9_INI_PATH_MAX];
} sd_blk_slot_info_t;

typedef struct {
    bool               card_present;
    int                sd_status;
    int                fat_rc;
    bool               sd_hc;
    uint32_t           sd_hz;
    bool               ini_loaded;
    bool               ini_truncated;
    unsigned           ini_keys;
    sd_blk_slot_info_t slots[SD_BLK_MAX_SLOTS];
} sd_blk_boot_t;

/* Core 0 (single-core pre-Core-1 boot only): initialize SD card, mount FatFs,
 * and parse /os9/os9.ini (with /os9/os9.ini.new recovery) before clock switch
 * and peripheral initialization. Populates `cfg` and initial SD fields of `out`. */
void sd_blk_early_boot_ini(os9_ini_t *cfg, sd_blk_boot_t *out);

/* Core 1: open /h0 and /d0../d3 disk images (honoring `cfg` if non-NULL).
 * Reuses FatFs mount from sd_blk_early_boot_ini() if already mounted. */
void sd_blk_core1_init(const os9_ini_t *cfg, sd_blk_boot_t *out);

/* Core 1, before Core 0 runs: read a file of exactly `len` bytes. */
bool sd_blk_core1_read_file(const char *path, void *buf, uint32_t len);

/* Core 1: a file of up to `cap` bytes into `buf`. 1, or 0 if it is not there, or -1 if it is
 * longer or will not read. */
int sd_blk_core1_read_text(const char *path, void *buf, uint32_t cap, uint32_t *len);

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

/* Core 0: what to do while it waits for Core 1 and the card. It runs inside a
 * system call, so it must touch neither the kernel nor the card. */
void sd_blk_set_wait_work(void (*work)(void));
void sd_blk_wait_work(void);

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

/* Core 0: atomically write `/os9/os9.ini` on SD card via `.new` + rename. */
bool sd_blk_save_ini(const char *text, size_t len);

/* Core 0: create a new blank (zero-filled) `.dsk`/`.vhd` image on SD card in
 * 4 KB chunks via a `.tmp` file + rename (never overwrites existing files,
 * never leaves a partial `.dsk`/`.vhd` on power loss, and yields Core 1 between
 * chunks so LCD/keyboard/RTC stay responsive). `out_err` receives FatFs FRESULT. */
bool sd_blk_create_open(const char *path, uint32_t total_sectors,
                        char *out_norm_path, size_t out_norm_cap, int *out_err);
bool sd_blk_create_chunk(uint32_t *out_rem_sectors, int *out_err);
bool sd_blk_create_close(bool commit, int *out_err);

/* Core 0: stream sectors in 4 KB batches from an SD image for `/r0` preload.
 * `out_err` receives the FatFs FRESULT on failure (L6). */
bool sd_blk_preload_open(const char *path, uint32_t *out_sectors, int *out_err);
bool sd_blk_preload_read_chunk(uint32_t lsn, uint32_t count, uint8_t *buf);
void sd_blk_preload_close(void);

#endif /* PICO_OS9_SD_BLK_H */
