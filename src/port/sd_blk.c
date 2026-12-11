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

typedef struct {
    bool     open;
    bool     read_only;
    uint32_t total_sectors;
    FIL      fp;
    char     path[96];
} sd_slot_t;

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
    RPC_OP_READ  = 1u,
    RPC_OP_WRITE = 2u,
    RPC_OP_FLUSH = 3u,
};

typedef struct {
    volatile uint32_t state;
    uint8_t           op;
    uint8_t           slot;
    bool              ok;
    uint32_t          lsn;
    uint8_t           buf[OS9_SECTOR_SIZE];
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

static bool open_slot_file(unsigned slot, const char *path) {
    if (slot >= SD_BLK_MAX_SLOTS || !s_fat_mounted) return false;
    sd_slot_t *sl = &s_slots[slot];
    memset(sl, 0, sizeof(*sl));

    bool ro = false;
    FRESULT fr = f_open(&sl->fp, path, FA_READ | FA_WRITE);
    if (fr != FR_OK) {
        ro = true;
        fr = f_open(&sl->fp, path, FA_READ);
    }
    if (fr != FR_OK) {
        return false;
    }

    FSIZE_t sz = f_size(&sl->fp);
    if (sz < (FSIZE_t)(4u * OS9_SECTOR_SIZE)) {
        f_close(&sl->fp);
        return false;
    }

    sl->open          = true;
    sl->read_only     = ro;
    sl->total_sectors = (uint32_t)(sz / (FSIZE_t)OS9_SECTOR_SIZE);
    snprintf(sl->path, sizeof(sl->path), "%s", path);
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

/* ---- Core 1 lifecycle & RPC handler ------------------------------------ */

void sd_blk_core1_init(sd_blk_boot_t *out) {
    memset(out, 0, sizeof(*out));
    memset(s_slots, 0, sizeof(s_slots));
    s_rpc.state   = RPC_IDLE;
    s_fat_mounted = false;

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
    if (rc != FR_OK) {
        return;
    }
    s_fat_mounted = true;

    /* Discover /h0 boot image in priority order (design.md §5.1, §7 M4). */
    static const char *const k_boot_candidates[] = {
        "/os9/boot.vhd",
        "/os9/boot.dsk",
        "/os9/h0.vhd",
        "/os9/h0.dsk",
    };
    bool h0_ok = false;
    for (unsigned i = 0; i < (sizeof(k_boot_candidates) / sizeof(k_boot_candidates[0])); i++) {
        if (open_slot_file(0u, k_boot_candidates[i])) {
            h0_ok = true;
            break;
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

    /* Optional /d0../d3 images under /os9/. */
    for (unsigned d = 0; d < 4u; d++) {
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
        snprintf(out->slots[i].path, sizeof(out->slots[i].path), "%s", s_slots[i].path);
    }
}

bool sd_blk_core1_poll(void) {
    if (s_rpc.state != RPC_PENDING) {
        return false;
    }
    __dmb();

    bool ok = false;
    if (s_rpc.slot < SD_BLK_MAX_SLOTS && s_slots[s_rpc.slot].open) {
        sd_slot_t *sl = &s_slots[s_rpc.slot];
        if (s_rpc.op == RPC_OP_READ) {
            if (s_rpc.lsn < sl->total_sectors) {
                FSIZE_t off = (FSIZE_t)s_rpc.lsn * (FSIZE_t)OS9_SECTOR_SIZE;
                UINT br = 0u;
                if (f_lseek(&sl->fp, off) == FR_OK &&
                    f_read(&sl->fp, s_rpc.buf, OS9_SECTOR_SIZE, &br) == FR_OK &&
                    br == OS9_SECTOR_SIZE) {
                    ok = true;
                }
            }
        } else if (s_rpc.op == RPC_OP_WRITE) {
            if (!sl->read_only && s_rpc.lsn < sl->total_sectors) {
                FSIZE_t off = (FSIZE_t)s_rpc.lsn * (FSIZE_t)OS9_SECTOR_SIZE;
                UINT bw = 0u;
                if (f_lseek(&sl->fp, off) == FR_OK &&
                    f_write(&sl->fp, s_rpc.buf, OS9_SECTOR_SIZE, &bw) == FR_OK &&
                    bw == OS9_SECTOR_SIZE) {
                    ok = true;
                }
            }
        } else if (s_rpc.op == RPC_OP_FLUSH) {
            if (sl->read_only || f_sync(&sl->fp) == FR_OK) {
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
    for (unsigned i = 0; i < SD_BLK_MAX_SLOTS; i++) {
        if (s_slots[i].open) {
            if (!s_slots[i].read_only) {
                (void)f_sync(&s_slots[i].fp);
            }
            (void)f_close(&s_slots[i].fp);
            s_slots[i].open = false;
        }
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
