/* os9_vm.h — per-process 6809/6309 virtual machine, 8x8 KB DAT & SWI2 trap seam.
 *
 * Pure OS-9 Level 2 ABI VM (design.md §4):
 *   - 64 KB logical address space mapped through 8 x 8 KB DAT pointers.
 *   - SWI2 ($10 $3F <func>) traps directly into ARM without touching guest S
 *     (unless the process overrode SWI2 via F$SSWI).
 *   - SWI ($3F) and SWI3 ($11 $3F) push a genuine 6809 (12 B) or 6309-native
 *     (14 B) E=1 frame and vector through per-process F$SSWI vectors.
 *   - Signals (F$Icpt) inject an E=1 frame onto guest S and enter SigVec with
 *     B=signal, U=SigDat so RTI resumes transparently (§8 #4).
 */
#ifndef PICO_OS9_VM_H
#define PICO_OS9_VM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "hot.h"
#include "mc6809.h"

#define OS9_DAT_FREE      0xFFFFu
#define OS9_IO_PAGE       0xFF00u  /* CoCo 3 I/O from here up, never a fault to write */
#define OS9_DAT_PROT_RW   0u
#define OS9_DAT_PROT_RO   1u

typedef struct {
    uint16_t block[OS9_DAT_SLOTS];  /* physical 8 KB block ID, or OS9_DAT_FREE */
    uint8_t *ptr[OS9_DAT_SLOTS];    /* direct read pointer to 8 KB backing     */
    uint8_t *wptr[OS9_DAT_SLOTS];   /* direct write pointer (NULL if RO/free)  */
    uint8_t  prot[OS9_DAT_SLOTS];   /* OS9_DAT_PROT_RW or OS9_DAT_PROT_RO      */
} os9_dat_t;

typedef enum {
    OS9_VM_CPU_6809     = 0,        /* strict MC6809E                          */
    OS9_VM_CPU_6309_EMU = 1,        /* HD6309E in emulation mode (MD.NM = 0)   */
    OS9_VM_CPU_6309_NAT = 2,        /* HD6309E in native mode (MD.NM = 1)      */
} os9_vm_cpu_mode_t;

typedef enum {
    OS9_VM_STOP_SLICE     = 0,      /* cycle budget completed normally         */
    OS9_VM_STOP_SWI2      = 1,      /* SWI2 trapped with no callback installed */
    OS9_VM_STOP_YIELD     = 2,      /* SWI2 callback returned false (yield/exit) */
    OS9_VM_STOP_FAULT_RD  = 3,      /* read from unmapped DAT slot             */
    OS9_VM_STOP_FAULT_WR  = 4,      /* write to an unmapped DAT slot           */
    OS9_VM_STOP_TRAP_ILL  = 5,      /* HD6309 illegal opcode or MC6809 HCF     */
    OS9_VM_STOP_TRAP_DIV0 = 6,      /* HD6309 division by zero                 */
    OS9_VM_STOP_SWI_UNSET = 7,      /* SWI or SWI3 executed with vector == 0   */
} os9_vm_stop_t;

struct os9_vm_s;

/* Synchronous SWI2 syscall hook.
 * Return true to continue executing the current time slice, or false to stop
 * immediately with OS9_VM_STOP_YIELD (e.g., process blocked or exited). */
typedef bool (*os9_vm_swi2_fn)(struct os9_vm_s *vm, uint8_t func, void *ctx);

typedef struct os9_vm_s {
    mc6809_t          cpu;
    os9_dat_t         dat;
    os9_vm_cpu_mode_t mode;

    /* Per-process F$SSWI vectors: [0]=SWI, [1]=SWI2 (0=OS-9 trap), [2]=SWI3. */
    uint16_t          swi_vec[3];

    os9_vm_swi2_fn    on_swi2;
    void             *swi2_ctx;

    os9_vm_stop_t     stop_reason;
    uint8_t           trap_func;    /* OS-9 syscall byte after SWI2            */
    uint16_t          fault_addr;   /* logical address of read/write fault     */
    uint16_t          fault_pc;     /* PC of faulting/trapping instruction     */
} os9_vm_t;

/* Initialize VM state, CPU mode, and unmap all 8 DAT slots. */
void os9_vm_init(os9_vm_t *vm, os9_vm_cpu_mode_t mode);

/* Map/unmap an 8 KB logical slot (slot = 0..7, logical base = slot << 13). */
void os9_vm_map_slot(os9_vm_t *vm, unsigned slot, uint16_t block_id,
                     uint8_t *backing, uint8_t prot);
void os9_vm_unmap_slot(os9_vm_t *vm, unsigned slot);

/* Set F$SSWI vector (code: 1=SWI, 2=SWI2, 3=SWI3). Returns false if invalid. */
bool os9_vm_set_swi_vec(os9_vm_t *vm, uint8_t code, uint16_t addr);

/* Register SWI2 kernel syscall callback (NULL => stop with OS9_VM_STOP_SWI2). */
void os9_vm_set_swi2_handler(os9_vm_t *vm, os9_vm_swi2_fn fn, void *ctx);

/* Execute up to `cycles` guest cycles (or until trap/fault/yield).
 * Returns cycles executed; inspect vm->stop_reason on return. */
uint32_t os9_vm_run(os9_vm_t *vm, uint32_t cycles);

/* Execute a single instruction. Returns cycles executed. */
uint32_t os9_vm_step(os9_vm_t *vm);

/* True if the guest stopped in SYNC or CWAI: no interrupt line is ever
 * asserted, so the kernel has to end the wait (design.md §8 #20). */
bool os9_vm_in_wait(const os9_vm_t *vm);

/* End a SYNC or CWAI as if an interrupt had come and its handler had returned:
 * CWAI's stacked state is dropped, since no register has changed. */
void os9_vm_end_wait(os9_vm_t *vm);

/* Deliver an OS-9 signal to an installed F$Icpt handler (design.md §8 #4):
 * pushes a full E=1 frame (12 B on 6809/6309-emu, 14 B with W on 6309-native)
 * onto guest S and sets B=sig, U=sig_dat, PC=sig_vec.
 * Returns false if pushing onto guest S faulted (unmapped/R/O stack). */
bool os9_vm_deliver_signal(os9_vm_t *vm, uint8_t sig, uint16_t sig_vec,
                           uint16_t sig_dat);

/* Safe guest memory copy helpers (kernel <-> guest logical address space).
 * Returns false if any byte hits an unmapped (or R/O for write) DAT slot. */
bool os9_vm_copy_from_guest(const os9_vm_t *vm, uint16_t src, void *dst, size_t len);
bool os9_vm_copy_to_guest(os9_vm_t *vm, uint16_t dst, const void *src, size_t len);

static inline bool os9_vm_read8(const os9_vm_t *vm, uint16_t addr, uint8_t *out) {
    const uint8_t *p = vm->dat.ptr[addr >> 13];
    if (p == NULL) {
        return false;
    }
    *out = p[addr & 0x1FFFu];
    return true;
}

static inline bool os9_vm_write8(os9_vm_t *vm, uint16_t addr, uint8_t val) {
    unsigned slot = (unsigned)(addr >> 13);
    uint8_t *p = vm->dat.ptr[slot];
    if (p == NULL || vm->dat.prot[slot] != OS9_DAT_PROT_RW) {
        return false;
    }
    p[addr & 0x1FFFu] = val;
    return true;
}

/* ---- Fast DAT memory access & trap hooks used by mc6809.c / hd6309.c -- */

uint8_t os9_vm_fault_read(os9_vm_t *vm, uint16_t addr);
void    os9_vm_fault_write(os9_vm_t *vm, uint16_t addr, uint8_t val);
void    os9_vm_trap_swi2(os9_vm_t *vm, uint16_t pc0, uint8_t func);
void    os9_vm_trap_swi_unset(os9_vm_t *vm, uint16_t pc0);
void    os9_vm_trap_hw(os9_vm_t *vm, uint16_t pc0, os9_vm_stop_t reason);

static inline uint8_t OS9_HOT1(os9_vm_read)(os9_vm_t *vm, uint16_t addr) {
    const uint8_t *p = vm->dat.ptr[addr >> 13];
    if (__builtin_expect(p != NULL, 1)) {
        return p[addr & 0x1FFFu];
    }
    return os9_vm_fault_read(vm, addr);
}

static inline void OS9_HOT1(os9_vm_write)(os9_vm_t *vm, uint16_t addr, uint8_t val) {
    uint8_t *p = vm->dat.wptr[addr >> 13];
    if (__builtin_expect(p != NULL, 1)) {
        p[addr & 0x1FFFu] = val;
        return;
    }
    os9_vm_fault_write(vm, addr, val);
}

#endif /* PICO_OS9_VM_H */
