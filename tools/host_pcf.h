/* host_pcf.h — POSIX host filesystem backend for OS-9 /sd (DT.PCF).
 *
 * Used by pico-os9-host (--sd <dir>) and host CTest suites.
 * Never compiled into the RP2350B target (src/port/sd_pcf.c backs /sd on board).
 */
#ifndef PICO_OS9_HOST_PCF_H
#define PICO_OS9_HOST_PCF_H

#include <stdbool.h>
#include <stddef.h>

#include "config.h"
#include "fm_pcf.h"

#define HOST_PCF_ROOT_MAX 512u
#define HOST_PCF_FULL_MAX (HOST_PCF_ROOT_MAX + OS9_PCF_PATH_MAX + 4u) /* root, path */

typedef struct {
    char  root[HOST_PCF_ROOT_MAX];
    bool  read_only;
    int   fds[OS9_PCF_MAX_FILES];
    void *dirs[OS9_PCF_MAX_OPEN_DIRS]; /* DIR* */
    char  dir_paths[OS9_PCF_MAX_OPEN_DIRS][HOST_PCF_FULL_MAX];
} host_pcf_ctx_t;

/* Initialize a POSIX hostfs backend rooted at host directory `root_dir`.
 * Populates `out_ops` suitable for os9_pcf_mount(). */
bool host_pcf_init(host_pcf_ctx_t *ctx, const char *root_dir, bool read_only,
                   os9_hostfs_ops_t *out_ops);

/* Close any open handles left in `ctx`. */
void host_pcf_shutdown(host_pcf_ctx_t *ctx);

#endif /* PICO_OS9_HOST_PCF_H */
