/* fm_rbf.h — Native ARM OS-9 Level 2 RBF (Random Block File Manager).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Implements full OS-9 RBF on-disk structures (LSN 0 DD.*, bitmap allocation
 * respecting DD.BIT, 48-segment FD.*, 32-byte DIR.*, raw '@' device access,
 * GetStat/SetStat) over an abstract 256-byte sector backend with a shared
 * SRAM sector cache (OS9_RBF_CACHE_SECTORS).
 */
#ifndef PICO_OS9_FM_RBF_H
#define PICO_OS9_FM_RBF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_kernel.h"

/* Abstract 256-byte logical sector backend (SD .dsk/.vhd, carrier PSRAM, host RAM/file). */
typedef struct {
    void    *ctx;
    uint32_t total_sectors;
    bool     read_only;
    bool   (*read_sector)(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]);
    bool   (*write_sector)(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]);
    void   (*flush)(void *ctx);
} os9_block_dev_t;

/* Shared SRAM sector cache (OS9_RBF_CACHE_SECTORS x 256 B = 16 KB).
 * Write-through, except that each open file may hold its one partly written
 * data sector and its file descriptor dirty until the sector fills, the path
 * moves to another sector or a path on the volume closes. */
typedef struct {
    bool     valid;
    bool     dirty;
    uint8_t  vol_id;
    uint32_t lsn;
    uint32_t stamp;
    uint8_t  data[OS9_SECTOR_SIZE];
} os9_rbf_cache_slot_t;

typedef struct {
    os9_rbf_cache_slot_t slots[OS9_RBF_CACHE_SECTORS];
    uint32_t             clock;
} os9_rbf_cache_t;

/* Mounted RBF volume state (LSN 0 metadata + backend). */
typedef struct {
    bool            mounted;
    uint8_t         vol_id;
    uint8_t         drive_num;
    os9_block_dev_t dev;
    os9_rbf_cache_t *cache;

    /* Parsed LSN 0 Identification Sector fields (defs/rbf.d). */
    uint32_t        dd_tot;     /* Total sectors on volume                   */
    uint8_t         dd_tks;     /* Track size in sectors                     */
    uint16_t        dd_map;     /* Allocation bitmap size in bytes           */
    uint16_t        dd_bit;     /* Sectors per bitmap bit (cluster size)     */
    uint32_t        dd_dir;     /* Root directory FD LSN                     */
    uint16_t        dd_own;     /* Owner ID                                  */
    uint8_t         dd_att;     /* Volume attributes                         */
    uint16_t        dd_dsk;     /* Disk ID                                   */
    uint8_t         dd_fmt;     /* Disk format byte                          */
    uint16_t        dd_spt;     /* Sectors per track                         */
    uint8_t         dd_sas;     /* Segment allocation size (sectors)         */
    uint8_t         vol_name[32];
} os9_rbf_vol_t;

/* Per-open-path RBF state (embedded in os9_path_t). */
typedef struct {
    os9_rbf_vol_t *vol;
    bool           raw_device;     /* true when opened with '@' suffix       */
    uint32_t       fd_lsn;         /* File descriptor LSN (0 for raw)        */
    uint32_t       parent_dir_lsn; /* Parent directory FD LSN                */
    uint32_t       dir_entry_off;  /* Byte offset of DIR entry in parent     */
    uint32_t       pos;            /* PD.CP: current byte position           */
    uint32_t       size;           /* PD.SIZ: current file size              */
    uint8_t        attr;           /* FD.ATT                                 */
    uint8_t        mode;           /* PD.MOD                                 */
    bool           fd_dirty;       /* larger FD.SIZ is only in the cache     */
    uint32_t       tail_lsn;       /* partly written data sector held in the
                                    * cache (0 = none)                       */
    uint8_t        opts[OS9_PD_OPT_SIZE];
} os9_rbf_path_t;

/* Cache management. */
void os9_rbf_cache_init(os9_rbf_cache_t *cache);
bool os9_rbf_cache_flush_vol(os9_rbf_vol_t *vol);
void os9_rbf_cache_invalidate_vol(os9_rbf_vol_t *vol);

/* Mount / refresh LSN 0 / unmount / format. */
uint8_t os9_rbf_mount(os9_rbf_vol_t *vol, os9_rbf_cache_t *cache,
                      uint8_t vol_id, uint8_t drive_num,
                      const os9_block_dev_t *dev);
uint8_t os9_rbf_reload_lsn0(os9_rbf_vol_t *vol);
void    os9_rbf_unmount(os9_rbf_vol_t *vol);

/* Format a blank RBF filesystem onto `vol->dev` and mount it. */
uint8_t os9_rbf_format(os9_rbf_vol_t *vol, os9_rbf_cache_t *cache,
                       uint8_t vol_id, uint8_t drive_num,
                       const os9_block_dev_t *dev,
                       uint16_t cluster_size, const char *vol_name,
                       const os9_time_t *now);

/* Path operations.
 * `rel_path` is the path after the device name (may be "", "@", "cmds/dir", etc.).
 * `start_dir_lsn` is the starting directory FD LSN (root `vol->dd_dir` for absolute
 * paths, or process CWD/CXD FD LSN for relative paths). */
uint8_t os9_rbf_open(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                     const char *rel_path, uint8_t mode,
                     os9_rbf_path_t *out);
uint8_t os9_rbf_create(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path, uint8_t mode, uint8_t attr,
                       uint16_t owner, uint32_t init_size,
                       const os9_time_t *now, os9_rbf_path_t *out);
uint8_t os9_rbf_makdir(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path, uint8_t attr,
                       uint16_t owner, const os9_time_t *now);
uint8_t os9_rbf_chgdir(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path, uint32_t *out_dir_lsn);
uint8_t os9_rbf_delete(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path);

uint8_t os9_rbf_seek(os9_rbf_path_t *p, uint32_t pos);
uint8_t os9_rbf_read(os9_rbf_path_t *p, uint8_t *dst, uint16_t req,
                     bool line_mode, uint16_t *out_got);
uint8_t os9_rbf_write(os9_rbf_path_t *p, const uint8_t *src, uint16_t req,
                      bool line_mode, const os9_time_t *now, uint16_t *out_put);
uint8_t os9_rbf_close(os9_rbf_path_t *p, const os9_time_t *now);

/* GetStat / SetStat helpers (operate directly on guest VM registers & memory). */
uint8_t os9_rbf_getstt(os9_rbf_path_t *p, os9_proc_t *proc, uint8_t code);
uint8_t os9_rbf_setstt(os9_rbf_path_t *p, os9_proc_t *proc, uint8_t code,
                       const os9_time_t *now);

/* Direct sector read/write through cache (also useful for host tools & tests). */
bool os9_rbf_read_sector(os9_rbf_vol_t *vol, uint32_t lsn,
                         uint8_t buf[OS9_SECTOR_SIZE]);
bool os9_rbf_write_sector(os9_rbf_vol_t *vol, uint32_t lsn,
                          const uint8_t buf[OS9_SECTOR_SIZE]);

/* Portable RAM disk (/r0) boot helper (M2):
 *   1. If `try_preserve` is true, mount existing RBF and verify
 *      `dd_tot > 0 && dd_tot <= bdev->total_sectors` and valid root dir.
 *   2. Else if `preload_src != NULL`, verify `preload_sectors > 0 &&
 *      preload_sectors <= bdev->total_sectors` (refusing oversized images),
 *      copy sectors via `preload_read_chunk`, mount, and verify `dd_tot`.
 *   3. Otherwise format a fresh blank RBF volume ("RAMDISK"). */
typedef enum {
    OS9_R0_PRESERVED = 0,
    OS9_R0_PRELOADED = 1,
    OS9_R0_FORMATTED = 2,
    OS9_R0_FAILED    = 3,
} os9_r0_boot_result_t;

typedef struct {
    void     *ctx;
    uint32_t  total_sectors;
    uint8_t  *chunk_buf;     /* caller-owned scratch (>= chunk_secs * 256 B) */
    uint32_t  chunk_secs;    /* sectors per read_sectors call (e.g. 16) */
    /* Read `count` (1..chunk_secs) contiguous sectors starting at `lsn` into `buf`. */
    bool (*read_sectors)(void *ctx, uint32_t lsn, uint32_t count, uint8_t *buf);
} os9_r0_preload_src_t;

os9_r0_boot_result_t os9_rbf_ramdisk_boot(
    os9_rbf_vol_t *vol, os9_rbf_cache_t *cache,
    uint8_t vol_id, uint8_t drive_num, const os9_block_dev_t *bdev,
    bool try_preserve, const os9_r0_preload_src_t *preload,
    const os9_time_t *now, bool *out_preload_oversize, uint8_t *out_err);

#endif /* PICO_OS9_FM_RBF_H */
