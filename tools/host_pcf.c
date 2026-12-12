/* host_pcf.c — POSIX host filesystem backend for OS-9 /sd (DT.PCF). */
#define _POSIX_C_SOURCE 200809L

#include "host_pcf.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static uint8_t errno_to_os9(int e) {
    switch (e) {
    case ENOENT:
    case ENOTDIR:  return OS9_E_PNNF;
    case EEXIST:   return OS9_E_CEF;
    case EACCES:
    case EPERM:    return OS9_E_FNA;
    case EROFS:    return OS9_E_WP;
    case ENOTEMPTY:return OS9_E_DNE;
    case ENOSPC:   return OS9_E_FULL;
    case EISDIR:   return OS9_E_FNA;
    default:       return OS9_E_READ;
    }
}

static bool ascii_ieq(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* Resolve `rel_path` under `ctx->root` into `out`, matching existing components
 * case-insensitively so OS-9 paths work identically on macOS and Linux. */
static bool build_host_path(const host_pcf_ctx_t *ctx, const char *rel_path,
                            char *out, size_t cap) {
    size_t rlen = strlen(ctx->root);
    if (rlen == 0u || rlen + 1u >= cap) {
        return false;
    }
    memcpy(out, ctx->root, rlen + 1u);
    while (rlen > 1u && out[rlen - 1u] == '/') {
        out[--rlen] = '\0';
    }
    if (rel_path == NULL || rel_path[0] == '\0') {
        return true;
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
            p++;
        }
        size_t clen = (size_t)(p - start);
        if (clen == 0u || clen >= 256u) {
            return false;
        }
        char comp[256];
        memcpy(comp, start, clen);
        comp[clen] = '\0';

        /* Try exact match first; if missing, scan parent dir case-insensitively. */
        size_t cur_len = strlen(out);
        if (cur_len + 1u + clen >= cap) {
            return false;
        }
        char try_path[HOST_PCF_FULL_MAX];
        snprintf(try_path, sizeof(try_path), "%s/%s", out, comp);
        struct stat st;
        if (stat(try_path, &st) == 0) {
            snprintf(out, cap, "%s", try_path);
            continue;
        }

        DIR *d = opendir(out);
        bool matched = false;
        if (d != NULL) {
            struct dirent *de;
            while ((de = readdir(d)) != NULL) {
                if (ascii_ieq(de->d_name, comp)) {
                    size_t mlen = strlen(de->d_name);
                    if (cur_len + 1u + mlen < cap) {
                        out[cur_len] = '/';
                        memcpy(out + cur_len + 1u, de->d_name, mlen + 1u);
                        matched = true;
                    }
                    break;
                }
            }
            closedir(d);
        }
        if (!matched) {
            out[cur_len] = '/';
            memcpy(out + cur_len + 1u, comp, clen + 1u);
        }
    }
    return true;
}

static void fill_stat(const struct stat *sb, bool vol_ro, os9_hostfs_stat_t *out) {
    memset(out, 0, sizeof(*out));
    out->is_dir    = S_ISDIR(sb->st_mode);
    out->read_only = vol_ro || ((sb->st_mode & 0200u) == 0u);
    out->size      = out->is_dir ? 0u : (uint32_t)sb->st_size;

    struct tm tm_buf;
    if (localtime_r(&sb->st_mtime, &tm_buf) != NULL) {
        out->mtime.year  = (uint8_t)(tm_buf.tm_year & 0xFF);
        out->mtime.month = (uint8_t)(tm_buf.tm_mon + 1);
        out->mtime.day   = (uint8_t)tm_buf.tm_mday;
        out->mtime.hour  = (uint8_t)tm_buf.tm_hour;
        out->mtime.min   = (uint8_t)tm_buf.tm_min;
        out->mtime.sec   = (uint8_t)tm_buf.tm_sec;
    }
}

static uint8_t op_stat(void *vctx, const char *rel_path, os9_hostfs_stat_t *out) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    char full[HOST_PCF_FULL_MAX];
    if (!build_host_path(ctx, rel_path, full, sizeof(full))) {
        return OS9_E_BPNAM;
    }
    struct stat sb;
    if (stat(full, &sb) != 0) {
        return errno_to_os9(errno);
    }
    fill_stat(&sb, ctx->read_only, out);
    return OS9_E_OK;
}

static uint8_t op_mkdir(void *vctx, const char *rel_path) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (ctx->read_only) {
        return OS9_E_WP;
    }
    char full[HOST_PCF_FULL_MAX];
    if (!build_host_path(ctx, rel_path, full, sizeof(full))) {
        return OS9_E_BPNAM;
    }
    if (mkdir(full, 0755) != 0) {
        return errno_to_os9(errno);
    }
    return OS9_E_OK;
}

static uint8_t op_unlink(void *vctx, const char *rel_path) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (ctx->read_only) {
        return OS9_E_WP;
    }
    char full[HOST_PCF_FULL_MAX];
    if (!build_host_path(ctx, rel_path, full, sizeof(full))) {
        return OS9_E_BPNAM;
    }
    if (unlink(full) != 0) {
        return errno_to_os9(errno);
    }
    return OS9_E_OK;
}

static uint8_t op_rmdir(void *vctx, const char *rel_path) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (ctx->read_only) {
        return OS9_E_WP;
    }
    char full[HOST_PCF_FULL_MAX];
    if (!build_host_path(ctx, rel_path, full, sizeof(full))) {
        return OS9_E_BPNAM;
    }
    if (rmdir(full) != 0) {
        return errno_to_os9(errno);
    }
    return OS9_E_OK;
}

static uint8_t op_file_open(void *vctx, const char *rel_path,
                            bool write, bool create_excl,
                            int *out_handle, os9_hostfs_stat_t *out_st) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if ((write || create_excl) && ctx->read_only) {
        return OS9_E_WP;
    }

    int slot = -1;
    for (int i = 0; i < (int)OS9_PCF_MAX_FILES; i++) {
        if (ctx->fds[i] < 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return OS9_E_PTHFUL;
    }

    char full[HOST_PCF_FULL_MAX];
    if (!build_host_path(ctx, rel_path, full, sizeof(full))) {
        return OS9_E_BPNAM;
    }

    int flags = write ? O_RDWR : O_RDONLY;
    if (create_excl) {
        flags = O_RDWR | O_CREAT | O_EXCL;
    }
    int fd = open(full, flags, 0644);
    if (fd < 0) {
        return errno_to_os9(errno);
    }

    struct stat sb;
    if (fstat(fd, &sb) != 0) {
        int e = errno;
        close(fd);
        return errno_to_os9(e);
    }
    if (S_ISDIR(sb.st_mode)) {
        close(fd);
        return OS9_E_FNA;
    }

    ctx->fds[slot] = fd;
    *out_handle    = slot;
    fill_stat(&sb, ctx->read_only, out_st);
    return OS9_E_OK;
}

static uint8_t op_file_read(void *vctx, int handle, uint32_t offset,
                            uint8_t *buf, uint16_t req, uint16_t *out_got) {
    *out_got = 0u;
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_FILES || ctx->fds[handle] < 0) {
        return OS9_E_BPNUM;
    }
    ssize_t n = pread(ctx->fds[handle], buf, req, (off_t)offset);
    if (n < 0) {
        return OS9_E_READ;
    }
    *out_got = (uint16_t)n;
    return OS9_E_OK;
}

static uint8_t op_file_write(void *vctx, int handle, uint32_t offset,
                             const uint8_t *buf, uint16_t req, uint16_t *out_put) {
    *out_put = 0u;
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_FILES || ctx->fds[handle] < 0) {
        return OS9_E_BPNUM;
    }
    ssize_t n = pwrite(ctx->fds[handle], buf, req, (off_t)offset);
    if (n < 0) {
        return OS9_E_WRITE;
    }
    *out_put = (uint16_t)n;
    return OS9_E_OK;
}

static uint8_t op_file_truncate(void *vctx, int handle, uint32_t new_size) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_FILES || ctx->fds[handle] < 0) {
        return OS9_E_BPNUM;
    }
    if (ftruncate(ctx->fds[handle], (off_t)new_size) != 0) {
        return OS9_E_WRITE;
    }
    return OS9_E_OK;
}

static uint8_t op_file_close(void *vctx, int handle) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_FILES || ctx->fds[handle] < 0) {
        return OS9_E_OK;
    }
    close(ctx->fds[handle]);
    ctx->fds[handle] = -1;
    return OS9_E_OK;
}

static uint8_t op_dir_open(void *vctx, const char *rel_path, int *out_handle) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    int slot = -1;
    for (int i = 0; i < (int)OS9_PCF_MAX_OPEN_DIRS; i++) {
        if (ctx->dirs[i] == NULL) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        return OS9_E_PTHFUL;
    }

    char full[HOST_PCF_FULL_MAX];
    if (!build_host_path(ctx, rel_path, full, sizeof(full))) {
        return OS9_E_BPNAM;
    }
    DIR *d = opendir(full);
    if (d == NULL) {
        return errno_to_os9(errno);
    }
    ctx->dirs[slot] = d;
    snprintf(ctx->dir_paths[slot], sizeof(ctx->dir_paths[slot]), "%s", full);
    *out_handle = slot;
    return OS9_E_OK;
}

static uint8_t op_dir_next(void *vctx, int handle, os9_hostfs_dirent_t *out) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_OPEN_DIRS || ctx->dirs[handle] == NULL) {
        return OS9_E_BPNUM;
    }
    DIR *d = (DIR *)ctx->dirs[handle];
    for (;;) {
        struct dirent *de = readdir(d);
        if (de == NULL) {
            return OS9_E_EOF;
        }
        /* Skip '.' and '..' (fm_pcf synthesizes them) and hidden macOS dotfiles. */
        if (de->d_name[0] == '.') {
            continue;
        }
        size_t nlen = strlen(de->d_name);
        if (nlen == 0u || nlen > OS9_DIR_NM_MAX) {
            continue;
        }

        char child[HOST_PCF_ROOT_MAX + OS9_PCF_PATH_MAX + 64u];
        int n = snprintf(child, sizeof(child), "%s/%s", ctx->dir_paths[handle], de->d_name);
        if (n < 0 || (size_t)n >= sizeof(child)) {
            continue; /* never the file a cut-off name would be */
        }
        struct stat sb;
        if (stat(child, &sb) != 0) {
            continue;
        }
        memset(out, 0, sizeof(*out));
        memcpy(out->name, de->d_name, nlen + 1u);
        fill_stat(&sb, ctx->read_only, &out->st);
        return OS9_E_OK;
    }
}

static uint8_t op_dir_rewind(void *vctx, int handle) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_OPEN_DIRS || ctx->dirs[handle] == NULL) {
        return OS9_E_BPNUM;
    }
    rewinddir((DIR *)ctx->dirs[handle]);
    return OS9_E_OK;
}

static uint8_t op_dir_close(void *vctx, int handle) {
    host_pcf_ctx_t *ctx = (host_pcf_ctx_t *)vctx;
    if (handle < 0 || handle >= (int)OS9_PCF_MAX_OPEN_DIRS || ctx->dirs[handle] == NULL) {
        return OS9_E_OK;
    }
    closedir((DIR *)ctx->dirs[handle]);
    ctx->dirs[handle] = NULL;
    return OS9_E_OK;
}

bool host_pcf_init(host_pcf_ctx_t *ctx, const char *root_dir, bool read_only,
                   os9_hostfs_ops_t *out_ops) {
    if (ctx == NULL || root_dir == NULL || out_ops == NULL) {
        return false;
    }
    struct stat sb;
    if (strlen(root_dir) >= sizeof(ctx->root) || stat(root_dir, &sb) != 0 || !S_ISDIR(sb.st_mode)) {
        return false;
    }
    memset(ctx, 0, sizeof(*ctx));
    snprintf(ctx->root, sizeof(ctx->root), "%s", root_dir);
    ctx->read_only = read_only;
    for (unsigned i = 0; i < OS9_PCF_MAX_FILES; i++) {
        ctx->fds[i] = -1;
    }

    memset(out_ops, 0, sizeof(*out_ops));
    out_ops->ctx           = ctx;
    out_ops->read_only     = read_only;
    out_ops->stat          = op_stat;
    out_ops->mkdir         = op_mkdir;
    out_ops->unlink        = op_unlink;
    out_ops->rmdir         = op_rmdir;
    out_ops->file_open     = op_file_open;
    out_ops->file_read     = op_file_read;
    out_ops->file_write    = op_file_write;
    out_ops->file_truncate = op_file_truncate;
    out_ops->file_close    = op_file_close;
    out_ops->dir_open      = op_dir_open;
    out_ops->dir_next      = op_dir_next;
    out_ops->dir_rewind    = op_dir_rewind;
    out_ops->dir_close     = op_dir_close;
    return true;
}

void host_pcf_shutdown(host_pcf_ctx_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    for (unsigned i = 0; i < OS9_PCF_MAX_FILES; i++) {
        if (ctx->fds[i] >= 0) {
            close(ctx->fds[i]);
            ctx->fds[i] = -1;
        }
    }
    for (unsigned i = 0; i < OS9_PCF_MAX_OPEN_DIRS; i++) {
        if (ctx->dirs[i] != NULL) {
            closedir((DIR *)ctx->dirs[i]);
            ctx->dirs[i] = NULL;
        }
    }
}
