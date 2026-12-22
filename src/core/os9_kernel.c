/* os9_kernel.c — Native ARM OS-9 Level 2 kernel core (M2).
 *
 * Implements:
 *   - Process table, parent/child/sibling links, priority+aging scheduler.
 *   - 60 Hz clock ticks + calendar rollover + timed/infinite F$Sleep.
 *   - Signals (S$Kill, S$Wake, S$Abort/Intrpt/Window/user, F$Icpt E=1 frames).
 *   - Complete Tier A SWI2 syscall dispatcher (design.md §4.4, §8 settled).
 */
#include "os9_kernel.h"

#include <string.h>

#include "calendar.h"

/* ---- Small internal helpers ------------------------------------------- */

void os9_sys_ok(os9_proc_t *p) {
    p->vm.cpu.cc &= (uint8_t)~MC6809_CC_C;
}

void os9_sys_err(os9_proc_t *p, uint8_t err) {
    p->vm.cpu.b   = err;
    p->vm.cpu.cc |= MC6809_CC_C;
}

static bool swi2_dispatch(os9_vm_t *vm, uint8_t func, void *ctx);

static os9_vm_cpu_mode_t select_cpu_mode(const os9_kernel_t *k,
                                         const os9_mod_entry_t *e) {
    if ((e->type_lang & OS9_LANG_MASK) == OS9_ML_OBJ6309 ||
        (e->attr_rev & OS9_MA_MODNAT) != 0u) {
        return OS9_VM_CPU_6309_NAT;
    }
    return k->default_cpu_mode;
}

static int find_proc_slot_by_pid(const os9_kernel_t *k, uint8_t pid) {
    if (pid == 0u) {
        return -1;
    }
    for (int i = 0; i < (int)OS9_MAX_PROCS; i++) {
        if (k->procs[i].state != OS9_PROC_FREE && k->procs[i].pid == pid) {
            return i;
        }
    }
    return -1;
}

os9_proc_t *os9_kernel_find_proc(os9_kernel_t *k, uint8_t pid) {
    int slot = find_proc_slot_by_pid(k, pid);
    return (slot >= 0) ? &k->procs[slot] : NULL;
}

static int alloc_proc_slot(os9_kernel_t *k, uint8_t *out_pid) {
    int free_slot = -1;
    for (int i = 0; i < (int)OS9_MAX_PROCS; i++) {
        if (k->procs[i].state == OS9_PROC_FREE) {
            free_slot = i;
            break;
        }
    }
    if (free_slot < 0) {
        return -1;
    }
    /* Allocate an unused PID in 2..255 (PID 1 reserved for system/init so
     * unmodified Level 2 `procs`, which scans 2..255, sees every user proc). */
    for (unsigned tries = 0; tries < 254u; tries++) {
        uint8_t cand = k->next_pid;
        k->next_pid = (cand == 255u) ? 2u : (uint8_t)(cand + 1u);
        if (cand < 2u) {
            continue;
        }
        if (find_proc_slot_by_pid(k, cand) < 0) {
            *out_pid = cand;
            return free_slot;
        }
    }
    return -1;
}

/* ---- Guest string / name parsing (fprsnam.asm) ------------------------ */

static bool guest_read_byte(const os9_vm_t *vm, uint16_t addr, uint8_t *out) {
    const uint8_t *p = vm->dat.ptr[addr >> 13];
    if (p == NULL) {
        return false;
    }
    *out = p[addr & 0x1FFFu];
    return true;
}

static bool guest_write_byte(os9_vm_t *vm, uint16_t addr, uint8_t val) {
    unsigned slot = (unsigned)(addr >> 13);
    uint8_t *p = vm->dat.ptr[slot];
    if (p == NULL || vm->dat.prot[slot] != OS9_DAT_PROT_RW) {
        return false;
    }
    p[addr & 0x1FFFu] = val;
    return true;
}

/* Parse a pathlist component per fprsnam.asm.
 * Returns OS9_E_OK with `out_start`, `out_end`, `out_len`, `out_delim`;
 * or OS9_E_BNAM with `out_end` = first non-space/non-comma delimiter. */
static uint8_t parse_guest_name(const os9_vm_t *vm, uint16_t in_addr,
                                uint16_t *out_start, uint16_t *out_end,
                                uint8_t *out_len, uint8_t *out_delim,
                                uint8_t *out_buf, size_t out_buf_cap) {
    uint16_t start = in_addr;
    uint16_t cur   = in_addr;
    uint8_t  ch    = 0;

    if (!guest_read_byte(vm, cur, &ch)) {
        *out_end = cur;
        return OS9_E_BNAM;
    }

    bool accepted_dot = false;
    if ((ch & 0x7Fu) == '.') {
        uint8_t next_ch = 0;
        if (guest_read_byte(vm, (uint16_t)(cur + 1u), &next_ch) &&
            os9_is_first_name_char(next_ch)) {
            accepted_dot = true;
        }
    }

    if (!accepted_dot) {
        if ((ch & 0x7Fu) == '/') {
            cur   = (uint16_t)(cur + 1u);
            start = cur;
            if (!guest_read_byte(vm, cur, &ch)) {
                *out_end = cur;
                return OS9_E_BNAM;
            }
        }
        if (!os9_is_first_name_char(ch)) {
            /* Skip spaces and commas on error (fprsnam.asm lines 97-103). */
            while (ch == ' ' || ch == ',') {
                cur = (uint16_t)(cur + 1u);
                if (!guest_read_byte(vm, cur, &ch)) {
                    break;
                }
            }
            *out_end   = cur;
            *out_delim = ch;
            return OS9_E_BNAM;
        }
    }

    /* Consume valid name characters until high-bit set or invalid char. */
    uint8_t len = 0;
    for (;;) {
        if (out_buf != NULL && len < out_buf_cap) {
            out_buf[len] = (uint8_t)(ch & 0x7Fu);
        }
        len++;
        cur = (uint16_t)(cur + 1u);
        if (ch & 0x80u) {
            /* High-bit set ends name; A returns this byte (fprsnam.asm:78-79). */
            *out_delim = ch;
            break;
        }
        if (len == 255u) {
            *out_delim = 0;
            break;
        }
        uint8_t next_ch = 0;
        if (!guest_read_byte(vm, cur, &next_ch)) {
            *out_delim = 0;
            break;
        }
        if (!os9_is_valid_name_char(next_ch)) {
            *out_delim = next_ch;
            break;
        }
        ch = next_ch;
    }

    *out_start = start;
    *out_end   = cur;
    *out_len   = len;
    return OS9_E_OK;
}

/* Skip leading spaces then parse a module name (ffmodul.asm lines 39-43, 134-141). */
static uint8_t parse_module_name_arg(const os9_vm_t *vm, uint16_t addr,
                                     uint8_t name_buf[OS9_MOD_NAME_MAX],
                                     uint8_t *out_len, uint16_t *out_next_addr) {
    uint8_t ch = 0;
    while (guest_read_byte(vm, addr, &ch) && ch == ' ') {
        addr = (uint16_t)(addr + 1u);
    }
    if ((ch & 0x7Fu) == '/') {
        return OS9_E_BNAM;
    }
    uint16_t start = 0, end = 0;
    uint8_t  delim = 0;
    uint8_t err = parse_guest_name(vm, addr, &start, &end, out_len, &delim,
                                   name_buf, OS9_MOD_NAME_MAX);
    if (err != OS9_E_OK) {
        return err;
    }
    *out_next_addr = end;
    return OS9_E_OK;
}

/* Read an OS-9 pathlist string for F$Load / F$Fork fallback. */
static bool read_guest_path(const os9_vm_t *vm, uint16_t addr,
                            char *out, size_t cap, uint16_t *out_next) {
    uint8_t ch = 0;
    while (guest_read_byte(vm, addr, &ch) && ch == ' ') {
        addr = (uint16_t)(addr + 1u);
    }
    size_t len = 0;
    while (len + 1u < cap && guest_read_byte(vm, addr, &ch)) {
        uint8_t lo = (uint8_t)(ch & 0x7Fu);
        if (lo <= 0x20u || lo == ',') {
            break;
        }
        out[len++] = (char)lo;
        addr = (uint16_t)(addr + 1u);
        if (ch & 0x80u) {
            break;
        }
    }
    out[len] = '\0';
    if (out_next != NULL) {
        *out_next = addr;
    }
    return len > 0;
}

/* ---- Process data area & module DAT mapping --------------------------- */

/* Empty DAT slot `s`, letting go of a block the process holds there
 * (held_slots). Every path that empties a slot comes here. */
static void proc_drop_slot(os9_kernel_t *k, os9_proc_t *p, unsigned s) {
    uint8_t bit = (uint8_t)(1u << s);
    if ((p->held_slots & bit) != 0u) {
        os9_mem_release(&k->mem, p->vm.dat.block[s]);
        p->held_slots &= (uint8_t)~bit;
    }
    p->data_slots &= (uint8_t)~bit;
    os9_vm_unmap_slot(&p->vm, s);
}

/* F$ClrBlk of a slot of the process's own data: NitrOS-9 frees nothing, and a
 * program may map the block back by number (Thexder does). Keep the reference
 * until F$Exit or F$Chain; one per block, and released if there is no room. */
static void proc_park_slot(os9_kernel_t *k, os9_proc_t *p, unsigned s) {
    uint16_t blk = p->vm.dat.block[s];
    uint8_t  bit = (uint8_t)(1u << s);
    bool     kept = false;
    for (uint8_t i = 0; i < p->n_parked; i++) {
        if (p->parked[i] == blk) kept = true;
    }
    if (!kept && p->n_parked < OS9_MAX_PARKED) {
        p->parked[p->n_parked++] = blk;
    } else {
        os9_mem_release(&k->mem, blk);
    }
    p->held_slots &= (uint8_t)~bit;
    p->data_slots &= (uint8_t)~bit;
    os9_vm_unmap_slot(&p->vm, s);
}

static void proc_release_parked(os9_kernel_t *k, os9_proc_t *p) {
    for (uint8_t i = 0; i < p->n_parked; i++) {
        os9_mem_release(&k->mem, p->parked[i]);
    }
    p->n_parked = 0u;
}

/* Resize process data area to `req_pages` (256-byte pages, 0..224).
 * If `check_sp` is true, enforces Level 2 F$Mem stack-pointer protection. */
static uint8_t proc_resize_data(os9_kernel_t *k, os9_proc_t *p,
                                uint16_t req_pages, bool check_sp) {
    if (req_pages > 255u) {
        return OS9_E_MEMFUL;
    }
    if (req_pages == p->data_pages) {
        return OS9_E_OK;
    }
    if (check_sp && req_pages < p->data_pages) {
        /* fmem.asm lines 106-111: refuse shrink if (req_pages<<8)-R$Size < P$SP. */
        uint16_t rsize  = (p->vm.mode == OS9_VM_CPU_6309_NAT) ? 14u : 12u;
        uint16_t thresh = (req_pages > 0u)
            ? (uint16_t)((req_pages << 8) - rsize) : 0u;
        if (thresh < p->vm.cpu.s) {
            return OS9_E_DELSP;
        }
    }

    uint8_t old_blks = p->data_blocks;
    uint8_t new_blks = (uint8_t)((req_pages + 31u) >> 5);
    if (new_blks > OS9_DAT_SLOTS) {
        return OS9_E_MEMFUL;
    }

    if (new_blks > old_blks) {
        /* Ensure target low DAT slots are free (not occupied by code modules). */
        for (uint8_t s = old_blks; s < new_blks; s++) {
            if (p->vm.dat.block[s] != OS9_DAT_FREE) {
                return OS9_E_MEMFUL;
            }
        }
        uint16_t added[OS9_DAT_SLOTS];
        uint8_t need = (uint8_t)(new_blks - old_blks);
        if (!os9_mem_alloc_list(&k->mem, need, added, OS9_BLK_RAM_IN_USE, true)) {
            return OS9_E_NORAM;
        }
        for (uint8_t i = 0; i < need; i++) {
            uint8_t slot = (uint8_t)(old_blks + i);
            os9_vm_map_slot(&p->vm, slot, added[i],
                            os9_mem_ptr(&k->mem, added[i]), OS9_DAT_PROT_RW);
            p->held_slots |= (uint8_t)(1u << slot);
            p->data_slots |= (uint8_t)(1u << slot);
        }
    } else if (new_blks < old_blks) {
        for (uint8_t s = new_blks; s < old_blks; s++) {
            proc_drop_slot(k, p, s);
        }
    }

    p->data_blocks = new_blks;
    p->data_pages  = (uint8_t)req_pages;
    return OS9_E_OK;
}

/* Map module `mod_idx` into process `p`'s DAT (top-down F$FreeHB convention),
 * incrementing module link count and per-slot P$Links.
 * Outputs logical header address `out_hdr_addr` and exec addr `out_exec_addr`. */
static uint8_t proc_map_module(os9_kernel_t *k, os9_proc_t *p, int mod_idx,
                               uint16_t *out_hdr_addr, uint16_t *out_exec_addr) {
    if (mod_idx < 0 || mod_idx >= (int)OS9_MAX_MODS ||
        !k->moddir.entries[mod_idx].used) {
        return OS9_E_MNF;
    }
    os9_mod_entry_t *e = &k->moddir.entries[mod_idx];

    /* Check ReEnt before modifying DAT. */
    if (e->link_cnt > 0u && !(e->attr_rev & OS9_MA_REENT)) {
        return OS9_E_MODBSY;
    }

    /* 1. Check if the module's exact block sequence is already mapped in p. */
    int chosen_slot = -1;
    bool already_mapped = false;
    for (int s = (int)OS9_DAT_SLOTS - (int)e->n_blocks; s >= (int)p->data_blocks; s--) {
        bool match = true;
        for (uint8_t i = 0; i < e->n_blocks; i++) {
            if (p->vm.dat.block[s + i] != e->blocks[i]) {
                match = false;
                break;
            }
        }
        if (match) {
            chosen_slot    = s;
            already_mapped = true;
            break;
        }
    }

    /* 2. Otherwise search top-down for e->n_blocks consecutive free DAT slots. */
    if (chosen_slot < 0) {
        for (int s = (int)OS9_DAT_SLOTS - (int)e->n_blocks; s >= (int)p->data_blocks; s--) {
            bool all_free = true;
            for (uint8_t i = 0; i < e->n_blocks; i++) {
                if (p->vm.dat.block[s + i] != OS9_DAT_FREE) {
                    all_free = false;
                    break;
                }
            }
            if (all_free) {
                chosen_slot = s;
                break;
            }
        }
    }

    if (chosen_slot < 0) {
        return OS9_E_MEMFUL;
    }

    uint8_t err = os9_mod_link_inc(&k->moddir, mod_idx);
    if (err != OS9_E_OK) {
        return err;
    }

    if (!already_mapped) {
        /* Data modules, Device Descriptors (edited in place by `xmode`),
         * ModProt modules, and non-reentrant modules are R/W; shared
         * reentrant code modules are mapped R/O, so a write to one goes the slow
         * way, where it still lands, as NitrOS-9 protects nothing (§8 #29). */
        uint8_t prot = OS9_DAT_PROT_RO;
        if ((e->type_lang & OS9_TYPE_MASK) == OS9_MT_DATA  ||
            (e->type_lang & OS9_TYPE_MASK) == OS9_MT_DEVIC ||
            (e->attr_rev & OS9_MA_MODPROT) != 0u ||
            (e->attr_rev & OS9_MA_REENT) == 0u) {
            prot = OS9_DAT_PROT_RW;
        }
        for (uint8_t i = 0; i < e->n_blocks; i++) {
            os9_vm_map_slot(&p->vm, (unsigned)(chosen_slot + i),
                            e->blocks[i], os9_mem_ptr(&k->mem, e->blocks[i]), prot);
        }
    }

    if (p->slot_links[chosen_slot] != 0xFFFFu) {
        p->slot_links[chosen_slot]++;
    }

    uint16_t hdr_addr = (uint16_t)(((uint16_t)chosen_slot << 13) + e->offset);
    if (out_hdr_addr != NULL) {
        *out_hdr_addr = hdr_addr;
    }
    if (out_exec_addr != NULL) {
        *out_exec_addr = (uint16_t)(hdr_addr + e->exec_off);
    }
    return OS9_E_OK;
}

/* Unlink a module mapped at logical address `hdr_addr` from process `p`. */
static void proc_unlink_addr(os9_kernel_t *k, os9_proc_t *p, uint16_t hdr_addr) {
    if (hdr_addr == 0u) {
        return;
    }
    int slot = (int)(hdr_addr >> 13);
    /* Scan downward for the starting slot that has a link count (funlink.asm). */
    while (slot > 0 && p->slot_links[slot] == 0u) {
        slot--;
    }
    if (slot == 0 || p->slot_links[slot] == 0u) {
        return;
    }

    uint16_t blk0 = p->vm.dat.block[slot];
    uint16_t off  = (uint16_t)(hdr_addr - ((uint16_t)slot << 13));

    int found = OS9_MOD_INVALID;
    for (int i = 0; i < (int)OS9_MAX_MODS; i++) {
        const os9_mod_entry_t *e = &k->moddir.entries[i];
        if (e->used && e->blocks[0] == blk0 && e->offset == off) {
            found = i;
            break;
        }
    }
    if (found == OS9_MOD_INVALID) {
        return;
    }

    uint8_t n_blocks = k->moddir.entries[found].n_blocks;
    os9_mod_link_dec(&k->moddir, &k->mem, found);

    if (p->slot_links[slot] > 0u) {
        p->slot_links[slot]--;
    }
    if (p->slot_links[slot] == 0u) {
        for (uint8_t i = 0; i < n_blocks && (unsigned)(slot + i) < OS9_DAT_SLOTS; i++) {
            proc_drop_slot(k, p, (unsigned)(slot + i));
        }
    }
}

static bool is_executable_module(uint8_t type_lang) {
    return type_lang == (OS9_MT_PRGRM | OS9_ML_OBJCT)   ||
           type_lang == (OS9_MT_SYSTM | OS9_ML_OBJCT)   ||
           type_lang == (OS9_MT_PRGRM | OS9_ML_OBJ6309) ||
           type_lang == (OS9_MT_SYSTM | OS9_ML_OBJ6309);
}

/* Set up initial VM registers & parameter area for F$Fork / F$Chain (§8 #2). */
static uint8_t proc_setup_exec(os9_kernel_t *k, os9_proc_t *p, int mod_idx,
                               uint8_t extra_pages,
                               const uint8_t *params, uint16_t param_len) {
    const os9_mod_entry_t *e = &k->moddir.entries[mod_idx];
    if (!is_executable_module(e->type_lang)) {
        return OS9_E_NEMOD;
    }

    /* Configure CPU mode for the target module while preserving current DAT. */
    os9_dat_t saved_dat = p->vm.dat;
    os9_vm_init(&p->vm, select_cpu_mode(k, e));
    p->vm.dat = saved_dat;
    os9_vm_set_swi2_handler(&p->vm, swi2_dispatch, k);

    /* Map primary module first (top-down from slot 7). */
    uint16_t hdr_addr = 0, exec_addr = 0;
    uint8_t err = proc_map_module(k, p, mod_idx, &hdr_addr, &exec_addr);
    if (err != OS9_E_OK) {
        return err;
    }
    p->p_modul         = hdr_addr;
    p->primary_mod_idx = mod_idx;

    /* Compute data area size: max(M$Mem, extra_pages * 256), rounded up to
     * 256-byte pages, minimum 1 page (ffork.asm / fchain.asm §8 #2). */
    uint32_t req_bytes = e->mem_req;
    uint32_t opt_bytes = (uint32_t)extra_pages << 8;
    if (opt_bytes > req_bytes) {
        req_bytes = opt_bytes;
    }
    uint32_t req_pages = (req_bytes + 255u) >> 8;
    if (req_pages == 0u) {
        req_pages = 1u;
    }
    uint32_t mem_top = req_pages << 8;
    uint16_t rsize   = (p->vm.mode == OS9_VM_CPU_6309_NAT) ? 14u : 12u;
    if (req_pages > 255u || (uint32_t)param_len + rsize > mem_top) {
        proc_unlink_addr(k, p, hdr_addr);
        p->p_modul         = 0;
        p->primary_mod_idx = OS9_MOD_INVALID;
        return OS9_E_IFORKP;
    }

    err = proc_resize_data(k, p, (uint16_t)req_pages, false);
    if (err != OS9_E_OK) {
        proc_unlink_addr(k, p, hdr_addr);
        p->p_modul         = 0;
        p->primary_mod_idx = OS9_MOD_INVALID;
        return err;
    }

    uint16_t y_top   = (uint16_t)((uint16_t)p->data_pages << 8);
    uint16_t x_param = (uint16_t)(y_top - param_len);

    if (param_len > 0u && params != NULL) {
        if (!os9_vm_copy_to_guest(&p->vm, x_param, params, param_len)) {
            return OS9_E_IFORKP;
        }
    }

    /* Initial register state (settled §8 #2):
     *   Y  = page-rounded top of data area (P$PagCnt << 8)
     *   X  = start of parameter area (Y - param_len)
     *   S  = X (stack grows down below parameter area)
     *   D  = param_len
     *   U  = $0000 (start of data area)
     *   DP = $00
     *   CC = $80 (Entire set, I=0, F=0)
     *   PC = hdr_addr + M$Exec */
    p->vm.cpu.y  = y_top;
    p->vm.cpu.x  = x_param;
    p->vm.cpu.s  = x_param;
    p->vm.cpu.a  = (uint8_t)(param_len >> 8);
    p->vm.cpu.b  = (uint8_t)(param_len & 0xFFu);
    p->vm.cpu.u  = 0x0000u;
    p->vm.cpu.dp = 0x00u;
    p->vm.cpu.cc = MC6809_CC_E;
    p->vm.cpu.pc = exec_addr;

    return OS9_E_OK;
}

/* ---- Process exit & parent reaping (fexit.asm / fwait.asm) ------------ */

static void free_proc_slot(os9_proc_t *p) {
    memset(p, 0, sizeof(*p));
    p->state           = OS9_PROC_FREE;
    p->primary_mod_idx = OS9_MOD_INVALID;
}

static void detach_child_from_parent(os9_kernel_t *k, os9_proc_t *parent,
                                     uint8_t child_pid) {
    if (parent->child_pid == child_pid) {
        os9_proc_t *child = os9_kernel_find_proc(k, child_pid);
        parent->child_pid = child ? child->sibling_pid : 0u;
        return;
    }
    uint8_t cur_pid = parent->child_pid;
    while (cur_pid != 0u) {
        os9_proc_t *cur = os9_kernel_find_proc(k, cur_pid);
        if (cur == NULL) {
            break;
        }
        if (cur->sibling_pid == child_pid) {
            os9_proc_t *child = os9_kernel_find_proc(k, child_pid);
            cur->sibling_pid = child ? child->sibling_pid : 0u;
            return;
        }
        cur_pid = cur->sibling_pid;
    }
}

/* Empty the DAT, letting go of the blocks that were kept for being in it. */
static void proc_unmap_all(os9_kernel_t *k, os9_proc_t *p) {
    for (unsigned s = 0; s < OS9_DAT_SLOTS; s++) {
        proc_drop_slot(k, p, s);
        p->slot_links[s] = 0;
    }
    proc_release_parked(k, p);
}

static void proc_exit(os9_kernel_t *k, os9_proc_t *p, uint8_t exit_status) {
    /* 0. Clean up any alarms/VIRQs owned by or targeting this exiting PID. */
    if (k->alarm_pid_sig != 0u && k->alarm_pid_sig != 1u &&
        k->alarm_pid_sig != 0xFFFFu && (uint8_t)(k->alarm_pid_sig >> 8) == p->pid) {
        k->alarm_pid_sig = 0u;
    }
    for (unsigned i = 0; i < OS9_MAX_TIMALMS; i++) {
        if (k->timalms[i].active && k->timalms[i].pid == p->pid) {
            k->timalms[i].active = false;
        }
    }
    for (unsigned i = 0; i < OS9_MAX_VIRQS; i++) {
        if (k->virqs[i].active && k->virqs[i].pid == p->pid) {
            k->virqs[i].active = false;
        }
    }

    /* 1. Close all open paths via M3 I/O hook. */
    if (k->io.on_exit_io != NULL) {
        k->io.on_exit_io(k, p, k->io.ctx);
    }

    /* 2. Free process data blocks (low DAT slots). */
    for (uint8_t s = 0; s < p->data_blocks; s++) {
        proc_drop_slot(k, p, s);
    }
    p->data_blocks = 0;
    p->data_pages  = 0;

    /* 3. Unlink primary module (per fexit.asm: only primary module is auto-unlinked;
     *    also unmap any leftover DAT mappings belonging to this process so we
     *    never leave stale pointers). */
    if (p->p_modul != 0u) {
        proc_unlink_addr(k, p, p->p_modul);
        p->p_modul         = 0;
        p->primary_mod_idx = OS9_MOD_INVALID;
    }
    proc_unmap_all(k, p);

    /* 4. Orphan living children and reap already-dead children (fexit.asm:100-116). */
    uint8_t cid = p->child_pid;
    p->child_pid = 0;
    while (cid != 0u) {
        os9_proc_t *child = os9_kernel_find_proc(k, cid);
        if (child == NULL) {
            break;
        }
        uint8_t next_sib = child->sibling_pid;
        child->sibling_pid = 0;
        child->parent_pid  = 0;
        if (child->state == OS9_PROC_ZOMBIE) {
            free_proc_slot(child);
        }
        cid = next_sib;
    }

    p->pending_sig    = exit_status;
    p->p_state_flags |= OS9_PS_DEAD;

    /* 5. Notify parent or free immediately if parent_pid == 0. */
    os9_proc_t *parent = os9_kernel_find_proc(k, p->parent_pid);
    if (parent == NULL) {
        k->last_root_exit_pid    = p->pid;
        k->last_root_exit_status = exit_status;
        free_proc_slot(p);
        return;
    }

    if (parent->state == OS9_PROC_WAIT_CHILD) {
        /* Wake waiting parent immediately with child PID in A, status in B. */
        parent->vm.cpu.a = p->pid;
        parent->vm.cpu.b = exit_status;
        os9_sys_ok(parent);
        parent->state = OS9_PROC_READY;
        detach_child_from_parent(k, parent, p->pid);
        free_proc_slot(p);
        return;
    }

    /* Parent is not currently waiting: remain a ZOMBIE until F$Wait. */
    p->state = OS9_PROC_ZOMBIE;
}

/* ---- Signal delivery (design.md §8 #4) -------------------------------- */

static uint8_t send_signal_internal(os9_proc_t *target, uint8_t sig) {
    if (target == NULL || target->state == OS9_PROC_FREE ||
        target->state == OS9_PROC_ZOMBIE) {
        return OS9_E_IPRCID;
    }

    if (sig == OS9_S_KILL) {
        target->p_state_flags |= OS9_PS_CONDEM;
        target->pending_sig    = OS9_E_PRCABT;
        if (target->state == OS9_PROC_SLEEP ||
            target->state == OS9_PROC_WAIT_CHILD ||
            target->state == OS9_PROC_WAIT_IO) {
            target->p_state_flags &= (uint8_t)~OS9_PS_TIMSLEEP;
            target->sleep_timed    = false;
            target->state          = OS9_PROC_READY;
        }
        return OS9_E_OK;
    }

    if (sig == OS9_S_WAKE) {
        if (target->pending_sig == 0u) {
            target->pending_sig = OS9_S_WAKE;
        }
        if (target->state == OS9_PROC_SLEEP) {
            if (target->sleep_timed) {
                if (!target->sleep_preserve_x) {
                    target->vm.cpu.x = target->sleep_ticks;
                }
                target->sleep_timed      = false;
                target->sleep_preserve_x = false;
                target->p_state_flags   &= (uint8_t)~OS9_PS_TIMSLEEP;
            }
            target->state = OS9_PROC_READY;
        }
        return OS9_E_OK;
    }

    /* Signal >= 2: fail with E$USigP if a non-wake signal is already pending. */
    if (target->pending_sig != 0u && target->pending_sig != OS9_S_WAKE) {
        return OS9_E_USIGP;
    }
    target->pending_sig = sig;

    if (target->state == OS9_PROC_SLEEP) {
        if (target->sleep_timed) {
            if (!target->sleep_preserve_x) {
                target->vm.cpu.x = target->sleep_ticks;
            }
            target->sleep_timed      = false;
            target->sleep_preserve_x = false;
            target->p_state_flags   &= (uint8_t)~OS9_PS_TIMSLEEP;
        }
        target->state = OS9_PROC_READY;
    } else if (target->state == OS9_PROC_WAIT_CHILD ||
               target->state == OS9_PROC_WAIT_IO) {
        target->state = OS9_PROC_READY;
    }
    return OS9_E_OK;
}

uint8_t os9_kernel_send_signal(os9_kernel_t *k, uint8_t target_pid, uint8_t sig) {
    return send_signal_internal(os9_kernel_find_proc(k, target_pid), sig);
}

/* Deliver pending signal/Condem before resuming `p`.
 * Returns true if `p` is still alive and runnable, false if `p` terminated. */
static bool deliver_pending_signal(os9_kernel_t *k, os9_proc_t *p) {
    if (p->p_state_flags & OS9_PS_CONDEM) {
        uint8_t code = p->pending_sig ? p->pending_sig : OS9_E_PRCABT;
        proc_exit(k, p, code);
        return false;
    }
    if (p->pending_sig == 0u) {
        return true;
    }

    uint8_t sig = p->pending_sig;
    p->pending_sig = 0u;

    if (sig == OS9_S_WAKE) {
        return true;
    }
    if (p->sig_vec == 0u) {
        proc_exit(k, p, sig);
        return false;
    }

    if (!os9_vm_deliver_signal(&p->vm, sig, p->sig_vec, p->sig_dat)) {
        proc_exit(k, p, OS9_E_PRCABT);
        return false;
    }
    if (k->io.on_signal_taken != NULL) {
        k->io.on_signal_taken(k, p, k->io.ctx);
    }
    return true;
}

/* ---- Tier A Syscall Implementations ----------------------------------- */

static void sys_link_common(os9_kernel_t *k, os9_proc_t *p, bool non_mapping) {
    uint8_t  name_buf[OS9_MOD_NAME_MAX];
    uint8_t  name_len  = 0;
    uint16_t next_addr = 0;

    uint8_t err = parse_module_name_arg(&p->vm, p->vm.cpu.x,
                                        name_buf, &name_len, &next_addr);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    int idx = os9_mod_find(&k->moddir, name_buf, name_len, p->vm.cpu.a);
    if (idx == OS9_MOD_INVALID) {
        os9_sys_err(p, OS9_E_MNF);
        return;
    }

    if (non_mapping) {
        err = os9_mod_link_inc(&k->moddir, idx);
        if (err != OS9_E_OK) {
            os9_sys_err(p, err);
            return;
        }
        const os9_mod_entry_t *e = &k->moddir.entries[idx];
        p->vm.cpu.a = e->type_lang;
        p->vm.cpu.b = e->attr_rev;
        p->vm.cpu.x = next_addr;
        /* F$NMLink returns M$Mem (word at offset $0B) in Y (ioman.asm:1624). */
        p->vm.cpu.y = e->mem_req;
        os9_sys_ok(p);
        return;
    }

    uint16_t hdr_addr = 0, exec_addr = 0;
    err = proc_map_module(k, p, idx, &hdr_addr, &exec_addr);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    const os9_mod_entry_t *e = &k->moddir.entries[idx];
    p->vm.cpu.a = e->type_lang;
    p->vm.cpu.b = e->attr_rev;
    p->vm.cpu.x = next_addr;
    p->vm.cpu.y = exec_addr;
    p->vm.cpu.u = hdr_addr;
    os9_sys_ok(p);
}

static void sys_load_common(os9_kernel_t *k, os9_proc_t *p, bool non_mapping) {
    char     path[128];
    uint16_t next_addr = p->vm.cpu.x;
    if (!read_guest_path(&p->vm, p->vm.cpu.x, path, sizeof(path), &next_addr)) {
        os9_sys_err(p, OS9_E_BPNAM);
        return;
    }

    if (k->io.on_load_module == NULL) {
        os9_sys_err(p, OS9_E_PNNF);
        return;
    }

    int idx = OS9_MOD_INVALID;
    uint8_t err = k->io.on_load_module(k, p, path, p->vm.cpu.a, &idx, k->io.ctx);
    if (err != OS9_E_OK && err != OS9_E_KWNMOD) {
        os9_sys_err(p, err);
        return;
    }
    if (idx == OS9_MOD_INVALID) {
        os9_sys_err(p, OS9_E_MNF);
        return;
    }

    if (non_mapping) {
        err = os9_mod_link_inc(&k->moddir, idx);
        if (err != OS9_E_OK) {
            os9_sys_err(p, err);
            return;
        }
        const os9_mod_entry_t *e = &k->moddir.entries[idx];
        p->vm.cpu.a = e->type_lang;
        p->vm.cpu.b = e->attr_rev;
        p->vm.cpu.x = next_addr;
        p->vm.cpu.y = e->mem_req;
        os9_sys_ok(p);
        return;
    }

    uint16_t hdr_addr = 0, exec_addr = 0;
    err = proc_map_module(k, p, idx, &hdr_addr, &exec_addr);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    const os9_mod_entry_t *e = &k->moddir.entries[idx];
    p->vm.cpu.a = e->type_lang;
    p->vm.cpu.b = e->attr_rev;
    p->vm.cpu.x = next_addr;
    p->vm.cpu.y = exec_addr;
    p->vm.cpu.u = hdr_addr;
    os9_sys_ok(p);
}

static void sys_unlink(os9_kernel_t *k, os9_proc_t *p) {
    proc_unlink_addr(k, p, p->vm.cpu.u);
    os9_sys_ok(p);
}

static void sys_unload(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t  name_buf[OS9_MOD_NAME_MAX];
    uint8_t  name_len  = 0;
    uint16_t next_addr = 0;

    uint8_t err = parse_module_name_arg(&p->vm, p->vm.cpu.x,
                                        name_buf, &name_len, &next_addr);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }

    int idx = os9_mod_find(&k->moddir, name_buf, name_len, p->vm.cpu.a);
    if (idx == OS9_MOD_INVALID) {
        os9_sys_err(p, OS9_E_MNF);
        return;
    }

    p->vm.cpu.x = next_addr;
    os9_mod_link_dec(&k->moddir, &k->mem, idx);
    os9_sys_ok(p);
}

/* Resolve module for F$Fork / F$Chain: try Module Directory first, then F$Load hook. */
static uint8_t resolve_exec_module(os9_kernel_t *k, os9_proc_t *p,
                                   uint16_t name_addr, uint8_t type_lang,
                                   int *out_idx, uint16_t *out_next_addr) {
    uint8_t  name_buf[OS9_MOD_NAME_MAX];
    uint8_t  name_len  = 0;
    uint16_t next_addr = name_addr;

    /* 1. Try Module Directory if not a path starting with '/' or containing '/'. */
    uint8_t err = parse_module_name_arg(&p->vm, name_addr,
                                        name_buf, &name_len, &next_addr);
    if (err == OS9_E_OK) {
        uint8_t trail = 0;
        bool is_pathlist = (os9_vm_read8(&p->vm, next_addr, &trail) && trail == '/');
        if (!is_pathlist) {
            int idx = os9_mod_find(&k->moddir, name_buf, name_len, type_lang);
            if (idx != OS9_MOD_INVALID) {
                *out_idx       = idx;
                *out_next_addr = next_addr;
                return OS9_E_OK;
            }
        }
    }

    /* 2. Fall back to storage loader hook (M3). */
    if (k->io.on_load_module != NULL) {
        char path[128];
        if (!read_guest_path(&p->vm, name_addr, path, sizeof(path), &next_addr)) {
            return OS9_E_BPNAM;
        }
        int idx = OS9_MOD_INVALID;
        err = k->io.on_load_module(k, p, path, type_lang, &idx, k->io.ctx);
        if ((err == OS9_E_OK || err == OS9_E_KWNMOD) && idx != OS9_MOD_INVALID) {
            *out_idx       = idx;
            *out_next_addr = next_addr;
            return OS9_E_OK;
        }
        return (err != OS9_E_OK) ? err : OS9_E_MNF;
    }

    return (err == OS9_E_BNAM) ? OS9_E_BNAM : OS9_E_MNF;
}

static void sys_fork(os9_kernel_t *k, os9_proc_t *parent) {
    uint8_t  type_lang   = parent->vm.cpu.a;
    uint8_t  extra_pages = parent->vm.cpu.b;
    uint16_t name_addr   = parent->vm.cpu.x;
    uint16_t param_len   = parent->vm.cpu.y;
    uint16_t param_addr  = parent->vm.cpu.u;

    uint8_t child_pid = 0;
    int child_slot = alloc_proc_slot(k, &child_pid);
    if (child_slot < 0) {
        os9_sys_err(parent, OS9_E_PRCFUL);
        return;
    }

    int      mod_idx   = OS9_MOD_INVALID;
    uint16_t next_addr = name_addr;
    uint8_t err = resolve_exec_module(k, parent, name_addr, type_lang,
                                      &mod_idx, &next_addr);
    if (err != OS9_E_OK) {
        os9_sys_err(parent, err);
        return;
    }

    os9_proc_t *child = &k->procs[child_slot];
    free_proc_slot(child);
    child->pid         = child_pid;
    child->parent_pid  = parent->pid;
    child->user_id     = parent->user_id;
    child->priority    = parent->priority;
    child->date_beg[0] = k->time.year;
    child->date_beg[1] = k->time.month;
    child->date_beg[2] = k->time.day;
    child->time_beg[0] = k->time.hour;
    child->time_beg[1] = k->time.min;
    child->time_beg[2] = k->time.sec;
    os9_vm_init(&child->vm, k->default_cpu_mode);

    err = proc_setup_exec(k, child, mod_idx, extra_pages, NULL, param_len);
    if (err != OS9_E_OK) {
        free_proc_slot(child);
        os9_sys_err(parent, err);
        return;
    }

    /* Copy parameter area directly from parent DAT -> child DAT in 256 B chunks
     * (zero static SRAM overhead, handles any parameter length cleanly). */
    if (param_len > 0u) {
        uint8_t  chunk_buf[256];
        uint16_t dst_addr = child->vm.cpu.x;
        uint16_t rem      = param_len;
        uint16_t off      = 0;
        while (rem > 0u) {
            uint16_t chunk = (rem > sizeof(chunk_buf)) ? (uint16_t)sizeof(chunk_buf) : rem;
            if (!os9_vm_copy_from_guest(&parent->vm, (uint16_t)(param_addr + off),
                                        chunk_buf, chunk) ||
                !os9_vm_copy_to_guest(&child->vm, (uint16_t)(dst_addr + off),
                                      chunk_buf, chunk)) {
                proc_exit(k, child, OS9_E_IFORKP);
                os9_sys_err(parent, OS9_E_IFORKP);
                return;
            }
            off = (uint16_t)(off + chunk);
            rem = (uint16_t)(rem - chunk);
        }
    }

    /* Inherit CWD/CXD & std paths 0..2 from parent via M3 hook. */
    memcpy(child->dio, parent->dio, sizeof(child->dio));
    if (k->io.on_fork_io != NULL) {
        k->io.on_fork_io(k, parent, child, k->io.ctx);
    }

    /* Link child into parent's child/sibling list (ffork.asm:267-270). */
    child->sibling_pid = parent->child_pid;
    parent->child_pid  = child->pid;
    child->state       = OS9_PROC_READY;

    parent->vm.cpu.a = child->pid;
    parent->vm.cpu.x = next_addr;
    os9_sys_ok(parent);
}

static bool sys_chain(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t  type_lang   = p->vm.cpu.a;
    uint8_t  extra_pages = p->vm.cpu.b;
    uint16_t name_addr   = p->vm.cpu.x;
    uint16_t param_len   = p->vm.cpu.y;
    uint16_t param_addr  = p->vm.cpu.u;

    int      mod_idx   = OS9_MOD_INVALID;
    uint16_t next_addr = name_addr;
    uint8_t err = resolve_exec_module(k, p, name_addr, type_lang,
                                      &mod_idx, &next_addr);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return true;
    }

    if (!is_executable_module(k->moddir.entries[mod_idx].type_lang)) {
        os9_sys_err(p, OS9_E_NEMOD);
        return true;
    }

    /* Snapshot parameters before tearing down old address space (handles overlap
     * and avoids static SRAM buffers: <=256 B on stack, >256 B in temp 8 KB blk). */
    uint8_t  small_params[256];
    uint16_t temp_blk = OS9_DAT_FREE;
    const uint8_t *param_src = NULL;
    if (param_len > OS9_BLOCK_SIZE) {
        os9_sys_err(p, OS9_E_IFORKP);
        return true;
    }
    if (param_len > 0u) {
        uint8_t *dst_buf = small_params;
        if (param_len > sizeof(small_params)) {
            temp_blk = os9_mem_alloc(&k->mem, OS9_BLK_RAM_IN_USE, false);
            if (temp_blk == OS9_DAT_FREE) {
                os9_sys_err(p, OS9_E_NORAM);
                return true;
            }
            dst_buf = os9_mem_ptr(&k->mem, temp_blk);
        }
        if (!os9_vm_copy_from_guest(&p->vm, param_addr, dst_buf, param_len)) {
            if (temp_blk != OS9_DAT_FREE) {
                os9_mem_release(&k->mem, temp_blk);
            }
            os9_sys_err(p, OS9_E_IFORKP);
            return true;
        }
        param_src = dst_buf;
    }

    /* Retain target module briefly so self-chaining doesn't unload it when we
     * unlink the old primary module. */
    bool same_mod = (mod_idx == p->primary_mod_idx);
    if (same_mod && k->moddir.entries[mod_idx].link_cnt != 0xFFFFu) {
        k->moddir.entries[mod_idx].link_cnt++;
    }

    /* Tear down old primary module, signals, SWI vectors, and old data area. */
    if (k->io.on_chain_io != NULL) {
        k->io.on_chain_io(k, p, k->io.ctx);
    }
    p->pending_sig = 0;
    p->sig_vec     = 0;
    p->sig_dat     = 0;
    if (p->p_modul != 0u) {
        proc_unlink_addr(k, p, p->p_modul);
        p->p_modul         = 0;
        p->primary_mod_idx = OS9_MOD_INVALID;
    }
    (void)proc_resize_data(k, p, 0u, false);
    proc_unmap_all(k, p);

    if (same_mod && k->moddir.entries[mod_idx].link_cnt > 0u &&
        k->moddir.entries[mod_idx].link_cnt != 0xFFFFu) {
        k->moddir.entries[mod_idx].link_cnt--;
    }

    err = proc_setup_exec(k, p, mod_idx, extra_pages, param_src, param_len);
    if (temp_blk != OS9_DAT_FREE) {
        os9_mem_release(&k->mem, temp_blk);
    }
    if (err != OS9_E_OK) {
        proc_exit(k, p, err);
        return false;
    }

    /* Yield so the scheduler starts the chained module cleanly (or continues). */
    return false;
}

static bool sys_wait(os9_kernel_t *k, os9_proc_t *p) {
    if (p->child_pid == 0u) {
        os9_sys_err(p, OS9_E_NOCHLD);
        return true;
    }

    /* Scan children for an already-terminated ZOMBIE child (fwait.asm:35-40). */
    uint8_t cid = p->child_pid;
    while (cid != 0u) {
        os9_proc_t *child = os9_kernel_find_proc(k, cid);
        if (child == NULL) {
            break;
        }
        if (child->state == OS9_PROC_ZOMBIE) {
            uint8_t cpid   = child->pid;
            uint8_t status = child->pending_sig;
            detach_child_from_parent(k, p, cpid);
            free_proc_slot(child);
            p->vm.cpu.a = cpid;
            p->vm.cpu.b = status;
            os9_sys_ok(p);
            return true;
        }
        cid = child->sibling_pid;
    }

    /* No dead child yet: clear A (fwait.asm:41) and block in WAIT_CHILD. */
    p->vm.cpu.a = 0u;
    os9_sys_ok(p);
    p->state = OS9_PROC_WAIT_CHILD;
    return false;
}

static bool sys_exit(os9_kernel_t *k, os9_proc_t *p) {
    proc_exit(k, p, p->vm.cpu.b);
    return false;
}

static void sys_mem(os9_kernel_t *k, os9_proc_t *p) {
    uint16_t req = (uint16_t)(((uint16_t)p->vm.cpu.a << 8) | p->vm.cpu.b);
    if (req != 0u) {
        uint32_t rounded = (uint32_t)req + 0x00FFu;
        if (rounded > 0xFFFFu) {
            os9_sys_err(p, OS9_E_MEMFUL);
            return;
        }
        uint16_t req_pages = (uint16_t)(rounded >> 8);
        uint8_t err = proc_resize_data(k, p, req_pages, true);
        if (err != OS9_E_OK) {
            os9_sys_err(p, err);
            return;
        }
    }
    uint16_t sz = (uint16_t)((uint16_t)p->data_pages << 8);
    p->vm.cpu.a = (uint8_t)(sz >> 8);
    p->vm.cpu.b = 0u;
    p->vm.cpu.y = sz;
    os9_sys_ok(p);
}

static void sys_send(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t target_pid = p->vm.cpu.a;
    uint8_t sig        = p->vm.cpu.b;

    os9_proc_t *target = os9_kernel_find_proc(k, target_pid);
    if (target == NULL || target->state == OS9_PROC_ZOMBIE) {
        os9_sys_err(p, OS9_E_IPRCID);
        return;
    }
    if (p->user_id != 0u && p->user_id != target->user_id) {
        os9_sys_err(p, OS9_E_IPRCID);
        return;
    }
    uint8_t err = send_signal_internal(target, sig);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }
    os9_sys_ok(p);
}

static void sys_icpt(os9_proc_t *p) {
    p->sig_vec = p->vm.cpu.x;
    p->sig_dat = p->vm.cpu.u;
    os9_sys_ok(p);
}

static bool sys_sleep(os9_proc_t *p) {
    /* Settled §8 #3 (fsleep.asm lines 124-208):
     *   - Pending signal on entry: if S$Wake clear it; yield immediately.
     *   - X == 0: sleep indefinitely until signal (returns X = 0).
     *   - X == 1: yield remainder of time slice (returns X = 0).
     *   - X > 1:  sleep X - 1 ticks (returns remaining ticks in X). */
    os9_sys_ok(p);
    if (p->pending_sig != 0u) {
        if (p->pending_sig == OS9_S_WAKE) {
            p->pending_sig = 0u;
        }
        p->p_state_flags &= (uint8_t)~OS9_PS_SUSPEND;
        return false;
    }

    uint16_t ticks = p->vm.cpu.x;
    if (ticks == 0u) {
        p->sleep_timed    = false;
        p->sleep_ticks    = 0u;
        p->p_state_flags &= (uint8_t)~OS9_PS_TIMSLEEP;
        p->state          = OS9_PROC_SLEEP;
        return false;
    }
    ticks--;
    p->vm.cpu.x = ticks;
    if (ticks == 0u) {
        /* X == 1: yield time slice, remain READY with X = 0. */
        return false;
    }
    p->sleep_timed      = true;
    p->sleep_preserve_x = false;
    p->sleep_ticks      = ticks;
    p->p_state_flags |= OS9_PS_TIMSLEEP;
    p->state          = OS9_PROC_SLEEP;
    return false;
}

static void sys_id(os9_proc_t *p) {
    p->vm.cpu.a = p->pid;
    p->vm.cpu.y = p->user_id;
    os9_sys_ok(p);
}

static void sys_sprior(os9_kernel_t *k, os9_proc_t *p) {
    os9_proc_t *target = os9_kernel_find_proc(k, p->vm.cpu.a);
    if (target == NULL || target->state == OS9_PROC_ZOMBIE) {
        os9_sys_err(p, OS9_E_BPRCID);
        return;
    }
    if (p->user_id != 0u && p->user_id != target->user_id) {
        os9_sys_err(p, OS9_E_BPRCID);
        return;
    }
    target->priority = p->vm.cpu.b;
    os9_sys_ok(p);
}

static void sys_sswi(os9_proc_t *p) {
    if (!os9_vm_set_swi_vec(&p->vm, p->vm.cpu.a, p->vm.cpu.x)) {
        os9_sys_err(p, OS9_E_ISWI);
        return;
    }
    os9_sys_ok(p);
}

static void sys_perr(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t code = p->vm.cpu.b;
    char msg[16];
    msg[0]  = 'E';
    msg[1]  = 'r';
    msg[2]  = 'r';
    msg[3]  = 'o';
    msg[4]  = 'r';
    msg[5]  = ' ';
    msg[6]  = '#';
    msg[7]  = (char)('0' + (code / 100u));
    msg[8]  = (char)('0' + ((code / 10u) % 10u));
    msg[9]  = (char)('0' + (code % 10u));
    msg[10] = '\r';
    msg[11] = '\0';

    if (k->io.on_perr != NULL) {
        k->io.on_perr(k, p, msg, 11u, k->io.ctx);
    }
    os9_sys_ok(p);
}

static void sys_prsnam(os9_proc_t *p) {
    uint16_t start = 0, end = 0;
    uint8_t  len   = 0, delim = 0;
    uint8_t err = parse_guest_name(&p->vm, p->vm.cpu.x,
                                   &start, &end, &len, &delim, NULL, 0u);
    if (err != OS9_E_OK) {
        p->vm.cpu.a = delim;
        p->vm.cpu.y = end;
        os9_sys_err(p, err);
        return;
    }
    p->vm.cpu.a = delim;
    p->vm.cpu.b = len;
    p->vm.cpu.x = start;
    p->vm.cpu.y = end;
    os9_sys_ok(p);
}

static void sys_cmpnam(os9_proc_t *p) {
    uint8_t  len1  = p->vm.cpu.b;
    uint16_t addr1 = p->vm.cpu.x;
    uint16_t addr2 = p->vm.cpu.y;

    if (len1 == 0u) {
        p->vm.cpu.cc |= MC6809_CC_C;
        return;
    }
    uint8_t rem = len1;
    for (;;) {
        uint8_t c1 = 0, c2 = 0;
        if (!guest_read_byte(&p->vm, addr1, &c1) ||
            !guest_read_byte(&p->vm, addr2, &c2)) {
            p->vm.cpu.cc |= MC6809_CC_C;
            return;
        }
        addr1 = (uint16_t)(addr1 + 1u);
        addr2 = (uint16_t)(addr2 + 1u);

        if (c2 & 0x80u) {
            if (rem != 1u) {
                p->vm.cpu.cc |= MC6809_CC_C;
                return;
            }
            if (((c1 ^ c2) & 0x5Fu) != 0u) {
                p->vm.cpu.cc |= MC6809_CC_C;
                return;
            }
            p->vm.cpu.cc &= (uint8_t)~MC6809_CC_C;
            return;
        }
        rem--;
        if (rem == 0u || ((c1 ^ c2) & 0xDFu) != 0u) {
            p->vm.cpu.cc |= MC6809_CC_C;
            return;
        }
    }
}

static void sys_schbit(os9_proc_t *p) {
    uint16_t start_bit = (uint16_t)(((uint16_t)p->vm.cpu.a << 8) | p->vm.cpu.b);
    uint16_t map_addr  = p->vm.cpu.x;
    uint16_t req_cnt   = p->vm.cpu.y;
    uint16_t end_addr  = p->vm.cpu.u;

    uint16_t map_bytes = (end_addr >= map_addr) ? (uint16_t)(end_addr - map_addr) : 0u;
    uint32_t total_bits = (uint32_t)map_bytes * 8u;

    uint16_t best_start = start_bit;
    uint16_t best_len   = 0u;
    uint16_t cur_start  = start_bit;
    uint16_t cur_len    = 0u;

    for (uint32_t bit = start_bit; bit < total_bits; bit++) {
        uint8_t b = 0;
        if (!guest_read_byte(&p->vm, (uint16_t)(map_addr + (bit >> 3)), &b)) {
            break;
        }
        uint8_t mask = (uint8_t)(0x80u >> (bit & 7u));
        if ((b & mask) == 0u) {
            if (cur_len == 0u) {
                cur_start = (uint16_t)bit;
            }
            cur_len++;
            if (cur_len >= req_cnt) {
                p->vm.cpu.a = (uint8_t)(cur_start >> 8);
                p->vm.cpu.b = (uint8_t)(cur_start & 0xFFu);
                p->vm.cpu.y = cur_len;
                os9_sys_ok(p);
                return;
            }
            if (cur_len > best_len) {
                best_len   = cur_len;
                best_start = cur_start;
            }
        } else {
            cur_len = 0u;
        }
    }

    /* Not found: return largest run in (D=start, Y=len) with Carry set. */
    p->vm.cpu.a   = (uint8_t)(best_start >> 8);
    p->vm.cpu.b   = (uint8_t)(best_start & 0xFFu);
    p->vm.cpu.y   = best_len;
    p->vm.cpu.cc |= MC6809_CC_C;
}

static void sys_modbit(os9_proc_t *p, bool set_bits) {
    uint16_t first_bit = (uint16_t)(((uint16_t)p->vm.cpu.a << 8) | p->vm.cpu.b);
    uint16_t map_addr  = p->vm.cpu.x;
    uint16_t count     = p->vm.cpu.y;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t bit  = (uint32_t)first_bit + i;
        uint16_t addr = (uint16_t)(map_addr + (bit >> 3));
        uint8_t  mask = (uint8_t)(0x80u >> (bit & 7u));
        uint8_t  val  = 0;
        if (!guest_read_byte(&p->vm, addr, &val)) {
            os9_sys_err(p, OS9_E_BPADDR);
            return;
        }
        val = set_bits ? (uint8_t)(val | mask) : (uint8_t)(val & (uint8_t)~mask);
        if (!guest_write_byte(&p->vm, addr, val)) {
            os9_sys_err(p, OS9_E_BPADDR);
            return;
        }
    }
    os9_sys_ok(p);
}

static void sys_time(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t pkt[6] = {
        k->time.year, k->time.month, k->time.day,
        k->time.hour, k->time.min,   k->time.sec
    };
    if (!os9_vm_copy_to_guest(&p->vm, p->vm.cpu.x, pkt, sizeof(pkt))) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }
    os9_sys_ok(p);
}

static void sys_stime(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t pkt[6];
    if (!os9_vm_copy_from_guest(&p->vm, p->vm.cpu.x, pkt, sizeof(pkt))) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }
    k->time.year  = pkt[0];
    k->time.month = (pkt[1] >= 1u && pkt[1] <= 12u) ? pkt[1] : 1u;
    k->time.day   = (pkt[2] >= 1u && pkt[2] <= 31u) ? pkt[2] : 1u;
    k->time.hour  = (pkt[3] <= 23u) ? pkt[3] : 0u;
    k->time.min   = (pkt[4] <= 59u) ? pkt[4] : 0u;
    k->time.sec   = (pkt[5] <= 59u) ? pkt[5] : 0u;
    k->time.tick  = 0u;
    if (k->io.on_stime != NULL) {
        k->io.on_stime(k, &k->time, k->io.ctx);
    }
    if (k->on_stime_cb != NULL) {
        k->on_stime_cb(k, &k->time, k->on_stime_ctx);
    }
    os9_sys_ok(p);
}

static void sys_crc(os9_proc_t *p) {
    uint16_t src   = p->vm.cpu.x;
    uint16_t count = p->vm.cpu.y;
    uint16_t acc_a = p->vm.cpu.u;

    if (count == 0u) {
        os9_sys_ok(p);
        return;
    }
    uint8_t acc[3];
    if (!os9_vm_copy_from_guest(&p->vm, acc_a, acc, 3u)) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }
    uint8_t chunk[256];
    uint16_t done = 0;
    while (done < count) {
        uint16_t n = (uint16_t)(count - done);
        if (n > sizeof(chunk)) {
            n = (uint16_t)sizeof(chunk);
        }
        if (!os9_vm_copy_from_guest(&p->vm, (uint16_t)(src + done), chunk, n)) {
            os9_sys_err(p, OS9_E_BPADDR);
            return;
        }
        os9_crc_update(acc, chunk, n);
        done = (uint16_t)(done + n);
    }
    if (!os9_vm_copy_to_guest(&p->vm, acc_a, acc, 3u)) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }
    os9_sys_ok(p);
}

void os9_kernel_serialize_procdesc(const os9_proc_t *p, uint8_t out[OS9_P_SIZE]) {
    memset(out, 0, OS9_P_SIZE);
    out[OS9_P_ID]     = p->pid;
    out[OS9_P_PID]    = p->parent_pid;
    out[OS9_P_SID]    = p->sibling_pid;
    out[OS9_P_CID]    = p->child_pid;
    os9_put_be16(&out[OS9_P_SP], p->vm.cpu.s);
    out[OS9_P_TASK]   = p->pid;
    out[OS9_P_PAGCNT] = p->data_pages;
    os9_put_be16(&out[OS9_P_USER], p->user_id);
    out[OS9_P_PRIOR]  = p->priority;
    out[OS9_P_AGE]    = p->age;
    out[OS9_P_STATE]  = p->p_state_flags;
    os9_put_be16(&out[OS9_P_PMODUL], p->p_modul);
    os9_put_be16(&out[OS9_P_SWI],    p->vm.swi_vec[0]);
    os9_put_be16(&out[OS9_P_SWI2],   p->vm.swi_vec[1]);
    os9_put_be16(&out[OS9_P_SWI3],   p->vm.swi_vec[2]);
    out[OS9_P_SIGNAL] = p->pending_sig;
    os9_put_be16(&out[OS9_P_SIGVEC], p->sig_vec);
    os9_put_be16(&out[OS9_P_SIGDAT], p->sig_dat);

    memcpy(&out[OS9_P_DIO],  p->dio,   sizeof(p->dio));
    memcpy(&out[OS9_P_PATH], p->paths, sizeof(p->paths));

    for (unsigned s = 0; s < OS9_DAT_SLOTS; s++) {
        os9_put_be16(&out[OS9_P_DATIMG + s * 2u], p->vm.dat.block[s]);
        os9_put_be16(&out[OS9_P_LINKS  + s * 2u], p->slot_links[s]);
    }

    out[OS9_P_SELP] = p->sel_path;
    os9_put_be32(&out[OS9_P_UTICKS], p->u_ticks);
    os9_put_be32(&out[OS9_P_STICKS], p->s_ticks);
    os9_put_be32(&out[OS9_P_FCALLS], p->f_calls);
    os9_put_be32(&out[OS9_P_ICALLS], p->i_calls);
    memcpy(&out[OS9_P_DATBEG], p->date_beg, 3u);
    memcpy(&out[OS9_P_TIMBEG], p->time_beg, 3u);
}

static void sys_gprdsc(os9_kernel_t *k, os9_proc_t *p) {
    os9_proc_t *target = os9_kernel_find_proc(k, p->vm.cpu.a);
    if (target == NULL) {
        os9_sys_err(p, OS9_E_BPRCID);
        return;
    }
    uint8_t buf[OS9_P_SIZE];
    os9_kernel_serialize_procdesc(target, buf);
    if (!os9_vm_copy_to_guest(&p->vm, p->vm.cpu.x, buf, sizeof(buf))) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }
    os9_sys_ok(p);
}

static void sys_gblkmp(os9_kernel_t *k, os9_proc_t *p) {
    /* Settled §8 #5 (fgblkmp.asm / mfree.asm):
     *   D = OS9_BLOCK_SIZE ($2000)
     *   Y = number of blocks in system block map (up to 1024)
     *   [X] = Y status bytes
     * Copied a piece at a time, to keep 1 KB off Core 0's 4 KB stack.
     * A block of video RAM shows as RAM in use (os9_mem_blkmap_flag):
     * NitrOS-9's GrfDrv allocates a window's screen with F$AlHRAM, which marks
     * it $01 (fallram.asm), and EOU's Thexder finds its window's screen by
     * looking for blocks that went from 0 to exactly $01 (thexs.asm L03A6). */
    uint16_t n = k->mem.num_blocks;
    if (n > OS9_MAX_BLOCKS) n = OS9_MAX_BLOCKS;
    uint8_t piece[64];
    for (uint16_t off = 0; off < n; off = (uint16_t)(off + sizeof(piece))) {
        uint16_t left = (uint16_t)(n - off);
        uint16_t len  = (left < (uint16_t)sizeof(piece)) ? left : (uint16_t)sizeof(piece);
        for (uint16_t i = 0; i < len; i++) {
            piece[i] = os9_mem_blkmap_flag(&k->mem, (uint16_t)(off + i));
        }
        if (!os9_vm_copy_to_guest(&p->vm, (uint16_t)(p->vm.cpu.x + off), piece, len)) {
            os9_sys_err(p, OS9_E_BPADDR);
            return;
        }
    }
    p->vm.cpu.a = (uint8_t)(OS9_BLOCK_SIZE >> 8);
    p->vm.cpu.b = (uint8_t)(OS9_BLOCK_SIZE & 0xFFu);
    p->vm.cpu.y = n;
    os9_sys_ok(p);
}

static void sys_gmoddr(os9_kernel_t *k, os9_proc_t *p) {
    /* Settled §8 #6 (fgmoddr.asm / mdir.asm):
     *   Copies 2,048-byte D.ModDir image to [X].
     *   Y = X + active_entry_bytes, U = sys_base (0x0800). */
    uint8_t  buf[OS9_GMODDR_SIZE];
    uint16_t sys_base   = 0;
    uint16_t entry_len  = os9_mod_build_gmoddr(&k->moddir, buf, &sys_base);
    uint16_t caller_buf = p->vm.cpu.x;

    if (!os9_vm_copy_to_guest(&p->vm, caller_buf, buf, sizeof(buf))) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }
    p->vm.cpu.y = (uint16_t)(caller_buf + entry_len);
    p->vm.cpu.u = sys_base;
    os9_sys_ok(p);
}

static void sys_cpymem(os9_kernel_t *k, os9_proc_t *p) {
    /* Settled §8 #6 & #7 (fcpymem.asm / mdir.asm / procs.asm):
     *   D = caller-space pointer to 16-byte (8 x 2 B BE) DAT image
     *   X = 16-bit logical offset within that DAT image
     *   Y = byte count
     *   U = caller destination buffer */
    uint16_t dat_ptr = (uint16_t)(((uint16_t)p->vm.cpu.a << 8) | p->vm.cpu.b);
    uint16_t src_off = p->vm.cpu.x;
    uint16_t count   = p->vm.cpu.y;
    uint16_t dst     = p->vm.cpu.u;

    if (count == 0u) {
        os9_sys_ok(p);
        return;
    }

    uint8_t raw_dat[OS9_DAT_SLOTS * 2u];
    uint16_t dat_blks[OS9_DAT_SLOTS];
    for (unsigned s = 0; s < OS9_DAT_SLOTS; s++) {
        uint8_t hi = 0xFFu, lo = 0xFFu;
        if (guest_read_byte(&p->vm, (uint16_t)(dat_ptr + s * 2u), &hi) &&
            guest_read_byte(&p->vm, (uint16_t)(dat_ptr + s * 2u + 1u), &lo)) {
            raw_dat[s * 2u]      = hi;
            raw_dat[s * 2u + 1u] = lo;
            dat_blks[s] = os9_be16(&raw_dat[s * 2u]);
        } else {
            dat_blks[s] = OS9_DAT_FREE;
        }
    }

    uint16_t done = 0;
    while (done < count) {
        uint16_t cur  = (uint16_t)(src_off + done);
        unsigned slot = (unsigned)(cur >> 13);
        uint16_t boff = (uint16_t)(cur & 0x1FFFu);
        uint16_t chunk = (uint16_t)(OS9_BLOCK_SIZE - boff);
        if (chunk > (uint16_t)(count - done)) {
            chunk = (uint16_t)(count - done);
        }

        const uint8_t *src_blk = os9_mem_ptr(&k->mem, dat_blks[slot]);
        if (src_blk != NULL) {
            if (!os9_vm_copy_to_guest(&p->vm, (uint16_t)(dst + done),
                                      src_blk + boff, chunk)) {
                os9_sys_err(p, OS9_E_BPADDR);
                return;
            }
        } else {
            /* Unmapped block in source DAT image: write zeroes safely. */
            uint8_t zeros[64];
            memset(zeros, 0, sizeof(zeros));
            uint16_t z = 0;
            while (z < chunk) {
                uint16_t n = (uint16_t)(chunk - z);
                if (n > sizeof(zeros)) {
                    n = (uint16_t)sizeof(zeros);
                }
                if (!os9_vm_copy_to_guest(&p->vm, (uint16_t)(dst + done + z),
                                          zeros, n)) {
                    os9_sys_err(p, OS9_E_BPADDR);
                    return;
                }
                z = (uint16_t)(z + n);
            }
        }
        done = (uint16_t)(done + chunk);
    }
    os9_sys_ok(p);
}

static void sys_suser(os9_proc_t *p) {
    p->user_id = p->vm.cpu.y;
    os9_sys_ok(p);
}

static void sys_tps(os9_proc_t *p) {
    p->vm.cpu.a = 0u;
    p->vm.cpu.b = (uint8_t)OS9_TPS;
    os9_sys_ok(p);
}

static void sys_mapblk(os9_kernel_t *k, os9_proc_t *p) {
    /* fmapblk.asm, ffreehb.asm (v3.3.0): B blocks from block X on, into the
     * highest run of B free slots; U = its address. 0 or more than 8 blocks is
     * E$IBA, no run E$MemFul. Not copied: a block that is not RAM in the pool
     * is E$IBA (after E$MemFul), where NitrOS-9 maps it, and the blocks are held while mapped,
     * as SS.MpGPB's are (os9_mem_hold), where NitrOS-9 keeps no count. */
    uint8_t n = p->vm.cpu.b;
    if (n == 0u || n > OS9_DAT_SLOTS) {
        os9_sys_err(p, OS9_E_IBA);
        return;
    }
    uint16_t first = p->vm.cpu.x;
    int found = -1;
    for (int s = (int)OS9_DAT_SLOTS - (int)n; s >= 0 && found < 0; s--) {
        bool all_free = true;
        for (uint8_t i = 0; i < n; i++) {
            if (p->vm.dat.block[(unsigned)s + i] != OS9_DAT_FREE) {
                all_free = false;
                break;
            }
        }
        if (all_free) found = s;
    }
    if (found < 0) {
        os9_sys_err(p, OS9_E_MEMFUL);
        return;
    }
    for (uint8_t i = 0; i < n; i++) {
        uint16_t blk = (uint16_t)(first + i);
        if (blk >= k->mem.num_blocks || (k->mem.flags[blk] & OS9_BLK_NOT_RAM) != 0u) {
            os9_sys_err(p, OS9_E_IBA);
            return;
        }
    }
    for (uint8_t i = 0; i < n; i++) {
        uint16_t blk  = (uint16_t)(first + i);
        unsigned slot = (unsigned)found + i;
        (void)os9_mem_hold(&k->mem, blk);
        os9_vm_map_slot(&p->vm, slot, blk, os9_mem_ptr(&k->mem, blk), OS9_DAT_PROT_RW);
        p->held_slots |= (uint8_t)(1u << slot);
    }
    p->vm.cpu.u = (uint16_t)((unsigned)found << 13);
    os9_sys_ok(p);
}

static void sys_clrblk(os9_kernel_t *k, os9_proc_t *p) {
    /* fclrblk.asm (v3.3.0): empty B slots from address U, which must be at the
     * start of one. B = 0 does nothing. It refuses (E$IBA) to empty the slot of
     * the stack, P$SP, when U is at or below it. The VM traps SWI2 before the
     * frame is pushed, so P$SP is S less the frame. Not copied: slots past the
     * eighth are E$IBA, where NitrOS-9 writes past the DAT image. As in
     * NitrOS-9 nothing is freed: the process's own data block stays its own,
     * to map back by number (Thexder does), until F$Exit or F$Chain, where
     * NitrOS-9 loses it until it reboots. A block F$MapBlk or SS.MpGPB holds is
     * let go, and one the process does not hold (a module's, an SS.AScrn
     * screen's) is only unmapped, wherever it is. */
    uint8_t n = p->vm.cpu.b;
    if (n == 0u) {
        os9_sys_ok(p);
        return;
    }
    uint16_t u = p->vm.cpu.u;
    if ((u & (OS9_BLOCK_SIZE - 1u)) != 0u) {
        os9_sys_err(p, OS9_E_IBA);
        return;
    }
    uint16_t rsize = (p->vm.mode == OS9_VM_CPU_6309_NAT) ? 14u : 12u;
    uint8_t  sp_hi = (uint8_t)(((uint16_t)(p->vm.cpu.s - rsize) >> 8) & 0xE0u);
    uint8_t  u_hi  = (uint8_t)(u >> 8);
    if (u_hi <= sp_hi && (uint8_t)((sp_hi - u_hi) >> 5) < n) {
        os9_sys_err(p, OS9_E_IBA);
        return;
    }
    unsigned slot = (unsigned)(u >> 13);
    if (slot + n > OS9_DAT_SLOTS) {
        os9_sys_err(p, OS9_E_IBA);
        return;
    }
    for (unsigned s = slot; s < slot + n; s++) {
        if ((p->data_slots & (1u << s)) != 0u) {
            proc_park_slot(k, p, s);
        } else {
            proc_drop_slot(k, p, s);
        }
        p->slot_links[s] = 0;
    }
    os9_sys_ok(p);
}

static void sys_alarm(os9_kernel_t *k, os9_proc_t *p) {
    /* Exact CoCo 3 NitrOS-9 Level 2 F$Alarm ($1E) (level2/modules/clock.asm:720-746):
     *   D = $0000: clear alarm
     *   D = $0001: set system bell alarm (X -> 5-byte [Y,M,D,H,Min])
     *   D = $0002: get alarm -> D = alarm_pid_sig, [X] <- 6-byte alarm_pkt
     *   A != 0:    set process alarm (A = PID, B = sig, X -> 5-byte [Y,M,D,H,Min])
     *   else:      E$IllArg */
    uint16_t d = (uint16_t)(((uint16_t)p->vm.cpu.a << 8) | p->vm.cpu.b);
    if (d == 0u) {
        k->alarm_pid_sig = 0u;
        os9_sys_ok(p);
        return;
    }
    if (p->vm.cpu.a != 0u || d == 1u) {
        uint8_t pkt[5];
        if (!os9_vm_copy_from_guest(&p->vm, p->vm.cpu.x, pkt, sizeof(pkt))) {
            os9_sys_err(p, OS9_E_BPADDR);
            return;
        }
        memcpy(k->alarm_pkt, pkt, sizeof(pkt));
        k->alarm_pkt[5]  = 0u;
        k->alarm_pid_sig = d;
        os9_sys_ok(p);
        return;
    }
    if (d == 2u) {
        p->vm.cpu.a = (uint8_t)(k->alarm_pid_sig >> 8);
        p->vm.cpu.b = (uint8_t)(k->alarm_pid_sig & 0xFFu);
        if (!os9_vm_copy_to_guest(&p->vm, p->vm.cpu.x, k->alarm_pkt, sizeof(k->alarm_pkt))) {
            os9_sys_err(p, OS9_E_BPADDR);
            return;
        }
        os9_sys_ok(p);
        return;
    }
    os9_sys_err(p, OS9_E_ILLARG);
}

static void sys_timalm(os9_kernel_t *k, os9_proc_t *p) {
    /* Individual per-process tick alarm call F$TimAlm ($26):
     *   A = 0: delete alarm ID X (or all caller's alarms if X == 0)
     *   A = 1: set one-shot alarm (B = sig, X = ticks >= 1) -> X = alarm ID
     *   A = 2: set cyclic alarm   (B = sig, X = period >= 1) -> X = alarm ID
     *   A = 3: query alarm ID X   -> Y = remaining ticks (or E$IllArg) */
    uint8_t  op = p->vm.cpu.a;
    uint16_t xv = p->vm.cpu.x;

    if (op == 0u) {
        for (unsigned i = 0; i < OS9_MAX_TIMALMS; i++) {
            if (k->timalms[i].active && k->timalms[i].pid == p->pid &&
                (xv == 0u || k->timalms[i].id == xv)) {
                k->timalms[i].active = false;
            }
        }
        os9_sys_ok(p);
        return;
    }

    if (op == 1u || op == 2u) {
        if (xv == 0u) {
            os9_sys_err(p, OS9_E_ILLARG);
            return;
        }
        int free_idx = -1;
        for (unsigned i = 0; i < OS9_MAX_TIMALMS; i++) {
            if (!k->timalms[i].active) {
                free_idx = (int)i;
                break;
            }
        }
        if (free_idx < 0) {
            os9_sys_err(p, OS9_E_TBLFUL);
            return;
        }
        /* Allocate a unique non-zero ID that does not collide with active alarms. */
        uint16_t cand = k->next_timalm_id;
        for (unsigned tries = 0; tries < 65535u; tries++) {
            cand++;
            if (cand == 0u) cand = 1u;
            bool in_use = false;
            for (unsigned i = 0; i < OS9_MAX_TIMALMS; i++) {
                if (k->timalms[i].active && k->timalms[i].id == cand) {
                    in_use = true;
                    break;
                }
            }
            if (!in_use) break;
        }
        k->next_timalm_id = cand;
        k->timalms[free_idx].active       = true;
        k->timalms[free_idx].cyclic       = (op == 2u);
        k->timalms[free_idx].pid          = p->pid;
        k->timalms[free_idx].sig          = p->vm.cpu.b;
        k->timalms[free_idx].id           = k->next_timalm_id;
        k->timalms[free_idx].ticks_left   = xv;
        k->timalms[free_idx].reload_ticks = xv;
        p->vm.cpu.x = k->timalms[free_idx].id;
        os9_sys_ok(p);
        return;
    }

    if (op == 3u) {
        for (unsigned i = 0; i < OS9_MAX_TIMALMS; i++) {
            if (k->timalms[i].active && k->timalms[i].pid == p->pid &&
                k->timalms[i].id == xv) {
                p->vm.cpu.y = k->timalms[i].ticks_left;
                os9_sys_ok(p);
                return;
            }
        }
        os9_sys_err(p, OS9_E_ILLARG);
        return;
    }

    os9_sys_err(p, OS9_E_ILLARG);
}

static void sys_virq(os9_kernel_t *k, os9_proc_t *p) {
    /* Exact NitrOS-9 F$VIRQ ($27) (level2/modules/clock.asm:648-715):
     *   X == 0: remove VIRQ entry for packet at Y (always OK)
     *   X != 0: install VIRQ packet at Y (5 B: Vi.Cnt, Vi.Rst, Vi.Stat),
     *           initializing Vi.Cnt = D (BE16). E$Poll if table full. */
    uint16_t pkt_addr = p->vm.cpu.y;
    if (p->vm.cpu.x == 0u) {
        for (unsigned i = 0; i < OS9_MAX_VIRQS; i++) {
            if (k->virqs[i].active && k->virqs[i].pid == p->pid &&
                k->virqs[i].pkt_addr == pkt_addr) {
                k->virqs[i].active = false;
                break;
            }
        }
        os9_sys_ok(p);
        return;
    }

    /* If this (pid, pkt_addr) is already installed, update Vi.Cnt in place. */
    int target_idx = -1;
    for (unsigned i = 0; i < OS9_MAX_VIRQS; i++) {
        if (k->virqs[i].active && k->virqs[i].pid == p->pid &&
            k->virqs[i].pkt_addr == pkt_addr) {
            target_idx = (int)i;
            break;
        }
    }
    if (target_idx < 0) {
        for (unsigned i = 0; i < OS9_MAX_VIRQS; i++) {
            if (!k->virqs[i].active) {
                target_idx = (int)i;
                break;
            }
        }
    }
    if (target_idx < 0) {
        os9_sys_err(p, OS9_E_POLL);
        return;
    }

    uint8_t cnt[2] = { p->vm.cpu.a, p->vm.cpu.b };
    if (!os9_vm_copy_to_guest(&p->vm, (uint16_t)(pkt_addr + OS9_VI_CNT), cnt, 2u)) {
        os9_sys_err(p, OS9_E_BPADDR);
        return;
    }

    k->virqs[target_idx].active   = true;
    k->virqs[target_idx].pid      = p->pid;
    k->virqs[target_idx].pkt_addr = pkt_addr;
    os9_sys_ok(p);
}

static void sys_vmodul(os9_kernel_t *k, os9_proc_t *p) {
    uint16_t dat_ptr = (uint16_t)(((uint16_t)p->vm.cpu.a << 8) | p->vm.cpu.b);
    uint16_t mod_off = p->vm.cpu.x;

    uint16_t blocks[OS9_DAT_SLOTS];
    uint8_t  n_blocks = 0;

    if (dat_ptr == 0u) {
        /* Convenience: D == 0 uses caller's own DAT starting at mod_off>>13. */
        unsigned start_s = (unsigned)(mod_off >> 13);
        mod_off &= 0x1FFFu;
        for (unsigned s = start_s; s < OS9_DAT_SLOTS; s++) {
            if (p->vm.dat.block[s] == OS9_DAT_FREE) {
                break;
            }
            blocks[n_blocks++] = p->vm.dat.block[s];
        }
    } else {
        for (unsigned s = 0; s < OS9_DAT_SLOTS; s++) {
            uint8_t hi = 0xFFu, lo = 0xFFu;
            if (!guest_read_byte(&p->vm, (uint16_t)(dat_ptr + s * 2u), &hi) ||
                !guest_read_byte(&p->vm, (uint16_t)(dat_ptr + s * 2u + 1u), &lo)) {
                break;
            }
            uint16_t blk = (uint16_t)(((uint16_t)hi << 8) | lo);
            if (blk >= k->mem.num_blocks) {
                break;
            }
            blocks[n_blocks++] = blk;
        }
    }

    int idx = OS9_MOD_INVALID;
    uint8_t err = os9_mod_vmodul(&k->moddir, &k->mem, blocks, n_blocks,
                                 mod_off, false, &idx);
    if (err != OS9_E_OK) {
        os9_sys_err(p, err);
        return;
    }
    /* Return synthetic module directory entry address in U. */
    p->vm.cpu.u = (uint16_t)(OS9_GMODDR_SYS_BASE + (uint16_t)idx * OS9_MD_ESIZE);
    os9_sys_ok(p);
}

static void sys_crcmod(os9_kernel_t *k, os9_proc_t *p) {
    uint8_t req = p->vm.cpu.a;
    if (req == 1u) {
        k->moddir.crc_enabled = false;
    } else if (req >= 2u) {
        k->moddir.crc_enabled = true;
    }
    p->vm.cpu.a = k->moddir.crc_enabled ? 1u : 0u;
    os9_sys_ok(p);
}

/* ---- Master SWI2 Dispatcher ------------------------------------------- */

static bool swi2_dispatch(os9_vm_t *vm, uint8_t func, void *ctx) {
    os9_kernel_t *k = (os9_kernel_t *)ctx;
    (void)vm;

    if (k->current_slot < 0 || k->current_slot >= (int)OS9_MAX_PROCS) {
        return false;
    }
    os9_proc_t *p = &k->procs[k->current_slot];

    if (func >= 0x80u) {
        p->i_calls++;
        if (k->io.on_io_call != NULL) {
            return k->io.on_io_call(k, p, func, k->io.ctx);
        }
        os9_sys_err(p, OS9_E_UNKSVC);
        return true;
    }

    p->f_calls++;

    switch (func) {
    case OS9_F_LINK:   sys_link_common(k, p, false); return true;
    case OS9_F_LOAD:   sys_load_common(k, p, false); return true;
    case OS9_F_UNLINK: sys_unlink(k, p);             return true;
    case OS9_F_FORK:   sys_fork(k, p);               return true;
    case OS9_F_WAIT:   return sys_wait(k, p);
    case OS9_F_CHAIN:  return sys_chain(k, p);
    case OS9_F_EXIT:   return sys_exit(k, p);
    case OS9_F_MEM:    sys_mem(k, p);                return true;
    case OS9_F_SEND:   sys_send(k, p);               return true;
    case OS9_F_ICPT:   sys_icpt(p);                  return true;
    case OS9_F_SLEEP:  return sys_sleep(p);
    case OS9_F_ID:     sys_id(p);                    return true;
    case OS9_F_SPRIOR: sys_sprior(k, p);             return true;
    case OS9_F_SSWI:   sys_sswi(p);                  return true;
    case OS9_F_PERR:   sys_perr(k, p);               return true;
    case OS9_F_PRSNAM: sys_prsnam(p);                return true;
    case OS9_F_CMPNAM: sys_cmpnam(p);                return true;
    case OS9_F_SCHBIT: sys_schbit(p);                return true;
    case OS9_F_ALLBIT: sys_modbit(p, true);          return true;
    case OS9_F_DELBIT: sys_modbit(p, false);         return true;
    case OS9_F_TIME:   sys_time(k, p);               return true;
    case OS9_F_STIME:  sys_stime(k, p);              return true;
    case OS9_F_CRC:    sys_crc(p);                   return true;
    case OS9_F_GPRDSC: sys_gprdsc(k, p);             return true;
    case OS9_F_GBLKMP: sys_gblkmp(k, p);             return true;
    case OS9_F_GMODDR: sys_gmoddr(k, p);             return true;
    case OS9_F_CPYMEM: sys_cpymem(k, p);             return true;
    case OS9_F_SUSER:  sys_suser(p);                 return true;
    case OS9_F_UNLOAD: sys_unload(k, p);             return true;
    case OS9_F_ALARM:  sys_alarm(k, p);              return true;
    case OS9_F_NMLINK: sys_link_common(k, p, true);  return true;
    case OS9_F_NMLOAD: sys_load_common(k, p, true);  return true;
    case OS9_F_TPS:    sys_tps(p);                   return true;
    case OS9_F_TIMALM: sys_timalm(k, p);             return true;
    case OS9_F_VIRQ:   sys_virq(k, p);               return true;
    case OS9_F_VMODUL: sys_vmodul(k, p);             return true;
    case OS9_F_MAPBLK: sys_mapblk(k, p);             return true;
    case OS9_F_CLRBLK: sys_clrblk(k, p);             return true;
    case OS9_F_CRCMOD: sys_crcmod(k, p);             return true;
    default:
        os9_sys_err(p, OS9_E_UNKSVC);
        return true;
    }
}

/* ---- Public Kernel Lifecycle & Scheduler ------------------------------ */

void os9_kernel_init(os9_kernel_t *k, uint8_t *ram_base, uint16_t num_blocks,
                     os9_vm_cpu_mode_t default_cpu_mode) {
    memset(k, 0, sizeof(*k));
    os9_mem_init(&k->mem, ram_base, num_blocks);
    os9_moddir_init(&k->moddir);
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        k->procs[i].state           = OS9_PROC_FREE;
        k->procs[i].primary_mod_idx = OS9_MOD_INVALID;
    }
    k->default_cpu_mode = default_cpu_mode;
    k->next_pid         = 2u;
    k->current_slot     = -1;
    k->last_sched_slot  = -1;

    /* Default clock: 2026-01-01 00:00:00 (updated from DS3231 RTC on board). */
    k->time.year  = 126u;
    k->time.month = 1u;
    k->time.day   = 1u;
}

void os9_kernel_set_io_hooks(os9_kernel_t *k, const os9_io_hooks_t *hooks) {
    if (hooks != NULL) {
        k->io = *hooks;
    } else {
        memset(&k->io, 0, sizeof(k->io));
    }
}

void os9_kernel_set_stime_cb(os9_kernel_t *k,
                             void (*cb)(os9_kernel_t *k, const os9_time_t *t, void *ctx),
                             void *ctx) {
    k->on_stime_cb  = cb;
    k->on_stime_ctx = ctx;
}

void os9_kernel_set_bell_cb(os9_kernel_t *k, void (*cb)(void *ctx), void *ctx) {
    k->on_bell_cb  = cb;
    k->on_bell_ctx = ctx;
}

void os9_kernel_set_time(os9_kernel_t *k, const os9_time_t *t) {
    if (t != NULL) {
        k->time = *t;
    }
}

static uint8_t days_in_month(int year_full, uint8_t month) {
    static const uint8_t mdays[12] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    if (month < 1u || month > 12u) {
        return 30u;
    }
    uint8_t d = mdays[month - 1u];
    if (month == 2u && ((year_full % 4 == 0 && year_full % 100 != 0) ||
                        (year_full % 400 == 0))) {
        d = 29u;
    }
    return d;
}

void os9_kernel_tick(os9_kernel_t *k) {
    k->total_ticks++;

    /* Advance 60 Hz wall clock. */
    bool minute_rolled = false;
    k->time.tick++;
    if (k->time.tick >= OS9_TPS) {
        k->time.tick = 0u;
        k->time.sec++;
        if (k->time.sec >= 60u) {
            k->time.sec = 0u;
            minute_rolled = true;
            k->time.min++;
            if (k->time.min >= 60u) {
                k->time.min = 0u;
                k->time.hour++;
                if (k->time.hour >= 24u) {
                    k->time.hour = 0u;
                    k->time.day++;
                    uint8_t dim = days_in_month(1900 + (int)k->time.year, k->time.month);
                    if (k->time.day > dim) {
                        k->time.day = 1u;
                        k->time.month++;
                        if (k->time.month > 12u) {
                            k->time.month = 1u;
                            k->time.year++;
                        }
                    }
                }
            }
        }
    }

    /* 1. Service F$VIRQ ($27) countdowns (level2/modules/clock.asm:481-498). */
    for (unsigned i = 0; i < OS9_MAX_VIRQS; i++) {
        if (!k->virqs[i].active) continue;
        os9_proc_t *owner = os9_kernel_find_proc(k, k->virqs[i].pid);
        if (owner == NULL || owner->state == OS9_PROC_FREE ||
            owner->state == OS9_PROC_ZOMBIE) {
            k->virqs[i].active = false;
            continue;
        }
        uint16_t addr = k->virqs[i].pkt_addr;
        uint8_t  pkt[OS9_VI_PKSZ];
        if (!os9_vm_copy_from_guest(&owner->vm, addr, pkt, sizeof(pkt))) {
            k->virqs[i].active = false;
            continue;
        }
        uint16_t cnt = os9_be16(&pkt[OS9_VI_CNT]);
        cnt = (uint16_t)(cnt - 1u);
        if (cnt == 0u) {
            uint8_t st = (uint8_t)(pkt[OS9_VI_STAT] | OS9_VI_IFLAG);
            pkt[OS9_VI_STAT] = st;
            if ((st & OS9_VI_RESET) != 0u) {
                uint16_t rst = os9_be16(&pkt[OS9_VI_RST]);
                os9_put_be16(&pkt[OS9_VI_CNT], rst);
            } else {
                os9_put_be16(&pkt[OS9_VI_CNT], 0u);
                k->virqs[i].active = false;
            }
            (void)os9_vm_copy_to_guest(&owner->vm, addr, pkt, sizeof(pkt));
        } else {
            os9_put_be16(&pkt[OS9_VI_CNT], cnt);
            (void)os9_vm_copy_to_guest(&owner->vm, (uint16_t)(addr + OS9_VI_CNT),
                                       &pkt[OS9_VI_CNT], 2u);
        }
    }

    /* 2. Service F$TimAlm ($26) per-process tick alarms. */
    for (unsigned i = 0; i < OS9_MAX_TIMALMS; i++) {
        if (!k->timalms[i].active) continue;
        if (k->timalms[i].ticks_left > 0u) {
            k->timalms[i].ticks_left--;
        }
        if (k->timalms[i].ticks_left == 0u) {
            uint8_t pid = k->timalms[i].pid;
            uint8_t sig = k->timalms[i].sig;
            if (k->timalms[i].cyclic) {
                k->timalms[i].ticks_left = k->timalms[i].reload_ticks;
            } else {
                k->timalms[i].active = false;
            }
            (void)os9_kernel_send_signal(k, pid, sig);
        }
    }

    /* 3. Service F$Alarm ($1E) minute match (level2/modules/clock.asm:572-597). */
    if (minute_rolled && k->alarm_pid_sig != 0u && k->alarm_pid_sig != 0xFFFFu) {
        if (k->time.year  == k->alarm_pkt[0] &&
            k->time.month == k->alarm_pkt[1] &&
            k->time.day   == k->alarm_pkt[2] &&
            k->time.hour  == k->alarm_pkt[3] &&
            k->time.min   == k->alarm_pkt[4]) {
            uint16_t ps = k->alarm_pid_sig;
            k->alarm_pid_sig = 0xFFFFu;
            if (ps == 1u) {
                if (k->on_bell_cb != NULL) {
                    k->on_bell_cb(k->on_bell_ctx);
                }
            } else {
                (void)os9_kernel_send_signal(k, (uint8_t)(ps >> 8),
                                             (uint8_t)(ps & 0xFFu));
            }
        }
    }

    /* Account user tick to currently active process if any. */
    if (k->current_slot >= 0 && k->current_slot < (int)OS9_MAX_PROCS &&
        k->procs[k->current_slot].state == OS9_PROC_READY) {
        k->procs[k->current_slot].u_ticks++;
    }

    /* Wake timed sleepers whose countdown expires. */
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        os9_proc_t *p = &k->procs[i];
        if (p->state == OS9_PROC_SLEEP && p->sleep_timed) {
            if (p->sleep_ticks > 0u) {
                p->sleep_ticks--;
            }
            if (p->sleep_ticks == 0u) {
                if (!p->sleep_preserve_x) {
                    p->vm.cpu.x = 0u;
                }
                p->sleep_timed      = false;
                p->sleep_preserve_x = false;
                p->p_state_flags   &= (uint8_t)~OS9_PS_TIMSLEEP;
                p->state            = OS9_PROC_READY;
            }
        }
    }
}

uint8_t os9_kernel_spawn(os9_kernel_t *k, const char *mod_name,
                         uint8_t type_lang, uint8_t extra_pages,
                         const void *params, uint16_t param_len,
                         uint8_t *out_err) {
    if (mod_name == NULL) {
        if (out_err) {
            *out_err = OS9_E_BNAM;
        }
        return 0u;
    }
    size_t nlen = strlen(mod_name);
    if (nlen == 0u || nlen >= OS9_MOD_NAME_MAX) {
        if (out_err) {
            *out_err = OS9_E_BNAM;
        }
        return 0u;
    }

    int mod_idx = os9_mod_find(&k->moddir, (const uint8_t *)mod_name,
                               (uint8_t)nlen, type_lang);
    if (mod_idx == OS9_MOD_INVALID) {
        if (out_err) {
            *out_err = OS9_E_MNF;
        }
        return 0u;
    }

    uint8_t pid = 0;
    int slot = alloc_proc_slot(k, &pid);
    if (slot < 0) {
        if (out_err) {
            *out_err = OS9_E_PRCFUL;
        }
        return 0u;
    }

    os9_proc_t *p = &k->procs[slot];
    free_proc_slot(p);
    p->pid         = pid;
    p->parent_pid  = 0u;
    p->user_id     = 0u;
    p->priority    = 128u;
    p->date_beg[0] = k->time.year;
    p->date_beg[1] = k->time.month;
    p->date_beg[2] = k->time.day;
    p->time_beg[0] = k->time.hour;
    p->time_beg[1] = k->time.min;
    p->time_beg[2] = k->time.sec;
    os9_vm_init(&p->vm, k->default_cpu_mode);

    uint8_t err = proc_setup_exec(k, p, mod_idx, extra_pages,
                                  (const uint8_t *)params, param_len);
    if (err != OS9_E_OK) {
        free_proc_slot(p);
        if (out_err) {
            *out_err = err;
        }
        return 0u;
    }

    p->state = OS9_PROC_READY;
    if (out_err) {
        *out_err = OS9_E_OK;
    }
    return pid;
}

unsigned os9_kernel_active_procs(const os9_kernel_t *k) {
    unsigned n = 0;
    for (unsigned i = 0; i < OS9_MAX_PROCS; i++) {
        if (k->procs[i].state != OS9_PROC_FREE &&
            k->procs[i].state != OS9_PROC_ZOMBIE) {
            n++;
        }
    }
    return n;
}

static void record_vm_fault(os9_kernel_t *k, const os9_proc_t *p) {
    k->last_fault_seq++;
    k->last_fault_pid      = p->pid;
    k->last_fault_reason   = p->vm.stop_reason;
    k->last_fault_pc       = p->vm.fault_pc;
    k->last_fault_addr     = p->vm.fault_addr;
    k->last_fault_s        = p->vm.cpu.s;
    k->last_fault_u        = p->vm.cpu.u;
    k->last_fault_x        = p->vm.cpu.x;
    k->last_fault_y        = p->vm.cpu.y;
    k->last_fault_dp       = p->vm.cpu.dp;
    k->last_fault_mod_base = 0xFFFFu;
    k->last_fault_mod[0]   = '\0';
    /* Find the loaded module actually containing fault_pc (handles linked
     * modules like GFX2 as well as the primary module, L8). */
    uint8_t  pc_slot = (uint8_t)(p->vm.fault_pc >> 13);
    uint16_t pc_blk  = p->vm.dat.block[pc_slot];
    uint16_t pc_off  = (uint16_t)(p->vm.fault_pc & (OS9_BLOCK_SIZE - 1u));
    if (pc_blk != OS9_DAT_FREE) {
        for (unsigned mi = 0u; mi < OS9_MAX_MODS; mi++) {
            const os9_mod_entry_t *e = &k->moddir.entries[mi];
            if (!e->used || e->n_blocks == 0u) continue;
            for (uint8_t bi = 0u; bi < e->n_blocks; bi++) {
                if (e->blocks[bi] != pc_blk) continue;
                uint32_t mod_pos = (uint32_t)bi * OS9_BLOCK_SIZE + (uint32_t)pc_off;
                if (mod_pos >= (uint32_t)e->offset &&
                    (mod_pos - (uint32_t)e->offset) < (uint32_t)e->size &&
                    pc_slot >= bi) {
                    k->last_fault_mod_base = (uint16_t)(((uint16_t)(pc_slot - bi) << 13) + e->offset);
                    size_t n = e->name_len;
                    if (n >= sizeof(k->last_fault_mod)) {
                        n = sizeof(k->last_fault_mod) - 1u;
                    }
                    memcpy(k->last_fault_mod, e->name, n);
                    k->last_fault_mod[n] = '\0';
                    mi = OS9_MAX_MODS; /* break outer */
                    break;
                }
            }
        }
    }
    for (unsigned s = 0; s < OS9_DAT_SLOTS; s++) {
        k->last_fault_dat_prot[s] = p->vm.dat.prot[s];
    }
}

bool os9_kernel_step(os9_kernel_t *k, uint32_t slice_cycles) {
    /* Pick highest (priority + age) READY process with round-robin tie-break. */
    int best_slot = -1;
    int best_score = -1;

    int start = (k->last_sched_slot + 1) % (int)OS9_MAX_PROCS;
    for (int off = 0; off < (int)OS9_MAX_PROCS; off++) {
        int idx = (start + off) % (int)OS9_MAX_PROCS;
        const os9_proc_t *p = &k->procs[idx];
        if (p->state != OS9_PROC_READY) {
            continue;
        }
        int score = (int)p->priority + (int)p->age;
        if (score > 255) {
            score = 255;
        }
        if (score > best_score) {
            best_score = score;
            best_slot  = idx;
        }
    }

    if (best_slot < 0) {
        k->current_slot = -1;
        return false;
    }

    /* Age other READY processes for starvation prevention (OS-9 aging). */
    for (int i = 0; i < (int)OS9_MAX_PROCS; i++) {
        if (i != best_slot && k->procs[i].state == OS9_PROC_READY) {
            if (k->procs[i].age < 255u) {
                k->procs[i].age++;
            }
        }
    }

    os9_proc_t *p = &k->procs[best_slot];
    p->age             = 0u;
    k->last_sched_slot = best_slot;
    k->current_slot    = best_slot;

    if (p->state == OS9_PROC_READY) {
        if ((p->pending_sig != 0u || (p->p_state_flags & OS9_PS_CONDEM)) &&
            k->io.on_io_cancel != NULL) {
            uint8_t sig = p->pending_sig ? p->pending_sig : OS9_E_PRCABT;
            k->io.on_io_cancel(k, p, sig, k->io.ctx);
        }
    }

    /* A process in SYNC or CWAI is READY again only after a tick or a signal:
     * end the wait before a signal handler's frame goes on the stack. */
    if (os9_vm_in_wait(&p->vm)) {
        os9_vm_end_wait(&p->vm);
    }

    if (!deliver_pending_signal(k, p)) {
        k->current_slot = -1;
        return true;
    }

    uint32_t ran_cycles = os9_vm_run(&p->vm, slice_cycles);
    k->total_cycles += ran_cycles;

    if (p->state == OS9_PROC_READY) {
        switch (p->vm.stop_reason) {
        case OS9_VM_STOP_SLICE:
            /* SYNC and CWAI wait for an interrupt. The CoCo's clock gives one
             * every tick, so that is how long they sleep, X untouched. */
            if (os9_vm_in_wait(&p->vm)) {
                p->sleep_timed      = true;
                p->sleep_preserve_x = true;
                p->sleep_ticks      = 1u;
                p->p_state_flags   |= OS9_PS_TIMSLEEP;
                p->state            = OS9_PROC_SLEEP;
            }
            break;
        case OS9_VM_STOP_YIELD:
            break;
        case OS9_VM_STOP_TRAP_DIV0:
            record_vm_fault(k, p);
            proc_exit(k, p, 45u); /* E$DivZer (krnp2.asm:110) */
            break;
        case OS9_VM_STOP_TRAP_ILL:
            record_vm_fault(k, p);
            proc_exit(k, p, 18u); /* E$IllOpr (krnp2.asm:105) */
            break;
        default:
            record_vm_fault(k, p);
            proc_exit(k, p, OS9_E_PRCABT);
            break;
        }
    }

    k->current_slot = -1;
    return true;
}
