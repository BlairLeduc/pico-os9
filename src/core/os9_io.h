/* os9_io.h — Native ARM OS-9 Level 2 Unified I/O Manager (IOMan).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Manages the OS-9 device namespace (/h0, /dd, /d0-/d3, /r0, /term, /pipe, /nil),
 * system Path Descriptors, per-process CWD/CXD & local path tables, blocking I/O
 * wakeups, F$Load/F$Fork module loading from storage, and F$PErr output.
 */
#ifndef PICO_OS9_IO_H
#define PICO_OS9_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "fm_pcf.h"
#include "fm_pipe.h"
#include "fm_rbf.h"
#include "fm_scf.h"
#include "os9_defs.h"
#include "os9_kernel.h"
#include "os9_win.h"

#define OS9_DEV_NAME_MAX 16u

typedef struct {
    bool     in_use;
    uint8_t  dt_type;                      /* OS9_DT_RBF / SCF / PIPE / PCF  */
    char     name[OS9_DEV_NAME_MAX];       /* e.g. "h0", "sd", "term", "pipe"*/
    uint8_t *desc_opts;                    /* live M$Opt bytes in k->mem     */
    uint8_t  desc_opt_len;                 /* length of M$Opt table          */
    uint8_t  desc_last_opts[OS9_SCF_OPTCNT]; /* last synced snapshot (M3)    */
    union {
        os9_rbf_vol_t *rbf;
        os9_scf_dev_t *scf;
        os9_pipeman_t *pipe;
        os9_pcf_vol_t *pcf;
    } fm;
} os9_dev_entry_t;

typedef struct {
    bool     in_use;
    uint8_t  sys_id;                       /* 1..OS9_MAX_PATHS               */
    uint8_t  dev_idx;                      /* index into os9_io_t.devs[]     */
    uint8_t  dt_type;                      /* OS9_DT_RBF / SCF / PIPE / PCF  */
    uint8_t  mode;                         /* PD.MOD                         */
    uint16_t refcount;                     /* PD.CNT (open handles)          */
    union {
        os9_rbf_path_t  rbf;
        os9_scf_path_t  scf;
        os9_pipe_path_t pipe;
        os9_pcf_path_t  pcf;
    } u;
} os9_path_t;

typedef struct {
    bool     active;
    uint8_t  sys_path;                     /* 1..OS9_MAX_PATHS               */
    bool     is_write;
    bool     line_mode;
    uint16_t buf_addr;
    uint16_t req;
    uint16_t done;
} os9_io_wait_t;

/* Optional pico-os9 control hook (OS9_SS_PCALC $C0, M8 mount/pcalc utils). */
typedef struct {
    void *ctx;
    uint8_t (*exec)(void *ctx, const char *cmd, const char *args,
                    char *out, size_t out_cap, size_t *out_len);
} os9_pcalc_ctl_t;

typedef struct {
    os9_dev_entry_t devs[OS9_MAX_DEVS];
    int             dd_dev_idx;            /* device slot for /dd itself     */
    int             dd_target_idx;         /* target device aliased by /dd   */

    os9_rbf_cache_t rbf_cache;
    os9_pipeman_t   pipeman;
    os9_scf_dev_t   nil_dev;

    os9_path_t      paths[OS9_MAX_PATHS];
    os9_io_wait_t   waits[OS9_MAX_PROCS];

    /* Optional multi-window manager (/term, /w, /w1../w7). */
    os9_win_mgr_t  *win_mgr;
    int             win_dev_idx[OS9_MAX_WINDOWS];
    int             dyn_w_dev_idx;         /* /w wildcard allocator slot     */

    /* /N: opens the device `dyn_n_alloc` picks, counted from dyn_n_first. */
    int             dyn_n_dev_idx;
    int             dyn_n_first;
    int           (*dyn_n_alloc)(void *ctx); /* -1: none is free */
    void           *dyn_n_ctx;

    /* Optional pico-os9 control handler (mount / pcalc utilities). */
    os9_pcalc_ctl_t pcalc_ctl;
} os9_io_t;

/* Initialize I/O manager (auto-registers /pipe and /nil). */
void os9_io_init(os9_io_t *io);

/* Attach this I/O manager to `k` via os9_kernel_set_io_hooks(). */
void os9_io_attach_kernel(os9_io_t *io, os9_kernel_t *k);

/* Device registration (returns device index >= 0, or -1 if full). */
int  os9_io_register_rbf(os9_io_t *io, const char *name, os9_rbf_vol_t *vol,
                         bool set_default_dd);
int  os9_io_register_scf(os9_io_t *io, const char *name, os9_scf_dev_t *dev);
int  os9_io_register_pcf(os9_io_t *io, const char *name, os9_pcf_vol_t *vol);
bool os9_io_register_scf_wildcard(os9_io_t *io, const char *name, int first_dev_idx,
                                  int (*alloc)(void *ctx), void *ctx);
bool os9_io_register_win_mgr(os9_io_t *io, os9_win_mgr_t *wm);
void        os9_io_set_default_dd(os9_io_t *io, int dev_idx);
bool        os9_io_set_default_dd_by_name(os9_io_t *io, const char *dev_name);
const char *os9_io_get_dd_target_name(const os9_io_t *io);

/* Synthesize resident OS-9 Level 2 Device Descriptor modules (MT_DEVIC) for
 * all registered devices into one shared 8 KB block in `k->moddir` so `mdir`,
 * `xmode`, and `F$Link(Devic, ...)` see and update them. */
bool os9_io_install_dev_descriptors(os9_io_t *io, os9_kernel_t *k);

/* Initialize a root process (e.g. initial shell): opens `term_dev` on local
 * paths 0, 1, 2 and sets CWD=`cwd_path`, CXD=`cxd_path`. */
uint8_t os9_io_init_proc(os9_io_t *io, os9_kernel_t *k, uint8_t pid,
                         const char *term_dev,
                         const char *cwd_path, const char *cxd_path);

/* Load a module from storage (e.g. "/dd/cmds/shell") directly into `k->moddir`
 * before spawning the initial root process. */
uint8_t os9_io_load_module_file(os9_io_t *io, os9_kernel_t *k,
                                const char *abs_path, int *out_mod_idx);

/* Return true if `abs_path` (e.g. "/dd/startup") exists as a readable regular file. */
bool os9_io_file_exists(os9_io_t *io, const char *abs_path);

/* Feed an input character (or EOF) to an SCF device, delivering Ctrl-C/E
 * signals and waking any blocked OS9_PROC_WAIT_IO reader or SS.SSig waiter. */
void os9_io_scf_feed(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev,
                     uint8_t ch);
void os9_io_scf_feed_eof(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev);

/* Advance any process blocked on SCF write (when dev->tx_ready becomes true). */
void os9_io_scf_pump_tx(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev);

/* What was put in `dev` without os9_io_scf_feed, to whoever waits for it, and
 * the writers it can take from again. */
void os9_io_scf_wake(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev);

/* The carrier is lost: S$HUP to each process with a path to `dev`, whatever signal
 * it had pending (dwio.asm RootThrough), and E$HangUp to its reads from now on. */
void os9_io_scf_hangup(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev);

/* Check whether any process is currently blocked waiting on `dev`. */
bool os9_io_scf_has_waiter(const os9_io_t *io, const os9_scf_dev_t *dev);

/* Register pico-os9 control callback (OS9_SS_PCALC $C0 for mount/pcalc). */
void os9_io_set_pcalc_ctl(os9_io_t *io, const os9_pcalc_ctl_t *ctl);

/* Return true if any open path or active process CWD/CXD references `dev_name`. */
bool os9_io_dev_is_busy(const os9_io_t *io, const os9_kernel_t *k,
                        const char *dev_name);

#endif /* PICO_OS9_IO_H */
