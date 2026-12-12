/* fm_rbf.c — Native ARM OS-9 Level 2 RBF (Random Block File Manager).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 */
#include "fm_rbf.h"

#include <string.h>

/* ---- Internal helpers ------------------------------------------------- */

static uint8_t to_upper_ascii(uint8_t c) {
    if (c >= 'a' && c <= 'z') {
        return (uint8_t)(c - ('a' - 'A'));
    }
    return c;
}

static bool valid_os9_filename(const char *name, size_t len) {
    if (len == 0u || len > OS9_DIR_NM_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)name[i];
        if (c <= 0x20u || c == '/' || c >= 0x7Fu) {
            return false;
        }
    }
    return true;
}

/* Compare a 29-byte OS-9 high-bit-terminated DIR.NM against an ASCII component. */
static bool dir_name_equals(const uint8_t dir_nm[OS9_DIR_NM_MAX],
                            const char *comp, size_t comp_len) {
    if (dir_nm[0] == 0u || comp_len == 0u || comp_len > OS9_DIR_NM_MAX) {
        return false;
    }
    size_t i = 0;
    for (;;) {
        uint8_t b    = dir_nm[i];
        bool    last = (b & 0x80u) != 0u;
        uint8_t ch   = (uint8_t)(b & 0x7Fu);
        if (i >= comp_len) {
            return false;
        }
        if (to_upper_ascii(ch) != to_upper_ascii((uint8_t)comp[i])) {
            return false;
        }
        i++;
        if (last) {
            return i == comp_len;
        }
        if (i >= OS9_DIR_NM_MAX) {
            return false;
        }
    }
}

static void encode_dir_name(uint8_t out[OS9_DIR_NM_MAX],
                            const char *comp, size_t comp_len) {
    memset(out, 0, OS9_DIR_NM_MAX);
    if (comp_len == 0u) {
        return;
    }
    if (comp_len > OS9_DIR_NM_MAX) {
        comp_len = OS9_DIR_NM_MAX;
    }
    for (size_t i = 0; i < comp_len; i++) {
        out[i] = (uint8_t)comp[i] & 0x7Fu;
    }
    out[comp_len - 1u] |= 0x80u;
}

static void stamp_fd_mtime(uint8_t fd[OS9_SECTOR_SIZE], const os9_time_t *now) {
    if (now == NULL) {
        return;
    }
    fd[OS9_FD_DAT + 0u] = now->year;
    fd[OS9_FD_DAT + 1u] = now->month;
    fd[OS9_FD_DAT + 2u] = now->day;
    fd[OS9_FD_DAT + 3u] = now->hour;
    fd[OS9_FD_DAT + 4u] = now->min;
}

static void stamp_fd_ctime(uint8_t fd[OS9_SECTOR_SIZE], const os9_time_t *now) {
    if (now == NULL) {
        return;
    }
    fd[OS9_FD_CREAT + 0u] = now->year;
    fd[OS9_FD_CREAT + 1u] = now->month;
    fd[OS9_FD_CREAT + 2u] = now->day;
}

/* ---- SRAM sector cache (write-through except deferred file tails) ------ */

void os9_rbf_cache_init(os9_rbf_cache_t *cache) {
    memset(cache, 0, sizeof(*cache));
}

/* Write a deferred slot of `vol` to the device. A slot that cannot be written
 * is dropped, as a failed write-through never enters the cache either. */
static bool cache_clean_slot(os9_rbf_vol_t *vol, os9_rbf_cache_slot_t *slot) {
    if (!slot->valid || !slot->dirty) {
        return true;
    }
    slot->dirty = false;
    if (vol->dev.write_sector(vol->dev.ctx, slot->lsn, slot->data)) {
        return true;
    }
    slot->valid = false;
    return false;
}

bool os9_rbf_cache_flush_vol(os9_rbf_vol_t *vol) {
    if (vol == NULL || !vol->mounted) {
        return true;
    }
    bool ok = true;
    if (vol->cache != NULL) {
        for (unsigned i = 0; i < OS9_RBF_CACHE_SECTORS; i++) {
            if (vol->cache->slots[i].vol_id == vol->vol_id &&
                !cache_clean_slot(vol, &vol->cache->slots[i])) {
                ok = false;
            }
        }
    }
    if (vol->dev.flush != NULL) {
        vol->dev.flush(vol->dev.ctx);
    }
    return ok;
}

void os9_rbf_cache_invalidate_vol(os9_rbf_vol_t *vol) {
    if (vol == NULL || vol->cache == NULL) {
        return;
    }
    for (unsigned i = 0; i < OS9_RBF_CACHE_SECTORS; i++) {
        if (vol->cache->slots[i].valid &&
            vol->cache->slots[i].vol_id == vol->vol_id) {
            vol->cache->slots[i].valid = false;
            vol->cache->slots[i].dirty = false;
        }
    }
}

static int cache_find_slot(const os9_rbf_cache_t *c, uint8_t vol_id, uint32_t lsn) {
    for (unsigned i = 0; i < OS9_RBF_CACHE_SECTORS; i++) {
        if (c->slots[i].valid &&
            c->slots[i].vol_id == vol_id &&
            c->slots[i].lsn == lsn) {
            return (int)i;
        }
    }
    return -1;
}

/* Oldest clean slot, or -1 when every slot holds a deferred write. */
static int cache_pick_victim(const os9_rbf_cache_t *c) {
    int      victim = -1;
    uint32_t oldest = UINT32_MAX;
    for (unsigned i = 0; i < OS9_RBF_CACHE_SECTORS; i++) {
        if (!c->slots[i].valid) {
            return (int)i;
        }
        if (!c->slots[i].dirty && c->slots[i].stamp < oldest) {
            oldest = c->slots[i].stamp;
            victim = (int)i;
        }
    }
    return victim;
}

/* Enter a sector into the cache; false when no slot can be reused. */
static bool cache_store(os9_rbf_vol_t *vol, uint32_t lsn,
                        const uint8_t buf[OS9_SECTOR_SIZE], bool dirty) {
    os9_rbf_cache_t *c = vol->cache;
    int idx = cache_find_slot(c, vol->vol_id, lsn);
    if (idx < 0) {
        idx = cache_pick_victim(c);
    }
    if (idx < 0) {
        return false;
    }
    c->slots[idx].valid  = true;
    c->slots[idx].dirty  = dirty;
    c->slots[idx].vol_id = vol->vol_id;
    c->slots[idx].lsn    = lsn;
    c->slots[idx].stamp  = ++c->clock;
    memcpy(c->slots[idx].data, buf, OS9_SECTOR_SIZE);
    return true;
}

bool os9_rbf_read_sector(os9_rbf_vol_t *vol, uint32_t lsn,
                         uint8_t buf[OS9_SECTOR_SIZE]) {
    if (vol == NULL || vol->dev.read_sector == NULL) {
        return false;
    }
    if (vol->dev.total_sectors > 0u && lsn >= vol->dev.total_sectors) {
        return false;
    }
    os9_rbf_cache_t *c = vol->cache;
    if (c != NULL) {
        int idx = cache_find_slot(c, vol->vol_id, lsn);
        if (idx >= 0) {
            c->slots[idx].stamp = ++c->clock;
            memcpy(buf, c->slots[idx].data, OS9_SECTOR_SIZE);
            return true;
        }
    }
    if (!vol->dev.read_sector(vol->dev.ctx, lsn, buf)) {
        return false;
    }
    if (c != NULL) {
        (void)cache_store(vol, lsn, buf, false);
    }
    return true;
}

bool os9_rbf_write_sector(os9_rbf_vol_t *vol, uint32_t lsn,
                          const uint8_t buf[OS9_SECTOR_SIZE]) {
    if (vol == NULL || vol->dev.write_sector == NULL || vol->dev.read_only) {
        return false;
    }
    if (vol->dev.total_sectors > 0u && lsn >= vol->dev.total_sectors) {
        return false;
    }
    /* Write-through to backing storage (design.md §5.2). */
    if (!vol->dev.write_sector(vol->dev.ctx, lsn, buf)) {
        return false;
    }
    os9_rbf_cache_t *c = vol->cache;
    if (c != NULL) {
        (void)cache_store(vol, lsn, buf, false);
    }
    return true;
}

/* Keep a file's partly written sector in the cache only (os9_rbf_path_t
 * tail_lsn / fd_dirty). Falls back to write-through when no slot is free. */
static bool rbf_defer_sector(os9_rbf_vol_t *vol, uint32_t lsn,
                             const uint8_t buf[OS9_SECTOR_SIZE]) {
    if (vol->cache == NULL || vol->dev.read_only ||
        (vol->dev.total_sectors > 0u && lsn >= vol->dev.total_sectors) ||
        !cache_store(vol, lsn, buf, true)) {
        return os9_rbf_write_sector(vol, lsn, buf);
    }
    return true;
}

/* Write sector `lsn` to the device if the cache holds it deferred. */
static bool rbf_write_back(os9_rbf_vol_t *vol, uint32_t lsn) {
    if (vol->cache == NULL) {
        return true;
    }
    int idx = cache_find_slot(vol->cache, vol->vol_id, lsn);
    return idx < 0 || cache_clean_slot(vol, &vol->cache->slots[idx]);
}

/* ---- Mount / Reload LSN 0 / Format ------------------------------------ */

uint8_t os9_rbf_reload_lsn0(os9_rbf_vol_t *vol) {
    uint8_t sec0[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, 0u, sec0)) {
        return OS9_E_READ;
    }
    uint32_t dd_tot = os9_be24(&sec0[OS9_DD_TOT]);
    uint16_t dd_map = os9_be16(&sec0[OS9_DD_MAP]);
    uint16_t dd_bit = os9_be16(&sec0[OS9_DD_BIT]);
    uint32_t dd_dir = os9_be24(&sec0[OS9_DD_DIR]);

    if (dd_tot < 4u || dd_map == 0u || dd_bit == 0u || dd_dir >= dd_tot) {
        /* Still allow raw '@' access even on unformatted media if dev has sectors. */
        vol->dd_tot = vol->dev.total_sectors;
        vol->dd_tks = 18u;
        vol->dd_map = 0u;
        vol->dd_bit = 1u;
        vol->dd_dir = 0u;
        vol->dd_sas = 8u;
        return OS9_E_BTYP;
    }

    vol->dd_tot = dd_tot;
    vol->dd_tks = sec0[OS9_DD_TKS];
    vol->dd_map = dd_map;
    vol->dd_bit = dd_bit;
    vol->dd_dir = dd_dir;
    vol->dd_own = os9_be16(&sec0[OS9_DD_OWN]);
    vol->dd_att = sec0[OS9_DD_ATT];
    vol->dd_dsk = os9_be16(&sec0[OS9_DD_DSK]);
    vol->dd_fmt = sec0[OS9_DD_FMT];
    vol->dd_spt = os9_be16(&sec0[OS9_DD_SPT]);
    vol->dd_sas = sec0[OS9_DD_OPT + OS9_RBF_SAS];
    if (vol->dd_sas == 0u) {
        vol->dd_sas = 8u;
    }
    memcpy(vol->vol_name, &sec0[OS9_DD_NAM], sizeof(vol->vol_name));
    return OS9_E_OK;
}

uint8_t os9_rbf_mount(os9_rbf_vol_t *vol, os9_rbf_cache_t *cache,
                      uint8_t vol_id, uint8_t drive_num,
                      const os9_block_dev_t *dev) {
    memset(vol, 0, sizeof(*vol));
    vol->vol_id    = vol_id;
    vol->drive_num = drive_num;
    vol->dev       = *dev;
    vol->cache     = cache;
    vol->mounted   = true;
    os9_rbf_cache_invalidate_vol(vol);
    return os9_rbf_reload_lsn0(vol);
}

void os9_rbf_unmount(os9_rbf_vol_t *vol) {
    if (vol == NULL || !vol->mounted) {
        return;
    }
    os9_rbf_cache_flush_vol(vol);
    os9_rbf_cache_invalidate_vol(vol);
    vol->mounted = false;
}

static void bitmap_set_bit(uint8_t *bm_sec, uint32_t bit_in_sec, bool val) {
    uint32_t byte_off = bit_in_sec >> 3;
    uint8_t  mask     = (uint8_t)(0x80u >> (bit_in_sec & 7u));
    if (val) {
        bm_sec[byte_off] |= mask;
    } else {
        bm_sec[byte_off] &= (uint8_t)~mask;
    }
}

uint8_t os9_rbf_format(os9_rbf_vol_t *vol, os9_rbf_cache_t *cache,
                       uint8_t vol_id, uint8_t drive_num,
                       const os9_block_dev_t *dev,
                       uint16_t cluster_size, const char *vol_name,
                       const os9_time_t *now) {
    if (dev == NULL || dev->read_only || dev->total_sectors < 8u ||
        dev->write_sector == NULL) {
        return OS9_E_WRITE;
    }
    if (cluster_size == 0u) {
        cluster_size = 1u;
    }

    memset(vol, 0, sizeof(*vol));
    vol->vol_id    = vol_id;
    vol->drive_num = drive_num;
    vol->dev       = *dev;
    vol->cache     = cache;
    vol->mounted   = true;
    os9_rbf_cache_invalidate_vol(vol);

    uint32_t tot      = dev->total_sectors;
    uint32_t clusters = tot / (uint32_t)cluster_size;
    uint32_t map_bytes = (clusters + 7u) / 8u;
    if (map_bytes > 65535u) {
        return OS9_E_FULL;
    }
    uint32_t map_secs = (map_bytes + OS9_SECTOR_SIZE - 1u) / OS9_SECTOR_SIZE;

    /* Pick a clean sectors-per-track divisor so format(1) sees exact capacity. */
    uint16_t spt = 18u;
    if (tot >= 2048u && (tot % 64u) == 0u) {
        spt = 64u;
    } else if (tot >= 1024u && (tot % 32u) == 0u) {
        spt = 32u;
    }

    /* Root FD starts at the first cluster-aligned LSN after LSN 0 + bitmap. */
    uint32_t sys_end    = 1u + map_secs;
    uint32_t root_clust = (sys_end + cluster_size - 1u) / cluster_size;
    uint32_t root_fd    = root_clust * cluster_size;
    uint32_t root_data  = (root_clust + 1u) * cluster_size;
    if (root_data + cluster_size > tot) {
        return OS9_E_FULL;
    }

    uint8_t sec[OS9_SECTOR_SIZE];

    /* 1. Write LSN 0 (DD.*). */
    memset(sec, 0, sizeof(sec));
    os9_put_be24(&sec[OS9_DD_TOT], tot);
    sec[OS9_DD_TKS] = (uint8_t)spt;
    os9_put_be16(&sec[OS9_DD_MAP], (uint16_t)map_bytes);
    os9_put_be16(&sec[OS9_DD_BIT], cluster_size);
    os9_put_be24(&sec[OS9_DD_DIR], root_fd);
    os9_put_be16(&sec[OS9_DD_OWN], 0u);
    sec[OS9_DD_ATT] = OS9_MODE_READ | OS9_MODE_WRITE | OS9_MODE_PREAD |
                      OS9_MODE_PWRIT | OS9_MODE_EXEC | OS9_MODE_PEXEC | OS9_MODE_DIR;
    os9_put_be16(&sec[OS9_DD_DSK], 0x504Fu); /* "PO" */
    sec[OS9_DD_FMT] = 0x02u; /* Single-sided double-density (SID=1) */
    os9_put_be16(&sec[OS9_DD_SPT], spt);
    if (now != NULL) {
        sec[OS9_DD_DAT + 0u] = now->year;
        sec[OS9_DD_DAT + 1u] = now->month;
        sec[OS9_DD_DAT + 2u] = now->day;
        sec[OS9_DD_DAT + 3u] = now->hour;
        sec[OS9_DD_DAT + 4u] = now->min;
    }
    const char *nm = (vol_name && vol_name[0]) ? vol_name : "PICO-OS9";
    size_t nmlen = strlen(nm);
    if (nmlen > 32u) {
        nmlen = 32u;
    }
    for (size_t i = 0; i < nmlen; i++) {
        sec[OS9_DD_NAM + i] = (uint8_t)nm[i] & 0x7Fu;
    }
    sec[OS9_DD_NAM + nmlen - 1u] |= 0x80u;
    sec[OS9_DD_OPT + OS9_RBF_DTP] = OS9_DT_RBF;
    sec[OS9_DD_OPT + OS9_RBF_DRV] = drive_num;
    sec[OS9_DD_OPT + OS9_RBF_SAS] = 8u;
    if (!os9_rbf_write_sector(vol, 0u, sec)) {
        return OS9_E_WRITE;
    }

    /* 2. Write allocation bitmap sectors (LSN 1..map_secs). */
    uint32_t used_clusters = root_clust + 2u; /* LSN0+bitmap + root_fd + root_data */
    for (uint32_t ms = 0; ms < map_secs; ms++) {
        memset(sec, 0, sizeof(sec));
        uint32_t first_bit = ms * OS9_SECTOR_SIZE * 8u;
        for (uint32_t b = 0; b < OS9_SECTOR_SIZE * 8u; b++) {
            uint32_t c = first_bit + b;
            if (c < used_clusters || c >= clusters) {
                bitmap_set_bit(sec, b, true);
            }
        }
        if (!os9_rbf_write_sector(vol, 1u + ms, sec)) {
            return OS9_E_WRITE;
        }
    }

    /* 3. Write root directory FD sector. */
    memset(sec, 0, sizeof(sec));
    sec[OS9_FD_ATT] = OS9_MODE_DIR | OS9_MODE_READ | OS9_MODE_WRITE |
                      OS9_MODE_PREAD | OS9_MODE_PWRIT | OS9_MODE_EXEC | OS9_MODE_PEXEC;
    os9_put_be16(&sec[OS9_FD_OWN], 0u);
    stamp_fd_mtime(sec, now);
    stamp_fd_ctime(sec, now);
    sec[OS9_FD_LNK] = 2u;
    os9_put_be32(&sec[OS9_FD_SIZ], 2u * OS9_DIR_SZ);
    os9_put_be24(&sec[OS9_FD_SEG + OS9_FDSL_A], root_data);
    os9_put_be16(&sec[OS9_FD_SEG + OS9_FDSL_B], cluster_size);
    if (!os9_rbf_write_sector(vol, root_fd, sec)) {
        return OS9_E_WRITE;
    }

    /* 4. Write root directory data sector ('..' and '.'). */
    memset(sec, 0, sizeof(sec));
    encode_dir_name(&sec[0u], "..", 2u);
    os9_put_be24(&sec[OS9_DIR_FD], root_fd);
    encode_dir_name(&sec[OS9_DIR_SZ], ".", 1u);
    os9_put_be24(&sec[OS9_DIR_SZ + OS9_DIR_FD], root_fd);
    if (!os9_rbf_write_sector(vol, root_data, sec)) {
        return OS9_E_WRITE;
    }
    for (uint32_t s = 1u; s < cluster_size; s++) {
        memset(sec, 0, sizeof(sec));
        if (!os9_rbf_write_sector(vol, root_data + s, sec)) {
            return OS9_E_WRITE;
        }
    }

    os9_rbf_cache_flush_vol(vol);
    return os9_rbf_reload_lsn0(vol);
}

/* ---- Allocation Bitmap Helpers ---------------------------------------- */

static uint32_t vol_total_clusters(const os9_rbf_vol_t *vol) {
    if (vol->dd_bit == 0u) {
        return 0u;
    }
    uint32_t by_tot = vol->dd_tot / (uint32_t)vol->dd_bit;
    uint32_t by_map = (uint32_t)vol->dd_map * 8u;
    return (by_tot < by_map) ? by_tot : by_map;
}

static bool bitmap_get_cluster(os9_rbf_vol_t *vol, uint32_t cluster, bool *out_used) {
    uint32_t byte_idx = cluster >> 3;
    uint32_t bm_lsn   = 1u + (byte_idx / OS9_SECTOR_SIZE);
    uint32_t bm_off   = byte_idx % OS9_SECTOR_SIZE;
    uint8_t  sec[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, bm_lsn, sec)) {
        return false;
    }
    uint8_t mask = (uint8_t)(0x80u >> (cluster & 7u));
    *out_used = (sec[bm_off] & mask) != 0u;
    return true;
}

static bool bitmap_set_cluster_range(os9_rbf_vol_t *vol, uint32_t start_cluster,
                                     uint32_t count, bool used) {
    if (count == 0u) {
        return true;
    }
    uint32_t cur = start_cluster;
    uint32_t end = start_cluster + count;
    while (cur < end) {
        uint32_t byte_idx = cur >> 3;
        uint32_t bm_lsn   = 1u + (byte_idx / OS9_SECTOR_SIZE);
        uint32_t sec_base_bit = (bm_lsn - 1u) * OS9_SECTOR_SIZE * 8u;
        uint32_t sec_end_bit  = sec_base_bit + OS9_SECTOR_SIZE * 8u;
        uint8_t  sec[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(vol, bm_lsn, sec)) {
            return false;
        }
        while (cur < end && cur < sec_end_bit) {
            bitmap_set_bit(sec, cur - sec_base_bit, used);
            cur++;
        }
        if (!os9_rbf_write_sector(vol, bm_lsn, sec)) {
            return false;
        }
    }
    return true;
}

/* Try to allocate `want_clusters` contiguous clusters; if not available, allocate
 * the largest contiguous run up to `want_clusters` (at least 1). */
static uint8_t bitmap_alloc_clusters(os9_rbf_vol_t *vol, uint32_t want_clusters,
                                     uint32_t *out_start_lsn, uint16_t *out_sectors) {
    if (vol->dev.read_only) {
        return OS9_E_WP;
    }
    uint32_t total_c = vol_total_clusters(vol);
    uint32_t map_secs = ((uint32_t)vol->dd_map + OS9_SECTOR_SIZE - 1u) / OS9_SECTOR_SIZE;
    if (want_clusters == 0u) {
        want_clusters = 1u;
    }

    uint32_t best_start = 0u;
    uint32_t best_len   = 0u;
    uint32_t run_start  = 0u;
    uint32_t run_len    = 0u;

    for (uint32_t ms = 0; ms < map_secs; ms++) {
        uint8_t sec[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(vol, 1u + ms, sec)) {
            return OS9_E_READ;
        }
        uint32_t base_c = ms * OS9_SECTOR_SIZE * 8u;
        for (uint32_t byte_i = 0; byte_i < OS9_SECTOR_SIZE; byte_i++) {
            uint32_t c_byte = base_c + byte_i * 8u;
            if (c_byte >= total_c) {
                break;
            }
            uint8_t b = sec[byte_i];
            if (b == 0xFFu) {
                run_len = 0u;
                continue;
            }
            for (unsigned bit = 0; bit < 8u; bit++) {
                uint32_t c = c_byte + bit;
                if (c >= total_c) {
                    break;
                }
                if ((b & (0x80u >> bit)) == 0u) {
                    if (run_len == 0u) {
                        run_start = c;
                    }
                    run_len++;
                    if (run_len > best_len) {
                        best_start = run_start;
                        best_len   = run_len;
                    }
                    if (best_len >= want_clusters) {
                        goto found;
                    }
                } else {
                    run_len = 0u;
                }
            }
        }
    }

found:
    if (best_len == 0u) {
        return OS9_E_FULL;
    }
    /* Cap to uint16_t sector count per segment. */
    uint32_t max_c_per_seg = 65535u / (uint32_t)vol->dd_bit;
    if (best_len > max_c_per_seg) {
        best_len = max_c_per_seg;
    }
    if (!bitmap_set_cluster_range(vol, best_start, best_len, true)) {
        return OS9_E_WRITE;
    }
    *out_start_lsn = best_start * (uint32_t)vol->dd_bit;
    *out_sectors   = (uint16_t)(best_len * (uint32_t)vol->dd_bit);
    return OS9_E_OK;
}

static bool bitmap_free_sectors(os9_rbf_vol_t *vol, uint32_t start_lsn, uint32_t n_sectors) {
    if (n_sectors == 0u || vol->dd_bit == 0u) {
        return true;
    }
    uint32_t start_c = start_lsn / (uint32_t)vol->dd_bit;
    uint32_t count_c = (n_sectors + (uint32_t)vol->dd_bit - 1u) / (uint32_t)vol->dd_bit;
    return bitmap_set_cluster_range(vol, start_c, count_c, false);
}

/* ---- File Descriptor Segment Mapping ---------------------------------- */

static uint32_t fd_total_allocated_sectors(const uint8_t fd[OS9_SECTOR_SIZE]) {
    uint32_t total = 0u;
    for (unsigned i = 0; i < OS9_FD_MAX_SEGS; i++) {
        uint16_t cnt = os9_be16(&fd[OS9_FD_SEG + i * OS9_FDSL_S + OS9_FDSL_B]);
        if (cnt == 0u) {
            break;
        }
        total += cnt;
    }
    return total;
}

/* Translate logical sector index `log_sec` within `fd` to physical LSN. */
static bool fd_map_sector(const uint8_t fd[OS9_SECTOR_SIZE], uint32_t log_sec,
                          uint32_t *out_lsn) {
    uint32_t off = log_sec;
    for (unsigned i = 0; i < OS9_FD_MAX_SEGS; i++) {
        const uint8_t *seg = &fd[OS9_FD_SEG + i * OS9_FDSL_S];
        uint32_t base = os9_be24(&seg[OS9_FDSL_A]);
        uint16_t cnt  = os9_be16(&seg[OS9_FDSL_B]);
        if (cnt == 0u) {
            return false;
        }
        if (off < (uint32_t)cnt) {
            *out_lsn = base + off;
            return true;
        }
        off -= (uint32_t)cnt;
    }
    return false;
}

/* Ensure `fd` has at least `need_sectors` allocated. Updates `fd` in memory
 * and writes `fd` back to `fd_lsn` when segments are added. */
static uint8_t fd_ensure_sectors(os9_rbf_vol_t *vol, uint32_t fd_lsn,
                                 uint8_t fd[OS9_SECTOR_SIZE],
                                 uint32_t need_sectors) {
    uint32_t have = fd_total_allocated_sectors(fd);
    if (have >= need_sectors) {
        return OS9_E_OK;
    }
    if (vol->dev.read_only) {
        return OS9_E_WP;
    }

    uint32_t total_c = vol_total_clusters(vol);
    bool     changed = false;

    while (have < need_sectors) {
        uint32_t deficit = need_sectors - have;
        /* Respect SAS for smoother contiguous growth, without exceeding deficit wildly. */
        uint32_t target_secs = deficit;
        if (target_secs < vol->dd_sas) {
            target_secs = vol->dd_sas;
        }
        uint32_t want_c = (target_secs + (uint32_t)vol->dd_bit - 1u) / (uint32_t)vol->dd_bit;
        if (want_c == 0u) {
            want_c = 1u;
        }

        /* Find last active segment. */
        unsigned seg_idx = 0u;
        while (seg_idx < OS9_FD_MAX_SEGS &&
               os9_be16(&fd[OS9_FD_SEG + seg_idx * OS9_FDSL_S + OS9_FDSL_B]) != 0u) {
            seg_idx++;
        }

        /* Try extending the previous segment contiguously first. */
        if (seg_idx > 0u) {
            uint8_t *prev = &fd[OS9_FD_SEG + (seg_idx - 1u) * OS9_FDSL_S];
            uint32_t p_start = os9_be24(&prev[OS9_FDSL_A]);
            uint16_t p_len   = os9_be16(&prev[OS9_FDSL_B]);
            uint32_t next_lsn = p_start + (uint32_t)p_len;
            if ((next_lsn % (uint32_t)vol->dd_bit) == 0u &&
                (uint32_t)p_len + (uint32_t)vol->dd_bit <= 65535u) {
                uint32_t next_c = next_lsn / (uint32_t)vol->dd_bit;
                uint32_t ext_c  = 0u;
                while (ext_c < want_c && (next_c + ext_c) < total_c &&
                       (uint32_t)p_len + (ext_c + 1u) * (uint32_t)vol->dd_bit <= 65535u) {
                    bool used = true;
                    if (!bitmap_get_cluster(vol, next_c + ext_c, &used) || used) {
                        break;
                    }
                    ext_c++;
                }
                if (ext_c > 0u) {
                    if (!bitmap_set_cluster_range(vol, next_c, ext_c, true)) {
                        return OS9_E_WRITE;
                    }
                    uint32_t add_secs = ext_c * (uint32_t)vol->dd_bit;
                    os9_put_be16(&prev[OS9_FDSL_B], (uint16_t)(p_len + add_secs));
                    have += add_secs;
                    changed = true;
                    continue;
                }
            }
        }

        if (seg_idx >= OS9_FD_MAX_SEGS) {
            if (changed) {
                (void)os9_rbf_write_sector(vol, fd_lsn, fd);
            }
            return OS9_E_SLF;
        }

        uint32_t new_lsn  = 0u;
        uint16_t new_secs = 0u;
        uint8_t  err = bitmap_alloc_clusters(vol, want_c, &new_lsn, &new_secs);
        if (err != OS9_E_OK) {
            if (changed) {
                (void)os9_rbf_write_sector(vol, fd_lsn, fd);
            }
            return err;
        }

        uint8_t *seg = &fd[OS9_FD_SEG + seg_idx * OS9_FDSL_S];
        os9_put_be24(&seg[OS9_FDSL_A], new_lsn);
        os9_put_be16(&seg[OS9_FDSL_B], new_secs);
        have += new_secs;
        changed = true;
    }

    if (changed && !os9_rbf_write_sector(vol, fd_lsn, fd)) {
        return OS9_E_WRITE;
    }
    return OS9_E_OK;
}

/* Shrink `fd` to keep only `keep_sectors`, freeing tail sectors in bitmap. */
static uint8_t fd_truncate_sectors(os9_rbf_vol_t *vol, uint32_t fd_lsn,
                                   uint8_t fd[OS9_SECTOR_SIZE],
                                   uint32_t keep_sectors) {
    if (vol->dev.read_only) {
        return OS9_E_WP;
    }
    /* Round keep_sectors up to cluster boundary so we never partially free a cluster. */
    uint32_t bit = (uint32_t)vol->dd_bit;
    uint32_t keep_aligned = (keep_sectors == 0u) ? 0u
                                                 : ((keep_sectors + bit - 1u) / bit) * bit;

    uint32_t seen = 0u;
    for (unsigned i = 0; i < OS9_FD_MAX_SEGS; i++) {
        uint8_t *seg = &fd[OS9_FD_SEG + i * OS9_FDSL_S];
        uint32_t base = os9_be24(&seg[OS9_FDSL_A]);
        uint16_t cnt  = os9_be16(&seg[OS9_FDSL_B]);
        if (cnt == 0u) {
            break;
        }
        if (seen >= keep_aligned) {
            (void)bitmap_free_sectors(vol, base, cnt);
            os9_put_be24(&seg[OS9_FDSL_A], 0u);
            os9_put_be16(&seg[OS9_FDSL_B], 0u);
        } else if (seen + (uint32_t)cnt > keep_aligned) {
            uint32_t keep_here = keep_aligned - seen;
            uint32_t free_here = (uint32_t)cnt - keep_here;
            (void)bitmap_free_sectors(vol, base + keep_here, free_here);
            os9_put_be16(&seg[OS9_FDSL_B], (uint16_t)keep_here);
        }
        seen += cnt;
    }
    if (!os9_rbf_write_sector(vol, fd_lsn, fd)) {
        return OS9_E_WRITE;
    }
    return OS9_E_OK;
}

/* ---- Low-level file byte I/O on an FD --------------------------------- */

static uint8_t fd_read_bytes(os9_rbf_vol_t *vol, const uint8_t fd[OS9_SECTOR_SIZE],
                             uint32_t pos, uint8_t *dst, uint32_t len) {
    uint8_t  sec[OS9_SECTOR_SIZE];
    uint32_t done = 0u;
    while (done < len) {
        uint32_t cur_pos = pos + done;
        uint32_t log_sec = cur_pos / OS9_SECTOR_SIZE;
        uint32_t sec_off = cur_pos % OS9_SECTOR_SIZE;
        uint32_t chunk   = OS9_SECTOR_SIZE - sec_off;
        if (chunk > len - done) {
            chunk = len - done;
        }
        uint32_t phys = 0u;
        if (!fd_map_sector(fd, log_sec, &phys)) {
            return OS9_E_NES;
        }
        if (!os9_rbf_read_sector(vol, phys, sec)) {
            return OS9_E_READ;
        }
        memcpy(dst + done, sec + sec_off, chunk);
        done += chunk;
    }
    return OS9_E_OK;
}

/* `tail_lsn` is NULL for write-through (directories). Otherwise it names the
 * path's deferred sector: a sector left partly written stays in the cache, and
 * the previous one is written back as soon as the path moves off it. */
static uint8_t fd_write_bytes(os9_rbf_vol_t *vol, uint32_t fd_lsn,
                              uint8_t fd[OS9_SECTOR_SIZE],
                              uint32_t pos, const uint8_t *src, uint32_t len,
                              uint32_t *tail_lsn) {
    if (len == 0u) {
        return OS9_E_OK;
    }
    uint32_t end_pos  = pos + len;
    uint32_t need_sec = (end_pos + OS9_SECTOR_SIZE - 1u) / OS9_SECTOR_SIZE;
    uint8_t  err = fd_ensure_sectors(vol, fd_lsn, fd, need_sec);
    if (err != OS9_E_OK) {
        return err;
    }

    uint8_t  sec[OS9_SECTOR_SIZE];
    uint32_t done = 0u;
    while (done < len) {
        uint32_t cur_pos = pos + done;
        uint32_t log_sec = cur_pos / OS9_SECTOR_SIZE;
        uint32_t sec_off = cur_pos % OS9_SECTOR_SIZE;
        uint32_t chunk   = OS9_SECTOR_SIZE - sec_off;
        if (chunk > len - done) {
            chunk = len - done;
        }
        uint32_t phys = 0u;
        if (!fd_map_sector(fd, log_sec, &phys)) {
            return OS9_E_NES;
        }
        if (chunk < OS9_SECTOR_SIZE) {
            if (!os9_rbf_read_sector(vol, phys, sec)) {
                return OS9_E_READ;
            }
        }
        memcpy(sec + sec_off, src + done, chunk);
        bool defer = (tail_lsn != NULL && sec_off + chunk < OS9_SECTOR_SIZE);
        if (tail_lsn != NULL) {
            uint32_t prev = *tail_lsn;
            *tail_lsn = defer ? phys : 0u;
            if (prev != 0u && prev != phys && !rbf_write_back(vol, prev)) {
                return OS9_E_WRITE;
            }
        }
        if (!(defer ? rbf_defer_sector(vol, phys, sec)
                    : os9_rbf_write_sector(vol, phys, sec))) {
            return OS9_E_WRITE;
        }
        done += chunk;
    }
    return OS9_E_OK;
}

/* ---- Directory Lookup & Mutation -------------------------------------- */

static uint8_t dir_lookup(os9_rbf_vol_t *vol, uint32_t dir_lsn,
                          const char *comp, size_t comp_len,
                          uint32_t *out_fd_lsn, uint32_t *out_entry_off,
                          uint32_t *out_free_off) {
    uint8_t dir_fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, dir_lsn, dir_fd)) {
        return OS9_E_READ;
    }
    if ((dir_fd[OS9_FD_ATT] & OS9_MODE_DIR) == 0u) {
        return OS9_E_PNNF;
    }
    uint32_t dir_size = os9_be32(&dir_fd[OS9_FD_SIZ]);
    uint32_t free_off = UINT32_MAX;

    uint8_t entry[OS9_DIR_SZ];
    for (uint32_t off = 0u; off + OS9_DIR_SZ <= dir_size; off += OS9_DIR_SZ) {
        uint8_t err = fd_read_bytes(vol, dir_fd, off, entry, OS9_DIR_SZ);
        if (err != OS9_E_OK) {
            return err;
        }
        if (entry[0] == 0u) {
            if (free_off == UINT32_MAX) {
                free_off = off;
            }
            continue;
        }
        if (dir_name_equals(entry, comp, comp_len)) {
            if (out_fd_lsn != NULL) {
                *out_fd_lsn = os9_be24(&entry[OS9_DIR_FD]);
            }
            if (out_entry_off != NULL) {
                *out_entry_off = off;
            }
            if (out_free_off != NULL) {
                *out_free_off = free_off;
            }
            return OS9_E_OK;
        }
    }

    if (out_free_off != NULL) {
        *out_free_off = (free_off != UINT32_MAX) ? free_off : dir_size;
    }
    return OS9_E_PNNF;
}

static bool dir_is_empty(os9_rbf_vol_t *vol, uint32_t dir_lsn, uint8_t *out_err) {
    uint8_t dir_fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, dir_lsn, dir_fd)) {
        *out_err = OS9_E_READ;
        return false;
    }
    uint32_t dir_size = os9_be32(&dir_fd[OS9_FD_SIZ]);
    uint8_t  entry[OS9_DIR_SZ];
    for (uint32_t off = 0u; off + OS9_DIR_SZ <= dir_size; off += OS9_DIR_SZ) {
        uint8_t err = fd_read_bytes(vol, dir_fd, off, entry, OS9_DIR_SZ);
        if (err != OS9_E_OK) {
            *out_err = err;
            return false;
        }
        if (entry[0] == 0u) {
            continue;
        }
        if (dir_name_equals(entry, ".", 1u) || dir_name_equals(entry, "..", 2u)) {
            continue;
        }
        *out_err = OS9_E_OK;
        return false;
    }
    *out_err = OS9_E_OK;
    return true;
}

/* Return true if `s[0..len-1]` consists entirely of '.' characters. */
static bool is_all_dots(const char *s, size_t len) {
    if (len == 0u) return false;
    for (size_t i = 0; i < len; i++) {
        if (s[i] != '.') return false;
    }
    return true;
}

/* Walk `rel_path` from `start_dir_lsn`, stopping at the parent directory and
 * returning the final component slice (`*out_leaf`, `*out_leaf_len`).
 * If `rel_path` has no final component (empty or "/"), `*out_leaf_len = 0` and
 * `*out_parent_lsn = start_dir_lsn`.
 * Supports OS-9 RBF multi-dot parent shorthands: "..." = "../..", "...." =
 * "../../..", etc. (N dots = N-1 parent hops; used by Shell+ prompt PWD). */
static uint8_t resolve_parent(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                              const char *rel_path,
                              uint32_t *out_parent_lsn,
                              const char **out_leaf, size_t *out_leaf_len) {
    const char *p = rel_path;
    while (*p == '/') {
        p++;
    }
    uint32_t cur_dir = start_dir_lsn;
    if (*p == '\0') {
        *out_parent_lsn = cur_dir;
        *out_leaf       = p;
        *out_leaf_len   = 0u;
        return OS9_E_OK;
    }

    for (;;) {
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        size_t len = (size_t)(p - start);
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            if (len >= 3u && is_all_dots(start, len)) {
                for (size_t hop = 0u; hop < len - 2u; hop++) {
                    uint32_t next_fd = 0u;
                    uint8_t err = dir_lookup(vol, cur_dir, "..", 2u, &next_fd, NULL, NULL);
                    if (err != OS9_E_OK) {
                        return err;
                    }
                    cur_dir = next_fd;
                }
                *out_parent_lsn = cur_dir;
                *out_leaf       = "..";
                *out_leaf_len   = 2u;
                return OS9_E_OK;
            }
            *out_parent_lsn = cur_dir;
            *out_leaf       = start;
            *out_leaf_len   = len;
            return OS9_E_OK;
        }
        /* Intermediate component: traverse into directory. */
        if (len >= 3u && is_all_dots(start, len)) {
            for (size_t hop = 0u; hop < len - 1u; hop++) {
                uint32_t next_fd = 0u;
                uint8_t err = dir_lookup(vol, cur_dir, "..", 2u, &next_fd, NULL, NULL);
                if (err != OS9_E_OK) {
                    return err;
                }
                cur_dir = next_fd;
            }
            continue;
        }
        if (!valid_os9_filename(start, len)) {
            return OS9_E_BPNAM;
        }
        uint32_t next_fd = 0u;
        uint8_t err = dir_lookup(vol, cur_dir, start, len, &next_fd, NULL, NULL);
        if (err != OS9_E_OK) {
            return err;
        }
        cur_dir = next_fd;
    }
}

static void init_rbf_opts(os9_rbf_path_t *p) {
    memset(p->opts, 0, sizeof(p->opts));
    p->opts[OS9_RBF_DTP] = OS9_DT_RBF;
    p->opts[OS9_RBF_DRV] = p->vol->drive_num;
    p->opts[OS9_RBF_TYP] = 0x80u; /* Hard-disk style / 256 B sectors */
    p->opts[OS9_RBF_DNS] = p->vol->dd_fmt;
    uint32_t tot = p->vol->dd_tot ? p->vol->dd_tot : p->vol->dev.total_sectors;
    uint16_t spt = p->vol->dd_spt;
    if (spt == 0u) {
        if (tot >= 2048u && (tot % 64u) == 0u) {
            spt = 64u;
        } else if (tot >= 1024u && (tot % 32u) == 0u) {
            spt = 32u;
        } else {
            spt = 18u;
        }
    }
    uint8_t  sid = (p->vol->dd_dir != 0u && (p->vol->dd_fmt & 0x01u)) ? 2u : 1u;
    uint32_t cyl32 = tot / ((uint32_t)spt * (uint32_t)sid);
    if (cyl32 > 65535u) {
        cyl32 = 65535u;
    }
    uint16_t cyl = (uint16_t)cyl32;
    os9_put_be16(&p->opts[OS9_RBF_CYL], cyl);
    p->opts[OS9_RBF_SID] = sid;
    p->opts[OS9_RBF_VFY] = 1u;
    os9_put_be16(&p->opts[OS9_RBF_SCT], spt);
    os9_put_be16(&p->opts[OS9_RBF_T0S], spt);
    p->opts[OS9_RBF_ILV] = 1u;
    p->opts[OS9_RBF_SAS] = p->vol->dd_sas;
    p->opts[OS9_RBF_ATT] = p->attr;
    os9_put_be24(&p->opts[OS9_RBF_FD], p->fd_lsn);
    os9_put_be24(&p->opts[OS9_RBF_DFD], p->parent_dir_lsn);
    os9_put_be32(&p->opts[OS9_RBF_DCP], p->dir_entry_off);
}

/* ---- Public Path Operations ------------------------------------------- */

uint8_t os9_rbf_open(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                     const char *rel_path, uint8_t mode,
                     os9_rbf_path_t *out) {
    if (vol == NULL || !vol->mounted || rel_path == NULL || out == NULL) {
        return OS9_E_NOTRDY;
    }
    memset(out, 0, sizeof(*out));
    out->vol  = vol;
    out->mode = mode;

    /* Raw entire-device access: "@" or "/@". */
    const char *rp = rel_path;
    while (*rp == '/') {
        rp++;
    }
    if (rp[0] == '@' && rp[1] == '\0') {
        if ((mode & OS9_MODE_WRITE) && vol->dev.read_only) {
            return OS9_E_WP;
        }
        out->raw_device = true;
        out->fd_lsn     = 0u;
        out->pos        = 0u;
        uint32_t secs   = vol->dd_tot ? vol->dd_tot : vol->dev.total_sectors;
        out->size       = secs * OS9_SECTOR_SIZE;
        out->attr       = OS9_MODE_READ | OS9_MODE_WRITE;
        init_rbf_opts(out);
        return OS9_E_OK;
    }

    if (vol->dd_dir == 0u) {
        return OS9_E_BTYP;
    }

    uint32_t    parent_lsn = start_dir_lsn;
    const char *leaf       = NULL;
    size_t      leaf_len   = 0u;
    uint8_t err = resolve_parent(vol, start_dir_lsn, rel_path,
                                 &parent_lsn, &leaf, &leaf_len);
    if (err != OS9_E_OK) {
        return err;
    }

    uint32_t target_lsn = parent_lsn;
    uint32_t entry_off  = 0u;
    if (leaf_len > 0u) {
        if (!valid_os9_filename(leaf, leaf_len)) {
            return OS9_E_BPNAM;
        }
        err = dir_lookup(vol, parent_lsn, leaf, leaf_len,
                         &target_lsn, &entry_off, NULL);
        if (err != OS9_E_OK) {
            return err;
        }
    }

    uint8_t fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, target_lsn, fd)) {
        return OS9_E_READ;
    }

    bool is_dir   = (fd[OS9_FD_ATT] & OS9_MODE_DIR) != 0u;
    bool want_dir = (mode & OS9_MODE_DIR) != 0u;
    if (is_dir != want_dir) {
        return OS9_E_FNA;
    }
    if ((mode & OS9_MODE_WRITE) && vol->dev.read_only) {
        return OS9_E_WP;
    }

    out->raw_device     = false;
    out->fd_lsn         = target_lsn;
    out->parent_dir_lsn = parent_lsn;
    out->dir_entry_off  = entry_off;
    out->pos            = 0u;
    out->size           = os9_be32(&fd[OS9_FD_SIZ]);
    out->attr           = fd[OS9_FD_ATT];
    out->fd_dirty       = false;
    out->tail_lsn       = 0u;
    init_rbf_opts(out);
    return OS9_E_OK;
}

uint8_t os9_rbf_create(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path, uint8_t mode, uint8_t attr,
                       uint16_t owner, uint32_t init_size,
                       const os9_time_t *now, os9_rbf_path_t *out) {
    if (vol == NULL || !vol->mounted || rel_path == NULL || out == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->dev.read_only) {
        return OS9_E_WP;
    }
    if (vol->dd_dir == 0u) {
        return OS9_E_BTYP;
    }

    uint32_t    parent_lsn = start_dir_lsn;
    const char *leaf       = NULL;
    size_t      leaf_len   = 0u;
    uint8_t err = resolve_parent(vol, start_dir_lsn, rel_path,
                                 &parent_lsn, &leaf, &leaf_len);
    if (err != OS9_E_OK) {
        return err;
    }
    if (!valid_os9_filename(leaf, leaf_len) ||
        (leaf_len == 1u && leaf[0] == '.') ||
        (leaf_len == 2u && leaf[0] == '.' && leaf[1] == '.')) {
        return OS9_E_BPNAM;
    }

    uint32_t existing_lsn = 0u;
    uint32_t free_off     = 0u;
    err = dir_lookup(vol, parent_lsn, leaf, leaf_len,
                     &existing_lsn, NULL, &free_off);
    if (err == OS9_E_OK) {
        return OS9_E_CEF;
    }
    if (err != OS9_E_PNNF) {
        return err;
    }

    /* Allocate FD sector (1 cluster). */
    uint32_t fd_lsn   = 0u;
    uint16_t fd_secs  = 0u;
    err = bitmap_alloc_clusters(vol, 1u, &fd_lsn, &fd_secs);
    if (err != OS9_E_OK) {
        return err;
    }

    uint8_t fd[OS9_SECTOR_SIZE];
    memset(fd, 0, sizeof(fd));
    /* Clear DIR. bit on normal file creation. */
    uint8_t eff_attr = (uint8_t)(attr & ~OS9_MODE_DIR);
    if (eff_attr == 0u) {
        eff_attr = OS9_MODE_READ | OS9_MODE_WRITE;
    }
    fd[OS9_FD_ATT] = eff_attr;
    os9_put_be16(&fd[OS9_FD_OWN], owner);
    stamp_fd_mtime(fd, now);
    stamp_fd_ctime(fd, now);
    fd[OS9_FD_LNK] = 1u;
    os9_put_be32(&fd[OS9_FD_SIZ], 0u);

    if (!os9_rbf_write_sector(vol, fd_lsn, fd)) {
        (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
        return OS9_E_WRITE;
    }

    if (init_size > 0u) {
        uint32_t need_secs = (init_size + OS9_SECTOR_SIZE - 1u) / OS9_SECTOR_SIZE;
        err = fd_ensure_sectors(vol, fd_lsn, fd, need_secs);
        if (err != OS9_E_OK) {
            (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
            return err;
        }
    }

    /* Insert 32-byte entry into parent directory. */
    uint8_t dir_fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, parent_lsn, dir_fd)) {
        (void)fd_truncate_sectors(vol, fd_lsn, fd, 0u);
        (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
        return OS9_E_READ;
    }

    uint8_t entry[OS9_DIR_SZ];
    encode_dir_name(entry, leaf, leaf_len);
    os9_put_be24(&entry[OS9_DIR_FD], fd_lsn);

    err = fd_write_bytes(vol, parent_lsn, dir_fd, free_off, entry, OS9_DIR_SZ, NULL);
    if (err != OS9_E_OK) {
        (void)fd_truncate_sectors(vol, fd_lsn, fd, 0u);
        (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
        return err;
    }

    uint32_t dir_size = os9_be32(&dir_fd[OS9_FD_SIZ]);
    if (free_off + OS9_DIR_SZ > dir_size) {
        os9_put_be32(&dir_fd[OS9_FD_SIZ], free_off + OS9_DIR_SZ);
    }
    stamp_fd_mtime(dir_fd, now);
    if (!os9_rbf_write_sector(vol, parent_lsn, dir_fd)) {
        return OS9_E_WRITE;
    }

    memset(out, 0, sizeof(*out));
    out->vol            = vol;
    out->raw_device     = false;
    out->fd_lsn         = fd_lsn;
    out->parent_dir_lsn = parent_lsn;
    out->dir_entry_off  = free_off;
    out->pos            = 0u;
    out->size           = 0u;
    out->attr           = eff_attr;
    out->mode           = mode;
    out->fd_dirty       = false;
    out->tail_lsn       = 0u;
    init_rbf_opts(out);
    return OS9_E_OK;
}

uint8_t os9_rbf_makdir(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path, uint8_t attr,
                       uint16_t owner, const os9_time_t *now) {
    if (vol == NULL || !vol->mounted || rel_path == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->dev.read_only) {
        return OS9_E_WP;
    }
    if (vol->dd_dir == 0u) {
        return OS9_E_BTYP;
    }

    uint32_t    parent_lsn = start_dir_lsn;
    const char *leaf       = NULL;
    size_t      leaf_len   = 0u;
    uint8_t err = resolve_parent(vol, start_dir_lsn, rel_path,
                                 &parent_lsn, &leaf, &leaf_len);
    if (err != OS9_E_OK) {
        return err;
    }
    if (!valid_os9_filename(leaf, leaf_len) ||
        (leaf_len == 1u && leaf[0] == '.') ||
        (leaf_len == 2u && leaf[0] == '.' && leaf[1] == '.')) {
        return OS9_E_BPNAM;
    }

    uint32_t existing_lsn = 0u;
    uint32_t free_off     = 0u;
    err = dir_lookup(vol, parent_lsn, leaf, leaf_len,
                     &existing_lsn, NULL, &free_off);
    if (err == OS9_E_OK) {
        return OS9_E_CEF;
    }
    if (err != OS9_E_PNNF) {
        return err;
    }

    /* Allocate 1 cluster for new directory FD and 1 cluster for its data sector. */
    uint32_t fd_lsn    = 0u;
    uint16_t fd_secs   = 0u;
    uint32_t data_lsn  = 0u;
    uint16_t data_secs = 0u;
    err = bitmap_alloc_clusters(vol, 1u, &fd_lsn, &fd_secs);
    if (err != OS9_E_OK) {
        return err;
    }
    err = bitmap_alloc_clusters(vol, 1u, &data_lsn, &data_secs);
    if (err != OS9_E_OK) {
        (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
        return err;
    }

    /* Write directory data sector with '..' and '.'. */
    uint8_t sec[OS9_SECTOR_SIZE];
    memset(sec, 0, sizeof(sec));
    encode_dir_name(&sec[0u], "..", 2u);
    os9_put_be24(&sec[OS9_DIR_FD], parent_lsn);
    encode_dir_name(&sec[OS9_DIR_SZ], ".", 1u);
    os9_put_be24(&sec[OS9_DIR_SZ + OS9_DIR_FD], fd_lsn);
    if (!os9_rbf_write_sector(vol, data_lsn, sec)) {
        (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
        (void)bitmap_free_sectors(vol, data_lsn, data_secs);
        return OS9_E_WRITE;
    }

    /* Write new directory FD. */
    memset(sec, 0, sizeof(sec));
    sec[OS9_FD_ATT] = (uint8_t)(attr | OS9_MODE_DIR);
    os9_put_be16(&sec[OS9_FD_OWN], owner);
    stamp_fd_mtime(sec, now);
    stamp_fd_ctime(sec, now);
    sec[OS9_FD_LNK] = 2u;
    os9_put_be32(&sec[OS9_FD_SIZ], 2u * OS9_DIR_SZ);
    os9_put_be24(&sec[OS9_FD_SEG + OS9_FDSL_A], data_lsn);
    os9_put_be16(&sec[OS9_FD_SEG + OS9_FDSL_B], data_secs);
    if (!os9_rbf_write_sector(vol, fd_lsn, sec)) {
        (void)bitmap_free_sectors(vol, fd_lsn, fd_secs);
        (void)bitmap_free_sectors(vol, data_lsn, data_secs);
        return OS9_E_WRITE;
    }

    /* Insert entry into parent directory. */
    uint8_t dir_fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, parent_lsn, dir_fd)) {
        return OS9_E_READ;
    }
    uint8_t entry[OS9_DIR_SZ];
    encode_dir_name(entry, leaf, leaf_len);
    os9_put_be24(&entry[OS9_DIR_FD], fd_lsn);

    err = fd_write_bytes(vol, parent_lsn, dir_fd, free_off, entry, OS9_DIR_SZ, NULL);
    if (err != OS9_E_OK) {
        return err;
    }
    uint32_t dir_size = os9_be32(&dir_fd[OS9_FD_SIZ]);
    if (free_off + OS9_DIR_SZ > dir_size) {
        os9_put_be32(&dir_fd[OS9_FD_SIZ], free_off + OS9_DIR_SZ);
    }
    if (dir_fd[OS9_FD_LNK] < 255u) {
        dir_fd[OS9_FD_LNK]++;
    }
    stamp_fd_mtime(dir_fd, now);
    if (!os9_rbf_write_sector(vol, parent_lsn, dir_fd)) {
        return OS9_E_WRITE;
    }

    os9_rbf_cache_flush_vol(vol);
    return OS9_E_OK;
}

uint8_t os9_rbf_chgdir(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path, uint32_t *out_dir_lsn) {
    if (vol == NULL || !vol->mounted || rel_path == NULL || out_dir_lsn == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->dd_dir == 0u) {
        return OS9_E_BTYP;
    }
    uint32_t    parent_lsn = start_dir_lsn;
    const char *leaf       = NULL;
    size_t      leaf_len   = 0u;
    uint8_t err = resolve_parent(vol, start_dir_lsn, rel_path,
                                 &parent_lsn, &leaf, &leaf_len);
    if (err != OS9_E_OK) {
        return err;
    }
    uint32_t target_lsn = parent_lsn;
    if (leaf_len > 0u) {
        if (!valid_os9_filename(leaf, leaf_len)) {
            return OS9_E_BPNAM;
        }
        err = dir_lookup(vol, parent_lsn, leaf, leaf_len, &target_lsn, NULL, NULL);
        if (err != OS9_E_OK) {
            return err;
        }
    }
    uint8_t fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, target_lsn, fd)) {
        return OS9_E_READ;
    }
    if ((fd[OS9_FD_ATT] & OS9_MODE_DIR) == 0u) {
        return OS9_E_FNA;
    }
    *out_dir_lsn = target_lsn;
    return OS9_E_OK;
}

uint8_t os9_rbf_delete(os9_rbf_vol_t *vol, uint32_t start_dir_lsn,
                       const char *rel_path) {
    if (vol == NULL || !vol->mounted || rel_path == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->dev.read_only) {
        return OS9_E_WP;
    }
    if (vol->dd_dir == 0u) {
        return OS9_E_BTYP;
    }

    uint32_t    parent_lsn = start_dir_lsn;
    const char *leaf       = NULL;
    size_t      leaf_len   = 0u;
    uint8_t err = resolve_parent(vol, start_dir_lsn, rel_path,
                                 &parent_lsn, &leaf, &leaf_len);
    if (err != OS9_E_OK) {
        return err;
    }
    if (!valid_os9_filename(leaf, leaf_len) ||
        (leaf_len == 1u && leaf[0] == '.') ||
        (leaf_len == 2u && leaf[0] == '.' && leaf[1] == '.')) {
        return OS9_E_BPNAM;
    }

    uint32_t target_lsn = 0u;
    uint32_t entry_off  = 0u;
    err = dir_lookup(vol, parent_lsn, leaf, leaf_len,
                     &target_lsn, &entry_off, NULL);
    if (err != OS9_E_OK) {
        return err;
    }

    uint8_t fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, target_lsn, fd)) {
        return OS9_E_READ;
    }
    if ((fd[OS9_FD_ATT] & OS9_MODE_DIR) != 0u) {
        return OS9_E_FNA;
    }

    /* Clear first byte of directory entry in parent directory. */
    uint8_t dir_fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(vol, parent_lsn, dir_fd)) {
        return OS9_E_READ;
    }
    uint8_t zero_entry[OS9_DIR_SZ];
    memset(zero_entry, 0, sizeof(zero_entry));
    err = fd_write_bytes(vol, parent_lsn, dir_fd, entry_off, zero_entry, OS9_DIR_SZ, NULL);
    if (err != OS9_E_OK) {
        return err;
    }

    /* Decrement link count; free segments + FD sector when link count reaches 0. */
    if (fd[OS9_FD_LNK] > 0u) {
        fd[OS9_FD_LNK]--;
    }
    if (fd[OS9_FD_LNK] == 0u) {
        (void)fd_truncate_sectors(vol, target_lsn, fd, 0u);
        (void)bitmap_free_sectors(vol, target_lsn, vol->dd_bit);
    } else {
        (void)os9_rbf_write_sector(vol, target_lsn, fd);
    }

    os9_rbf_cache_flush_vol(vol);
    return OS9_E_OK;
}

uint8_t os9_rbf_seek(os9_rbf_path_t *p, uint32_t pos) {
    if (p == NULL || p->vol == NULL) {
        return OS9_E_BPNUM;
    }
    p->pos = pos;
    return OS9_E_OK;
}

uint8_t os9_rbf_read(os9_rbf_path_t *p, uint8_t *dst, uint16_t req,
                     bool line_mode, uint16_t *out_got) {
    *out_got = 0u;
    if (p == NULL || p->vol == NULL) {
        return OS9_E_BPNUM;
    }
    if (req == 0u) {
        return OS9_E_OK;
    }
    if (p->pos >= p->size) {
        return OS9_E_EOF;
    }

    uint32_t avail = p->size - p->pos;
    uint32_t to_read = (req < avail) ? (uint32_t)req : avail;

    uint8_t fd[OS9_SECTOR_SIZE];
    if (!p->raw_device) {
        if (!os9_rbf_read_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_READ;
        }
    }

    uint8_t  sec[OS9_SECTOR_SIZE];
    uint32_t done = 0u;
    while (done < to_read) {
        uint32_t cur_pos = p->pos + done;
        uint32_t log_sec = cur_pos / OS9_SECTOR_SIZE;
        uint32_t sec_off = cur_pos % OS9_SECTOR_SIZE;
        uint32_t chunk   = OS9_SECTOR_SIZE - sec_off;
        if (chunk > to_read - done) {
            chunk = to_read - done;
        }

        uint32_t phys = log_sec;
        if (!p->raw_device) {
            if (!fd_map_sector(fd, log_sec, &phys)) {
                return OS9_E_NES;
            }
        }
        if (!os9_rbf_read_sector(p->vol, phys, sec)) {
            return OS9_E_READ;
        }

        if (line_mode) {
            for (uint32_t i = 0; i < chunk; i++) {
                uint8_t ch = sec[sec_off + i];
                dst[done++] = ch;
                if (ch == OS9_C_CR) {
                    p->pos += done;
                    *out_got = (uint16_t)done;
                    return OS9_E_OK;
                }
            }
        } else {
            memcpy(dst + done, sec + sec_off, chunk);
            done += chunk;
        }
    }

    p->pos += done;
    *out_got = (uint16_t)done;
    return OS9_E_OK;
}

uint8_t os9_rbf_write(os9_rbf_path_t *p, const uint8_t *src, uint16_t req,
                      bool line_mode, const os9_time_t *now, uint16_t *out_put) {
    *out_put = 0u;
    if (p == NULL || p->vol == NULL) {
        return OS9_E_BPNUM;
    }
    if (p->vol->dev.read_only) {
        return OS9_E_WP;
    }
    if (req == 0u) {
        return OS9_E_OK;
    }

    uint32_t to_write = req;
    if (line_mode) {
        for (uint32_t i = 0; i < req; i++) {
            if (src[i] == OS9_C_CR) {
                to_write = i + 1u;
                break;
            }
        }
    }

    if (p->raw_device) {
        if (p->pos >= p->size) {
            return OS9_E_SECT;
        }
        if (to_write > p->size - p->pos) {
            return OS9_E_SECT;
        }
        uint8_t  sec[OS9_SECTOR_SIZE];
        uint32_t done = 0u;
        while (done < to_write) {
            uint32_t cur_pos = p->pos + done;
            uint32_t lsn     = cur_pos / OS9_SECTOR_SIZE;
            uint32_t sec_off = cur_pos % OS9_SECTOR_SIZE;
            uint32_t chunk   = OS9_SECTOR_SIZE - sec_off;
            if (chunk > to_write - done) {
                chunk = to_write - done;
            }
            if (chunk < OS9_SECTOR_SIZE) {
                if (!os9_rbf_read_sector(p->vol, lsn, sec)) {
                    return OS9_E_READ;
                }
            }
            memcpy(sec + sec_off, src + done, chunk);
            if (!os9_rbf_write_sector(p->vol, lsn, sec)) {
                return OS9_E_WRITE;
            }
            done += chunk;
        }
        p->pos += done;
        *out_put = (uint16_t)done;
        return OS9_E_OK;
    }

    uint8_t fd[OS9_SECTOR_SIZE];
    if (!os9_rbf_read_sector(p->vol, p->fd_lsn, fd)) {
        return OS9_E_READ;
    }

    uint32_t old_tail = p->tail_lsn;
    uint8_t  err = fd_write_bytes(p->vol, p->fd_lsn, fd, p->pos, src, to_write,
                                  &p->tail_lsn);
    if (err != OS9_E_OK) {
        return err;
    }

    p->pos += to_write;
    if (p->pos > p->size) {
        p->size = p->pos;
        os9_put_be32(&fd[OS9_FD_SIZ], p->size);
        p->fd_dirty = true;
    }
    stamp_fd_mtime(fd, now);
    /* Once data reaches the device, so must the size that makes it reachable.
     * A date-only change can wait for the close. */
    bool data_out = (p->tail_lsn == 0u) ||
                    (old_tail != 0u && old_tail != p->tail_lsn);
    if (p->fd_dirty && data_out) {
        if (!os9_rbf_write_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_WRITE;
        }
        p->fd_dirty = false;
    } else if (!rbf_defer_sector(p->vol, p->fd_lsn, fd)) {
        return OS9_E_WRITE;
    }
    *out_put = (uint16_t)to_write;
    return OS9_E_OK;
}

uint8_t os9_rbf_close(os9_rbf_path_t *p, const os9_time_t *now) {
    if (p == NULL || p->vol == NULL) {
        return OS9_E_OK;
    }
    if (p->raw_device && (p->mode & OS9_MODE_WRITE)) {
        /* Raw writes (e.g. format) may have updated LSN 0. */
        (void)os9_rbf_reload_lsn0(p->vol);
    }
    (void)now; /* FD.DAT was stamped by the last write */
    /* Data first, then the FD that describes it. */
    bool ok = (p->tail_lsn == 0u) || rbf_write_back(p->vol, p->tail_lsn);
    p->tail_lsn = 0u;
    p->fd_dirty = false;
    ok = os9_rbf_cache_flush_vol(p->vol) && ok;
    return ok ? OS9_E_OK : OS9_E_WRITE;
}

/* ---- GetStat / SetStat ------------------------------------------------ */

uint8_t os9_rbf_getstt(os9_rbf_path_t *p, os9_proc_t *proc, uint8_t code) {
    switch (code) {
    case OS9_SS_OPT: {
        init_rbf_opts(p);
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < OS9_PD_OPT_SIZE; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), p->opts[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_READY:
        proc->vm.cpu.b = 0u;
        return OS9_E_OK;

    case OS9_SS_SIZE:
        proc->vm.cpu.x = (uint16_t)(p->size >> 16);
        proc->vm.cpu.u = (uint16_t)(p->size & 0xFFFFu);
        return OS9_E_OK;

    case OS9_SS_POS:
        proc->vm.cpu.x = (uint16_t)(p->pos >> 16);
        proc->vm.cpu.u = (uint16_t)(p->pos & 0xFFFFu);
        return OS9_E_OK;

    case OS9_SS_EOF:
        if (p->pos >= p->size) {
            return OS9_E_EOF;
        }
        proc->vm.cpu.b = 0u;
        return OS9_E_OK;

    case OS9_SS_FD: {
        if (p->raw_device) {
            return OS9_E_UNKSVC;
        }
        uint8_t fd[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_READ;
        }
        uint16_t count = proc->vm.cpu.y;
        if (count > OS9_SECTOR_SIZE) {
            count = OS9_SECTOR_SIZE;
        }
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < count; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), fd[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_FDINF: {
        /* Verified from level1/modules/rbf.asm:1578-1585:
         * Y high byte = LSN[23:16], U = LSN[15:0], Y low byte = length. */
        uint32_t lsn = ((uint32_t)(proc->vm.cpu.y >> 8) << 16) | (uint32_t)proc->vm.cpu.u;
        uint16_t len = (uint16_t)(proc->vm.cpu.y & 0xFFu);
        uint8_t  sec[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(p->vol, lsn, sec)) {
            return OS9_E_READ;
        }
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < len; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), sec[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_DSIZE: {
        /* Return disk size in sectors (A=LSN[23:16], X=LSN[15:0]). */
        uint32_t secs = p->vol->dd_tot ? p->vol->dd_tot : p->vol->dev.total_sectors;
        proc->vm.cpu.a = (uint8_t)((secs >> 16) & 0xFFu);
        proc->vm.cpu.x = (uint16_t)(secs & 0xFFFFu);
        return OS9_E_OK;
    }

    case OS9_SS_VARSECT:
        /* 256-byte sector size indicator (0 = 256 B). */
        proc->vm.cpu.b = 0u;
        return OS9_E_OK;

    default:
        return OS9_E_UNKSVC;
    }
}

uint8_t os9_rbf_setstt(os9_rbf_path_t *p, os9_proc_t *proc, uint8_t code,
                       const os9_time_t *now) {
    switch (code) {
    case OS9_SS_OPT: {
        /* Copy PD.STP..PD.SAS (offsets 2..14, skipping PD.DTP and PD.DRV). */
        uint16_t src = proc->vm.cpu.x;
        for (uint16_t i = OS9_RBF_STP; i < OS9_RBF_TFM; i++) {
            uint8_t b = 0;
            if (!os9_vm_read8(&proc->vm, (uint16_t)(src + i), &b)) {
                return OS9_E_READ;
            }
            p->opts[i] = b;
        }
        return OS9_E_OK;
    }

    case OS9_SS_SIZE: {
        if (p->raw_device) {
            return OS9_E_UNKSVC;
        }
        if ((p->mode & OS9_MODE_WRITE) == 0u) {
            return OS9_E_BMODE;
        }
        if (p->vol->dev.read_only) {
            return OS9_E_WP;
        }
        uint32_t new_size = ((uint32_t)proc->vm.cpu.x << 16) | (uint32_t)proc->vm.cpu.u;
        uint8_t  fd[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_READ;
        }
        uint32_t need_secs = (new_size + OS9_SECTOR_SIZE - 1u) / OS9_SECTOR_SIZE;
        uint8_t  err;
        if (new_size >= p->size) {
            err = fd_ensure_sectors(p->vol, p->fd_lsn, fd, need_secs);
        } else {
            err = fd_truncate_sectors(p->vol, p->fd_lsn, fd, need_secs);
        }
        if (err != OS9_E_OK) {
            return err;
        }
        p->size = new_size;
        os9_put_be32(&fd[OS9_FD_SIZ], new_size);
        stamp_fd_mtime(fd, now);
        if (!os9_rbf_write_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_WRITE;
        }
        p->fd_dirty = false;
        return OS9_E_OK;
    }

    case OS9_SS_FD: {
        /* Verified from level1/modules/rbf.asm:1658-1688:
         * Updates FD.ATT (always); if WRITE., also updates FD.DAT, FD.Creat,
         * and (if user_id == 0) FD.OWN. */
        if (p->raw_device) {
            return OS9_E_UNKSVC;
        }
        if (p->vol->dev.read_only) {
            return OS9_E_WP;
        }
        uint8_t fd[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_READ;
        }
        uint16_t src = proc->vm.cpu.x;
        uint8_t  b = 0;
        if ((p->mode & OS9_MODE_WRITE) != 0u) {
            if (proc->user_id == 0u) {
                for (uint16_t i = 0; i < 2u; i++) {
                    if (os9_vm_read8(&proc->vm, (uint16_t)(src + OS9_FD_OWN + i), &b)) {
                        fd[OS9_FD_OWN + i] = b;
                    }
                }
            }
            for (uint16_t i = 0; i < 5u; i++) {
                if (os9_vm_read8(&proc->vm, (uint16_t)(src + OS9_FD_DAT + i), &b)) {
                    fd[OS9_FD_DAT + i] = b;
                }
            }
            for (uint16_t i = 0; i < 3u; i++) {
                if (os9_vm_read8(&proc->vm, (uint16_t)(src + OS9_FD_CREAT + i), &b)) {
                    fd[OS9_FD_CREAT + i] = b;
                }
            }
        }
        if (os9_vm_read8(&proc->vm, (uint16_t)(src + OS9_FD_ATT), &b)) {
            /* Preserve DIR bit safety on SS.FD. */
            fd[OS9_FD_ATT] = (uint8_t)((fd[OS9_FD_ATT] & OS9_MODE_DIR) | (b & ~OS9_MODE_DIR));
            p->attr = fd[OS9_FD_ATT];
        }
        if (!os9_rbf_write_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_WRITE;
        }
        return OS9_E_OK;
    }

    case OS9_SS_ATTR: {
        if (p->raw_device) {
            return OS9_E_UNKSVC;
        }
        if (p->vol->dev.read_only) {
            return OS9_E_WP;
        }
        uint8_t fd[OS9_SECTOR_SIZE];
        if (!os9_rbf_read_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_READ;
        }
        uint16_t owner = os9_be16(&fd[OS9_FD_OWN]);
        if (proc->user_id != 0u && proc->user_id != owner) {
            return OS9_E_FNA;
        }
        uint8_t new_att = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        if (((new_att ^ fd[OS9_FD_ATT]) & OS9_MODE_DIR) != 0u) {
            if ((new_att & OS9_MODE_DIR) != 0u) {
                return OS9_E_DNE;
            }
            if (p->fd_lsn == p->vol->dd_dir) {
                return OS9_E_FNA;
            }
            uint8_t err = OS9_E_OK;
            if (!dir_is_empty(p->vol, p->fd_lsn, &err)) {
                return (err != OS9_E_OK) ? err : OS9_E_DNE;
            }
        }
        fd[OS9_FD_ATT] = new_att;
        p->attr = new_att;
        if (!os9_rbf_write_sector(p->vol, p->fd_lsn, fd)) {
            return OS9_E_WRITE;
        }
        return OS9_E_OK;
    }

    case OS9_SS_WTRK:
        /* RAM/image-backed RBF devices require no low-level track formatting. */
        if (p->vol->dev.read_only) {
            return OS9_E_WP;
        }
        return OS9_E_OK;

    case OS9_SS_RESET:
    case OS9_SS_LOCK:
    case OS9_SS_TICKS:
    case OS9_SS_RSBIT:
    case OS9_SS_FSIG:
        return OS9_E_OK;

    default:
        return OS9_E_UNKSVC;
    }
}

static bool r0_validate_mounted(os9_rbf_vol_t *vol, uint32_t max_sectors) {
    if (!vol->mounted || vol->dd_tot == 0u || vol->dd_tot > max_sectors) {
        return false;
    }
    uint32_t chk_dir = 0u;
    return os9_rbf_chgdir(vol, vol->dd_dir, "", &chk_dir) == OS9_E_OK;
}

os9_r0_boot_result_t os9_rbf_ramdisk_boot(
    os9_rbf_vol_t *vol, os9_rbf_cache_t *cache,
    uint8_t vol_id, uint8_t drive_num, const os9_block_dev_t *bdev,
    bool try_preserve, const os9_r0_preload_src_t *preload,
    const os9_time_t *now, bool *out_preload_oversize, uint8_t *out_err) {
    if (out_preload_oversize != NULL) *out_preload_oversize = false;
    if (out_err != NULL) *out_err = OS9_E_OK;
    if (vol == NULL || cache == NULL || bdev == NULL || bdev->total_sectors < 4u) {
        if (out_err != NULL) *out_err = OS9_E_ILLARG;
        return OS9_R0_FAILED;
    }

    if (try_preserve) {
        if (os9_rbf_mount(vol, cache, vol_id, drive_num, bdev) == OS9_E_OK &&
            r0_validate_mounted(vol, bdev->total_sectors)) {
            return OS9_R0_PRESERVED;
        }
        os9_rbf_unmount(vol);
    }

    if (preload != NULL && preload->read_sectors != NULL &&
        preload->chunk_buf != NULL && preload->chunk_secs > 0u) {
        if (preload->total_sectors > bdev->total_sectors) {
            if (out_preload_oversize != NULL) *out_preload_oversize = true;
        } else if (preload->total_sectors >= 4u) {
            bool copy_ok = true;
            for (uint32_t s = 0u; s < preload->total_sectors; ) {
                uint32_t n = preload->total_sectors - s;
                if (n > preload->chunk_secs) n = preload->chunk_secs;
                if (!preload->read_sectors(preload->ctx, s, n, preload->chunk_buf)) {
                    copy_ok = false;
                    break;
                }
                for (uint32_t i = 0u; i < n; i++) {
                    if (bdev->write_sector == NULL ||
                        !bdev->write_sector(bdev->ctx, s + i,
                                            preload->chunk_buf + (size_t)i * OS9_SECTOR_SIZE)) {
                        copy_ok = false;
                        break;
                    }
                }
                if (!copy_ok) break;
                s += n;
            }
            if (copy_ok &&
                os9_rbf_mount(vol, cache, vol_id, drive_num, bdev) == OS9_E_OK &&
                r0_validate_mounted(vol, bdev->total_sectors)) {
                return OS9_R0_PRELOADED;
            }
            os9_rbf_unmount(vol);
        }
    }

    uint8_t ferr = os9_rbf_format(vol, cache, vol_id, drive_num, bdev,
                                  1u, "RAMDISK", now);
    if (out_err != NULL) *out_err = ferr;
    if (ferr == OS9_E_OK) {
        return OS9_R0_FORMATTED;
    }
    os9_rbf_unmount(vol);
    return OS9_R0_FAILED;
}
