/* os9_vm.c — per-process 6809/6309 VM wrapper, DAT fault/trap seam & signals. */

#include "os9_vm.h"

#include <string.h>

#include "hot.h"

void os9_vm_init(os9_vm_t *vm, os9_vm_cpu_mode_t mode) {
    memset(vm, 0, sizeof(*vm));
    mc6809_init(&vm->cpu);
    vm->mode = mode;
    if (mode == OS9_VM_CPU_6309_NAT) {
        vm->cpu.md = HD6309_MD_NM;
    }
    for (unsigned i = 0; i < OS9_DAT_SLOTS; i++) {
        vm->dat.block[i] = OS9_DAT_FREE;
        vm->dat.ptr[i]   = NULL;
        vm->dat.wptr[i]  = NULL;
        vm->dat.prot[i]  = OS9_DAT_PROT_RW;
    }
}

void os9_vm_map_slot(os9_vm_t *vm, unsigned slot, uint16_t block_id,
                     uint8_t *backing, uint8_t prot) {
    if (slot >= OS9_DAT_SLOTS) return;
    vm->dat.block[slot] = block_id;
    vm->dat.ptr[slot]   = backing;
    vm->dat.wptr[slot]  = (prot == OS9_DAT_PROT_RW) ? backing : NULL;
    vm->dat.prot[slot]  = prot;
}

void os9_vm_unmap_slot(os9_vm_t *vm, unsigned slot) {
    if (slot >= OS9_DAT_SLOTS) return;
    vm->dat.block[slot] = OS9_DAT_FREE;
    vm->dat.ptr[slot]   = NULL;
    vm->dat.wptr[slot]  = NULL;
    vm->dat.prot[slot]  = OS9_DAT_PROT_RW;
}

bool os9_vm_set_swi_vec(os9_vm_t *vm, uint8_t code, uint16_t addr) {
    if (code < 1u || code > 3u) return false;
    vm->swi_vec[code - 1u] = addr;
    return true;
}

void os9_vm_set_swi2_handler(os9_vm_t *vm, os9_vm_swi2_fn fn, void *ctx) {
    vm->on_swi2  = fn;
    vm->swi2_ctx = ctx;
}

uint32_t OS9_HOT1(os9_vm_run)(os9_vm_t *vm, uint32_t cycles) {
    vm->stop_reason = OS9_VM_STOP_SLICE;
    if (vm->mode == OS9_VM_CPU_6809) {
        return mc6809_run(vm, cycles);
    }
    return hd6309_run(vm, cycles);
}

uint32_t os9_vm_step(os9_vm_t *vm) {
    vm->stop_reason = OS9_VM_STOP_SLICE;
    if (vm->mode == OS9_VM_CPU_6809) {
        return mc6809_step(vm);
    }
    return hd6309_step(vm);
}

bool os9_vm_in_wait(const os9_vm_t *vm) {
    return vm->cpu.wait == MC6809_SYNC || vm->cpu.wait == MC6809_CWAI;
}

void os9_vm_end_wait(os9_vm_t *vm) {
    if (vm->cpu.wait == MC6809_CWAI) {
        bool native = vm->mode != OS9_VM_CPU_6809 &&
                      (vm->cpu.md & HD6309_MD_NM) != 0u;
        vm->cpu.s = (uint16_t)(vm->cpu.s + (native ? 14u : 12u));
    }
    vm->cpu.wait = MC6809_RUNNING;
}

/* ---- Trap and fault hooks called from mc6809.c / hd6309.c ------------- */

/* A fault ends the process (E$PrcAbt), but the CPU finishes the instruction it
 * was in: an operand fetched from nothing comes as $FF, and the store or SWI2
 * it ends in must not happen, least of all to a module other processes share. */
static inline bool fault_pending(const os9_vm_t *vm) {
    return vm->stop_reason == OS9_VM_STOP_FAULT_RD ||
           vm->stop_reason == OS9_VM_STOP_FAULT_WR;
}

uint8_t OS9_HOT1(os9_vm_fault_read)(os9_vm_t *vm, uint16_t addr) {
    /* NitrOS-9 maps DAT.Free ($333E, coco.d) into an empty slot, which the
     * GIME takes as a block of RAM: a program may read there and go on, and
     * EOU's Thexder does (ThexS pulls 8 bytes with 7 left below $8000). Only
     * a fetch, with the PC in the empty slot, stops it here, so a program that
     * runs away still stops. What NitrOS-9 reads there is not settled; this
     * reads $FF (design.md §8 #29). The CPU fetches with RD(pc++), so a fetch
     * is a read of the byte just before the PC; a TFM's reads, with its PC
     * back at the TFM, and a stack or vector read, are not. */
    if ((uint16_t)(vm->cpu.pc - 1u) != addr) {
        return 0xFFu;
    }
    if (vm->stop_reason == OS9_VM_STOP_SLICE) {
        vm->stop_reason = OS9_VM_STOP_FAULT_RD;
        vm->fault_addr  = addr;
        vm->fault_pc    = vm->cpu.pc;
        /* Every write the instruction still makes comes to os9_vm_fault_write,
         * which drops it. */
        for (unsigned i = 0; i < OS9_DAT_SLOTS; i++) {
            vm->dat.wptr[i] = NULL;
        }
    }
    mc6809_stop(&vm->cpu);
    return 0xFFu;
}

void OS9_HOT1(os9_vm_fault_write)(os9_vm_t *vm, uint16_t addr, uint8_t val) {
    if (fault_pending(vm)) {
        return;
    }
    /* The CoCo 3 decodes $FF00-$FFFF as I/O whatever the DAT maps there, so a
     * program's write never meets its own R/O module. There is no hardware
     * here to take it: drop it (design.md §4, §8 #19). */
    if (addr >= OS9_IO_PAGE) {
        return;
    }
    /* NitrOS-9 protects no memory, and a program may change its own code:
     * EOU's Thexder patches a branch in itself (Thexder+$247C). A module is
     * mapped R/O so the write comes here, off the fast path, and lands
     * (design.md §8 #29). Only a slot with nothing in it faults. */
    uint8_t *p = vm->dat.ptr[addr >> 13];
    if (p != NULL) {
        p[addr & 0x1FFFu] = val;
        return;
    }
    if (vm->stop_reason == OS9_VM_STOP_SLICE) {
        vm->stop_reason = OS9_VM_STOP_FAULT_WR;
        vm->fault_addr  = addr;
        vm->fault_pc    = vm->cpu.pc;
    }
    mc6809_stop(&vm->cpu);
}

void OS9_HOT1(os9_vm_trap_swi2)(os9_vm_t *vm, uint16_t pc0, uint8_t func) {
    if (fault_pending(vm)) {
        mc6809_stop(&vm->cpu);
        return;
    }
    vm->trap_func = func;
    vm->fault_pc  = pc0;
    if (vm->on_swi2 != NULL) {
        if (!vm->on_swi2(vm, func, vm->swi2_ctx)) {
            if (vm->stop_reason == OS9_VM_STOP_SLICE) {
                vm->stop_reason = OS9_VM_STOP_YIELD;
            }
            mc6809_stop(&vm->cpu);
        }
    } else {
        vm->stop_reason = OS9_VM_STOP_SWI2;
        mc6809_stop(&vm->cpu);
    }
}

void os9_vm_trap_swi_unset(os9_vm_t *vm, uint16_t pc0) {
    if (vm->stop_reason == OS9_VM_STOP_SLICE) {
        vm->stop_reason = OS9_VM_STOP_SWI_UNSET;
        vm->fault_pc    = pc0;
    }
    mc6809_stop(&vm->cpu);
}

void os9_vm_trap_hw(os9_vm_t *vm, uint16_t pc0, os9_vm_stop_t reason) {
    if (vm->stop_reason == OS9_VM_STOP_SLICE) {
        vm->stop_reason = reason;
        vm->fault_pc    = pc0;
    }
    mc6809_stop(&vm->cpu);
}

/* ---- Safe kernel <-> guest memory transfers --------------------------- */

bool os9_vm_copy_from_guest(const os9_vm_t *vm, uint16_t src, void *dst, size_t len) {
    uint8_t *out = (uint8_t *)dst;
    uint16_t addr = src;
    while (len > 0u) {
        unsigned slot = (unsigned)(addr >> 13);
        const uint8_t *page = vm->dat.ptr[slot];
        if (page == NULL) return false;
        unsigned off = (unsigned)(addr & 0x1FFFu);
        size_t chunk = OS9_BLOCK_SIZE - off;
        if (chunk > len) chunk = len;
        memcpy(out, page + off, chunk);
        out  += chunk;
        addr  = (uint16_t)(addr + chunk);
        len  -= chunk;
    }
    return true;
}

bool os9_vm_copy_to_guest(os9_vm_t *vm, uint16_t dst, const void *src, size_t len) {
    const uint8_t *in = (const uint8_t *)src;
    uint16_t addr = dst;
    while (len > 0u) {
        unsigned slot = (unsigned)(addr >> 13);
        uint8_t *page = vm->dat.ptr[slot];
        if (page == NULL || vm->dat.prot[slot] != OS9_DAT_PROT_RW) return false;
        unsigned off = (unsigned)(addr & 0x1FFFu);
        size_t chunk = OS9_BLOCK_SIZE - off;
        if (chunk > len) chunk = len;
        memcpy(page + off, in, chunk);
        in   += chunk;
        addr  = (uint16_t)(addr + chunk);
        len  -= chunk;
    }
    return true;
}

/* ---- Signal delivery into guest stack (design.md §8 #4) --------------- */

bool os9_vm_deliver_signal(os9_vm_t *vm, uint8_t sig, uint16_t sig_vec,
                           uint16_t sig_dat) {
    mc6809_t *c = &vm->cpu;
    bool native6309 = (vm->mode != OS9_VM_CPU_6809) && ((c->md & HD6309_MD_NM) != 0u);

    /* Build the exact E=1 hardware interrupt frame (low address -> high):
     *   6809 / 6309-emu (12 B): CC, A, B, DP, X, Y, U, PC
     *   6309-native     (14 B): CC, A, B, E, F, DP, X, Y, U, PC */
    uint8_t frame[14];
    size_t n = 0u;
    frame[n++] = (uint8_t)(c->cc | MC6809_CC_E);
    frame[n++] = c->a;
    frame[n++] = c->b;
    if (native6309) {
        frame[n++] = (uint8_t)(c->w >> 8);
        frame[n++] = (uint8_t)c->w;
    }
    frame[n++] = c->dp;
    frame[n++] = (uint8_t)(c->x >> 8);
    frame[n++] = (uint8_t)c->x;
    frame[n++] = (uint8_t)(c->y >> 8);
    frame[n++] = (uint8_t)c->y;
    frame[n++] = (uint8_t)(c->u >> 8);
    frame[n++] = (uint8_t)c->u;
    frame[n++] = (uint8_t)(c->pc >> 8);
    frame[n++] = (uint8_t)c->pc;

    uint16_t new_s = (uint16_t)(c->s - (uint16_t)n);
    if (!os9_vm_copy_to_guest(vm, new_s, frame, n)) {
        return false;
    }

    c->s  = new_s;
    c->b  = sig;
    c->u  = sig_dat;
    c->pc = sig_vec;
    return true;
}
