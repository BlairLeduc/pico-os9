/* os9_io.c — Native ARM OS-9 Level 2 Unified I/O Manager (IOMan).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 */
#include "os9_io.h"

#include <string.h>

/* ---- Internal string & path helpers ----------------------------------- */

static uint8_t to_upper_ascii(uint8_t c) {
    if (c >= 'a' && c <= 'z') {
        return (uint8_t)(c - ('a' - 'A'));
    }
    return c;
}

static bool ascii_ieq_n(const char *a, const char *b, size_t b_len) {
    for (size_t i = 0; i < b_len; i++) {
        if (a[i] == '\0') {
            return false;
        }
        if (to_upper_ascii((uint8_t)a[i]) != to_upper_ascii((uint8_t)b[i])) {
            return false;
        }
    }
    return a[b_len] == '\0';
}

static bool is_path_char(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= 'a' && c <= 'z') return true;
    if (c >= '0' && c <= '9') return true;
    return c == '_' || c == '.' || c == '$' || c == '-' || c == '/' || c == '@';
}

/* Read an OS-9 pathlist from guest memory at `addr`:
 * skips leading spaces, parses valid path characters (stopping at delimiter or
 * after a high-bit-set character), returns NUL-terminated ASCII in `out` and
 * sets `*out_next` to the first byte after the pathlist (matching IOMan/RBF/SCF). */
static bool read_guest_pathlist(const os9_vm_t *vm, uint16_t addr,
                                char *out, size_t cap, uint16_t *out_next) {
    uint16_t cur = addr;
    uint8_t  b   = 0u;

    /* Skip leading spaces (ioman.asm:1090). */
    while (os9_vm_read8(vm, cur, &b) && b == OS9_C_SPAC) {
        cur++;
    }

    size_t len = 0u;
    bool   ended_hi = false;
    for (;;) {
        if (!os9_vm_read8(vm, cur, &b)) {
            return false;
        }
        bool    hi = (b & 0x80u) != 0u;
        uint8_t ch = (uint8_t)(b & 0x7Fu);
        if (!is_path_char(ch)) {
            break;
        }
        if (len + 1u >= cap) {
            return false;
        }
        out[len++] = (char)ch;
        cur++;
        if (hi) {
            ended_hi = true;
            break;
        }
    }
    out[len] = '\0';
    if (!ended_hi) {
        /* Match upstream rbf.asm + fprsnam.asm:97-103: I$Open/I$Create/etc.
         * advance R$X past trailing spaces and commas so callers like `rename`
         * and `edit` see the next operand directly at X. */
        while (os9_vm_read8(vm, cur, &b) && (b == OS9_C_SPAC || b == ',')) {
            cur++;
        }
    }
    if (out_next != NULL) {
        *out_next = cur;
    }
    return len > 0u;
}

static int find_dev_by_name(const os9_io_t *io, const char *name, size_t len) {
    for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
        if (io->devs[i].in_use && ascii_ieq_n(io->devs[i].name, name, len)) {
            return (int)i;
        }
    }
    return -1;
}

/* Process CWD/CXD encoding inside proc->dio[16]:
 *   dio[0]     = CWD dev_idx + 1 (0 = unset)
 *   dio[1..3]  = CWD dir FD LSN (24-bit BE)
 *   dio[6]     = CXD dev_idx + 1 (0 = unset)
 *   dio[7..9]  = CXD dir FD LSN (24-bit BE) */
static void proc_set_cwd(os9_proc_t *p, int dev_idx, uint32_t dir_lsn) {
    p->dio[0] = (uint8_t)(dev_idx + 1);
    os9_put_be24(&p->dio[1], dir_lsn);
}

static void proc_set_cxd(os9_proc_t *p, int dev_idx, uint32_t dir_lsn) {
    p->dio[6] = (uint8_t)(dev_idx + 1);
    os9_put_be24(&p->dio[7], dir_lsn);
}

static bool proc_get_dir(const os9_proc_t *p, bool exec_dir,
                         int *out_dev_idx, uint32_t *out_dir_lsn) {
    unsigned base = exec_dir ? 6u : 0u;
    if (p->dio[base] == 0u) {
        return false;
    }
    *out_dev_idx = (int)p->dio[base] - 1;
    *out_dir_lsn = os9_be24(&p->dio[base + 1u]);
    return true;
}

/* Resolve an OS-9 pathlist (absolute "/dev/..." or relative to CWD/CXD) into:
 *   *out_dev_idx   : device index
 *   *out_start_lsn : starting RBF directory FD LSN
 *   *out_rel       : pointer inside `path` to remaining relative path */
static uint8_t resolve_device_and_rel(const os9_io_t *io, const os9_proc_t *p,
                                      const char *path, bool use_exec_dir,
                                      int *out_dev_idx, uint32_t *out_start_lsn,
                                      const char **out_rel) {
    if (path == NULL || path[0] == '\0') {
        return OS9_E_BPNAM;
    }

    if (path[0] == '/') {
        /* Absolute path: /<dev>[/<rest> | @] */
        const char *name = path + 1;
        const char *q    = name;
        while (*q != '\0' && *q != '/' && *q != '@') {
            q++;
        }
        size_t nlen = (size_t)(q - name);
        if (nlen == 0u) {
            return OS9_E_BPNAM;
        }
        int dev_idx = find_dev_by_name(io, name, nlen);
        if (dev_idx < 0) {
            return OS9_E_PNNF;
        }
        const os9_dev_entry_t *dev = &io->devs[dev_idx];
        *out_dev_idx   = dev_idx;
        *out_start_lsn = (dev->dt_type == OS9_DT_RBF && dev->fm.rbf != NULL)
                             ? dev->fm.rbf->dd_dir
                             : 0u;
        if (*q == '/') {
            *out_rel = q + 1;
        } else {
            /* "" or "@" */
            *out_rel = q;
        }
        return OS9_E_OK;
    }

    /* Relative path: resolve against process CWD or CXD. */
    int      dev_idx = -1;
    uint32_t dir_lsn = 0u;
    if (p == NULL || !proc_get_dir(p, use_exec_dir, &dev_idx, &dir_lsn)) {
        return OS9_E_BPNAM;
    }
    if (dev_idx < 0 || dev_idx >= (int)OS9_MAX_DEVS || !io->devs[dev_idx].in_use) {
        return OS9_E_PNNF;
    }
    *out_dev_idx   = dev_idx;
    *out_start_lsn = dir_lsn;
    *out_rel       = path;
    return OS9_E_OK;
}

/* ---- Path Table Helpers ----------------------------------------------- */

static os9_path_t *alloc_sys_path(os9_io_t *io) {
    for (unsigned i = 0; i < OS9_MAX_PATHS; i++) {
        if (!io->paths[i].in_use) {
            os9_path_t *pd = &io->paths[i];
            memset(pd, 0, sizeof(*pd));
            pd->in_use   = true;
            pd->sys_id   = (uint8_t)(i + 1u);
            pd->refcount = 1u;
            return pd;
        }
    }
    return NULL;
}

static os9_path_t *get_sys_path(os9_io_t *io, uint8_t sys_id) {
    if (sys_id == 0u || sys_id > OS9_MAX_PATHS) {
        return NULL;
    }
    os9_path_t *pd = &io->paths[sys_id - 1u];
    return pd->in_use ? pd : NULL;
}

static int find_free_local_path(const os9_proc_t *p) {
    for (unsigned i = 0; i < OS9_PROC_PATHS; i++) {
        if (p->paths[i] == 0u) {
            return (int)i;
        }
    }
    return -1;
}

static os9_path_t *get_proc_path(os9_io_t *io, const os9_proc_t *p, uint8_t local_id) {
    if (local_id >= OS9_PROC_PATHS) {
        return NULL;
    }
    return get_sys_path(io, p->paths[local_id]);
}

static int proc_slot_index(const os9_kernel_t *k, const os9_proc_t *p) {
    if (k == NULL || p == NULL) {
        return -1;
    }
    ptrdiff_t idx = p - k->procs;
    if (idx < 0 || idx >= (ptrdiff_t)OS9_MAX_PROCS) {
        return -1;
    }
    return (int)idx;
}

/* ---- Blocking I/O Waiter Pumps ---------------------------------------- */

static void finish_waiter(os9_proc_t *p, os9_io_wait_t *w, uint8_t err) {
    uint16_t done = w->done;
    w->active = false;
    if (err == OS9_E_OK) {
        p->vm.cpu.y = done;
        os9_sys_ok(p);
    } else {
        os9_sys_err(p, err);
    }
    if (p->state == OS9_PROC_WAIT_IO) {
        p->state = OS9_PROC_READY;
    }
}

static void pump_scf_waiters(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev) {
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        os9_io_wait_t *w = &io->waits[i];
        if (!w->active || w->is_write) {
            continue;
        }
        os9_proc_t *p = &k->procs[i];
        if (p->state != OS9_PROC_WAIT_IO) {
            w->active = false;
            continue;
        }
        os9_path_t *pd = get_sys_path(io, w->sys_path);
        if (pd == NULL || pd->dt_type != OS9_DT_SCF || pd->u.scf.dev != dev) {
            continue;
        }
        uint8_t err = OS9_E_OK;
        os9_scf_step_t st = os9_scf_read_step(&pd->u.scf, p, w->buf_addr,
                                              w->req, w->line_mode,
                                              &w->done, &err);
        if (st == OS9_SCF_STEP_DONE) {
            finish_waiter(p, w, err);
        }
        /* Only one SCF reader consumes input at a time. */
        break;
    }
}

static void pump_pipe_waiters(os9_io_t *io, os9_kernel_t *k, os9_pipe_t *pipe) {
    if (pipe == NULL) {
        return;
    }
    bool progress = true;
    while (progress) {
        progress = false;
        for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
            os9_io_wait_t *w = &io->waits[i];
            if (!w->active) {
                continue;
            }
            os9_proc_t *p = &k->procs[i];
            if (p->state != OS9_PROC_WAIT_IO) {
                w->active = false;
                continue;
            }
            os9_path_t *pd = get_sys_path(io, w->sys_path);
            if (pd == NULL || pd->dt_type != OS9_DT_PIPE || pd->u.pipe.pipe != pipe) {
                continue;
            }

            uint16_t before = w->done;
            uint8_t  err    = OS9_E_OK;
            os9_pipe_step_t st;
            if (w->is_write) {
                st = os9_pipe_write_step(&pd->u.pipe, p, w->buf_addr,
                                         w->req, w->line_mode,
                                         &w->done, k, &err);
            } else {
                st = os9_pipe_read_step(&pd->u.pipe, p, w->buf_addr,
                                        w->req, w->line_mode,
                                        &w->done, &err);
            }
            if (st == OS9_PIPE_STEP_DONE) {
                finish_waiter(p, w, err);
                progress = true;
            } else if (w->done != before) {
                progress = true;
            }
        }
    }
}

/* ---- Close System Path ------------------------------------------------ */

/* The path is always released; the result reports deferred data that could not
 * be written. */
static uint8_t close_sys_path(os9_io_t *io, os9_kernel_t *k, os9_path_t *pd,
                              uint8_t pid) {
    uint8_t err = OS9_E_OK;
    if (pd == NULL || !pd->in_use) {
        return err;
    }
    os9_pipe_t *wake_pipe = NULL;

    if (pd->dt_type == OS9_DT_PIPE) {
        wake_pipe = pd->u.pipe.pipe;
        os9_pipe_close(&pd->u.pipe, pid);
    } else if (pd->dt_type == OS9_DT_SCF) {
        os9_scf_close(&pd->u.scf, pid);
    }

    if (pd->refcount > 0u) {
        pd->refcount--;
    }
    if (pd->refcount == 0u) {
        if (pd->dt_type == OS9_DT_RBF) {
            err = os9_rbf_close(&pd->u.rbf, k ? &k->time : NULL);
        } else if (pd->dt_type == OS9_DT_PCF) {
            err = os9_pcf_close(&pd->u.pcf);
        } else if (pd->dt_type == OS9_DT_SCF && pd->u.scf.dev != NULL &&
                   pd->u.scf.dev->on_close != NULL) {
            pd->u.scf.dev->on_close(pd->u.scf.dev->drv_ctx);
        }
        memset(pd, 0, sizeof(*pd));
    }

    if (wake_pipe != NULL && k != NULL) {
        pump_pipe_waiters(io, k, wake_pipe);
    }
    return err;
}

/* ---- OS-9 Device Descriptor Module Synthesis (mdir / xmode) ----------- */

/* Sync live SCF device defaults from its resident OS-9 Device Descriptor
 * module (if installed) so changes made via `xmode` take effect on open. */
static void sync_scf_from_desc(os9_dev_entry_t *dev) {
    if (dev == NULL || dev->dt_type != OS9_DT_SCF || dev->fm.scf == NULL ||
        dev->desc_opts == NULL || dev->desc_opt_len == 0u) {
        return;
    }
    os9_scf_dev_t *scf = dev->fm.scf;
    uint8_t old_par = scf->default_opts[OS9_SCF_PAR];
    uint8_t old_bau = scf->default_opts[OS9_SCF_BAU];
    uint8_t copy_n  = (dev->desc_opt_len < OS9_SCF_OPTCNT)
                          ? dev->desc_opt_len
                          : (uint8_t)OS9_SCF_OPTCNT;
    /* Only sync option bytes that changed in the resident descriptor since last
     * sync (e.g. via `xmode`), so live geometry updates (PAG) are preserved (M3). */
    for (uint8_t i = 0u; i < copy_n; i++) {
        if (dev->desc_opts[i] != dev->desc_last_opts[i]) {
            scf->default_opts[i] = dev->desc_opts[i];
            dev->desc_last_opts[i] = dev->desc_opts[i];
        }
    }
    scf->default_opts[OS9_SCF_DTP] = OS9_DT_SCF;
    scf->int_char = scf->default_opts[OS9_SCF_INT];
    scf->qut_char = scf->default_opts[OS9_SCF_QUT];
    if ((scf->default_opts[OS9_SCF_PAR] != old_par ||
         scf->default_opts[OS9_SCF_BAU] != old_bau) &&
        scf->on_comst != NULL) {
        scf->on_comst(scf->drv_ctx,
                      scf->default_opts[OS9_SCF_PAR],
                      scf->default_opts[OS9_SCF_BAU]);
    }
}

static size_t write_hibit_name(uint8_t *dst, const char *src, bool os9_case) {
    size_t n = strlen(src);
    if (n == 0u) return 0u;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)src[i];
        if (os9_case) {
            if (n <= 2u || i == 0u) {
                if (c >= 'a' && c <= 'z') c = (uint8_t)(c - ('a' - 'A'));
            } else {
                if (c >= 'A' && c <= 'Z') c = (uint8_t)(c + ('a' - 'A'));
            }
        }
        if (i + 1u == n) {
            c |= 0x80u;
        }
        dst[i] = c;
    }
    return n;
}

static const os9_win_t *find_win_for_dev(const os9_io_t *io, int dev_idx) {
    if (io == NULL || io->win_mgr == NULL) return NULL;
    if (dev_idx == io->dyn_w_dev_idx) {
        return os9_win_get(io->win_mgr, 0u);
    }
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        if (io->win_dev_idx[i] == dev_idx) {
            return os9_win_get(io->win_mgr, (uint8_t)i);
        }
    }
    return NULL;
}

/* The window a device names: /term or /w1../w7, and not /w, which picks one. */
static os9_win_t *named_win(const os9_io_t *io, int dev_idx) {
    if (io == NULL || io->win_mgr == NULL) return NULL;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        if (io->win_dev_idx[i] == dev_idx) return os9_win_get(io->win_mgr, (uint8_t)i);
    }
    return NULL;
}

static size_t build_dev_descriptor(const os9_io_t *io, int dev_idx,
                                   uint8_t *out, size_t cap,
                                   uint8_t *out_opt_len) {
    const os9_dev_entry_t *dev = &io->devs[dev_idx];
    const os9_win_t       *win = find_win_for_dev(io, dev_idx);

    const char *fmgr = "SCF";
    const char *drvr = "Null";
    uint8_t     mode = OS9_MODE_UPDAT;
    uint32_t    port = 0u;
    uint8_t     opt_len = 0u;
    uint8_t     opts[36];
    memset(opts, 0, sizeof(opts));

    switch (dev->dt_type) {
    case OS9_DT_SCF:
        fmgr = "SCF";
        if (win != NULL) {
            drvr    = "VTIO";
            opt_len = 36u; /* $12..$35: full CoCo 3 WindInt/xmode option block */
        } else if (dev->fm.scf != NULL && !dev->fm.scf->is_null) {
            drvr    = (dev->fm.scf->driver != NULL) ? dev->fm.scf->driver : "ACIA";
            if (dev->fm.scf->modes != 0u) mode = dev->fm.scf->modes;
            port    = dev->fm.scf->port;
            opt_len = (uint8_t)OS9_SCF_OPTCNT;
        } else {
            drvr    = "Null";
            opt_len = (uint8_t)OS9_SCF_OPTCNT;
        }
        if (dev->fm.scf != NULL) {
            memcpy(opts, dev->fm.scf->default_opts, OS9_SCF_OPTCNT);
            if (win != NULL) {
                opts[26] = (uint8_t)(dev->fm.scf->cols > 255u ? 255u : dev->fm.scf->cols);
                opts[27] = (uint8_t)(dev->fm.scf->rows > 255u ? 255u : dev->fm.scf->rows);
                opts[28] = win->win_id;
                opts[29] = 0u;
                opts[30] = win->sty;
                opts[31] = 0u;
                opts[32] = 0u;
                opts[33] = win->fg_idx;
                opts[34] = win->bg_idx;
                opts[35] = win->scr->border_idx;
            }
        }
        opts[0] = OS9_DT_SCF;
        break;

    case OS9_DT_RBF:
        fmgr    = "RBF";
        drvr    = ascii_ieq_n("r0", dev->name, strlen(dev->name)) ? "RAMMer" : "RBFDrv";
        mode    = 0xBFu; /* OS-9 RBF default mode: DIR/EXEC/READ/WRITE */
        opt_len = 20u;
        opts[0] = OS9_DT_RBF;
        if (dev->fm.rbf != NULL) {
            opts[1] = dev->fm.rbf->drive_num;
        }
        opts[3] = 0x80u; /* hard/RAM disk flag */
        break;

    case OS9_DT_PCF:
        fmgr    = "PCF";
        drvr    = "SDDrv";
        mode    = 0xBFu;
        opt_len = 20u;
        opts[0] = OS9_DT_PCF;
        break;

    case OS9_DT_PIPE:
        fmgr    = "PipeMan";
        drvr    = "Piper";
        mode    = OS9_MODE_UPDAT;
        opt_len = 1u;
        opts[0] = OS9_DT_PIPE;
        break;

    default:
        return 0u;
    }

    size_t name_len = strlen(dev->name);
    size_t fmgr_len = strlen(fmgr);
    size_t drvr_len = strlen(drvr);
    size_t name_off = 0x12u + (size_t)opt_len;
    size_t fmgr_off = name_off + name_len + 1u; /* +1 edition byte after name */
    size_t drvr_off = fmgr_off + fmgr_len;
    size_t mod_len  = drvr_off + drvr_len + 3u; /* +3 trailing CRC-24 */
    if (mod_len > cap || mod_len > 128u) {
        return 0u;
    }

    memset(out, 0, mod_len);
    out[0] = OS9_M_ID1;
    out[1] = OS9_M_ID2;
    os9_put_be16(&out[OS9_M_SIZE], (uint16_t)mod_len);
    os9_put_be16(&out[OS9_M_NAME], (uint16_t)name_off);
    out[OS9_M_TYPE] = (uint8_t)(OS9_MT_DEVIC | OS9_ML_OBJCT);
    out[OS9_M_REVS] = (uint8_t)(OS9_MA_REENT | 0x01u);
    uint8_t par = 0xFFu;
    for (unsigned j = 0; j < 8u; j++) {
        par ^= out[j];
    }
    out[OS9_M_PARITY] = par;

    os9_put_be16(&out[0x09u], (uint16_t)fmgr_off); /* M$FMgr */
    os9_put_be16(&out[0x0Bu], (uint16_t)drvr_off); /* M$PDev */
    out[0x0Du] = mode;                             /* M$Mode */
    os9_put_be24(&out[0x0Eu], port);               /* M$Port */
    out[0x11u] = opt_len;                          /* M$Opt  */
    memcpy(&out[0x12u], opts, opt_len);

    (void)write_hibit_name(&out[name_off], dev->name, true);
    out[name_off + name_len] = 1u; /* Edition #1 (read by `ident -m`) */
    (void)write_hibit_name(&out[fmgr_off], fmgr, false);
    (void)write_hibit_name(&out[drvr_off], drvr, false);

    uint8_t crc[3] = { 0xFFu, 0xFFu, 0xFFu };
    os9_crc_update(crc, out, mod_len - 3u);
    out[mod_len - 3u] = (uint8_t)~crc[0];
    out[mod_len - 2u] = (uint8_t)~crc[1];
    out[mod_len - 1u] = (uint8_t)~crc[2];

    if (out_opt_len != NULL) {
        *out_opt_len = opt_len;
    }
    return mod_len;
}

bool os9_io_install_dev_descriptors(os9_io_t *io, os9_kernel_t *k) {
    if (io == NULL || k == NULL) {
        return false;
    }

    /* Stage concatenated descriptors in one temporary 8 KB RAM block (zero stack/BSS). */
    uint16_t tmp_blk = os9_mem_alloc_contig(&k->mem, 1u, OS9_BLK_RAM_IN_USE, false);
    if (tmp_blk == OS9_DAT_FREE) {
        return false;
    }
    uint8_t *buf  = os9_mem_ptr(&k->mem, tmp_blk);
    size_t   used = 0u;
    uint8_t  opt_lens[OS9_MAX_DEVS];
    memset(opt_lens, 0, sizeof(opt_lens));

    for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
        if (!io->devs[i].in_use) continue;
        size_t n = build_dev_descriptor(io, (int)i, buf + used,
                                        OS9_BLOCK_SIZE - used, &opt_lens[i]);
        if (n > 0u) {
            used += n;
        }
    }

    bool ok = false;
    if (used > 0u) {
        int primary = OS9_MOD_INVALID;
        uint8_t err = os9_mod_load_buffer(&k->moddir, &k->mem, buf, used, true, &primary);
        ok = (err == OS9_E_OK || err == OS9_E_KWNMOD);
    }
    os9_mem_release(&k->mem, tmp_blk);
    if (!ok) {
        return false;
    }

    /* Bind each device entry's live `desc_opts` pointer directly into the loaded
     * resident descriptor module so `xmode` edits take effect automatically. */
    for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
        if (!io->devs[i].in_use || opt_lens[i] == 0u) continue;
        size_t nlen = strlen(io->devs[i].name);
        int midx = os9_mod_find(&k->moddir, (const uint8_t *)io->devs[i].name,
                                (uint8_t)nlen, OS9_MT_DEVIC);
        if (midx != OS9_MOD_INVALID) {
            const os9_mod_entry_t *e = &k->moddir.entries[midx];
            if (e->n_blocks == 1u &&
                (uint32_t)e->offset + 0x12u + (uint32_t)opt_lens[i] <= OS9_BLOCK_SIZE) {
                io->devs[i].desc_opts    = os9_mem_ptr(&k->mem, e->blocks[0]) + e->offset + 0x12u;
                io->devs[i].desc_opt_len = opt_lens[i];
                uint8_t snap_n = (opt_lens[i] < OS9_SCF_OPTCNT)
                                     ? opt_lens[i]
                                     : (uint8_t)OS9_SCF_OPTCNT;
                memcpy(io->devs[i].desc_last_opts, io->devs[i].desc_opts, snap_n);
            }
        }
    }
    return true;
}

/* ---- Core I$* Syscall Handlers ---------------------------------------- */

static void io_open_or_create(os9_io_t *io, os9_kernel_t *k, os9_proc_t *p,
                              bool is_create) {
    int local_id = find_free_local_path(p);
    if (local_id < 0) {
        os9_sys_err(p, OS9_E_PTHFUL);
        return;
    }

    char     path[128];
    uint16_t next_x = p->vm.cpu.x;
    if (!read_guest_pathlist(&p->vm, p->vm.cpu.x, path, sizeof(path), &next_x)) {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }

    uint8_t mode = p->vm.cpu.a;
    uint8_t attr = p->vm.cpu.b;
    uint32_t init_size = (is_create && (mode & OS9_MODE_ISIZ))
                             ? (uint32_t)p->vm.cpu.y
                             : 0u;

    int         dev_idx   = -1;
    uint32_t    start_lsn = 0u;
    const char *rel       = NULL;
    uint8_t err = resolve_device_and_rel(io, p, path,
                                         (mode & OS9_MODE_EXEC) != 0u,
                                         &dev_idx, &start_lsn, &rel);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    os9_path_t *pd = alloc_sys_path(io);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_PTHFUL);
        return;
    }

    os9_dev_entry_t *dev = &io->devs[dev_idx];
    /* Dynamic /w allocator (cowin.asm SS.Open): rebind path to first free /w1../w7. */
    if (io->win_mgr != NULL && dev_idx == io->dyn_w_dev_idx) {
        if (rel[0] != '\0') {
            memset(pd, 0, sizeof(*pd));
            os9_sys_err(p, OS9_E_BPNAM);
            return;
        }
        uint8_t wid = os9_win_alloc_dynamic(io->win_mgr);
        if (wid == 0u || wid >= OS9_MAX_WINDOWS || io->win_dev_idx[wid] < 0) {
            memset(pd, 0, sizeof(*pd));
            os9_sys_err(p, OS9_E_MNF);
            return;
        }
        dev_idx = io->win_dev_idx[wid];
        dev     = &io->devs[dev_idx];
    }

    /* And /N, to the first free /N1../N4 (scdwv.asm SS.Open). */
    if (io->dyn_n_alloc != NULL && dev_idx == io->dyn_n_dev_idx && rel[0] == '\0') {
        int n = io->dyn_n_alloc(io->dyn_n_ctx);
        if (n < 0) {
            memset(pd, 0, sizeof(*pd));
            os9_sys_err(p, OS9_E_MNF);
            return;
        }
        dev_idx = io->dyn_n_first + n;
        dev     = &io->devs[dev_idx];
    }

    pd->dev_idx = (uint8_t)dev_idx;
    pd->dt_type = dev->dt_type;
    pd->mode    = mode;

    switch (dev->dt_type) {
    case OS9_DT_RBF:
        if (is_create) {
            err = os9_rbf_create(dev->fm.rbf, start_lsn, rel, mode, attr,
                                 p->user_id, init_size, &k->time, &pd->u.rbf);
        } else {
            err = os9_rbf_open(dev->fm.rbf, start_lsn, rel, mode, &pd->u.rbf);
        }
        break;

    case OS9_DT_SCF:
        if (rel[0] != '\0') {
            err = OS9_E_BPNAM;
        } else {
            sync_scf_from_desc(dev);
            err = os9_scf_open(dev->fm.scf, mode, &pd->u.scf);
            if (err == OS9_E_OK && dev->fm.scf->on_open != NULL) {
                dev->fm.scf->on_open(dev->fm.scf->drv_ctx);
            }
        }
        break;

    case OS9_DT_PIPE:
        err = os9_pipe_open(dev->fm.pipe, rel, mode, p->pid, &pd->u.pipe);
        if (err == OS9_E_OK) {
            pd->mode = pd->u.pipe.mode;
        }
        break;

    case OS9_DT_PCF:
        if (is_create) {
            err = os9_pcf_create(dev->fm.pcf, start_lsn, rel, mode, attr, &pd->u.pcf);
        } else {
            err = os9_pcf_open(dev->fm.pcf, start_lsn, rel, mode, &pd->u.pcf);
        }
        break;

    default:
        err = OS9_E_BTYP;
        break;
    }

    if (err != OS9_E_OK) {
        memset(pd, 0, sizeof(*pd));
        os9_sys_err(p, err);
        return;
    }

    p->paths[local_id] = pd->sys_id;
    p->vm.cpu.a        = (uint8_t)local_id;
    p->vm.cpu.x        = next_x;
    os9_sys_ok(p);
}

static void io_dup(os9_io_t *io, os9_proc_t *p) {
    os9_path_t *pd = get_proc_path(io, p, p->vm.cpu.a);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return;
    }
    int new_local = find_free_local_path(p);
    if (new_local < 0) {
        os9_sys_err(p, OS9_E_PTHFUL);
        return;
    }
    pd->refcount++;
    if (pd->dt_type == OS9_DT_PIPE) {
        os9_pipe_dup(&pd->u.pipe);
    }
    p->paths[new_local] = pd->sys_id;
    p->vm.cpu.a         = (uint8_t)new_local;
    os9_sys_ok(p);
}

static void io_close(os9_io_t *io, os9_kernel_t *k, os9_proc_t *p) {
    uint8_t local_id = p->vm.cpu.a;
    os9_path_t *pd = get_proc_path(io, p, local_id);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return;
    }
    p->paths[local_id] = 0u;
    uint8_t err = close_sys_path(io, k, pd, p->pid);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }
    os9_sys_ok(p);
}

static void io_makdir(os9_io_t *io, os9_kernel_t *k, os9_proc_t *p) {
    char     path[128];
    uint16_t next_x = p->vm.cpu.x;
    if (!read_guest_pathlist(&p->vm, p->vm.cpu.x, path, sizeof(path), &next_x)) {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }

    int         dev_idx   = -1;
    uint32_t    start_lsn = 0u;
    const char *rel       = NULL;
    uint8_t err = resolve_device_and_rel(io, p, path, false,
                                         &dev_idx, &start_lsn, &rel);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    os9_dev_entry_t *dev = &io->devs[dev_idx];
    if (dev->dt_type == OS9_DT_RBF) {
        uint8_t attr = p->vm.cpu.b;
        if (attr == 0u) {
            attr = OS9_MODE_READ | OS9_MODE_WRITE | OS9_MODE_PREAD |
                   OS9_MODE_PWRIT | OS9_MODE_EXEC | OS9_MODE_PEXEC;
        }
        err = os9_rbf_makdir(dev->fm.rbf, start_lsn, rel, attr, p->user_id, &k->time);
    } else if (dev->dt_type == OS9_DT_PCF) {
        err = os9_pcf_makdir(dev->fm.pcf, start_lsn, rel);
    } else {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }
    p->vm.cpu.x = next_x;
    os9_sys_ok(p);
}

static void io_chgdir(os9_io_t *io, os9_proc_t *p) {
    char     path[128];
    uint16_t next_x = p->vm.cpu.x;
    if (!read_guest_pathlist(&p->vm, p->vm.cpu.x, path, sizeof(path), &next_x)) {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }

    uint8_t mode = p->vm.cpu.a;
    bool    want_exec = (mode & (OS9_MODE_EXEC | OS9_MODE_PEXEC)) != 0u;
    bool    want_data = (mode & (OS9_MODE_READ | OS9_MODE_WRITE |
                                 OS9_MODE_PREAD | OS9_MODE_PWRIT)) != 0u;

    int         dev_idx   = -1;
    uint32_t    start_lsn = 0u;
    const char *rel       = NULL;
    /* Match IOMan: if EXEC. bit set in mode, relative path resolves from CXD. */
    uint8_t err = resolve_device_and_rel(io, p, path,
                                         (mode & OS9_MODE_EXEC) != 0u,
                                         &dev_idx, &start_lsn, &rel);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    os9_dev_entry_t *dev = &io->devs[dev_idx];
    uint32_t new_dir_lsn = 0u;
    if (dev->dt_type == OS9_DT_RBF) {
        err = os9_rbf_chgdir(dev->fm.rbf, start_lsn, rel, &new_dir_lsn);
    } else if (dev->dt_type == OS9_DT_PCF) {
        err = os9_pcf_chgdir(dev->fm.pcf, start_lsn, rel, &new_dir_lsn);
    } else {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    if (want_data) {
        proc_set_cwd(p, dev_idx, new_dir_lsn);
    }
    if (want_exec) {
        proc_set_cxd(p, dev_idx, new_dir_lsn);
    }
    p->vm.cpu.x = next_x;
    os9_sys_ok(p);
}

static void io_delete(os9_io_t *io, os9_proc_t *p, bool is_deletx) {
    char     path[128];
    uint16_t next_x = p->vm.cpu.x;
    if (!read_guest_pathlist(&p->vm, p->vm.cpu.x, path, sizeof(path), &next_x)) {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }

    bool use_exec = is_deletx && ((p->vm.cpu.a & OS9_MODE_EXEC) != 0u);
    int         dev_idx   = -1;
    uint32_t    start_lsn = 0u;
    const char *rel       = NULL;
    uint8_t err = resolve_device_and_rel(io, p, path, use_exec,
                                         &dev_idx, &start_lsn, &rel);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    os9_dev_entry_t *dev = &io->devs[dev_idx];
    if (dev->dt_type == OS9_DT_RBF) {
        err = os9_rbf_delete(dev->fm.rbf, start_lsn, rel);
    } else if (dev->dt_type == OS9_DT_PCF) {
        err = os9_pcf_delete(dev->fm.pcf, start_lsn, rel);
    } else if (dev->dt_type == OS9_DT_PIPE) {
        err = os9_pipe_delete(dev->fm.pipe, rel);
    } else if (dev->dt_type == OS9_DT_SCF) {
        err = OS9_E_OK; /* SCF delete returns OK (scf.asm:727). */
    } else {
        err = OS9_E_UNKSVC;
    }

    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }
    p->vm.cpu.x = next_x;
    os9_sys_ok(p);
}

static void io_seek(os9_io_t *io, os9_proc_t *p) {
    os9_path_t *pd = get_proc_path(io, p, p->vm.cpu.a);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return;
    }
    uint32_t pos = ((uint32_t)p->vm.cpu.x << 16) | (uint32_t)p->vm.cpu.u;
    if (pd->dt_type == OS9_DT_RBF) {
        uint8_t err = os9_rbf_seek(&pd->u.rbf, pos);
        if (err != OS9_E_OK) {
            os9_sys_err(p, err);
            return;
        }
    } else if (pd->dt_type == OS9_DT_PCF) {
        uint8_t err = os9_pcf_seek(&pd->u.pcf, pos);
        if (err != OS9_E_OK) {
            os9_sys_err(p, err);
            return;
        }
    }
    /* SCF and PipeMan seek are no-ops returning OK. */
    os9_sys_ok(p);
}

static bool io_read_common(os9_io_t *io, os9_kernel_t *k, os9_proc_t *p,
                           bool line_mode) {
    os9_path_t *pd = get_proc_path(io, p, p->vm.cpu.a);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return true;
    }
    if ((pd->mode & (OS9_MODE_READ | OS9_MODE_EXEC)) == 0u) {
        os9_sys_err(p, OS9_E_BMODE);
        return true;
    }

    uint16_t buf_addr = p->vm.cpu.x;
    uint16_t req      = p->vm.cpu.y;
    if (req == 0u) {
        p->vm.cpu.y = 0u;
        os9_sys_ok(p);
        return true;
    }

    if (pd->dt_type == OS9_DT_RBF || pd->dt_type == OS9_DT_PCF) {
        uint8_t  chunk[OS9_SECTOR_SIZE];
        uint16_t total = 0u;
        while (total < req) {
            uint16_t want = (uint16_t)(req - total);
            if (want > sizeof(chunk)) {
                want = (uint16_t)sizeof(chunk);
            }
            uint16_t got = 0u;
            uint8_t  err = (pd->dt_type == OS9_DT_RBF)
                               ? os9_rbf_read(&pd->u.rbf, chunk, want, line_mode, &got)
                               : os9_pcf_read(&pd->u.pcf, chunk, want, line_mode, &got);
            if (err == OS9_E_EOF) {
                if (total == 0u) {
                    os9_sys_err(p, OS9_E_EOF);
                    return true;
                }
                break;
            }
            if (err != OS9_E_OK) {
                os9_sys_err(p, err);
                return true;
            }
            for (uint16_t i = 0; i < got; i++) {
                if (!os9_vm_write8(&p->vm, (uint16_t)(buf_addr + total + i), chunk[i])) {
                    os9_sys_err(p, OS9_E_READ);
                    return true;
                }
            }
            total = (uint16_t)(total + got);
            if (got < want || (line_mode && got > 0u && chunk[got - 1u] == OS9_C_CR)) {
                break;
            }
        }
        p->vm.cpu.y = total;
        os9_sys_ok(p);
        return true;
    }

    if (pd->dt_type == OS9_DT_SCF) {
        uint16_t done = 0u;
        uint8_t  err  = OS9_E_OK;
        os9_scf_step_t st = os9_scf_read_step(&pd->u.scf, p, buf_addr, req,
                                              line_mode, &done, &err);
        if (st == OS9_SCF_STEP_DONE) {
            if (err == OS9_E_OK) {
                p->vm.cpu.y = done;
                os9_sys_ok(p);
            } else {
                os9_sys_err(p, err);
            }
            return true;
        }
        int slot = proc_slot_index(k, p);
        if (slot < 0) {
            os9_sys_err(p, OS9_E_READ);
            return true;
        }
        os9_io_wait_t *w = &io->waits[slot];
        w->active    = true;
        w->sys_path  = pd->sys_id;
        w->is_write  = false;
        w->line_mode = line_mode;
        w->buf_addr  = buf_addr;
        w->req       = req;
        w->done      = done;
        p->state     = OS9_PROC_WAIT_IO;
        return false;
    }

    if (pd->dt_type == OS9_DT_PIPE) {
        uint16_t    done = 0u;
        uint8_t     err  = OS9_E_OK;
        os9_pipe_t *pipe = pd->u.pipe.pipe;
        os9_pipe_step_t st = os9_pipe_read_step(&pd->u.pipe, p, buf_addr, req,
                                                line_mode, &done, &err);
        if (done > 0u) {
            pump_pipe_waiters(io, k, pipe);
        }
        if (st == OS9_PIPE_STEP_DONE) {
            if (err == OS9_E_OK) {
                p->vm.cpu.y = done;
                os9_sys_ok(p);
            } else {
                os9_sys_err(p, err);
            }
            return true;
        }
        /* Re-try once if pump_pipe_waiters refilled the pipe from a blocked writer. */
        if (pipe->count > 0u || pipe->open_refs <= 1u) {
            st = os9_pipe_read_step(&pd->u.pipe, p, buf_addr, req,
                                    line_mode, &done, &err);
            pump_pipe_waiters(io, k, pipe);
            if (st == OS9_PIPE_STEP_DONE) {
                if (err == OS9_E_OK) {
                    p->vm.cpu.y = done;
                    os9_sys_ok(p);
                } else {
                    os9_sys_err(p, err);
                }
                return true;
            }
        }
        int slot = proc_slot_index(k, p);
        if (slot < 0) {
            os9_sys_err(p, OS9_E_READ);
            return true;
        }
        os9_io_wait_t *w = &io->waits[slot];
        w->active    = true;
        w->sys_path  = pd->sys_id;
        w->is_write  = false;
        w->line_mode = line_mode;
        w->buf_addr  = buf_addr;
        w->req       = req;
        w->done      = done;
        p->state     = OS9_PROC_WAIT_IO;
        return false;
    }

    os9_sys_err(p, OS9_E_UNKSVC);
    return true;
}

static bool io_write_common(os9_io_t *io, os9_kernel_t *k, os9_proc_t *p,
                            bool line_mode) {
    os9_path_t *pd = get_proc_path(io, p, p->vm.cpu.a);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return true;
    }
    if ((pd->mode & OS9_MODE_WRITE) == 0u) {
        os9_sys_err(p, OS9_E_BMODE);
        return true;
    }

    uint16_t buf_addr = p->vm.cpu.x;
    uint16_t req      = p->vm.cpu.y;
    if (req == 0u) {
        p->vm.cpu.y = 0u;
        os9_sys_ok(p);
        return true;
    }

    if (pd->dt_type == OS9_DT_RBF || pd->dt_type == OS9_DT_PCF) {
        uint8_t  chunk[OS9_SECTOR_SIZE];
        uint16_t total = 0u;
        while (total < req) {
            uint16_t want = (uint16_t)(req - total);
            if (want > sizeof(chunk)) {
                want = (uint16_t)sizeof(chunk);
            }
            bool hit_cr = false;
            for (uint16_t i = 0; i < want; i++) {
                if (!os9_vm_read8(&p->vm, (uint16_t)(buf_addr + total + i), &chunk[i])) {
                    os9_sys_err(p, OS9_E_WRITE);
                    return true;
                }
                if (line_mode && chunk[i] == OS9_C_CR) {
                    want   = (uint16_t)(i + 1u);
                    hit_cr = true;
                    break;
                }
            }
            uint16_t put = 0u;
            uint8_t  err = (pd->dt_type == OS9_DT_RBF)
                               ? os9_rbf_write(&pd->u.rbf, chunk, want, false, &k->time, &put)
                               : os9_pcf_write(&pd->u.pcf, chunk, want, false, &put);
            if (err != OS9_E_OK) {
                os9_sys_err(p, err);
                return true;
            }
            total = (uint16_t)(total + put);
            if (hit_cr) {
                break;
            }
        }
        p->vm.cpu.y = total;
        os9_sys_ok(p);
        return true;
    }

    if (pd->dt_type == OS9_DT_SCF) {
        uint16_t done = 0u;
        uint8_t  err  = OS9_E_OK;
        os9_scf_step_t st = os9_scf_write_step(&pd->u.scf, p, buf_addr, req,
                                               line_mode, &done, &err);
        if (st == OS9_SCF_STEP_DONE) {
            if (err == OS9_E_OK) {
                p->vm.cpu.y = done;
                os9_sys_ok(p);
            } else {
                os9_sys_err(p, err);
            }
            return true;
        }
        int slot = proc_slot_index(k, p);
        if (slot < 0) {
            os9_sys_err(p, OS9_E_WRITE);
            return true;
        }
        os9_io_wait_t *w = &io->waits[slot];
        w->active    = true;
        w->sys_path  = pd->sys_id;
        w->is_write  = true;
        w->line_mode = line_mode;
        w->buf_addr  = buf_addr;
        w->req       = req;
        w->done      = done;
        p->state     = OS9_PROC_WAIT_IO;
        return false;
    }

    if (pd->dt_type == OS9_DT_PIPE) {
        uint16_t    done = 0u;
        uint8_t     err  = OS9_E_OK;
        os9_pipe_t *pipe = pd->u.pipe.pipe;
        os9_pipe_step_t st = os9_pipe_write_step(&pd->u.pipe, p, buf_addr, req,
                                                 line_mode, &done, k, &err);
        if (done > 0u) {
            pump_pipe_waiters(io, k, pipe);
        }
        if (st == OS9_PIPE_STEP_DONE) {
            if (err == OS9_E_OK) {
                p->vm.cpu.y = done;
                os9_sys_ok(p);
            } else {
                os9_sys_err(p, err);
            }
            return true;
        }
        /* Re-try once if pump_pipe_waiters drained space. */
        if (pipe->count < OS9_PIPE_BUF_SIZE) {
            st = os9_pipe_write_step(&pd->u.pipe, p, buf_addr, req,
                                     line_mode, &done, k, &err);
            pump_pipe_waiters(io, k, pipe);
            if (st == OS9_PIPE_STEP_DONE) {
                if (err == OS9_E_OK) {
                    p->vm.cpu.y = done;
                    os9_sys_ok(p);
                } else {
                    os9_sys_err(p, err);
                }
                return true;
            }
        }
        int slot = proc_slot_index(k, p);
        if (slot < 0) {
            os9_sys_err(p, OS9_E_WRITE);
            return true;
        }
        os9_io_wait_t *w = &io->waits[slot];
        w->active    = true;
        w->sys_path  = pd->sys_id;
        w->is_write  = true;
        w->line_mode = line_mode;
        w->buf_addr  = buf_addr;
        w->req       = req;
        w->done      = done;
        p->state     = OS9_PROC_WAIT_IO;
        return false;
    }

    os9_sys_err(p, OS9_E_UNKSVC);
    return true;
}

static bool io_getstt(os9_io_t *io, os9_proc_t *p) {
    os9_path_t *pd = get_proc_path(io, p, p->vm.cpu.a);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return true;
    }

    uint8_t code = p->vm.cpu.b;
    if (code == OS9_SS_DEVNM) {
        /* Copy high-bit-terminated device name to [X] (ioman.asm:1410). */
        const char *nm  = io->devs[pd->dev_idx].name;
        size_t      len = strlen(nm);
        if (len > OS9_PD_OPT_SIZE) {
            len = OS9_PD_OPT_SIZE;
        }
        uint16_t dst = p->vm.cpu.x;
        for (size_t i = 0; i < len; i++) {
            uint8_t b = (uint8_t)nm[i] & 0x7Fu;
            if (i + 1u == len) {
                b |= 0x80u;
            }
            if (!os9_vm_write8(&p->vm, (uint16_t)(dst + i), b)) {
                os9_sys_err(p, OS9_E_WRITE);
                return true;
            }
        }
        os9_sys_ok(p);
        return true;
    }

    if (code == OS9_SS_PCALC) {
        if (io->pcalc_ctl.exec == NULL) {
            os9_sys_err(p, OS9_E_UNKSVC);
            return true;
        }
        char     line[160];
        uint16_t src = p->vm.cpu.x;
        size_t   n   = 0u;
        while (n + 1u < sizeof(line)) {
            uint8_t b = 0u;
            if (!os9_vm_read8(&p->vm, (uint16_t)(src + n), &b)) {
                os9_sys_err(p, OS9_E_READ);
                return true;
            }
            if (b == 0u || b == OS9_C_CR || b == OS9_C_LF) {
                break;
            }
            line[n++] = (char)(b & 0x7Fu);
        }
        line[n] = '\0';

        /* Split leading command token and trimmed args. */
        char *cmd = line;
        while (*cmd == ' ' || *cmd == '\t') cmd++;
        char *sp = cmd;
        while (*sp != '\0' && *sp != ' ' && *sp != '\t') sp++;
        char *args = sp;
        if (*sp != '\0') {
            *sp = '\0';
            args = sp + 1;
            while (*args == ' ' || *args == '\t') args++;
        }

        char   resp[512];
        size_t resp_cap = (p->vm.cpu.y < sizeof(resp)) ? (size_t)p->vm.cpu.y : sizeof(resp);
        size_t resp_len = 0u;
        uint8_t err = io->pcalc_ctl.exec(io->pcalc_ctl.ctx, cmd, args,
                                         resp, resp_cap, &resp_len);
        if (resp_len > resp_cap) {
            resp_len = resp_cap;
        }
        uint16_t dst = p->vm.cpu.u;
        for (size_t i = 0; i < resp_len; i++) {
            if (!os9_vm_write8(&p->vm, (uint16_t)(dst + i), (uint8_t)resp[i])) {
                os9_sys_err(p, OS9_E_WRITE);
                return true;
            }
        }
        p->vm.cpu.y = (uint16_t)resp_len;
        if (err == OS9_E_OK) {
            os9_sys_ok(p);
        } else {
            os9_sys_err(p, err);
        }
        return true;
    }

    uint8_t err = OS9_E_UNKSVC;
    switch (pd->dt_type) {
    case OS9_DT_RBF:
        err = os9_rbf_getstt(&pd->u.rbf, p, code);
        break;
    case OS9_DT_SCF:
        err = os9_scf_getstt(&pd->u.scf, p, code);
        break;
    case OS9_DT_PIPE:
        err = os9_pipe_getstt(&pd->u.pipe, p, code);
        break;
    case OS9_DT_PCF:
        err = os9_pcf_getstt(&pd->u.pcf, p, code);
        break;
    default:
        err = OS9_E_UNKSVC;
        break;
    }

    if (err == OS9_E_OK) {
        if (p->state == OS9_PROC_WAIT_IO) {
            return false; /* Blocked (e.g., interactive SS.MnSel pull-down) */
        }
        os9_sys_ok(p);
    } else {
        os9_sys_err(p, err);
    }
    return true;
}

static bool io_setstt(os9_io_t *io, os9_kernel_t *k, os9_proc_t *p) {
    os9_path_t *pd = get_proc_path(io, p, p->vm.cpu.a);
    if (pd == NULL) {
        os9_sys_err(p, OS9_E_BPNUM);
        return true;
    }

    uint8_t code = p->vm.cpu.b;
    uint8_t err  = OS9_E_UNKSVC;
    switch (pd->dt_type) {
    case OS9_DT_RBF:
        err = os9_rbf_setstt(&pd->u.rbf, p, code, &k->time);
        break;
    case OS9_DT_SCF:
        err = os9_scf_setstt(&pd->u.scf, p, code, k);
        break;
    case OS9_DT_PIPE:
        err = os9_pipe_setstt(&pd->u.pipe, p, code, k);
        break;
    case OS9_DT_PCF:
        err = os9_pcf_setstt(&pd->u.pcf, p, code);
        break;
    default:
        err = OS9_E_UNKSVC;
        break;
    }

    if (err == OS9_E_OK) {
        os9_sys_ok(p);
    } else {
        os9_sys_err(p, err);
    }
    return (p->state == OS9_PROC_READY);
}

static void io_attach(os9_io_t *io, os9_proc_t *p) {
    char     path[64];
    uint16_t next_x = p->vm.cpu.x;
    if (!read_guest_pathlist(&p->vm, p->vm.cpu.x, path, sizeof(path), &next_x)) {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }
    const char *nm = (path[0] == '/') ? (path + 1) : path;
    int dev_idx = find_dev_by_name(io, nm, strlen(nm));
    if (dev_idx < 0) {
        os9_sys_err(p, OS9_E_PNNF);
        return;
    }
    p->vm.cpu.x = next_x;
    p->vm.cpu.u = (uint16_t)(0xE000u + (uint16_t)dev_idx);
    os9_win_t *w = named_win(io, dev_idx);
    if (w != NULL) {
        sync_scf_from_desc(&io->devs[dev_idx]);
        os9_win_on_attach(w);
    }
    os9_sys_ok(p);
}

/* U is what I$Attach gave. */
static void io_detach(os9_io_t *io, os9_proc_t *p) {
    uint16_t u = p->vm.cpu.u;
    if (u >= 0xE000u && u - 0xE000u < OS9_MAX_DEVS) {
        os9_win_t *w = named_win(io, (int)(u - 0xE000u));
        if (w != NULL) os9_win_on_detach(w);
    }
    os9_sys_ok(p);
}

/* ---- Kernel Hook Callbacks -------------------------------------------- */

static bool hook_on_io_call(os9_kernel_t *k, os9_proc_t *p, uint8_t func,
                            void *ctx) {
    os9_io_t *io = (os9_io_t *)ctx;
    switch (func) {
    case OS9_I_ATTACH:
        io_attach(io, p);
        return true;
    case OS9_I_DETACH:
        io_detach(io, p);
        return true;
    case OS9_I_DUP:
        io_dup(io, p);
        return true;
    case OS9_I_CREATE:
        io_open_or_create(io, k, p, true);
        return true;
    case OS9_I_OPEN:
        io_open_or_create(io, k, p, false);
        return true;
    case OS9_I_MAKDIR:
        io_makdir(io, k, p);
        return true;
    case OS9_I_CHGDIR:
        io_chgdir(io, p);
        return true;
    case OS9_I_DELETE:
        io_delete(io, p, false);
        return true;
    case OS9_I_DELETX:
        io_delete(io, p, true);
        return true;
    case OS9_I_SEEK:
        io_seek(io, p);
        return true;
    case OS9_I_READ:
        return io_read_common(io, k, p, false);
    case OS9_I_READLN:
        return io_read_common(io, k, p, true);
    case OS9_I_WRITE:
        return io_write_common(io, k, p, false);
    case OS9_I_WRITLN:
        return io_write_common(io, k, p, true);
    case OS9_I_GETSTT:
        return io_getstt(io, p);
    case OS9_I_SETSTT:
        return io_setstt(io, k, p);
    case OS9_I_CLOSE:
        io_close(io, k, p);
        return true;
    default:
        os9_sys_err(p, OS9_E_UNKSVC);
        return true;
    }
}

/* Load an OS-9 module file from an RBF or PCF volume into `k->moddir` using
 * temporary blocks from `k->mem` (zero malloc, zero large static SRAM buffers). */
static uint8_t load_storage_module_internal(os9_io_t *io, os9_kernel_t *k,
                                            os9_proc_t *p, const char *path,
                                            uint8_t type_lang, int *out_mod_idx) {
    (void)type_lang;
    int         dev_idx   = -1;
    uint32_t    start_lsn = 0u;
    const char *rel       = NULL;
    uint8_t err = resolve_device_and_rel(io, p, path, true,
                                         &dev_idx, &start_lsn, &rel);
    if (err != OS9_E_OK) {
        return err;
    }
    os9_dev_entry_t *dev = &io->devs[dev_idx];
    if (dev->dt_type != OS9_DT_RBF && dev->dt_type != OS9_DT_PCF) {
        return OS9_E_BPNAM;
    }

    bool is_pcf = (dev->dt_type == OS9_DT_PCF);
    os9_rbf_path_t rbf_p;
    os9_pcf_path_t pcf_p;
    uint32_t file_size = 0u;

    if (is_pcf) {
        err = os9_pcf_open(dev->fm.pcf, start_lsn, rel,
                           OS9_MODE_READ | OS9_MODE_EXEC, &pcf_p);
        if (err != OS9_E_OK) {
            return err;
        }
        file_size = pcf_p.size;
    } else {
        err = os9_rbf_open(dev->fm.rbf, start_lsn, rel,
                           OS9_MODE_READ | OS9_MODE_EXEC, &rbf_p);
        if (err != OS9_E_OK) {
            return err;
        }
        file_size = rbf_p.size;
    }

    if (file_size < OS9_M_IDSIZE + 3u || file_size > 65536u) {
        if (is_pcf) (void)os9_pcf_close(&pcf_p);
        else        (void)os9_rbf_close(&rbf_p, &k->time);
        return OS9_E_BMID;
    }

    uint16_t n_blocks  = (uint16_t)((file_size + OS9_BLOCK_SIZE - 1u) / OS9_BLOCK_SIZE);
    uint16_t first_blk = os9_mem_alloc_contig(&k->mem, n_blocks,
                                              OS9_BLK_RAM_IN_USE, false);
    if (first_blk == OS9_DAT_FREE) {
        if (is_pcf) (void)os9_pcf_close(&pcf_p);
        else        (void)os9_rbf_close(&rbf_p, &k->time);
        return OS9_E_NORAM;
    }

    uint8_t *tmp = os9_mem_ptr(&k->mem, first_blk);
    uint32_t pos = 0u;
    while (pos < file_size) {
        uint16_t chunk = (uint16_t)((file_size - pos > OS9_SECTOR_SIZE)
                                        ? OS9_SECTOR_SIZE
                                        : (file_size - pos));
        uint16_t got = 0u;
        err = is_pcf ? os9_pcf_read(&pcf_p, tmp + pos, chunk, false, &got)
                     : os9_rbf_read(&rbf_p, tmp + pos, chunk, false, &got);
        if (err != OS9_E_OK || got == 0u) {
            for (uint16_t i = 0; i < n_blocks; i++) {
                os9_mem_release(&k->mem, (uint16_t)(first_blk + i));
            }
            if (is_pcf) (void)os9_pcf_close(&pcf_p);
            else        (void)os9_rbf_close(&rbf_p, &k->time);
            return (err != OS9_E_OK) ? err : OS9_E_READ;
        }
        pos += got;
    }
    if (is_pcf) (void)os9_pcf_close(&pcf_p);
    else        (void)os9_rbf_close(&rbf_p, &k->time);

    int primary = OS9_MOD_INVALID;
    err = os9_mod_load_buffer(&k->moddir, &k->mem, tmp, file_size, false, &primary);

    for (uint16_t i = 0; i < n_blocks; i++) {
        os9_mem_release(&k->mem, (uint16_t)(first_blk + i));
    }

    if ((err == OS9_E_OK || err == OS9_E_KWNMOD) && primary != OS9_MOD_INVALID) {
        *out_mod_idx = primary;
        return OS9_E_OK;
    }
    return err;
}

static uint8_t hook_on_load_module(os9_kernel_t *k, os9_proc_t *p,
                                   const char *path, uint8_t type_lang,
                                   int *out_mod_idx, void *ctx) {
    os9_io_t *io = (os9_io_t *)ctx;
    return load_storage_module_internal(io, k, p, path, type_lang, out_mod_idx);
}

static void hook_on_fork_io(os9_kernel_t *k, os9_proc_t *parent,
                            os9_proc_t *child, void *ctx) {
    (void)k;
    os9_io_t *io = (os9_io_t *)ctx;
    memcpy(child->dio, parent->dio, sizeof(child->dio));

    /* OS-9 F$Fork inherits paths 0, 1, 2 (ffork.asm:129, 209). */
    for (unsigned i = 0; i < 3u; i++) {
        uint8_t sys_id = parent->paths[i];
        if (sys_id == 0u) {
            child->paths[i] = 0u;
            continue;
        }
        os9_path_t *pd = get_sys_path(io, sys_id);
        if (pd == NULL) {
            child->paths[i] = 0u;
            continue;
        }
        pd->refcount++;
        if (pd->dt_type == OS9_DT_PIPE) {
            os9_pipe_dup(&pd->u.pipe);
        }
        child->paths[i] = sys_id;
    }
}

static void hook_on_chain_io(os9_kernel_t *k, os9_proc_t *p, void *ctx) {
    (void)k;
    os9_io_t *io = (os9_io_t *)ctx;
    if (io->win_mgr != NULL) {
        os9_win_on_proc_chain(io->win_mgr, p->pid);
    }
}

static void hook_on_exit_io(os9_kernel_t *k, os9_proc_t *p, void *ctx) {
    os9_io_t *io = (os9_io_t *)ctx;
    os9_scf_dev_t *unpause_dev = NULL;
    int slot = proc_slot_index(k, p);
    if (slot >= 0) {
        if (io->waits[slot].active && io->waits[slot].is_write) {
            os9_path_t *wpd = get_sys_path(io, io->waits[slot].sys_path);
            if (wpd != NULL && wpd->dt_type == OS9_DT_SCF && wpd->u.scf.dev != NULL) {
                unpause_dev = wpd->u.scf.dev;
            }
        }
        io->waits[slot].active = false;
    }
    for (unsigned i = 0; i < OS9_PROC_PATHS; i++) {
        uint8_t sys_id = p->paths[i];
        if (sys_id != 0u) {
            p->paths[i] = 0u;
            os9_path_t *pd = get_sys_path(io, sys_id);
            (void)close_sys_path(io, k, pd, p->pid);
        }
    }
    if (io->win_mgr != NULL) {
        os9_win_on_proc_exit(io->win_mgr, p->pid);
    }
    if (unpause_dev != NULL && unpause_dev->paused) {
        unpause_dev->paused        = false;
        unpause_dev->pause_consume = false;
        os9_io_scf_pump_tx(io, k, unpause_dev);
    }
}

static void hook_on_io_cancel(os9_kernel_t *k, os9_proc_t *p, uint8_t sig,
                              void *ctx) {
    os9_io_t *io = (os9_io_t *)ctx;
    if (io->win_mgr != NULL && os9_win_mv_dd_cancel_pid(io->win_mgr, p->pid, sig)) {
        return;
    }
    int slot = proc_slot_index(k, p);
    if (slot < 0) {
        return;
    }
    os9_io_wait_t *w = &io->waits[slot];
    if (!w->active) {
        return;
    }
    os9_scf_dev_t *unpause_dev = NULL;
    os9_path_t *pd = get_sys_path(io, w->sys_path);
    if (pd != NULL && pd->dt_type == OS9_DT_SCF && pd->u.scf.dev != NULL) {
        os9_scf_dev_t *dev = pd->u.scf.dev;
        if (w->is_write && dev->paused) {
            dev->paused        = false;
            dev->pause_consume = false;
            unpause_dev        = dev;
        }
        if (w->line_mode && (sig == OS9_S_ABORT || sig == OS9_S_INTRPT) &&
            pd->u.scf.opts[OS9_SCF_EKO] != 0u && dev->tx_byte != NULL) {
            dev->tx_byte(dev->tx_ctx, OS9_C_CR);
            if (pd->u.scf.opts[OS9_SCF_ALF] != 0u) {
                dev->tx_byte(dev->tx_ctx, OS9_C_LF);
            }
        }
        dev->edit_in_progress = false;
        dev->edit_len         = 0u;
        if (w->is_write) os9_scf_release(dev, p->pid);
    }
    w->active = false;
    os9_sys_err(p, sig);
    if (unpause_dev != NULL) {
        os9_io_scf_pump_tx(io, k, unpause_dev);
    }
}

/* An SS.SSig whose data came while another signal was pending (os9_io_scf_wake). */
static void hook_on_signal_taken(os9_kernel_t *k, os9_proc_t *p, void *ctx) {
    os9_io_t *io = (os9_io_t *)ctx;
    for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
        os9_dev_entry_t *d = &io->devs[i];
        if (d->in_use && d->dt_type == OS9_DT_SCF && d->fm.scf->ssig_pid == p->pid &&
            d->fm.scf->rx_count > 0u) {
            os9_io_scf_wake(io, k, d->fm.scf);
        }
    }
}

static void hook_on_perr(os9_kernel_t *k, os9_proc_t *p,
                         const char *msg, size_t len, void *ctx) {
    os9_io_t *io = (os9_io_t *)ctx;
    os9_path_t *pd = get_proc_path(io, p, 2u); /* stderr */
    if (pd == NULL) {
        return;
    }
    if (pd->dt_type == OS9_DT_SCF) {
        os9_scf_dev_t *dev = pd->u.scf.dev;
        if (dev != NULL && !dev->is_null && dev->tx_byte != NULL) {
            for (size_t i = 0; i < len; i++) {
                uint8_t ch = (uint8_t)msg[i];
                dev->tx_byte(dev->tx_ctx, ch);
                if (ch == OS9_C_CR && pd->u.scf.opts[OS9_SCF_ALF] != 0u) {
                    dev->tx_byte(dev->tx_ctx, OS9_C_LF);
                }
            }
        }
    } else if (pd->dt_type == OS9_DT_RBF) {
        uint16_t put = 0u;
        (void)os9_rbf_write(&pd->u.rbf, (const uint8_t *)msg,
                            (uint16_t)len, false, &k->time, &put);
    } else if (pd->dt_type == OS9_DT_PCF) {
        uint16_t put = 0u;
        (void)os9_pcf_write(&pd->u.pcf, (const uint8_t *)msg,
                            (uint16_t)len, false, &put);
    }
}

/* ---- Public Setup & Host/Hardware Drivers API ------------------------- */

static int alloc_dev_slot(os9_io_t *io, const char *name, uint8_t dt_type) {
    if (io == NULL || name == NULL || name[0] == '\0') {
        return -1;
    }
    size_t len = strlen(name);
    if (len >= OS9_DEV_NAME_MAX) {
        return -1;
    }
    /* Reuse existing slot with same name if re-registering. */
    for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
        if (io->devs[i].in_use && ascii_ieq_n(io->devs[i].name, name, len)) {
            io->devs[i].dt_type = dt_type;
            return (int)i;
        }
    }
    for (unsigned i = 0; i < OS9_MAX_DEVS; i++) {
        if (!io->devs[i].in_use) {
            memset(&io->devs[i], 0, sizeof(io->devs[i]));
            io->devs[i].in_use  = true;
            io->devs[i].dt_type = dt_type;
            memcpy(io->devs[i].name, name, len + 1u);
            return (int)i;
        }
    }
    return -1;
}

void os9_io_init(os9_io_t *io) {
    memset(io, 0, sizeof(*io));
    io->dd_dev_idx    = -1;
    io->dd_target_idx = -1;
    io->dyn_w_dev_idx = -1;
    io->dyn_n_dev_idx = -1;
    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        io->win_dev_idx[i] = -1;
    }
    os9_rbf_cache_init(&io->rbf_cache);
    os9_pipeman_init(&io->pipeman);
    os9_scf_dev_init(&io->nil_dev, NULL, NULL, 80u, 24u, true);

    /* Built-in /pipe and /nil devices. */
    int pipe_slot = alloc_dev_slot(io, "pipe", OS9_DT_PIPE);
    if (pipe_slot >= 0) {
        io->devs[pipe_slot].fm.pipe = &io->pipeman;
    }
    (void)os9_io_register_scf(io, "nil", &io->nil_dev);
}

void os9_io_attach_kernel(os9_io_t *io, os9_kernel_t *k) {
    os9_io_hooks_t hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.ctx            = io;
    hooks.on_io_call     = hook_on_io_call;
    hooks.on_load_module = hook_on_load_module;
    hooks.on_fork_io     = hook_on_fork_io;
    hooks.on_chain_io    = hook_on_chain_io;
    hooks.on_exit_io     = hook_on_exit_io;
    hooks.on_io_cancel   = hook_on_io_cancel;
    hooks.on_signal_taken = hook_on_signal_taken;
    hooks.on_perr        = hook_on_perr;
    os9_kernel_set_io_hooks(k, &hooks);
}

int os9_io_register_rbf(os9_io_t *io, const char *name, os9_rbf_vol_t *vol,
                        bool set_default_dd) {
    int idx = alloc_dev_slot(io, name, OS9_DT_RBF);
    if (idx < 0) {
        return -1;
    }
    io->devs[idx].fm.rbf = vol;
    if (set_default_dd || io->dd_target_idx < 0) {
        os9_io_set_default_dd(io, idx);
    }
    return idx;
}

int os9_io_register_scf(os9_io_t *io, const char *name, os9_scf_dev_t *dev) {
    int idx = alloc_dev_slot(io, name, OS9_DT_SCF);
    if (idx < 0) {
        return -1;
    }
    io->devs[idx].fm.scf = dev;
    return idx;
}

int os9_io_register_pcf(os9_io_t *io, const char *name, os9_pcf_vol_t *vol) {
    int idx = alloc_dev_slot(io, name, OS9_DT_PCF);
    if (idx < 0) {
        return -1;
    }
    io->devs[idx].fm.pcf = vol;
    return idx;
}

static void win_scf_on_open_cb(void *ctx) {
    os9_win_on_open((os9_win_t *)ctx);
}

static void win_scf_on_close_cb(void *ctx) {
    os9_win_on_close((os9_win_t *)ctx);
}

/* The window P$SelP names: its path's, unless that is not to a window. */
static os9_win_t *selected_win_cb(void *ctx, const os9_proc_t *p) {
    os9_io_t *io = (os9_io_t *)ctx;
    const os9_path_t *pd = (p->sel_path < OS9_PROC_PATHS)
                               ? get_sys_path(io, p->paths[p->sel_path]) : NULL;
    const os9_win_t *w = (pd != NULL) ? find_win_for_dev(io, pd->dev_idx) : NULL;
    return (w != NULL) ? os9_win_get(io->win_mgr, w->win_id) : NULL;
}

bool os9_io_register_win_mgr(os9_io_t *io, os9_win_mgr_t *wm) {
    if (io == NULL || wm == NULL) return false;
    io->win_mgr      = wm;
    wm->selected_win = selected_win_cb;
    wm->selected_ctx = io;

    for (unsigned i = 0; i < OS9_MAX_WINDOWS; i++) {
        os9_win_t *w = &wm->wins[i];
        w->scf.on_open  = win_scf_on_open_cb;
        w->scf.on_close = win_scf_on_close_cb;

        char nm[8];
        if (i == 0u) {
            nm[0] = 't'; nm[1] = 'e'; nm[2] = 'r'; nm[3] = 'm'; nm[4] = '\0';
        } else {
            nm[0] = 'w'; nm[1] = (char)('0' + i); nm[2] = '\0';
        }
        int idx = os9_io_register_scf(io, nm, &w->scf);
        if (idx < 0) return false;
        io->win_dev_idx[i] = idx;
    }

    /* Register /w dynamic wildcard window allocator. */
    int widx = os9_io_register_scf(io, "w", &wm->wins[0].scf);
    if (widx < 0) return false;
    io->dyn_w_dev_idx = widx;
    return true;
}

bool os9_io_register_scf_wildcard(os9_io_t *io, const char *name, int first_dev_idx,
                                  int (*alloc)(void *ctx), void *ctx) {
    int idx = os9_io_register_scf(io, name, io->devs[first_dev_idx].fm.scf);
    if (idx < 0) return false;
    io->dyn_n_dev_idx = idx;
    io->dyn_n_first   = first_dev_idx;
    io->dyn_n_alloc   = alloc;
    io->dyn_n_ctx     = ctx;
    return true;
}

void os9_io_set_default_dd(os9_io_t *io, int dev_idx) {
    if (io == NULL || dev_idx < 0 || dev_idx >= (int)OS9_MAX_DEVS ||
        !io->devs[dev_idx].in_use || dev_idx == io->dd_dev_idx) {
        return;
    }
    const os9_dev_entry_t *tgt = &io->devs[dev_idx];
    if (tgt->dt_type != OS9_DT_RBF && tgt->dt_type != OS9_DT_PCF) {
        return;
    }
    if (io->dd_dev_idx < 0) {
        int slot = alloc_dev_slot(io, "dd", tgt->dt_type);
        if (slot < 0) {
            return;
        }
        io->dd_dev_idx = slot;
    }
    io->devs[io->dd_dev_idx].dt_type = tgt->dt_type;
    io->devs[io->dd_dev_idx].fm      = tgt->fm;
    io->dd_target_idx                = dev_idx;
}

bool os9_io_set_default_dd_by_name(os9_io_t *io, const char *dev_name) {
    if (io == NULL || dev_name == NULL || dev_name[0] == '\0') {
        return false;
    }
    if (dev_name[0] == '/') {
        dev_name++;
    }
    size_t len = strlen(dev_name);
    if (len == 0u || ascii_ieq_n("dd", dev_name, len)) {
        return false;
    }
    int idx = find_dev_by_name(io, dev_name, len);
    if (idx < 0) {
        return false;
    }
    const os9_dev_entry_t *tgt = &io->devs[idx];
    if (tgt->dt_type == OS9_DT_RBF) {
        if (tgt->fm.rbf == NULL || !tgt->fm.rbf->mounted) {
            return false;
        }
    } else if (tgt->dt_type == OS9_DT_PCF) {
        if (tgt->fm.pcf == NULL || !tgt->fm.pcf->mounted) {
            return false;
        }
    } else {
        return false;
    }
    os9_io_set_default_dd(io, idx);
    return (io->dd_dev_idx >= 0 && io->dd_target_idx == idx);
}

const char *os9_io_get_dd_target_name(const os9_io_t *io) {
    if (io == NULL || io->dd_target_idx < 0 ||
        io->dd_target_idx >= (int)OS9_MAX_DEVS ||
        !io->devs[io->dd_target_idx].in_use) {
        return NULL;
    }
    return io->devs[io->dd_target_idx].name;
}

uint8_t os9_io_init_proc(os9_io_t *io, os9_kernel_t *k, uint8_t pid,
                         const char *term_dev,
                         const char *cwd_path, const char *cxd_path) {
    os9_proc_t *p = os9_kernel_find_proc(k, pid);
    if (p == NULL) {
        return OS9_E_IPRCID;
    }

    /* 1. Open terminal device once and dup onto local paths 0, 1, 2
     *    (matching OS-9 SysGo so tmode on path 0 updates stdin/stdout/stderr). */
    if (term_dev != NULL && term_dev[0] != '\0') {
        const char *nm = (term_dev[0] == '/') ? (term_dev + 1) : term_dev;
        int dev_idx = find_dev_by_name(io, nm, strlen(nm));
        if (dev_idx < 0 || io->devs[dev_idx].dt_type != OS9_DT_SCF) {
            return OS9_E_PNNF;
        }
        os9_path_t *pd = alloc_sys_path(io);
        if (pd == NULL) {
            return OS9_E_PTHFUL;
        }
        pd->dev_idx  = (uint8_t)dev_idx;
        pd->dt_type  = OS9_DT_SCF;
        pd->mode     = OS9_MODE_UPDAT;
        pd->refcount = 3u;
        sync_scf_from_desc(&io->devs[dev_idx]);
        uint8_t err = os9_scf_open(io->devs[dev_idx].fm.scf, OS9_MODE_UPDAT, &pd->u.scf);
        if (err != OS9_E_OK) {
            memset(pd, 0, sizeof(*pd));
            return err;
        }
        if (io->devs[dev_idx].fm.scf->on_open != NULL) {
            io->devs[dev_idx].fm.scf->on_open(io->devs[dev_idx].fm.scf->drv_ctx);
        }
        p->paths[0] = pd->sys_id;
        p->paths[1] = pd->sys_id;
        p->paths[2] = pd->sys_id;
        io->devs[dev_idx].fm.scf->last_proc_pid = pid;
    }

    /* 2. Set CWD. */
    if (cwd_path != NULL && cwd_path[0] != '\0') {
        int         dev_idx   = -1;
        uint32_t    start_lsn = 0u;
        const char *rel       = NULL;
        uint8_t err = resolve_device_and_rel(io, p, cwd_path, false,
                                             &dev_idx, &start_lsn, &rel);
        if (err != OS9_E_OK) {
            return err;
        }
        uint32_t dir_lsn = 0u;
        if (io->devs[dev_idx].dt_type == OS9_DT_PCF) {
            err = os9_pcf_chgdir(io->devs[dev_idx].fm.pcf, start_lsn, rel, &dir_lsn);
        } else {
            err = os9_rbf_chgdir(io->devs[dev_idx].fm.rbf, start_lsn, rel, &dir_lsn);
        }
        if (err != OS9_E_OK) {
            return err;
        }
        proc_set_cwd(p, dev_idx, dir_lsn);
    }

    /* 3. Set CXD. */
    if (cxd_path != NULL && cxd_path[0] != '\0') {
        int         dev_idx   = -1;
        uint32_t    start_lsn = 0u;
        const char *rel       = NULL;
        uint8_t err = resolve_device_and_rel(io, p, cxd_path, false,
                                             &dev_idx, &start_lsn, &rel);
        if (err != OS9_E_OK) {
            return err;
        }
        uint32_t dir_lsn = 0u;
        if (io->devs[dev_idx].dt_type == OS9_DT_PCF) {
            err = os9_pcf_chgdir(io->devs[dev_idx].fm.pcf, start_lsn, rel, &dir_lsn);
        } else {
            err = os9_rbf_chgdir(io->devs[dev_idx].fm.rbf, start_lsn, rel, &dir_lsn);
        }
        if (err != OS9_E_OK) {
            return err;
        }
        proc_set_cxd(p, dev_idx, dir_lsn);
    }

    return OS9_E_OK;
}

uint8_t os9_io_load_module_file(os9_io_t *io, os9_kernel_t *k,
                                const char *abs_path, int *out_mod_idx) {
    int idx = OS9_MOD_INVALID;
    uint8_t err = load_storage_module_internal(io, k, NULL, abs_path, 0u, &idx);
    if (err == OS9_E_OK && out_mod_idx != NULL) {
        *out_mod_idx = idx;
    }
    return err;
}

bool os9_io_file_exists(os9_io_t *io, const char *abs_path) {
    if (io == NULL || abs_path == NULL || abs_path[0] != '/') {
        return false;
    }
    int         dev_idx   = -1;
    uint32_t    start_lsn = 0u;
    const char *rel       = NULL;
    if (resolve_device_and_rel(io, NULL, abs_path, false,
                               &dev_idx, &start_lsn, &rel) != OS9_E_OK) {
        return false;
    }
    os9_dev_entry_t *dev = &io->devs[dev_idx];
    if (dev->dt_type == OS9_DT_RBF && dev->fm.rbf != NULL) {
        os9_rbf_path_t rp;
        if (os9_rbf_open(dev->fm.rbf, start_lsn, rel, OS9_MODE_READ, &rp) == OS9_E_OK) {
            (void)os9_rbf_close(&rp, NULL);
            return true;
        }
    } else if (dev->dt_type == OS9_DT_PCF && dev->fm.pcf != NULL) {
        os9_pcf_path_t pp;
        if (os9_pcf_open(dev->fm.pcf, start_lsn, rel, OS9_MODE_READ, &pp) == OS9_E_OK) {
            (void)os9_pcf_close(&pp);
            return true;
        }
    }
    return false;
}

void os9_io_scf_feed(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev,
                     uint8_t ch) {
    if (io != NULL && io->win_mgr != NULL && os9_win_mv_dd_key(io->win_mgr, dev, ch)) {
        return;
    }
    uint8_t sig = 0u;
    (void)os9_scf_push_rx(dev, ch, &sig);

    if (sig != 0u && k != NULL) {
        /* Deliver keyboard interrupt/abort to last active process on this device. */
        if (dev->last_proc_pid != 0u) {
            (void)os9_kernel_send_signal(k, dev->last_proc_pid, sig);
        }
        /* Pump writers in case another process was paused on this device (M9). */
        os9_io_scf_pump_tx(io, k, dev);
        return;
    }

    if (k != NULL) {
        os9_io_scf_wake(io, k, dev);
    }
}

void os9_io_scf_wake(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev) {
    if (dev->ssig_pid != 0u && dev->ssig_code != 0u && dev->rx_count > 0u) {
        /* With another signal pending it stays armed until that is taken: `telnet`
         * waits for a key and for the network, and would never hear of this one. */
        if (os9_kernel_send_signal(k, dev->ssig_pid, dev->ssig_code) != OS9_E_USIGP) {
            dev->ssig_pid  = 0u;
            dev->ssig_code = 0u;
        }
    }
    pump_scf_waiters(io, k, dev);
    os9_io_scf_pump_tx(io, k, dev);
}

void os9_io_scf_hangup(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev) {
    os9_scf_push_hangup(dev);
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        os9_proc_t *p = &k->procs[i];
        if (p->state == OS9_PROC_FREE || p->state == OS9_PROC_ZOMBIE ||
            (p->p_state_flags & OS9_PS_CONDEM) != 0u) {
            continue;
        }
        for (unsigned j = 0; j < OS9_PROC_PATHS; j++) {
            const os9_path_t *pd = get_sys_path(io, p->paths[j]);
            if (pd == NULL || pd->dt_type != OS9_DT_SCF || pd->u.scf.dev != dev) continue;
            p->pending_sig = 0u;
            (void)os9_kernel_send_signal(k, p->pid, OS9_S_HUP);
            break;
        }
    }
}

void os9_io_scf_feed_eof(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev) {
    os9_scf_push_eof(dev);
    if (k != NULL) {
        pump_scf_waiters(io, k, dev);
        os9_io_scf_pump_tx(io, k, dev);
    }
}

void os9_io_scf_pump_tx(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev) {
    if (io == NULL || k == NULL || dev == NULL) return;
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        os9_io_wait_t *w = &io->waits[i];
        if (!w->active || !w->is_write) {
            continue;
        }
        os9_proc_t *p = &k->procs[i];
        if (p->state != OS9_PROC_WAIT_IO) {
            continue; /* woken by a signal: hook_on_io_cancel ends the write */
        }
        os9_path_t *pd = get_sys_path(io, w->sys_path);
        if (pd == NULL || pd->dt_type != OS9_DT_SCF || pd->u.scf.dev != dev) {
            continue;
        }
        uint8_t err = OS9_E_OK;
        os9_scf_step_t st = os9_scf_write_step(&pd->u.scf, p, w->buf_addr,
                                               w->req, w->line_mode,
                                               &w->done, &err);
        if (st == OS9_SCF_STEP_DONE) {
            finish_waiter(p, w, err);
        }
        if (dev->tx_ready != NULL && !dev->tx_ready(dev->tx_ctx)) {
            break;
        }
    }
}

bool os9_io_scf_has_waiter(const os9_io_t *io, const os9_scf_dev_t *dev) {
    if (dev != NULL && dev->ssig_pid != 0u) {
        return true;
    }
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        if (!io->waits[i].active || io->waits[i].is_write) {
            continue;
        }
        uint8_t sid = io->waits[i].sys_path;
        if (sid > 0u && sid <= OS9_MAX_PATHS) {
            const os9_path_t *pd = &io->paths[sid - 1u];
            if (pd->in_use && pd->dt_type == OS9_DT_SCF && pd->u.scf.dev == dev) {
                return true;
            }
        }
    }
    return false;
}

void os9_io_set_pcalc_ctl(os9_io_t *io, const os9_pcalc_ctl_t *ctl) {
    if (io == NULL) return;
    if (ctl != NULL) {
        io->pcalc_ctl = *ctl;
    } else {
        memset(&io->pcalc_ctl, 0, sizeof(io->pcalc_ctl));
    }
}

bool os9_io_dev_is_busy(const os9_io_t *io, const os9_kernel_t *k,
                        const char *dev_name) {
    if (io == NULL || dev_name == NULL) return false;
    int idx = find_dev_by_name(io, dev_name, strlen(dev_name));
    if (idx < 0) return false;

    /* If /dd aliases this device, any open path or CWD/CXD on /dd also pins it. */
    int alias_idx = (io->dd_dev_idx >= 0 && io->dd_target_idx == idx)
                        ? io->dd_dev_idx
                        : -1;

    for (unsigned i = 0; i < OS9_MAX_PATHS; i++) {
        if (!io->paths[i].in_use) continue;
        if (io->paths[i].dev_idx == (uint8_t)idx ||
            (alias_idx >= 0 && io->paths[i].dev_idx == (uint8_t)alias_idx)) {
            return true;
        }
    }
    if (k != NULL) {
        uint8_t enc       = (uint8_t)(idx + 1);
        uint8_t alias_enc = (alias_idx >= 0) ? (uint8_t)(alias_idx + 1) : 0u;
        for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
            const os9_proc_t *p = &k->procs[i];
            if (p->state == OS9_PROC_FREE || p->state == OS9_PROC_ZOMBIE) {
                continue;
            }
            if (p->dio[0] == enc || p->dio[6] == enc) {
                return true;
            }
            if (alias_enc != 0u && (p->dio[0] == alias_enc || p->dio[6] == alias_enc)) {
                return true;
            }
        }
    }
    return false;
}
