/* sd_pcf.c — Core 1 FatFs RPC service for OS-9 /sd (DT.PCF, M5).
 *
 * Every FatFs FIL/DIR/FILINFO lives in static SRAM (never on Core 1's 4 KB
 * stack, HW §2.3). Core 1 never calls sleep_us/sleep_ms (HW §9.7).
 */

#include "sd_pcf.h"

#include <stdio.h>
#include <string.h>

#include "hardware/sync.h"
#include "pico/stdlib.h"

#include "config.h"
#include "ff.h"
#include "sd_blk.h"

/* ---- Static Core 1 FatFs objects (never on Core 1 stack, HW §2.3) ------ */

static FIL     s_files[OS9_PCF_MAX_FILES];
static bool    s_file_used[OS9_PCF_MAX_FILES];
static DIR     s_dirs[OS9_PCF_MAX_OPEN_DIRS];
static bool    s_dir_used[OS9_PCF_MAX_OPEN_DIRS];
static FILINFO s_fno;
static char    s_fat_path[OS9_PCF_PATH_MAX + 4u];

/* ---- Core 0 <-> Core 1 single-slot synchronous RPC --------------------- */

enum {
    PCF_RPC_IDLE    = 0u,
    PCF_RPC_PENDING = 1u,
    PCF_RPC_DONE    = 2u,
};

enum {
    PCF_OP_STAT       = 1u,
    PCF_OP_MKDIR      = 2u,
    PCF_OP_UNLINK     = 3u,
    PCF_OP_RMDIR      = 4u,
    PCF_OP_FILE_OPEN  = 5u,
    PCF_OP_FILE_READ  = 6u,
    PCF_OP_FILE_WRITE = 7u,
    PCF_OP_FILE_TRUNC = 8u,
    PCF_OP_FILE_CLOSE = 9u,
    PCF_OP_DIR_OPEN   = 10u,
    PCF_OP_DIR_NEXT   = 11u,
    PCF_OP_DIR_REWIND = 12u,
    PCF_OP_DIR_CLOSE  = 13u,
};

typedef struct {
    volatile uint32_t  state;
    uint8_t            op;
    uint8_t            err;
    bool               flag_write;
    bool               flag_create;
    int                handle;
    uint32_t           offset;
    uint16_t           req;
    uint16_t           done;
    char               path[OS9_PCF_PATH_MAX];
    os9_hostfs_stat_t  st;
    os9_hostfs_dirent_t dirent;
    uint8_t            buf[OS9_SECTOR_SIZE];
} pcf_rpc_t;

static pcf_rpc_t s_rpc;

/* ---- FatFs <-> OS-9 conversion helpers --------------------------------- */

static uint8_t fresult_to_os9(FRESULT fr) {
    switch (fr) {
    case FR_OK:              return OS9_E_OK;
    case FR_NO_FILE:
    case FR_NO_PATH:         return OS9_E_PNNF;
    case FR_INVALID_NAME:    return OS9_E_BPNAM;
    case FR_EXIST:           return OS9_E_CEF;
    case FR_DENIED:          return OS9_E_FNA;
    case FR_WRITE_PROTECTED: return OS9_E_WP;
    case FR_NOT_READY:       return OS9_E_NOTRDY;
    case FR_TOO_MANY_OPEN_FILES: return OS9_E_PTHFUL;
    default:                 return OS9_E_READ;
    }
}

static void fat_time_to_os9(WORD fdate, WORD ftime, os9_time_t *out) {
    memset(out, 0, sizeof(*out));
    if (fdate == 0u) {
        out->year  = 126u;
        out->month = 1u;
        out->day   = 1u;
        return;
    }
    unsigned yr = 1980u + (unsigned)((fdate >> 9) & 0x7Fu);
    out->year   = (uint8_t)((yr >= 1900u) ? (yr - 1900u) : 80u);
    out->month  = (uint8_t)((fdate >> 5) & 0x0Fu);
    out->day    = (uint8_t)(fdate & 0x1Fu);
    out->hour   = (uint8_t)((ftime >> 11) & 0x1Fu);
    out->min    = (uint8_t)((ftime >> 5) & 0x3Fu);
    out->sec    = (uint8_t)((ftime & 0x1Fu) * 2u);
}

static void fno_to_stat(const FILINFO *fno, os9_hostfs_stat_t *out) {
    memset(out, 0, sizeof(*out));
    out->is_dir    = (fno->fattrib & AM_DIR) != 0u;
    out->read_only = (fno->fattrib & AM_RDO) != 0u;
    out->size      = out->is_dir ? 0u : (uint32_t)fno->fsize;
    fat_time_to_os9(fno->fdate, fno->ftime, &out->mtime);
}

static const char *make_fat_path(const char *rel) {
    if (rel == NULL || rel[0] == '\0') {
        s_fat_path[0] = '/';
        s_fat_path[1] = '\0';
        return s_fat_path;
    }
    s_fat_path[0] = '/';
    size_t len = strlen(rel);
    if (len >= OS9_PCF_PATH_MAX) {
        len = OS9_PCF_PATH_MAX - 1u;
    }
    memcpy(s_fat_path + 1u, rel, len);
    s_fat_path[1u + len] = '\0';
    return s_fat_path;
}

/* ---- Core 1 lifecycle & RPC handler ------------------------------------ */

void sd_pcf_core1_init(void) {
    memset(s_files, 0, sizeof(s_files));
    memset(s_file_used, 0, sizeof(s_file_used));
    memset(s_dirs, 0, sizeof(s_dirs));
    memset(s_dir_used, 0, sizeof(s_dir_used));
    s_rpc.state = PCF_RPC_IDLE;
}

void sd_pcf_core1_shutdown(void) {
    for (unsigned i = 0; i < OS9_PCF_MAX_FILES; i++) {
        if (s_file_used[i]) {
            (void)f_sync(&s_files[i]);
            (void)f_close(&s_files[i]);
            s_file_used[i] = false;
        }
    }
    for (unsigned i = 0; i < OS9_PCF_MAX_OPEN_DIRS; i++) {
        if (s_dir_used[i]) {
            (void)f_closedir(&s_dirs[i]);
            s_dir_used[i] = false;
        }
    }
}

bool sd_pcf_core1_poll(void) {
    if (s_rpc.state != PCF_RPC_PENDING) {
        return false;
    }
    __dmb();

    uint8_t err = OS9_E_NOTRDY;
    if (sd_blk_is_fat_mounted()) {
        switch (s_rpc.op) {
        case PCF_OP_STAT: {
            if (s_rpc.path[0] == '\0') {
                memset(&s_rpc.st, 0, sizeof(s_rpc.st));
                s_rpc.st.is_dir      = true;
                s_rpc.st.read_only   = false;
                s_rpc.st.mtime.year  = 126u;
                s_rpc.st.mtime.month = 1u;
                s_rpc.st.mtime.day   = 1u;
                err = OS9_E_OK;
            } else {
                FRESULT fr = f_stat(make_fat_path(s_rpc.path), &s_fno);
                if (fr == FR_OK) {
                    fno_to_stat(&s_fno, &s_rpc.st);
                    err = OS9_E_OK;
                } else {
                    err = fresult_to_os9(fr);
                }
            }
            break;
        }

        case PCF_OP_MKDIR: {
            FRESULT fr = f_mkdir(make_fat_path(s_rpc.path));
            err = fresult_to_os9(fr);
            break;
        }

        case PCF_OP_UNLINK:
        case PCF_OP_RMDIR: {
            FRESULT fr = f_unlink(make_fat_path(s_rpc.path));
            err = fresult_to_os9(fr);
            break;
        }

        case PCF_OP_FILE_OPEN: {
            int slot = -1;
            for (int i = 0; i < (int)OS9_PCF_MAX_FILES; i++) {
                if (!s_file_used[i]) {
                    slot = i;
                    break;
                }
            }
            if (slot < 0) {
                err = OS9_E_PTHFUL;
                break;
            }
            const char *fp_path = make_fat_path(s_rpc.path);
            BYTE mode = s_rpc.flag_create
                            ? (FA_CREATE_NEW | FA_READ | FA_WRITE)
                            : (s_rpc.flag_write ? (FA_OPEN_EXISTING | FA_READ | FA_WRITE)
                                                : (FA_OPEN_EXISTING | FA_READ));
            FRESULT fr = f_open(&s_files[slot], fp_path, mode);
            if (fr != FR_OK) {
                err = fresult_to_os9(fr);
                break;
            }
            s_file_used[slot] = true;
            s_rpc.handle      = slot;
            memset(&s_rpc.st, 0, sizeof(s_rpc.st));
            if (f_stat(fp_path, &s_fno) == FR_OK) {
                fno_to_stat(&s_fno, &s_rpc.st);
            } else {
                s_rpc.st.size = (uint32_t)f_size(&s_files[slot]);
            }
            err = OS9_E_OK;
            break;
        }

        case PCF_OP_FILE_READ: {
            int h = s_rpc.handle;
            if (h < 0 || h >= (int)OS9_PCF_MAX_FILES || !s_file_used[h]) {
                err = OS9_E_BPNUM;
                break;
            }
            uint16_t want = (s_rpc.req > OS9_SECTOR_SIZE) ? OS9_SECTOR_SIZE : s_rpc.req;
            FRESULT fr = FR_OK;
            if ((uint32_t)f_tell(&s_files[h]) != s_rpc.offset) {
                fr = f_lseek(&s_files[h], (FSIZE_t)s_rpc.offset);
            }
            UINT br = 0u;
            if (fr == FR_OK) {
                fr = f_read(&s_files[h], s_rpc.buf, want, &br);
            }
            if (fr == FR_OK) {
                s_rpc.done = (uint16_t)br;
                err = OS9_E_OK;
            } else {
                err = OS9_E_READ;
            }
            break;
        }

        case PCF_OP_FILE_WRITE: {
            int h = s_rpc.handle;
            if (h < 0 || h >= (int)OS9_PCF_MAX_FILES || !s_file_used[h]) {
                err = OS9_E_BPNUM;
                break;
            }
            uint16_t want = (s_rpc.req > OS9_SECTOR_SIZE) ? OS9_SECTOR_SIZE : s_rpc.req;
            FRESULT fr = FR_OK;
            if ((uint32_t)f_tell(&s_files[h]) != s_rpc.offset) {
                fr = f_lseek(&s_files[h], (FSIZE_t)s_rpc.offset);
            }
            UINT bw = 0u;
            if (fr == FR_OK) {
                fr = f_write(&s_files[h], s_rpc.buf, want, &bw);
            }
            if (fr == FR_OK) {
                s_rpc.done = (uint16_t)bw;
                err = (bw == want) ? OS9_E_OK : OS9_E_FULL;
            } else {
                err = OS9_E_WRITE;
            }
            break;
        }

        case PCF_OP_FILE_TRUNC: {
            int h = s_rpc.handle;
            if (h < 0 || h >= (int)OS9_PCF_MAX_FILES || !s_file_used[h]) {
                err = OS9_E_BPNUM;
                break;
            }
            FRESULT fr = f_lseek(&s_files[h], (FSIZE_t)s_rpc.offset);
            if (fr == FR_OK) {
                fr = f_truncate(&s_files[h]);
            }
            err = (fr == FR_OK) ? OS9_E_OK : OS9_E_WRITE;
            break;
        }

        case PCF_OP_FILE_CLOSE: {
            int h = s_rpc.handle;
            if (h >= 0 && h < (int)OS9_PCF_MAX_FILES && s_file_used[h]) {
                (void)f_close(&s_files[h]);
                s_file_used[h] = false;
            }
            err = OS9_E_OK;
            break;
        }

        case PCF_OP_DIR_OPEN: {
            int slot = -1;
            for (int i = 0; i < (int)OS9_PCF_MAX_OPEN_DIRS; i++) {
                if (!s_dir_used[i]) {
                    slot = i;
                    break;
                }
            }
            if (slot < 0) {
                err = OS9_E_PTHFUL;
                break;
            }
            FRESULT fr = f_opendir(&s_dirs[slot], make_fat_path(s_rpc.path));
            if (fr != FR_OK) {
                err = fresult_to_os9(fr);
                break;
            }
            s_dir_used[slot] = true;
            s_rpc.handle     = slot;
            err = OS9_E_OK;
            break;
        }

        case PCF_OP_DIR_NEXT: {
            int h = s_rpc.handle;
            if (h < 0 || h >= (int)OS9_PCF_MAX_OPEN_DIRS || !s_dir_used[h]) {
                err = OS9_E_BPNUM;
                break;
            }
            for (;;) {
                FRESULT fr = f_readdir(&s_dirs[h], &s_fno);
                if (fr != FR_OK) {
                    err = OS9_E_READ;
                    break;
                }
                if (s_fno.fname[0] == '\0') {
                    err = OS9_E_EOF;
                    break;
                }
                if (s_fno.fname[0] == '.' || (s_fno.fattrib & AM_SYS) != 0u) {
                    continue;
                }
                const char *chosen = s_fno.fname;
                size_t nlen = strlen(chosen);
                if (nlen > OS9_DIR_NM_MAX) {
                    /* Fall back to FatFs 8.3 SFN (altname) so the entry can still be opened! */
                    if (s_fno.altname[0] != '\0' && strlen(s_fno.altname) <= OS9_DIR_NM_MAX) {
                        chosen = s_fno.altname;
                        nlen   = strlen(chosen);
                    } else {
                        continue;
                    }
                }
                memset(&s_rpc.dirent, 0, sizeof(s_rpc.dirent));
                memcpy(s_rpc.dirent.name, chosen, nlen + 1u);
                fno_to_stat(&s_fno, &s_rpc.dirent.st);
                err = OS9_E_OK;
                break;
            }
            break;
        }

        case PCF_OP_DIR_REWIND: {
            int h = s_rpc.handle;
            if (h < 0 || h >= (int)OS9_PCF_MAX_OPEN_DIRS || !s_dir_used[h]) {
                err = OS9_E_BPNUM;
                break;
            }
            FRESULT fr = f_readdir(&s_dirs[h], NULL);
            err = (fr == FR_OK) ? OS9_E_OK : OS9_E_SEEK;
            break;
        }

        case PCF_OP_DIR_CLOSE: {
            int h = s_rpc.handle;
            if (h >= 0 && h < (int)OS9_PCF_MAX_OPEN_DIRS && s_dir_used[h]) {
                (void)f_closedir(&s_dirs[h]);
                s_dir_used[h] = false;
            }
            err = OS9_E_OK;
            break;
        }

        default:
            err = OS9_E_UNKSVC;
            break;
        }
    }

    s_rpc.err = err;
    __dmb();
    s_rpc.state = PCF_RPC_DONE;
    return true;
}

/* ---- Core 0 os9_hostfs_ops_t RPC client -------------------------------- */

static uint8_t rpc_exec(uint8_t op) {
    s_rpc.op  = op;
    s_rpc.err = OS9_E_NOTRDY;
    __dmb();
    s_rpc.state = PCF_RPC_PENDING;
    while (s_rpc.state != PCF_RPC_DONE) {
        sd_blk_wait_work();
        tight_loop_contents();
    }
    __dmb();
    uint8_t err = s_rpc.err;
    __dmb();
    s_rpc.state = PCF_RPC_IDLE;
    return err;
}

static void rpc_set_path(const char *rel) {
    if (rel == NULL) {
        s_rpc.path[0] = '\0';
        return;
    }
    size_t len = strlen(rel);
    if (len >= OS9_PCF_PATH_MAX) {
        len = OS9_PCF_PATH_MAX - 1u;
    }
    memcpy(s_rpc.path, rel, len);
    s_rpc.path[len] = '\0';
}

static uint8_t cli_stat(void *ctx, const char *rel_path, os9_hostfs_stat_t *out) {
    (void)ctx;
    rpc_set_path(rel_path);
    uint8_t err = rpc_exec(PCF_OP_STAT);
    if (err == OS9_E_OK) {
        *out = s_rpc.st;
    }
    return err;
}

static uint8_t cli_mkdir(void *ctx, const char *rel_path) {
    (void)ctx;
    rpc_set_path(rel_path);
    return rpc_exec(PCF_OP_MKDIR);
}

static uint8_t cli_unlink(void *ctx, const char *rel_path) {
    (void)ctx;
    rpc_set_path(rel_path);
    return rpc_exec(PCF_OP_UNLINK);
}

static uint8_t cli_rmdir(void *ctx, const char *rel_path) {
    (void)ctx;
    rpc_set_path(rel_path);
    return rpc_exec(PCF_OP_RMDIR);
}

static uint8_t cli_file_open(void *ctx, const char *rel_path,
                             bool write, bool create_excl,
                             int *out_handle, os9_hostfs_stat_t *out_st) {
    (void)ctx;
    rpc_set_path(rel_path);
    s_rpc.flag_write  = write;
    s_rpc.flag_create = create_excl;
    s_rpc.handle      = -1;
    uint8_t err = rpc_exec(PCF_OP_FILE_OPEN);
    if (err == OS9_E_OK) {
        *out_handle = s_rpc.handle;
        *out_st     = s_rpc.st;
    }
    return err;
}

static uint8_t cli_file_read(void *ctx, int handle, uint32_t offset,
                             uint8_t *buf, uint16_t req, uint16_t *out_got) {
    (void)ctx;
    *out_got = 0u;
    uint16_t total = 0u;
    while (total < req) {
        uint16_t want = (uint16_t)(req - total);
        if (want > OS9_SECTOR_SIZE) want = OS9_SECTOR_SIZE;
        s_rpc.handle = handle;
        s_rpc.offset = offset + total;
        s_rpc.req    = want;
        s_rpc.done   = 0u;
        uint8_t err = rpc_exec(PCF_OP_FILE_READ);
        if (err != OS9_E_OK) {
            return err;
        }
        uint16_t got = s_rpc.done;
        if (got > 0u) {
            memcpy(buf + total, s_rpc.buf, got);
            total = (uint16_t)(total + got);
        }
        if (got < want) {
            break;
        }
    }
    *out_got = total;
    return OS9_E_OK;
}

static uint8_t cli_file_write(void *ctx, int handle, uint32_t offset,
                              const uint8_t *buf, uint16_t req, uint16_t *out_put) {
    (void)ctx;
    *out_put = 0u;
    uint16_t total = 0u;
    while (total < req) {
        uint16_t want = (uint16_t)(req - total);
        if (want > OS9_SECTOR_SIZE) want = OS9_SECTOR_SIZE;
        memcpy(s_rpc.buf, buf + total, want);
        s_rpc.handle = handle;
        s_rpc.offset = offset + total;
        s_rpc.req    = want;
        s_rpc.done   = 0u;
        uint8_t err = rpc_exec(PCF_OP_FILE_WRITE);
        if (err != OS9_E_OK) {
            return err;
        }
        total = (uint16_t)(total + s_rpc.done);
        if (s_rpc.done < want) {
            break;
        }
    }
    *out_put = total;
    return OS9_E_OK;
}

static uint8_t cli_file_truncate(void *ctx, int handle, uint32_t new_size) {
    (void)ctx;
    s_rpc.handle = handle;
    s_rpc.offset = new_size;
    return rpc_exec(PCF_OP_FILE_TRUNC);
}

static uint8_t cli_file_close(void *ctx, int handle) {
    (void)ctx;
    s_rpc.handle = handle;
    return rpc_exec(PCF_OP_FILE_CLOSE);
}

static uint8_t cli_dir_open(void *ctx, const char *rel_path, int *out_handle) {
    (void)ctx;
    rpc_set_path(rel_path);
    s_rpc.handle = -1;
    uint8_t err = rpc_exec(PCF_OP_DIR_OPEN);
    if (err == OS9_E_OK) {
        *out_handle = s_rpc.handle;
    }
    return err;
}

static uint8_t cli_dir_next(void *ctx, int handle, os9_hostfs_dirent_t *out) {
    (void)ctx;
    s_rpc.handle = handle;
    uint8_t err = rpc_exec(PCF_OP_DIR_NEXT);
    if (err == OS9_E_OK) {
        *out = s_rpc.dirent;
    }
    return err;
}

static uint8_t cli_dir_rewind(void *ctx, int handle) {
    (void)ctx;
    s_rpc.handle = handle;
    return rpc_exec(PCF_OP_DIR_REWIND);
}

static uint8_t cli_dir_close(void *ctx, int handle) {
    (void)ctx;
    s_rpc.handle = handle;
    return rpc_exec(PCF_OP_DIR_CLOSE);
}

void sd_pcf_make_ops(os9_hostfs_ops_t *out_ops) {
    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->ctx           = NULL;
    out_ops->read_only     = false;
    out_ops->stat          = cli_stat;
    out_ops->mkdir         = cli_mkdir;
    out_ops->unlink        = cli_unlink;
    out_ops->rmdir         = cli_rmdir;
    out_ops->file_open     = cli_file_open;
    out_ops->file_read     = cli_file_read;
    out_ops->file_write    = cli_file_write;
    out_ops->file_truncate = cli_file_truncate;
    out_ops->file_close    = cli_file_close;
    out_ops->dir_open      = cli_dir_open;
    out_ops->dir_next      = cli_dir_next;
    out_ops->dir_rewind    = cli_dir_rewind;
    out_ops->dir_close     = cli_dir_close;
}
