/* fm_pcf.c — Native ARM OS-9 Level 2 PCF (PC FAT / HostFS File Manager).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 */
#include "fm_pcf.h"

#include <string.h>

#include "os9_wifi.h"

/* ---- Internal helpers ------------------------------------------------- */

static uint8_t to_upper_ascii(uint8_t c) {
    if (c >= 'a' && c <= 'z') {
        return (uint8_t)(c - ('a' - 'A'));
    }
    return c;
}

static bool ascii_ieq(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (to_upper_ascii((uint8_t)*a) != to_upper_ascii((uint8_t)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* Deterministic non-zero 24-bit synthetic FD ID from normalized path.
 * Root ("") always maps to 1; all other paths map to 2..0xFFFFFF. */
static uint32_t pcf_path_id(const char *norm_path) {
    if (norm_path == NULL || norm_path[0] == '\0') {
        return 1u;
    }
    uint32_t h = 2166136261u; /* FNV-1a 32-bit offset basis */
    for (const char *p = norm_path; *p != '\0'; p++) {
        h ^= (uint32_t)to_upper_ascii((uint8_t)*p);
        h *= 16777619u;
    }
    uint32_t id = (h ^ (h >> 24)) & 0x00FFFFFFu;
    if (id < 2u) {
        id += 2u;
    }
    return id;
}

static void encode_dir_name(uint8_t out[OS9_DIR_SZ], const char *name) {
    memset(out, 0, OS9_DIR_SZ);
    size_t len = strlen(name);
    if (len == 0u) {
        return;
    }
    if (len > OS9_DIR_NM_MAX) {
        len = OS9_DIR_NM_MAX;
    }
    for (size_t i = 0; i < len; i++) {
        out[i] = (uint8_t)name[i] & 0x7Fu;
    }
    out[len - 1u] |= 0x80u;
}

static uint8_t stat_to_os9_attr(const os9_pcf_vol_t *vol,
                                const os9_hostfs_stat_t *st) {
    uint8_t att = OS9_MODE_READ | OS9_MODE_EXEC | OS9_MODE_PREAD | OS9_MODE_PEXEC;
    if (!vol->ops.read_only && !st->read_only) {
        att |= OS9_MODE_WRITE | OS9_MODE_PWRIT;
    }
    if (st->is_dir) {
        att |= OS9_MODE_DIR;
    }
    return att;
}

static void build_synth_fd(const os9_pcf_vol_t *vol,
                           const os9_hostfs_stat_t *st,
                           uint8_t fd[OS9_SECTOR_SIZE]) {
    memset(fd, 0, OS9_SECTOR_SIZE);
    fd[OS9_FD_ATT] = stat_to_os9_attr(vol, st);
    os9_put_be16(&fd[OS9_FD_OWN], 0u);

    uint8_t yr = st->mtime.month ? st->mtime.year : 126u;
    uint8_t mo = st->mtime.month ? st->mtime.month : 1u;
    uint8_t dy = st->mtime.day ? st->mtime.day : 1u;
    fd[OS9_FD_DAT + 0u] = yr;
    fd[OS9_FD_DAT + 1u] = mo;
    fd[OS9_FD_DAT + 2u] = dy;
    fd[OS9_FD_DAT + 3u] = st->mtime.hour;
    fd[OS9_FD_DAT + 4u] = st->mtime.min;

    fd[OS9_FD_LNK] = st->is_dir ? 2u : 1u;
    os9_put_be32(&fd[OS9_FD_SIZ], st->is_dir ? (2u * OS9_DIR_SZ) : st->size);

    fd[OS9_FD_CREAT + 0u] = yr;
    fd[OS9_FD_CREAT + 1u] = mo;
    fd[OS9_FD_CREAT + 2u] = dy;
}

static void fdinf_cache_put(os9_pcf_vol_t *vol, uint32_t id,
                            const os9_hostfs_stat_t *st) {
    for (unsigned i = 0; i < OS9_PCF_FDINF_CACHE; i++) {
        if (vol->fdinf[i].id == id) {
            vol->fdinf[i].st = *st;
            return;
        }
    }
    uint32_t slot = vol->fdinf_next % OS9_PCF_FDINF_CACHE;
    vol->fdinf_next++;
    vol->fdinf[slot].id = id;
    vol->fdinf[slot].st = *st;
}

static bool fdinf_cache_get(const os9_pcf_vol_t *vol, uint32_t id,
                            os9_hostfs_stat_t *out) {
    for (unsigned i = 0; i < OS9_PCF_FDINF_CACHE; i++) {
        if (vol->fdinf[i].id == id) {
            *out = vol->fdinf[i].st;
            return true;
        }
    }
    return false;
}

static void pcf_parent_path(const char *norm, char out[OS9_PCF_PATH_MAX]) {
    if (norm == NULL || norm[0] == '\0') {
        out[0] = '\0';
        return;
    }
    const char *slash = strrchr(norm, '/');
    if (slash == NULL) {
        out[0] = '\0';
        return;
    }
    size_t len = (size_t)(slash - norm);
    if (len >= OS9_PCF_PATH_MAX) {
        len = OS9_PCF_PATH_MAX - 1u;
    }
    memcpy(out, norm, len);
    out[len] = '\0';
}

/* Combine base directory (`start_dir_id`) + `rel_path` into a clean normalized
 * relative path without leading/trailing slashes, resolving '.' and '..'. */
static uint8_t pcf_resolve_path(const os9_pcf_vol_t *vol,
                                uint32_t start_dir_id,
                                const char *rel_path,
                                char out[OS9_PCF_PATH_MAX]) {
    if (vol == NULL || !vol->mounted || rel_path == NULL) {
        return OS9_E_NOTRDY;
    }

    size_t out_len = 0u;
    out[0] = '\0';

    if (start_dir_id > 0u && start_dir_id < OS9_PCF_MAX_DIRS &&
        vol->dirs[start_dir_id].in_use) {
        out_len = strlen(vol->dirs[start_dir_id].path);
        if (out_len >= OS9_PCF_PATH_MAX) {
            return OS9_E_BPNAM;
        }
        memcpy(out, vol->dirs[start_dir_id].path, out_len + 1u);
    }

    const char *p = rel_path;
    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != '/') {
            if ((uint8_t)*p < 0x20u || *p == '\\') {
                return OS9_E_BPNAM;
            }
            p++;
        }
        size_t clen = (size_t)(p - start);
        bool all_dots = (clen > 0u);
        for (size_t i = 0u; i < clen; i++) {
            if (start[i] != '.') {
                all_dots = false;
                break;
            }
        }
        if (all_dots) {
            /* OS-9 dot shorthand: "." = cur, ".." = parent, "..." = ../.., etc. */
            for (size_t hop = 1u; hop < clen; hop++) {
                if (out_len > 0u) {
                    while (out_len > 0u && out[out_len - 1u] != '/') {
                        out_len--;
                    }
                    if (out_len > 0u && out[out_len - 1u] == '/') {
                        out_len--;
                    }
                    out[out_len] = '\0';
                }
            }
            continue;
        }
        if (clen > OS9_DIR_NM_MAX) {
            return OS9_E_BPNAM;
        }
        size_t need = out_len + (out_len > 0u ? 1u : 0u) + clen;
        if (need >= OS9_PCF_PATH_MAX) {
            return OS9_E_BPNAM;
        }
        if (out_len > 0u) {
            out[out_len++] = '/';
        }
        memcpy(out + out_len, start, clen);
        out_len += clen;
        out[out_len] = '\0';
    }
    /* The Wi-Fi password: to a program, there is no such file. */
    return os9_wifi_is_secret(out) ? OS9_E_PNNF : OS9_E_OK;
}

static uint32_t pcf_intern_dir(os9_pcf_vol_t *vol, const char *norm_path) {
    if (norm_path[0] == '\0') {
        return 0u;
    }
    for (unsigned i = 1u; i < OS9_PCF_MAX_DIRS; i++) {
        if (vol->dirs[i].in_use && ascii_ieq(vol->dirs[i].path, norm_path)) {
            vol->dirs[i].stamp = ++vol->dir_clock;
            return i;
        }
    }
    unsigned best = 1u;
    uint32_t best_stamp = UINT32_MAX;
    for (unsigned i = 1u; i < OS9_PCF_MAX_DIRS; i++) {
        if (!vol->dirs[i].in_use) {
            best = i;
            break;
        }
        if (vol->dirs[i].stamp < best_stamp) {
            best_stamp = vol->dirs[i].stamp;
            best = i;
        }
    }
    vol->dirs[best].in_use = true;
    vol->dirs[best].stamp  = ++vol->dir_clock;
    size_t len = strlen(norm_path);
    if (len >= OS9_PCF_PATH_MAX) {
        len = OS9_PCF_PATH_MAX - 1u;
    }
    memcpy(vol->dirs[best].path, norm_path, len);
    vol->dirs[best].path[len] = '\0';
    return best;
}

static void init_pcf_opts(os9_pcf_path_t *p) {
    memset(p->opts, 0, sizeof(p->opts));
    p->opts[OS9_RBF_DTP] = OS9_DT_PCF;
    p->opts[OS9_RBF_DRV] = 0u;
    p->opts[OS9_RBF_ATT] = p->attr;
    os9_put_be24(&p->opts[OS9_RBF_FD], p->self_id);
    os9_put_be24(&p->opts[OS9_RBF_DFD], p->parent_id);
}

static bool pcf_dir_is_empty(os9_pcf_vol_t *vol, const char *norm_path,
                             uint8_t *out_err) {
    *out_err = OS9_E_OK;
    int dh = -1;
    uint8_t err = vol->ops.dir_open(vol->ops.ctx, norm_path, &dh);
    if (err != OS9_E_OK) {
        *out_err = err;
        return false;
    }
    os9_hostfs_dirent_t ent;
    err = vol->ops.dir_next(vol->ops.ctx, dh, &ent);
    (void)vol->ops.dir_close(vol->ops.ctx, dh);
    if (err == OS9_E_EOF) {
        return true;
    }
    if (err != OS9_E_OK) {
        *out_err = err;
    }
    return false;
}

/* ---- Mount / Unmount -------------------------------------------------- */

uint8_t os9_pcf_mount(os9_pcf_vol_t *vol, const os9_hostfs_ops_t *ops) {
    if (vol == NULL || ops == NULL || ops->stat == NULL ||
        ops->file_open == NULL || ops->file_read == NULL ||
        ops->file_close == NULL || ops->dir_open == NULL ||
        ops->dir_next == NULL || ops->dir_close == NULL) {
        return OS9_E_NOTRDY;
    }
    memset(vol, 0, sizeof(*vol));
    vol->ops           = *ops;
    vol->mounted       = true;
    vol->dirs[0].in_use = true;
    vol->dirs[0].path[0] = '\0';
    return OS9_E_OK;
}

void os9_pcf_unmount(os9_pcf_vol_t *vol) {
    if (vol == NULL) {
        return;
    }
    vol->mounted = false;
}

/* ---- Path Operations -------------------------------------------------- */

uint8_t os9_pcf_open(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                     const char *rel_path, uint8_t mode,
                     os9_pcf_path_t *out) {
    if (vol == NULL || !vol->mounted || rel_path == NULL || out == NULL) {
        return OS9_E_NOTRDY;
    }
    /* Raw '@' device access is not supported on FAT32/PCF. */
    if (rel_path[0] == '@' && rel_path[1] == '\0') {
        return OS9_E_BTYP;
    }

    char norm[OS9_PCF_PATH_MAX];
    uint8_t err = pcf_resolve_path(vol, start_dir_id, rel_path, norm);
    if (err != OS9_E_OK) {
        return err;
    }

    os9_hostfs_stat_t st;
    memset(&st, 0, sizeof(st));
    err = vol->ops.stat(vol->ops.ctx, norm, &st);
    if (err != OS9_E_OK) {
        return err;
    }

    bool want_dir = (mode & OS9_MODE_DIR) != 0u;
    if (st.is_dir != want_dir) {
        return OS9_E_FNA;
    }
    if ((mode & OS9_MODE_WRITE) != 0u && (vol->ops.read_only || st.read_only)) {
        return OS9_E_WP;
    }

    memset(out, 0, sizeof(*out));
    out->vol       = vol;
    out->is_dir    = st.is_dir;
    out->handle    = -1;
    out->mode      = mode;
    out->st        = st;
    out->attr      = stat_to_os9_attr(vol, &st);
    out->pos       = 0u;
    out->size      = st.is_dir ? (2u * OS9_DIR_SZ) : st.size;
    out->self_id   = pcf_path_id(norm);
    char parent[OS9_PCF_PATH_MAX];
    pcf_parent_path(norm, parent);
    out->parent_id = pcf_path_id(parent);
    memcpy(out->path, norm, sizeof(out->path));

    if (st.is_dir) {
        err = vol->ops.dir_open(vol->ops.ctx, norm, &out->handle);
        if (err != OS9_E_OK) {
            return err;
        }
        out->dir_cur_idx     = UINT32_MAX;
        out->dir_stream_next = 2u;
        out->dir_eof         = false;
        fdinf_cache_put(vol, out->self_id, &st);
    } else {
        bool want_write = (mode & OS9_MODE_WRITE) != 0u;
        os9_hostfs_stat_t open_st;
        memset(&open_st, 0, sizeof(open_st));
        err = vol->ops.file_open(vol->ops.ctx, norm, want_write, false,
                                 &out->handle, &open_st);
        if (err != OS9_E_OK) {
            return err;
        }
        out->st   = open_st;
        out->size = open_st.size;
        fdinf_cache_put(vol, out->self_id, &open_st);
    }

    init_pcf_opts(out);
    return OS9_E_OK;
}

uint8_t os9_pcf_create(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path, uint8_t mode, uint8_t attr,
                       os9_pcf_path_t *out) {
    (void)attr;
    if (vol == NULL || !vol->mounted || rel_path == NULL || out == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->ops.read_only || vol->ops.file_open == NULL) {
        return OS9_E_WP;
    }

    char norm[OS9_PCF_PATH_MAX];
    uint8_t err = pcf_resolve_path(vol, start_dir_id, rel_path, norm);
    if (err != OS9_E_OK) {
        return err;
    }
    if (norm[0] == '\0') {
        return OS9_E_BPNAM;
    }

    int handle = -1;
    os9_hostfs_stat_t st;
    memset(&st, 0, sizeof(st));
    err = vol->ops.file_open(vol->ops.ctx, norm, true, true, &handle, &st);
    if (err != OS9_E_OK) {
        return err;
    }

    memset(out, 0, sizeof(*out));
    out->vol       = vol;
    out->is_dir    = false;
    out->handle    = handle;
    out->mode      = mode;
    out->st        = st;
    out->attr      = stat_to_os9_attr(vol, &st);
    out->pos       = 0u;
    out->size      = 0u;
    out->self_id   = pcf_path_id(norm);
    char parent[OS9_PCF_PATH_MAX];
    pcf_parent_path(norm, parent);
    out->parent_id = pcf_path_id(parent);
    memcpy(out->path, norm, sizeof(out->path));

    fdinf_cache_put(vol, out->self_id, &st);
    init_pcf_opts(out);
    return OS9_E_OK;
}

uint8_t os9_pcf_makdir(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path) {
    if (vol == NULL || !vol->mounted || rel_path == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->ops.read_only || vol->ops.mkdir == NULL) {
        return OS9_E_WP;
    }
    char norm[OS9_PCF_PATH_MAX];
    uint8_t err = pcf_resolve_path(vol, start_dir_id, rel_path, norm);
    if (err != OS9_E_OK) {
        return err;
    }
    if (norm[0] == '\0') {
        return OS9_E_CEF;
    }
    return vol->ops.mkdir(vol->ops.ctx, norm);
}

uint8_t os9_pcf_chgdir(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path, uint32_t *out_dir_id) {
    if (vol == NULL || !vol->mounted || rel_path == NULL || out_dir_id == NULL) {
        return OS9_E_NOTRDY;
    }
    char norm[OS9_PCF_PATH_MAX];
    uint8_t err = pcf_resolve_path(vol, start_dir_id, rel_path, norm);
    if (err != OS9_E_OK) {
        return err;
    }

    os9_hostfs_stat_t st;
    memset(&st, 0, sizeof(st));
    err = vol->ops.stat(vol->ops.ctx, norm, &st);
    if (err != OS9_E_OK) {
        return err;
    }
    if (!st.is_dir) {
        return OS9_E_FNA;
    }

    *out_dir_id = pcf_intern_dir(vol, norm);
    return OS9_E_OK;
}

uint8_t os9_pcf_delete(os9_pcf_vol_t *vol, uint32_t start_dir_id,
                       const char *rel_path) {
    if (vol == NULL || !vol->mounted || rel_path == NULL) {
        return OS9_E_NOTRDY;
    }
    if (vol->ops.read_only || vol->ops.unlink == NULL) {
        return OS9_E_WP;
    }
    char norm[OS9_PCF_PATH_MAX];
    uint8_t err = pcf_resolve_path(vol, start_dir_id, rel_path, norm);
    if (err != OS9_E_OK) {
        return err;
    }
    if (norm[0] == '\0') {
        return OS9_E_FNA;
    }

    os9_hostfs_stat_t st;
    memset(&st, 0, sizeof(st));
    err = vol->ops.stat(vol->ops.ctx, norm, &st);
    if (err != OS9_E_OK) {
        return err;
    }
    if (st.is_dir) {
        if (vol->ops.rmdir == NULL) {
            return OS9_E_FNA;
        }
        uint8_t chk_err = OS9_E_OK;
        if (!pcf_dir_is_empty(vol, norm, &chk_err)) {
            return (chk_err != OS9_E_OK) ? chk_err : OS9_E_DNE;
        }
        return vol->ops.rmdir(vol->ops.ctx, norm);
    }
    return vol->ops.unlink(vol->ops.ctx, norm);
}

uint8_t os9_pcf_seek(os9_pcf_path_t *p, uint32_t pos) {
    if (p == NULL || p->vol == NULL) {
        return OS9_E_BPNUM;
    }
    p->pos = pos;
    if (p->is_dir) {
        uint32_t target_idx = pos / OS9_DIR_SZ;
        if (target_idx < p->dir_stream_next) {
            p->dir_eof = false;
        }
    }
    return OS9_E_OK;
}

/* Populate `p->dir_rec` with synthetic 32-byte OS-9 directory record `want_idx`.
 * Returns OS9_E_OK on success, OS9_E_EOF when past end of directory. */
static uint8_t pcf_load_dir_record(os9_pcf_path_t *p, uint32_t want_idx) {
    if (want_idx == p->dir_cur_idx) {
        return OS9_E_OK;
    }
    os9_pcf_vol_t *vol = p->vol;

    if (want_idx == 0u) {
        encode_dir_name(p->dir_rec, "..");
        os9_put_be24(&p->dir_rec[OS9_DIR_FD], p->parent_id);
        p->dir_cur_idx = 0u;
        char parent[OS9_PCF_PATH_MAX];
        pcf_parent_path(p->path, parent);
        os9_hostfs_stat_t pst;
        memset(&pst, 0, sizeof(pst));
        if (vol->ops.stat(vol->ops.ctx, parent, &pst) == OS9_E_OK) {
            fdinf_cache_put(vol, p->parent_id, &pst);
        } else {
            fdinf_cache_put(vol, p->parent_id, &p->st);
        }
        return OS9_E_OK;
    }

    if (want_idx == 1u) {
        encode_dir_name(p->dir_rec, ".");
        os9_put_be24(&p->dir_rec[OS9_DIR_FD], p->self_id);
        p->dir_cur_idx = 1u;
        fdinf_cache_put(vol, p->self_id, &p->st);
        return OS9_E_OK;
    }

    /* Stream entries >= 2 from backend directory handle. */
    if (want_idx < p->dir_stream_next) {
        if (vol->ops.dir_rewind == NULL) {
            return OS9_E_SEEK;
        }
        uint8_t err = vol->ops.dir_rewind(vol->ops.ctx, p->handle);
        if (err != OS9_E_OK) {
            return err;
        }
        p->dir_stream_next = 2u;
        p->dir_eof         = false;
    }

    if (p->dir_eof) {
        return OS9_E_EOF;
    }

    while (p->dir_stream_next <= want_idx) {
        os9_hostfs_dirent_t ent;
        memset(&ent, 0, sizeof(ent));
        uint8_t err = vol->ops.dir_next(vol->ops.ctx, p->handle, &ent);
        if (err == OS9_E_EOF) {
            p->dir_eof = true;
            return OS9_E_EOF;
        }
        if (err != OS9_E_OK) {
            return err;
        }

        /* Build normalized child path for deterministic 24-bit ID. */
        char child_path[OS9_PCF_PATH_MAX];
        size_t plen = strlen(p->path);
        size_t nlen = strlen(ent.name);
        if (plen == 0u) {
            if (nlen >= OS9_PCF_PATH_MAX) nlen = OS9_PCF_PATH_MAX - 1u;
            memcpy(child_path, ent.name, nlen);
            child_path[nlen] = '\0';
        } else if (plen + 1u + nlen < OS9_PCF_PATH_MAX) {
            memcpy(child_path, p->path, plen);
            child_path[plen] = '/';
            memcpy(child_path + plen + 1u, ent.name, nlen + 1u);
        } else {
            memcpy(child_path, ent.name, (nlen < OS9_PCF_PATH_MAX) ? nlen : (OS9_PCF_PATH_MAX - 1u));
            child_path[(nlen < OS9_PCF_PATH_MAX) ? nlen : (OS9_PCF_PATH_MAX - 1u)] = '\0';
        }

        if (os9_wifi_is_secret(child_path)) {
            continue;
        }

        uint32_t cid = pcf_path_id(child_path);
        fdinf_cache_put(vol, cid, &ent.st);

        if (p->dir_stream_next == want_idx) {
            encode_dir_name(p->dir_rec, ent.name);
            os9_put_be24(&p->dir_rec[OS9_DIR_FD], cid);
            p->dir_cur_idx = want_idx;
        }
        p->dir_stream_next++;
    }

    return OS9_E_OK;
}

uint8_t os9_pcf_read(os9_pcf_path_t *p, uint8_t *dst, uint16_t req,
                     bool line_mode, uint16_t *out_got) {
    *out_got = 0u;
    if (p == NULL || p->vol == NULL || p->handle < 0) {
        return OS9_E_BPNUM;
    }
    if (req == 0u) {
        return OS9_E_OK;
    }

    if (p->is_dir) {
        uint16_t done = 0u;
        while (done < req) {
            uint32_t idx = p->pos / OS9_DIR_SZ;
            uint32_t off = p->pos % OS9_DIR_SZ;
            uint8_t  err = pcf_load_dir_record(p, idx);
            if (err == OS9_E_EOF) {
                if (done == 0u) {
                    return OS9_E_EOF;
                }
                break;
            }
            if (err != OS9_E_OK) {
                return err;
            }
            uint16_t chunk = (uint16_t)(OS9_DIR_SZ - off);
            if (chunk > (uint16_t)(req - done)) {
                chunk = (uint16_t)(req - done);
            }
            memcpy(dst + done, p->dir_rec + off, chunk);
            done   = (uint16_t)(done + chunk);
            p->pos += chunk;
        }
        *out_got = done;
        return OS9_E_OK;
    }

    if (p->pos >= p->size) {
        return OS9_E_EOF;
    }

    uint32_t avail = p->size - p->pos;
    uint16_t to_read = (req < avail) ? req : (uint16_t)avail;
    uint16_t got = 0u;
    uint8_t err = p->vol->ops.file_read(p->vol->ops.ctx, p->handle,
                                        p->pos, dst, to_read, &got);
    if (err != OS9_E_OK) {
        return err;
    }
    if (got == 0u) {
        return OS9_E_EOF;
    }

    if (line_mode) {
        for (uint16_t i = 0; i < got; i++) {
            if (dst[i] == OS9_C_CR) {
                got = (uint16_t)(i + 1u);
                break;
            }
        }
    }

    p->pos  += got;
    *out_got = got;
    return OS9_E_OK;
}

uint8_t os9_pcf_write(os9_pcf_path_t *p, const uint8_t *src, uint16_t req,
                      bool line_mode, uint16_t *out_put) {
    *out_put = 0u;
    if (p == NULL || p->vol == NULL || p->handle < 0) {
        return OS9_E_BPNUM;
    }
    if (p->is_dir) {
        return OS9_E_FNA;
    }
    if (p->vol->ops.read_only || p->vol->ops.file_write == NULL) {
        return OS9_E_WP;
    }
    if (req == 0u) {
        return OS9_E_OK;
    }

    uint16_t to_write = req;
    if (line_mode) {
        for (uint16_t i = 0; i < req; i++) {
            if (src[i] == OS9_C_CR) {
                to_write = (uint16_t)(i + 1u);
                break;
            }
        }
    }

    uint16_t put = 0u;
    uint8_t err = p->vol->ops.file_write(p->vol->ops.ctx, p->handle,
                                         p->pos, src, to_write, &put);
    if (err != OS9_E_OK) {
        return err;
    }

    p->pos += put;
    if (p->pos > p->size) {
        p->size    = p->pos;
        p->st.size = p->size;
    }
    *out_put = put;
    return OS9_E_OK;
}

uint8_t os9_pcf_close(os9_pcf_path_t *p) {
    if (p == NULL || p->vol == NULL || p->handle < 0) {
        return OS9_E_OK;
    }
    uint8_t err = OS9_E_OK;
    if (p->is_dir) {
        if (p->vol->ops.dir_close != NULL) {
            err = p->vol->ops.dir_close(p->vol->ops.ctx, p->handle);
        }
    } else {
        if (p->vol->ops.file_close != NULL) {
            err = p->vol->ops.file_close(p->vol->ops.ctx, p->handle);
        }
    }
    p->handle = -1;
    return err;
}

/* ---- GetStat / SetStat ------------------------------------------------ */

uint8_t os9_pcf_getstt(os9_pcf_path_t *p, os9_proc_t *proc, uint8_t code) {
    switch (code) {
    case OS9_SS_OPT: {
        init_pcf_opts(p);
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
        if (p->is_dir) {
            if (p->dir_eof) {
                return OS9_E_EOF;
            }
            proc->vm.cpu.b = 0u;
            return OS9_E_OK;
        }
        if (p->pos >= p->size) {
            return OS9_E_EOF;
        }
        proc->vm.cpu.b = 0u;
        return OS9_E_OK;

    case OS9_SS_FD: {
        uint8_t fd[OS9_SECTOR_SIZE];
        build_synth_fd(p->vol, &p->st, fd);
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
        uint32_t id  = ((uint32_t)(proc->vm.cpu.y >> 8) << 16) | (uint32_t)proc->vm.cpu.u;
        uint16_t len = (uint16_t)(proc->vm.cpu.y & 0xFFu);
        os9_hostfs_stat_t st;
        memset(&st, 0, sizeof(st));
        if (!fdinf_cache_get(p->vol, id, &st)) {
            if (id == p->self_id) {
                st = p->st;
            } else {
                return OS9_E_READ;
            }
        }
        uint8_t fd[OS9_SECTOR_SIZE];
        build_synth_fd(p->vol, &st, fd);
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < len; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), fd[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    default:
        return OS9_E_UNKSVC;
    }
}

uint8_t os9_pcf_setstt(os9_pcf_path_t *p, os9_proc_t *proc, uint8_t code) {
    switch (code) {
    case OS9_SS_OPT:
    case OS9_SS_LOCK:
    case OS9_SS_TICKS:
    case OS9_SS_FSIG:
        return OS9_E_OK;

    case OS9_SS_SIZE: {
        if (p->is_dir) {
            return OS9_E_FNA;
        }
        if ((p->mode & OS9_MODE_WRITE) == 0u) {
            return OS9_E_BMODE;
        }
        if (p->vol->ops.read_only || p->vol->ops.file_truncate == NULL) {
            return OS9_E_WP;
        }
        uint32_t new_size = ((uint32_t)proc->vm.cpu.x << 16) | (uint32_t)proc->vm.cpu.u;
        uint8_t err = p->vol->ops.file_truncate(p->vol->ops.ctx, p->handle, new_size);
        if (err != OS9_E_OK) {
            return err;
        }
        p->size    = new_size;
        p->st.size = new_size;
        return OS9_E_OK;
    }

    case OS9_SS_ATTR: {
        if (p->vol->ops.read_only) {
            return OS9_E_WP;
        }
        uint8_t new_att = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        if (p->is_dir && (new_att & OS9_MODE_DIR) == 0u) {
            if (p->path[0] == '\0') {
                return OS9_E_FNA;
            }
            uint8_t err = OS9_E_OK;
            if (!pcf_dir_is_empty(p->vol, p->path, &err)) {
                return (err != OS9_E_OK) ? err : OS9_E_DNE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_FD: {
        if (p->vol->ops.read_only) {
            return OS9_E_WP;
        }
        uint8_t new_att = 0u;
        if (p->is_dir && os9_vm_read8(&proc->vm, (uint16_t)(proc->vm.cpu.x + OS9_FD_ATT), &new_att)) {
            if ((new_att & OS9_MODE_DIR) == 0u) {
                if (p->path[0] == '\0') {
                    return OS9_E_FNA;
                }
                uint8_t err = OS9_E_OK;
                if (!pcf_dir_is_empty(p->vol, p->path, &err)) {
                    return (err != OS9_E_OK) ? err : OS9_E_DNE;
                }
            }
        }
        return OS9_E_OK;
    }

    default:
        return OS9_E_UNKSVC;
    }
}
