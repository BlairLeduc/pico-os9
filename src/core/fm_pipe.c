/* fm_pipe.c — Native ARM OS-9 Level 2 PipeMan (unnamed & named pipes).
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 */
#include "fm_pipe.h"

#include <string.h>

static uint8_t to_upper_ascii(uint8_t c) {
    if (c >= 'a' && c <= 'z') {
        return (uint8_t)(c - ('a' - 'A'));
    }
    return c;
}

static bool pipe_name_eq(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (to_upper_ascii((uint8_t)*a) != to_upper_ascii((uint8_t)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static void pipe_free(os9_pipe_t *pipe) {
    memset(pipe, 0, sizeof(*pipe));
}

void os9_pipeman_init(os9_pipeman_t *pm) {
    memset(pm, 0, sizeof(*pm));
}

uint8_t os9_pipe_open(os9_pipeman_t *pm, const char *rel_path, uint8_t mode,
                      uint8_t owner_pid, os9_pipe_path_t *out) {
    if (pm == NULL || rel_path == NULL || out == NULL) {
        return OS9_E_BPNAM;
    }
    memset(out, 0, sizeof(*out));

    const char *p = rel_path;
    while (*p == '/') {
        p++;
    }
    bool is_named = (*p != '\0');
    if (is_named) {
        size_t len = strlen(p);
        if (len > OS9_DIR_NM_MAX) {
            return OS9_E_BPNAM;
        }
        for (size_t i = 0; i < len; i++) {
            if (p[i] == '/') {
                return OS9_E_BPNAM;
            }
        }
        if ((mode & OS9_MODE_DIR) != 0u) {
            return OS9_E_BPNAM;
        }
        /* Look up existing named pipe. */
        for (unsigned i = 0; i < OS9_MAX_PIPES; i++) {
            os9_pipe_t *slot = &pm->slots[i];
            if (slot->in_use && slot->named && pipe_name_eq(slot->name, p)) {
                slot->open_refs++;
                out->pipe = slot;
                out->mode = (uint8_t)(mode | OS9_MODE_READ | OS9_MODE_WRITE);
                return OS9_E_OK;
            }
        }
    }

    /* Allocate a new pipe slot. */
    os9_pipe_t *free_slot = NULL;
    for (unsigned i = 0; i < OS9_MAX_PIPES; i++) {
        if (!pm->slots[i].in_use) {
            free_slot = &pm->slots[i];
            break;
        }
    }
    if (free_slot == NULL) {
        return OS9_E_PTHFUL;
    }

    memset(free_slot, 0, sizeof(*free_slot));
    free_slot->in_use    = true;
    free_slot->named     = is_named;
    free_slot->open_refs = 1u;
    free_slot->owner_pid = owner_pid;
    if (is_named) {
        size_t len = strlen(p);
        memcpy(free_slot->name, p, len);
        free_slot->name[len] = '\0';
        out->mode = (uint8_t)(mode | OS9_MODE_READ | OS9_MODE_WRITE);
    } else {
        out->mode = (uint8_t)(mode | OS9_MODE_READ | OS9_MODE_WRITE);
    }
    out->pipe = free_slot;
    return OS9_E_OK;
}

void os9_pipe_dup(os9_pipe_path_t *p) {
    if (p != NULL && p->pipe != NULL && p->pipe->in_use) {
        p->pipe->open_refs++;
    }
}

void os9_pipe_close(os9_pipe_path_t *p, uint8_t pid) {
    if (p == NULL || p->pipe == NULL || !p->pipe->in_use) {
        return;
    }
    os9_pipe_t *pipe = p->pipe;
    if (pipe->ssig_pid == pid) {
        pipe->ssig_pid  = 0u;
        pipe->ssig_code = 0u;
    }
    if (pipe->open_refs > 0u) {
        pipe->open_refs--;
    }
    if (pipe->open_refs == 0u) {
        /* Named pipe stays alive while buffered data remains (pipeman_named.asm:817). */
        if (!pipe->named || pipe->count == 0u) {
            pipe_free(pipe);
        }
    }
}

uint8_t os9_pipe_delete(os9_pipeman_t *pm, const char *rel_path) {
    if (pm == NULL || rel_path == NULL) {
        return OS9_E_BPNAM;
    }
    const char *p = rel_path;
    while (*p == '/') {
        p++;
    }
    if (*p == '\0') {
        return OS9_E_BPNAM;
    }
    for (unsigned i = 0; i < OS9_MAX_PIPES; i++) {
        os9_pipe_t *slot = &pm->slots[i];
        if (slot->in_use && slot->named && pipe_name_eq(slot->name, p)) {
            if (slot->open_refs > 0u) {
                return OS9_E_FNA;
            }
            pipe_free(slot);
            return OS9_E_OK;
        }
    }
    return OS9_E_PNNF;
}

os9_pipe_step_t os9_pipe_read_step(os9_pipe_path_t *p, os9_proc_t *proc,
                                   uint16_t buf_addr, uint16_t req,
                                   bool line_mode, uint16_t *io_done,
                                   uint8_t *out_err) {
    *out_err = OS9_E_OK;
    if (p == NULL || p->pipe == NULL || !p->pipe->in_use) {
        *out_err = OS9_E_BPNUM;
        return OS9_PIPE_STEP_DONE;
    }
    if (req == 0u) {
        return OS9_PIPE_STEP_DONE;
    }
    os9_pipe_t *pipe = p->pipe;

    while (*io_done < req) {
        if (pipe->count == 0u) {
            /* No data left: if no other open handle exists, EOF! */
            if (pipe->open_refs <= 1u) {
                if (*io_done == 0u) {
                    *out_err = OS9_E_EOF;
                }
                return OS9_PIPE_STEP_DONE;
            }
            /* Other processes still have the pipe open: block until data or close. */
            return OS9_PIPE_STEP_BLOCK;
        }

        uint8_t ch = pipe->buf[pipe->tail];
        pipe->tail = (uint16_t)((pipe->tail + 1u) % OS9_PIPE_BUF_SIZE);
        pipe->count--;

        if (!os9_vm_write8(&proc->vm, (uint16_t)(buf_addr + *io_done), ch)) {
            *out_err = OS9_E_READ;
            return OS9_PIPE_STEP_DONE;
        }
        (*io_done)++;

        if (line_mode && ch == OS9_C_CR) {
            return OS9_PIPE_STEP_DONE;
        }
    }
    return OS9_PIPE_STEP_DONE;
}

os9_pipe_step_t os9_pipe_write_step(os9_pipe_path_t *p, os9_proc_t *proc,
                                    uint16_t buf_addr, uint16_t req,
                                    bool line_mode, uint16_t *io_done,
                                    os9_kernel_t *k, uint8_t *out_err) {
    *out_err = OS9_E_OK;
    if (p == NULL || p->pipe == NULL || !p->pipe->in_use) {
        *out_err = OS9_E_BPNUM;
        return OS9_PIPE_STEP_DONE;
    }
    if (req == 0u) {
        return OS9_PIPE_STEP_DONE;
    }
    os9_pipe_t *pipe = p->pipe;

    while (*io_done < req) {
        if (pipe->count >= OS9_PIPE_BUF_SIZE) {
            /* Buffer full: if no other handle exists on an unnamed pipe, E$Write. */
            if (!pipe->named && pipe->open_refs <= 1u) {
                *out_err = OS9_E_WRITE;
                return OS9_PIPE_STEP_DONE;
            }
            return OS9_PIPE_STEP_BLOCK;
        }

        uint8_t ch = 0u;
        if (!os9_vm_read8(&proc->vm, (uint16_t)(buf_addr + *io_done), &ch)) {
            *out_err = OS9_E_WRITE;
            return OS9_PIPE_STEP_DONE;
        }

        pipe->buf[pipe->head] = ch;
        pipe->head = (uint16_t)((pipe->head + 1u) % OS9_PIPE_BUF_SIZE);
        pipe->count++;
        (*io_done)++;

        if (pipe->ssig_pid != 0u && pipe->ssig_code != 0u && k != NULL) {
            uint8_t tpid = pipe->ssig_pid;
            uint8_t tsig = pipe->ssig_code;
            pipe->ssig_pid  = 0u;
            pipe->ssig_code = 0u;
            (void)os9_kernel_send_signal(k, tpid, tsig);
        }

        if (line_mode && ch == OS9_C_CR) {
            return OS9_PIPE_STEP_DONE;
        }
    }
    return OS9_PIPE_STEP_DONE;
}

uint8_t os9_pipe_getstt(os9_pipe_path_t *p, os9_proc_t *proc, uint8_t code) {
    if (p == NULL || p->pipe == NULL || !p->pipe->in_use) {
        return OS9_E_BPNUM;
    }
    os9_pipe_t *pipe = p->pipe;

    switch (code) {
    case OS9_SS_OPT: {
        uint8_t opt[OS9_PD_OPT_SIZE];
        memset(opt, 0, sizeof(opt));
        opt[0] = OS9_DT_PIPE;
        opt[1] = 1u; /* PD.ESiz = 1 byte */
        os9_put_be16(&opt[2], OS9_PIPE_BUF_SIZE);
        if (pipe->named) {
            size_t len = strlen(pipe->name);
            if (len > OS9_DIR_NM_MAX) {
                len = OS9_DIR_NM_MAX;
            }
            for (size_t i = 0; i < len; i++) {
                opt[3u + i] = (uint8_t)pipe->name[i] & 0x7Fu;
            }
            if (len > 0u) {
                opt[3u + len - 1u] |= 0x80u;
            }
        }
        uint16_t dst = proc->vm.cpu.x;
        for (uint16_t i = 0; i < OS9_PD_OPT_SIZE; i++) {
            if (!os9_vm_write8(&proc->vm, (uint16_t)(dst + i), opt[i])) {
                return OS9_E_WRITE;
            }
        }
        return OS9_E_OK;
    }

    case OS9_SS_READY:
        if (pipe->count == 0u) {
            return (pipe->open_refs <= 1u) ? OS9_E_EOF : OS9_E_NOTRDY;
        }
        proc->vm.cpu.b = (uint8_t)(pipe->count > 255u ? 255u : pipe->count);
        return OS9_E_OK;

    case OS9_SS_SIZE:
        proc->vm.cpu.x = 0u;
        proc->vm.cpu.u = OS9_PIPE_BUF_SIZE;
        return OS9_E_OK;

    case OS9_SS_EOF:
        if (pipe->count == 0u && pipe->open_refs <= 1u) {
            return OS9_E_EOF;
        }
        proc->vm.cpu.b = 0u;
        return OS9_E_OK;

    case OS9_SS_SCSIZ:
        /* Must return E$UnkSvc (pipeman_named.asm:1094) so dir uses 80 cols. */
        return OS9_E_UNKSVC;

    default:
        return OS9_E_UNKSVC;
    }
}

uint8_t os9_pipe_setstt(os9_pipe_path_t *p, os9_proc_t *proc, uint8_t code,
                        os9_kernel_t *k) {
    if (p == NULL || p->pipe == NULL || !p->pipe->in_use) {
        return OS9_E_BPNUM;
    }
    os9_pipe_t *pipe = p->pipe;

    switch (code) {
    case OS9_SS_OPT:
    case OS9_SS_FD:
    case OS9_SS_ATTR:
        return OS9_E_OK;

    case OS9_SS_SIZE:
        if (proc->vm.cpu.x == 0u && proc->vm.cpu.u == 0u) {
            pipe->head  = 0u;
            pipe->tail  = 0u;
            pipe->count = 0u;
        }
        return OS9_E_OK;

    case OS9_SS_SSIG:
        if (pipe->count > 0u) {
            uint8_t sig = (uint8_t)(proc->vm.cpu.x & 0xFFu);
            (void)os9_kernel_send_signal(k, proc->pid, sig);
            return OS9_E_OK;
        }
        if (pipe->ssig_pid != 0u && pipe->ssig_pid != proc->pid) {
            return OS9_E_NOTRDY;
        }
        pipe->ssig_pid  = proc->pid;
        pipe->ssig_code = (uint8_t)(proc->vm.cpu.x & 0xFFu);
        return OS9_E_OK;

    case OS9_SS_RELEA:
        if (pipe->ssig_pid == proc->pid) {
            pipe->ssig_pid  = 0u;
            pipe->ssig_code = 0u;
        }
        return OS9_E_OK;

    default:
        return OS9_E_UNKSVC;
    }
}
