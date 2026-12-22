/* sd_blk.c — Core 1 FatFs SD image block service + Core 0 RPC client (M4).
 *
 * Every FatFs FIL/DIR/FILINFO lives in static SRAM (never on Core 1's 4 KB
 * stack, HW §2.3).
 */

#include "sd_blk.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "hardware/sync.h"
#include "pico/stdlib.h"

#include "ff.h"
#include "sd.h"
#include "storage.h"

/* ---- Static Core 1 FatFs objects (never on Core 1 stack, HW §2.3) ------ */

/* Pool of SD_BLK_MAX_SLOTS + 1 static FILs enables atomic mount/swap without
 * ever copying a FIL struct or closing the old image before the new one opens. */
#define SD_BLK_FP_POOL (SD_BLK_MAX_SLOTS + 1u)

typedef struct {
    bool     open;
    bool     read_only;
    uint32_t total_sectors;
    uint32_t pieces;          /* fragments of it on the card           */
    int8_t   fp_idx;          /* index into s_fp_pool[], -1 if none */
    char     path[96];
} sd_slot_t;

static FIL       s_fp_pool[SD_BLK_FP_POOL];
static bool      s_fp_used[SD_BLK_FP_POOL];
/* Where each image's clusters are, for FatFs's fast seek: without it a seek back
 * follows the FAT from the start of the file, dozens of card reads in a large one.
 * An image in more pieces than there is room for is read the slow way. */
static DWORD     s_fp_map[SD_BLK_FP_POOL][2u * (SD_BLK_MAX_PIECES + 1u)];
static FIL       s_aux_fp;          /* static FIL for os9.ini, /r0 preload & mkdisk */
static bool      s_preload_open;
static uint32_t  s_preload_sectors;
static bool      s_create_open;
static uint32_t  s_create_rem;
static char      s_create_final[96];
static char      s_create_tmp[104];
static uint8_t   s_preload_buf[SD_BLK_PRELOAD_CHUNK * OS9_SECTOR_SIZE]; /* 4 KB (L7) */
static char      s_ini_buf[OS9_INI_MAX_BYTES];
static sd_slot_t s_slots[SD_BLK_MAX_SLOTS];
static DIR       s_scan_dir;
static FILINFO   s_scan_fno;
static bool      s_fat_mounted;

/* ---- Core 0 <-> Core 1 single-slot synchronous RPC --------------------- */

enum {
    RPC_IDLE    = 0u,
    RPC_PENDING = 1u,
    RPC_DONE    = 2u,
};

enum {
    RPC_OP_READ          = 1u,
    RPC_OP_WRITE         = 2u,
    RPC_OP_FLUSH         = 3u,
    RPC_OP_MOUNT         = 4u,
    RPC_OP_UNMOUNT       = 5u,
    RPC_OP_LIST_IMGS     = 6u,
    RPC_OP_SAVE_INI      = 7u,
    RPC_OP_PRELOAD_OPEN  = 8u,
    RPC_OP_PRELOAD_READ  = 9u,
    RPC_OP_PRELOAD_CLOSE = 10u,
    RPC_OP_CREATE_OPEN   = 11u,
    RPC_OP_CREATE_CHUNK  = 12u,
    RPC_OP_CREATE_CLOSE  = 13u,
};

#define SD_BLK_MAX_LIST 16u

typedef struct {
    volatile uint32_t state;
    uint8_t           op;
    uint8_t           slot;
    bool              ok;
    uint32_t          lsn;
    uint32_t          aux_u32;
    uint8_t           buf[OS9_SECTOR_SIZE];
    char              path[96];
    unsigned          list_count;
    char              list_paths[SD_BLK_MAX_LIST][96];
} sd_rpc_t;

static sd_rpc_t s_rpc;

/* ---- Filename helpers -------------------------------------------------- */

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

static bool is_disk_image_name(const char *name) {
    if (name[0] == '.' || name[0] == '\0') return false;
    return ends_with_ci(name, ".vhd") || ends_with_ci(name, ".dsk");
}

static bool streq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int8_t alloc_fp_idx(void) {
    for (unsigned i = 0; i < SD_BLK_FP_POOL; i++) {
        if (!s_fp_used[i]) {
            s_fp_used[i] = true;
            return (int8_t)i;
        }
    }
    return -1;
}

static void free_fp_idx(int8_t idx) {
    if (idx >= 0 && (unsigned)idx < SD_BLK_FP_POOL) {
        s_fp_used[idx] = false;
    }
}

static void close_slot_file(unsigned slot) {
    if (slot >= SD_BLK_MAX_SLOTS) return;
    sd_slot_t *sl = &s_slots[slot];
    if (sl->open && sl->fp_idx >= 0) {
        FIL *fp = &s_fp_pool[sl->fp_idx];
        if (!sl->read_only) {
            (void)f_sync(fp);
        }
        (void)f_close(fp);
        free_fp_idx(sl->fp_idx);
    }
    memset(sl, 0, sizeof(*sl));
    sl->fp_idx = -1;
}

static void normalize_sd_path(const char *in, char out[96]) {
    if (in == NULL || in[0] == '\0') {
        out[0] = '\0';
        return;
    }
    /* Strip optional OS-9 "/sd" prefix so both "/sd/os9/foo.dsk" and "/os9/foo.dsk" work. */
    if ((in[0] == '/') &&
        (in[1] == 's' || in[1] == 'S') &&
        (in[2] == 'd' || in[2] == 'D') &&
        (in[3] == '/' || in[3] == '\0')) {
        in += 3;
        if (in[0] == '\0') in = "/";
    }
    if (in[0] == '/') {
        snprintf(out, 96u, "%.95s", in);
    } else {
        snprintf(out, 96u, "/os9/%.90s", in);
    }
}

static bool path_open_in_other_slot(unsigned slot, const char *norm_path) {
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        if (i == slot || !s_slots[i].open) continue;
        if (streq_ci(s_slots[i].path, norm_path)) {
            return true;
        }
    }
    return false;
}

static void scan_dir_images(const char *dir_path, char paths[][96],
                            unsigned max_imgs, unsigned *count) {
    if (*count >= max_imgs || !s_fat_mounted) return;
    if (f_opendir(&s_scan_dir, dir_path) != FR_OK) return;
    while (*count < max_imgs &&
           f_readdir(&s_scan_dir, &s_scan_fno) == FR_OK &&
           s_scan_fno.fname[0] != '\0') {
        if (s_scan_fno.fattrib & AM_DIR) continue;
        if (!is_disk_image_name(s_scan_fno.fname)) continue;
        int n;
        if (strcmp(dir_path, "/") == 0) {
            n = snprintf(paths[*count], 96u, "/%s", s_scan_fno.fname);
        } else {
            n = snprintf(paths[*count], 96u, "%s/%s", dir_path, s_scan_fno.fname);
        }
        /* L8: skip filenames that would be silently truncated. */
        if (n > 0 && n < 96) {
            (*count)++;
        }
    }
    f_closedir(&s_scan_dir);
}

/* Atomically open `path` into a spare pool FIL first; only close the old slot
 * file on success so a failed mount never drops an already-mounted disk (H2). */
static bool open_slot_file(unsigned slot, const char *path) {
    if (slot >= SD_BLK_MAX_SLOTS || !s_fat_mounted) return false;
    int8_t idx = alloc_fp_idx();
    if (idx < 0) return false;
    FIL *fp = &s_fp_pool[idx];

    bool    ro = false;
    FRESULT fr = f_open(fp, path, FA_READ | FA_WRITE);
    if (fr != FR_OK) {
        /* If FatFs locked the file (FF_FS_LOCK duplicate open), do not bypass
         * with read-only — fail cleanly so two FILs never alias one file (M2). */
        if (fr == FR_LOCKED) {
            free_fp_idx(idx);
            return false;
        }
        ro = true;
        fr = f_open(fp, path, FA_READ);
    }
    if (fr != FR_OK) {
        free_fp_idx(idx);
        return false;
    }

    FSIZE_t sz = f_size(fp);
    if (sz < (FSIZE_t)(4u * OS9_SECTOR_SIZE)) {
        (void)f_close(fp);
        free_fp_idx(idx);
        return false;
    }

    fp->cltbl    = s_fp_map[idx];
    fp->cltbl[0] = (DWORD)(sizeof(s_fp_map[idx]) / sizeof(s_fp_map[idx][0]));
    FRESULT  mr     = f_lseek(fp, CREATE_LINKMAP);
    uint32_t pieces = fp->cltbl[0] / 2u - 1u; /* also when they do not fit */
    if (mr == FR_NOT_ENOUGH_CORE) {
        fp->cltbl = NULL; /* in too many pieces to map: read along the chain */
    } else if (mr != FR_OK) {
        /* The card failed, or its FAT is bad: FatFs keeps the error, and would
         * fail every read and write after it. */
        (void)f_close(fp);
        free_fp_idx(idx);
        return false;
    }

    /* New file opened & verified: now safely close any previous image in slot. */
    close_slot_file(slot);

    sd_slot_t *sl     = &s_slots[slot];
    sl->open          = true;
    sl->read_only     = ro;
    sl->total_sectors = (uint32_t)(sz / (FSIZE_t)OS9_SECTOR_SIZE);
    sl->pieces        = pieces;
    sl->fp_idx        = idx;
    snprintf(sl->path, sizeof(sl->path), "%.95s", path);
    return true;
}

static bool find_first_image_in_dir(const char *dir_path, char *out_path, size_t out_sz) {
    if (f_opendir(&s_scan_dir, dir_path) != FR_OK) {
        return false;
    }
    bool found = false;
    while (f_readdir(&s_scan_dir, &s_scan_fno) == FR_OK && s_scan_fno.fname[0] != '\0') {
        if (s_scan_fno.fattrib & AM_DIR) continue;
        if (is_disk_image_name(s_scan_fno.fname)) {
            if (strcmp(dir_path, "/") == 0) {
                snprintf(out_path, out_sz, "/%s", s_scan_fno.fname);
            } else {
                snprintf(out_path, out_sz, "%s/%s", dir_path, s_scan_fno.fname);
            }
            found = true;
            break;
        }
    }
    f_closedir(&s_scan_dir);
    return found;
}

/* ---- Core 0 early boot & Core 1 lifecycle / RPC handler ---------------- */

static void mount_sd_and_fatfs(sd_blk_boot_t *out) {
    out->card_present = sd_present();
    if (!out->card_present) {
        out->sd_status = (int)SD_NO_CARD;
        out->fat_rc    = -1;
        return;
    }

    sd_status_t st = sd_init(&out->sd_hz, &out->sd_hc);
    out->sd_status = (int)st;
    if (st != SD_OK) {
        out->fat_rc = -1;
        return;
    }

    int rc = storage_mount();
    out->fat_rc = rc;
    if (rc == FR_OK) {
        s_fat_mounted = true;
    }
}

void sd_blk_early_boot_ini(os9_ini_t *cfg, sd_blk_boot_t *out) {
    memset(out, 0, sizeof(*out));
    memset(s_slots, 0, sizeof(s_slots));
    memset(s_fp_used, 0, sizeof(s_fp_used));
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        s_slots[i].fp_idx = -1;
    }
    s_preload_open    = false;
    s_preload_sectors = 0u;
    s_rpc.state       = RPC_IDLE;
    s_fat_mounted     = false;

    if (cfg != NULL) {
        os9_ini_defaults(cfg);
    }

    mount_sd_and_fatfs(out);
    if (!s_fat_mounted || cfg == NULL) {
        return;
    }

    /* Try /os9/os9.ini first; recover /os9/os9.ini.new ONLY when os9.ini is
     * absent (FR_NO_FILE) so disk I/O errors don't silently mask a corrupt file (L5). */
    FRESULT fr = f_open(&s_aux_fp, "/os9/os9.ini", FA_READ);
    if (fr == FR_NO_FILE) {
        fr = f_open(&s_aux_fp, "/os9/os9.ini.new", FA_READ);
    }
    if (fr == FR_OK) {
        FSIZE_t fsz = f_size(&s_aux_fp);
        if (fsz >= (FSIZE_t)sizeof(s_ini_buf)) {
            out->ini_truncated = true;
        }
        UINT br = 0u;
        if (f_read(&s_aux_fp, s_ini_buf, sizeof(s_ini_buf) - 1u, &br) == FR_OK) {
            s_ini_buf[br] = '\0';
            out->ini_keys   = os9_ini_parse(cfg, s_ini_buf, br);
            out->ini_loaded = true;
        }
        (void)f_close(&s_aux_fp);
    }
}

void sd_blk_core1_init(const os9_ini_t *cfg, sd_blk_boot_t *out) {
    if (!s_fat_mounted) {
        memset(out, 0, sizeof(*out));
        memset(s_slots, 0, sizeof(s_slots));
        memset(s_fp_used, 0, sizeof(s_fp_used));
        for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
            s_slots[i].fp_idx = -1;
        }
        s_preload_open    = false;
        s_preload_sectors = 0u;
        s_rpc.state       = RPC_IDLE;
        mount_sd_and_fatfs(out);
        if (!s_fat_mounted) {
            return;
        }
    }

    /* Discover /h0 boot image: honor os9.ini boot_disk first, then fallback list. */
    bool h0_ok = false;
    if (cfg != NULL && cfg->boot_disk[0] != '\0') {
        static char norm_h0[96];
        normalize_sd_path(cfg->boot_disk, norm_h0);
        if (norm_h0[0] != '\0') {
            h0_ok = open_slot_file(0u, norm_h0);
        }
    }
    static const char *const k_boot_candidates[] = {
        "/os9/boot.vhd",
        "/os9/boot.dsk",
        "/os9/dd.vhd",
        "/os9/dd.dsk",
        "/os9/h0.vhd",
        "/os9/h0.dsk",
    };
    for (unsigned i = 0; !h0_ok && i < (sizeof(k_boot_candidates) / sizeof(k_boot_candidates[0])); i++) {
        if (open_slot_file(0u, k_boot_candidates[i])) {
            h0_ok = true;
        }
    }
    if (!h0_ok) {
        static char found_path[96];
        if (find_first_image_in_dir("/os9", found_path, sizeof(found_path))) {
            h0_ok = open_slot_file(0u, found_path);
        }
        if (!h0_ok && find_first_image_in_dir("/", found_path, sizeof(found_path))) {
            h0_ok = open_slot_file(0u, found_path);
        }
    }

    /* Optional /d0../d3 images: honor explicit os9.ini entries, else /os9/dN.{vhd,dsk}. */
    for (unsigned d = 0; d < 4u; d++) {
        if (cfg != NULL && cfg->drives_explicit[d]) {
            if (cfg->drives[d][0] != '\0') {
                static char norm_d[96];
                normalize_sd_path(cfg->drives[d], norm_d);
                if (norm_d[0] != '\0' && !path_open_in_other_slot(d + 1u, norm_d)) {
                    (void)open_slot_file(d + 1u, norm_d);
                }
            }
            continue;
        }
        static char pbuf[32];
        snprintf(pbuf, sizeof(pbuf), "/os9/d%u.vhd", d);
        if (!open_slot_file(d + 1u, pbuf)) {
            snprintf(pbuf, sizeof(pbuf), "/os9/d%u.dsk", d);
            (void)open_slot_file(d + 1u, pbuf);
        }
    }

    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        out->slots[i].mounted       = s_slots[i].open;
        out->slots[i].read_only     = s_slots[i].read_only;
        out->slots[i].total_sectors = s_slots[i].total_sectors;
        out->slots[i].pieces        = s_slots[i].pieces;
        snprintf(out->slots[i].path, sizeof(out->slots[i].path), "%s", s_slots[i].path);
    }
}

bool sd_blk_core1_read_file(const char *path, void *buf, uint32_t len) {
    if (!s_fat_mounted || f_open(&s_aux_fp, path, FA_READ) != FR_OK) {
        return false;
    }
    UINT br = 0u;
    bool ok = f_size(&s_aux_fp) == len && f_read(&s_aux_fp, buf, len, &br) == FR_OK && br == len;
    (void)f_close(&s_aux_fp);
    return ok;
}

int sd_blk_core1_read_text(const char *path, void *buf, uint32_t cap, uint32_t *len) {
    if (!s_fat_mounted || f_open(&s_aux_fp, path, FA_READ) != FR_OK) {
        return 0;
    }
    UINT br = 0u;
    int  rc = (f_size(&s_aux_fp) <= cap && f_read(&s_aux_fp, buf, cap, &br) == FR_OK) ? 1 : -1;
    (void)f_close(&s_aux_fp);
    *len = br;
    return rc;
}

static bool save_ini_core1(size_t len) {
    if (!s_fat_mounted || len == 0u || len >= sizeof(s_ini_buf)) {
        return false;
    }
    if (s_preload_open) {
        (void)f_close(&s_aux_fp);
        s_preload_open = false;
    }
    (void)f_mkdir("/os9");
    if (f_open(&s_aux_fp, "/os9/os9.ini.new", FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        return false;
    }
    UINT bw = 0u;
    FRESULT fr = f_write(&s_aux_fp, s_ini_buf, (UINT)len, &bw);
    FRESULT fs = f_sync(&s_aux_fp);
    FRESULT fc = f_close(&s_aux_fp);
    if (fr != FR_OK || bw != (UINT)len || fs != FR_OK || fc != FR_OK) {
        (void)f_unlink("/os9/os9.ini.new");
        return false;
    }
    /* FatFs f_rename returns FR_EXIST if destination exists; unlink then rename.
     * Boot recovers /os9/os9.ini.new if power fails between these two calls. */
    FRESULT fu = f_unlink("/os9/os9.ini");
    if (fu != FR_OK && fu != FR_NO_FILE) {
        return false;
    }
    return f_rename("/os9/os9.ini.new", "/os9/os9.ini") == FR_OK;
}

static void create_abort_core1(void) {
    if (s_create_open) {
        (void)f_close(&s_aux_fp);
        if (s_create_tmp[0] != '\0') {
            (void)f_unlink(s_create_tmp);
        }
        s_create_open     = false;
        s_create_rem      = 0u;
        s_create_final[0] = '\0';
        s_create_tmp[0]   = '\0';
    }
}

static bool create_open_core1(const char *raw_path, uint32_t total_sectors,
                              char out_norm[96], int *out_fr) {
    *out_fr     = (int)FR_NOT_READY;
    out_norm[0] = '\0';
    if (!s_fat_mounted || raw_path == NULL || raw_path[0] == '\0' || total_sectors < 4u) {
        *out_fr = (int)FR_INVALID_PARAMETER;
        return false;
    }

    static char norm[96];
    normalize_sd_path(raw_path, norm);
    if (norm[0] == '\0' || !is_disk_image_name(norm)) {
        *out_fr = (int)FR_INVALID_NAME;
        return false;
    }

    /* Check existence explicitly (catches existing files AND directories). */
    FRESULT st = f_stat(norm, NULL);
    if (st == FR_OK) {
        *out_fr = (int)FR_EXIST;
        return false;
    }
    if (st != FR_NO_FILE) {
        *out_fr = (int)st;
        return false;
    }

    int tn = snprintf(s_create_tmp, sizeof(s_create_tmp), "%s.tmp", norm);
    if (tn <= 0 || tn >= (int)sizeof(s_create_tmp)) {
        s_create_tmp[0] = '\0';
        *out_fr = (int)FR_INVALID_NAME;
        return false;
    }

    if (s_preload_open) {
        (void)f_close(&s_aux_fp);
        s_preload_open    = false;
        s_preload_sectors = 0u;
    }
    create_abort_core1();

    (void)f_mkdir("/os9");
    (void)f_unlink(s_create_tmp);
    FRESULT fr = f_open(&s_aux_fp, s_create_tmp, FA_CREATE_ALWAYS | FA_WRITE);
    if (fr != FR_OK) {
        s_create_tmp[0] = '\0';
        *out_fr = (int)fr;
        return false;
    }

    memset(s_preload_buf, 0, sizeof(s_preload_buf));
    s_create_open = true;
    s_create_rem  = total_sectors;
    snprintf(s_create_final, sizeof(s_create_final), "%s", norm);
    snprintf(out_norm, 96u, "%s", norm);
    *out_fr = (int)FR_OK;
    return true;
}

static bool create_chunk_core1(uint32_t *out_rem, int *out_fr) {
    *out_rem = 0u;
    *out_fr  = (int)FR_INVALID_OBJECT;
    if (!s_create_open) {
        return false;
    }
    if (s_create_rem == 0u) {
        *out_fr = (int)FR_OK;
        return true;
    }
    uint32_t chunk = (s_create_rem > SD_BLK_PRELOAD_CHUNK) ? SD_BLK_PRELOAD_CHUNK : s_create_rem;
    UINT want = (UINT)(chunk * OS9_SECTOR_SIZE);
    UINT bw   = 0u;
    FRESULT fr = f_write(&s_aux_fp, s_preload_buf, want, &bw);
    if (fr != FR_OK || bw != want) {
        create_abort_core1();
        /* Use FR_DENIED for short-write (disk full) when FatFs returned FR_OK. */
        *out_fr = (fr != FR_OK) ? (int)fr : (int)FR_DENIED;
        return false;
    }
    s_create_rem -= chunk;
    *out_rem = s_create_rem;
    *out_fr  = (int)FR_OK;
    return true;
}

static bool create_close_core1(bool commit, int *out_fr) {
    *out_fr = (int)FR_OK;
    if (!s_create_open) {
        return !commit;
    }
    if (!commit) {
        create_abort_core1();
        return true;
    }
    FRESULT fs = f_sync(&s_aux_fp);
    FRESULT fc = f_close(&s_aux_fp);
    s_create_open = false;
    s_create_rem  = 0u;
    if (fs != FR_OK || fc != FR_OK) {
        (void)f_unlink(s_create_tmp);
        s_create_final[0] = '\0';
        s_create_tmp[0]   = '\0';
        *out_fr = (fs != FR_OK) ? (int)fs : (int)fc;
        return false;
    }
    FRESULT fr = f_rename(s_create_tmp, s_create_final);
    if (fr != FR_OK) {
        (void)f_unlink(s_create_tmp);
        s_create_final[0] = '\0';
        s_create_tmp[0]   = '\0';
        *out_fr = (int)fr;
        return false;
    }
    s_create_final[0] = '\0';
    s_create_tmp[0]   = '\0';
    return true;
}

bool sd_blk_core1_poll(void) {
    if (s_rpc.state != RPC_PENDING) {
        return false;
    }
    __dmb();

    bool ok = false;
    if (s_rpc.op == RPC_OP_LIST_IMGS) {
        s_rpc.list_count = 0u;
        if (s_fat_mounted) {
            scan_dir_images("/os9", s_rpc.list_paths, SD_BLK_MAX_LIST, &s_rpc.list_count);
            scan_dir_images("/", s_rpc.list_paths, SD_BLK_MAX_LIST, &s_rpc.list_count);
            ok = true;
        }
    } else if (s_rpc.op == RPC_OP_MOUNT) {
        if (s_rpc.slot >= 1u && s_rpc.slot < SD_BLK_MAX_SLOTS && s_fat_mounted) {
            static char norm[96];
            normalize_sd_path(s_rpc.path, norm);
            if (norm[0] != '\0' && !path_open_in_other_slot(s_rpc.slot, norm)) {
                if (s_slots[s_rpc.slot].open &&
                    streq_ci(s_slots[s_rpc.slot].path, norm)) {
                    ok = true; /* same image already mounted in this slot */
                } else {
                    ok = open_slot_file(s_rpc.slot, norm);
                }
            }
        }
    } else if (s_rpc.op == RPC_OP_UNMOUNT) {
        if (s_rpc.slot >= 1u && s_rpc.slot < SD_BLK_MAX_SLOTS) {
            close_slot_file(s_rpc.slot);
            ok = true;
        }
    } else if (s_rpc.op == RPC_OP_SAVE_INI) {
        create_abort_core1();
        ok = save_ini_core1(s_rpc.aux_u32);
    } else if (s_rpc.op == RPC_OP_CREATE_OPEN) {
        static char norm_out[96];
        int fr = (int)FR_NOT_READY;
        ok = create_open_core1(s_rpc.path, s_rpc.aux_u32, norm_out, &fr);
        s_rpc.aux_u32 = (uint32_t)fr;
        if (ok) {
            snprintf(s_rpc.path, sizeof(s_rpc.path), "%s", norm_out);
        }
    } else if (s_rpc.op == RPC_OP_CREATE_CHUNK) {
        uint32_t rem = 0u;
        int fr = (int)FR_NOT_READY;
        ok = create_chunk_core1(&rem, &fr);
        s_rpc.lsn     = rem;
        s_rpc.aux_u32 = (uint32_t)fr;
    } else if (s_rpc.op == RPC_OP_CREATE_CLOSE) {
        int fr = (int)FR_NOT_READY;
        ok = create_close_core1(s_rpc.aux_u32 != 0u, &fr);
        s_rpc.aux_u32 = (uint32_t)fr;
    } else if (s_rpc.op == RPC_OP_PRELOAD_OPEN) {
        s_rpc.aux_u32 = (uint32_t)FR_NOT_READY;
        if (s_fat_mounted) {
            if (s_preload_open) {
                (void)f_close(&s_aux_fp);
                s_preload_open = false;
            }
            static char norm_p[OS9_INI_PATH_MAX];
            normalize_sd_path(s_rpc.path, norm_p);
            if (norm_p[0] != '\0') {
                FRESULT fr = f_open(&s_aux_fp, norm_p, FA_READ);
                if (fr == FR_OK) {
                    FSIZE_t sz = f_size(&s_aux_fp);
                    if (sz >= (FSIZE_t)(4u * OS9_SECTOR_SIZE)) {
                        s_preload_open    = true;
                        s_preload_sectors = (uint32_t)(sz / (FSIZE_t)OS9_SECTOR_SIZE);
                        s_rpc.aux_u32     = s_preload_sectors;
                        ok = true;
                    } else {
                        (void)f_close(&s_aux_fp);
                        s_rpc.aux_u32 = (uint32_t)FR_INVALID_OBJECT;
                    }
                } else {
                    /* L6: return exact FatFs FRESULT (e.g. FR_LOCKED, FR_NO_FILE). */
                    s_rpc.aux_u32 = (uint32_t)fr;
                }
            } else {
                s_rpc.aux_u32 = (uint32_t)FR_INVALID_NAME;
            }
        }
    } else if (s_rpc.op == RPC_OP_PRELOAD_READ) {
        uint32_t cnt = s_rpc.aux_u32;
        if (s_preload_open && cnt > 0u && cnt <= SD_BLK_PRELOAD_CHUNK &&
            s_rpc.lsn < s_preload_sectors &&
            cnt <= (s_preload_sectors - s_rpc.lsn)) {
            FSIZE_t off  = (FSIZE_t)s_rpc.lsn * (FSIZE_t)OS9_SECTOR_SIZE;
            UINT    want = (UINT)(cnt * OS9_SECTOR_SIZE);
            UINT    br   = 0u;
            if ((f_tell(&s_aux_fp) == off || f_lseek(&s_aux_fp, off) == FR_OK) &&
                f_read(&s_aux_fp, s_preload_buf, want, &br) == FR_OK &&
                br == want) {
                ok = true;
            }
        }
    } else if (s_rpc.op == RPC_OP_PRELOAD_CLOSE) {
        if (s_preload_open) {
            (void)f_close(&s_aux_fp);
            s_preload_open    = false;
            s_preload_sectors = 0u;
        }
        ok = true;
    } else if (s_rpc.slot < SD_BLK_MAX_SLOTS && s_slots[s_rpc.slot].open &&
               s_slots[s_rpc.slot].fp_idx >= 0) {
        sd_slot_t *sl = &s_slots[s_rpc.slot];
        FIL       *fp = &s_fp_pool[sl->fp_idx];
        if (s_rpc.op == RPC_OP_READ) {
            if (s_rpc.lsn < sl->total_sectors) {
                FSIZE_t off = (FSIZE_t)s_rpc.lsn * (FSIZE_t)OS9_SECTOR_SIZE;
                UINT br = 0u;
                if (f_lseek(fp, off) == FR_OK &&
                    f_read(fp, s_rpc.buf, OS9_SECTOR_SIZE, &br) == FR_OK &&
                    br == OS9_SECTOR_SIZE) {
                    ok = true;
                }
            }
        } else if (s_rpc.op == RPC_OP_WRITE) {
            if (!sl->read_only && s_rpc.lsn < sl->total_sectors) {
                FSIZE_t off = (FSIZE_t)s_rpc.lsn * (FSIZE_t)OS9_SECTOR_SIZE;
                UINT bw = 0u;
                if (f_lseek(fp, off) == FR_OK &&
                    f_write(fp, s_rpc.buf, OS9_SECTOR_SIZE, &bw) == FR_OK &&
                    bw == OS9_SECTOR_SIZE) {
                    ok = true;
                }
            }
        } else if (s_rpc.op == RPC_OP_FLUSH) {
            if (sl->read_only || f_sync(fp) == FR_OK) {
                ok = true;
            }
        }
    }

    s_rpc.ok = ok;
    __dmb();
    s_rpc.state = RPC_DONE;
    return true;
}

void sd_blk_core1_shutdown(void) {
    create_abort_core1();
    if (s_preload_open) {
        (void)f_close(&s_aux_fp);
        s_preload_open    = false;
        s_preload_sectors = 0u;
    }
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        close_slot_file(i);
    }
    if (s_fat_mounted) {
        storage_unmount();
        s_fat_mounted = false;
    }
}

bool sd_blk_is_fat_mounted(void) {
    return s_fat_mounted;
}

/* ---- Core 0 os9_block_dev_t RPC client --------------------------------- */

static void (*s_wait_work)(void);

void sd_blk_set_wait_work(void (*work)(void)) { s_wait_work = work; }

void sd_blk_wait_work(void) {
    if (s_wait_work != NULL) s_wait_work();
}

static bool rpc_call(uint8_t op, uint8_t slot, uint32_t lsn,
                     uint8_t *rd_buf, const uint8_t *wr_buf) {
    s_rpc.op   = op;
    s_rpc.slot = slot;
    s_rpc.lsn  = lsn;
    s_rpc.ok   = false;
    if (wr_buf != NULL) {
        memcpy(s_rpc.buf, wr_buf, OS9_SECTOR_SIZE);
    }
    __dmb();
    s_rpc.state = RPC_PENDING;

    while (s_rpc.state != RPC_DONE) {
        sd_blk_wait_work();
        tight_loop_contents();
    }
    __dmb();
    bool ok = s_rpc.ok;
    if (ok && rd_buf != NULL) {
        memcpy(rd_buf, s_rpc.buf, OS9_SECTOR_SIZE);
    }
    __dmb();
    s_rpc.state = RPC_IDLE;
    return ok;
}

static bool slot_read(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    unsigned slot = (unsigned)(uintptr_t)ctx;
    return rpc_call(RPC_OP_READ, (uint8_t)slot, lsn, buf, NULL);
}

static bool slot_write(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    unsigned slot = (unsigned)(uintptr_t)ctx;
    return rpc_call(RPC_OP_WRITE, (uint8_t)slot, lsn, NULL, buf);
}

static void slot_flush(void *ctx) {
    unsigned slot = (unsigned)(uintptr_t)ctx;
    (void)rpc_call(RPC_OP_FLUSH, (uint8_t)slot, 0u, NULL, NULL);
}

bool sd_blk_make_bdev(unsigned slot, os9_block_dev_t *out) {
    if (slot >= SD_BLK_MAX_SLOTS || !s_slots[slot].open || out == NULL) {
        return false;
    }
    out->ctx           = (void *)(uintptr_t)slot;
    out->total_sectors = s_slots[slot].total_sectors;
    out->read_only     = s_slots[slot].read_only;
    out->read_sector   = slot_read;
    out->write_sector  = slot_write;
    out->flush         = slot_flush;
    return true;
}

void sd_blk_get_slot_info(unsigned slot, sd_blk_slot_info_t *out) {
    if (out == NULL) return;
    memset(out, 0, sizeof(*out));
    if (slot >= SD_BLK_MAX_SLOTS) return;
    __dmb();
    out->mounted       = s_slots[slot].open;
    out->read_only     = s_slots[slot].read_only;
    out->total_sectors = s_slots[slot].total_sectors;
    out->pieces        = s_slots[slot].pieces;
    snprintf(out->path, sizeof(out->path), "%s", s_slots[slot].path);
}

bool sd_blk_mount_slot(unsigned slot, const char *path, os9_block_dev_t *out_bdev) {
    if (slot < 1u || slot >= SD_BLK_MAX_SLOTS || path == NULL || path[0] == '\0') {
        return false;
    }
    snprintf(s_rpc.path, sizeof(s_rpc.path), "%s", path);
    if (!rpc_call(RPC_OP_MOUNT, (uint8_t)slot, 0u, NULL, NULL)) {
        return false;
    }
    return sd_blk_make_bdev(slot, out_bdev);
}

bool sd_blk_unmount_slot(unsigned slot) {
    if (slot < 1u || slot >= SD_BLK_MAX_SLOTS) {
        return false;
    }
    return rpc_call(RPC_OP_UNMOUNT, (uint8_t)slot, 0u, NULL, NULL);
}

unsigned sd_blk_list_images(char paths[][96], unsigned max_imgs) {
    if (paths == NULL || max_imgs == 0u) return 0u;
    if (!rpc_call(RPC_OP_LIST_IMGS, 0u, 0u, NULL, NULL)) {
        return 0u;
    }
    unsigned n = s_rpc.list_count;
    if (n > max_imgs) n = max_imgs;
    for (unsigned i = 0; i < n; i++) {
        snprintf(paths[i], 96u, "%s", s_rpc.list_paths[i]);
    }
    return n;
}

bool sd_blk_save_ini(const char *text, size_t len) {
    if (text == NULL || len == 0u || len >= sizeof(s_ini_buf)) {
        return false;
    }
    memcpy(s_ini_buf, text, len);
    s_ini_buf[len] = '\0';
    s_rpc.aux_u32  = (uint32_t)len;
    return rpc_call(RPC_OP_SAVE_INI, 0u, 0u, NULL, NULL);
}

bool sd_blk_create_open(const char *path, uint32_t total_sectors,
                        char *out_norm_path, size_t out_norm_cap, int *out_err) {
    if (out_norm_path != NULL && out_norm_cap > 0u) out_norm_path[0] = '\0';
    if (out_err != NULL) *out_err = (int)FR_INVALID_NAME;
    if (path == NULL || path[0] == '\0' || total_sectors < 4u) {
        return false;
    }
    snprintf(s_rpc.path, sizeof(s_rpc.path), "%s", path);
    s_rpc.aux_u32 = total_sectors;
    if (!rpc_call(RPC_OP_CREATE_OPEN, 0u, 0u, NULL, NULL)) {
        if (out_err != NULL) *out_err = (int)s_rpc.aux_u32;
        return false;
    }
    if (out_norm_path != NULL && out_norm_cap > 0u) {
        snprintf(out_norm_path, out_norm_cap, "%s", s_rpc.path);
    }
    if (out_err != NULL) *out_err = (int)FR_OK;
    return true;
}

bool sd_blk_create_chunk(uint32_t *out_rem_sectors, int *out_err) {
    if (out_rem_sectors != NULL) *out_rem_sectors = 0u;
    if (out_err != NULL) *out_err = (int)FR_NOT_READY;
    if (!rpc_call(RPC_OP_CREATE_CHUNK, 0u, 0u, NULL, NULL)) {
        if (out_err != NULL) *out_err = (int)s_rpc.aux_u32;
        return false;
    }
    if (out_rem_sectors != NULL) *out_rem_sectors = s_rpc.lsn;
    if (out_err != NULL) *out_err = (int)FR_OK;
    return true;
}

bool sd_blk_create_close(bool commit, int *out_err) {
    if (out_err != NULL) *out_err = (int)FR_NOT_READY;
    s_rpc.aux_u32 = commit ? 1u : 0u;
    if (!rpc_call(RPC_OP_CREATE_CLOSE, 0u, 0u, NULL, NULL)) {
        if (out_err != NULL) *out_err = (int)s_rpc.aux_u32;
        return false;
    }
    if (out_err != NULL) *out_err = (int)FR_OK;
    return true;
}

bool sd_blk_preload_open(const char *path, uint32_t *out_sectors, int *out_err) {
    if (out_sectors != NULL) *out_sectors = 0u;
    if (out_err != NULL) *out_err = (int)FR_INVALID_NAME;
    if (path == NULL || path[0] == '\0') return false;
    snprintf(s_rpc.path, sizeof(s_rpc.path), "%s", path);
    s_rpc.aux_u32 = 0u;
    if (!rpc_call(RPC_OP_PRELOAD_OPEN, 0u, 0u, NULL, NULL)) {
        if (out_err != NULL) *out_err = (int)s_rpc.aux_u32;
        return false;
    }
    if (out_sectors != NULL) {
        *out_sectors = s_rpc.aux_u32;
    }
    if (out_err != NULL) *out_err = (int)FR_OK;
    return true;
}

bool sd_blk_preload_read_chunk(uint32_t lsn, uint32_t count, uint8_t *buf) {
    if (buf == NULL || count == 0u || count > SD_BLK_PRELOAD_CHUNK) return false;
    s_rpc.aux_u32 = count;
    if (!rpc_call(RPC_OP_PRELOAD_READ, 0u, lsn, NULL, NULL)) {
        return false;
    }
    memcpy(buf, s_preload_buf, (size_t)count * OS9_SECTOR_SIZE);
    return true;
}

void sd_blk_preload_close(void) {
    (void)rpc_call(RPC_OP_PRELOAD_CLOSE, 0u, 0u, NULL, NULL);
}
