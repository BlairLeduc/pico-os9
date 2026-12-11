/* fm_pcf.h — Native ARM OS-9 Level 2 PCF (PC FAT / HostFS File Manager).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Mounts a host/FAT32 filesystem (SD card via Core 1 FatFs RPC on PicoCalc;
 * POSIX directory via host backend in CTest / pico-os9-host) as OS-9 /sd
 * (DT.PCF = 7, design.md §5.4).
 *
 * Synthesizes valid 32-byte OS-9 directory records (high-bit terminated names,
 * ".." and ".", deterministic 24-bit entry IDs) and synthetic 256-byte FD
 * sectors for SS.FD / SS.FDInf so unmodified NitrOS-9 commands (dir, dir -e,
 * chd, pwd, copy, list, dump, makdir, del, deldir, Shell+ wildcards) work
 * seamlessly with verbatim binary fidelity.
 */
#ifndef PICO_OS9_FM_PCF_H
#define PICO_OS9_FM_PCF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_kernel.h"

/* Host/FatFs entry metadata. */
typedef struct {
    bool       is_dir;
    bool       read_only;
    uint32_t   size;
    os9_time_t mtime;
} os9_hostfs_stat_t;

/* Single enumerated directory entry from backend (excluding "." and ".."). */
typedef struct {
    char              name[OS9_DIR_NM_MAX + 1u];
    os9_hostfs_stat_t st;
} os9_hostfs_dirent_t;

/* Abstract host/FAT32 filesystem backend (POSIX on host, Core 1 FatFs RPC on PicoCalc). */
typedef struct {
    void *ctx;
    bool  read_only;

    uint8_t (*stat)(void *ctx, const char *rel_path, os9_hostfs_stat_t *out);
    uint8_t (*mkdir)(void *ctx, const char *rel_path);
    uint8_t (*unlink)(void *ctx, const char *rel_path);
    uint8_t (*rmdir)(void *ctx, const char *rel_path);

    uint8_t (*file_open)(void *ctx, const char *rel_path,
                         bool write, bool create_excl,
                         int *out_handle, os9_hostfs_stat_t *out_st);
    uint8_t (*file_read)(void *ctx, int handle, uint32_t offset,
                         uint8_t *buf, uint16_t req, uint16_t *out_got);
    uint8_t (*file_write)(void *ctx, int handle, uint32_t offset,
                          const uint8_t *buf, uint16_t req, uint16_t *out_put);
    uint8_t (*file_truncate)(void *ctx, int handle, uint32_t new_size);
    uint8_t (*file_close)(void *ctx, int handle);

    uint8_t (*dir_open)(void *ctx, const char *rel_path, int *out_handle);
    uint8_t (*dir_next)(void *ctx, int handle, os9_hostfs_dirent_t *out);
    uint8_t (*dir_rewind)(void *ctx, int handle);
    uint8_t (*dir_close)(void *ctx, int handle);
} os9_hostfs_ops_t;

typedef struct {
    bool     in_use;
    uint32_t stamp;
    char     path[OS9_PCF_PATH_MAX];
} os9_pcf_dir_slot_t;

typedef struct {
    uint32_t          id;
    os9_hostfs_stat_t st;
} os9_pcf_fdinf_entry_t;

/* Mounted PCF volume state. */
typedef struct {
    bool                  mounted;
    os9_hostfs_ops_t      ops;
    uint32_t              dir_clock;
    os9_pcf_dir_slot_t    dirs[OS9_PCF_MAX_DIRS];
    uint32_t              fdinf_next;
    os9_pcf_fdinf_entry_t fdinf[OS9_PCF_FDINF_CACHE];
} os9_pcf_vol_t;

/* Per-open-path PCF state (embedded in os9_path_t). */
typedef struct {
    os9_pcf_vol_t    *vol;
    bool              is_dir;
    int               handle;
    uint8_t           mode;
    uint8_t           attr;
    uint32_t          pos;
    uint32_t          size;
    uint32_t          self_id;
    uint32_t          parent_id;
    os9_hostfs_stat_t st;
    char              path[OS9_PCF_PATH_MAX];

    /* Directory streaming state (when is_dir == true). */
    uint32_t          dir_cur_idx;
    uint32_t          dir_stream_next;
    bool              dir_eof;
    uint8_t           dir_rec[OS9_DIR_SZ];
    uint8_t           opts[OS9_PD_OPT_SIZE];
} os9_pcf_path_t;

/* Mount / unmount PCF volume. */
uint8_t os9_pcf_mount(os9_pcf_vol_t *vol, const os9_hostfs_ops_t *ops);
void    os9_pcf_unmount(os9_pcf_vol_t *vol);

/* Path operations (`start_dir_id` is 0 for root, or an interned ID from chgdir). */
uint8_t os9_pcf_open(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                     const char *rel_path, uint8_t mode,
                     os9_pcf_path_t *out);
uint8_t os9_pcf_create(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path, uint8_t mode, uint8_t attr,
                       os9_pcf_path_t *out);
uint8_t os9_pcf_makdir(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path);
uint8_t os9_pcf_chgdir(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path, uint32_t *out_dir_id);
uint8_t os9_pcf_delete(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path);

uint8_t os9_pcf_seek(os9_pcf_path_t *p, uint32_t pos);
uint8_t os9_pcf_read(os9_pcf_path_t *p, uint8_t *dst, uint16_t req,
                     bool line_mode, uint16_t *out_got);
uint8_t os9_pcf_write(os9_pcf_path_t *p, const uint8_t *src, uint16_t req,
                      bool line_mode, uint16_t *out_put);
uint8_t os9_pcf_close(os9_pcf_path_t *p);

/* GetStat / SetStat helpers (operate directly on guest VM registers & memory). */
uint8_t os9_pcf_getstt(os9_pcf_path_t *p, os9_proc_t *proc, uint8_t code);
uint8_t os9_pcf_setstt(os9_pcf_path_t *p, os9_proc_t *proc, uint8_t code);

#endif /* PICO_OS9_FM_PCF_H */
