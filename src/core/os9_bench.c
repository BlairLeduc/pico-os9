/* os9_bench.c — Portable deterministic 6809/6309 VM benchmark suite (M9). */
#include "os9_bench.h"

#include <string.h>

/* Assembled with lwasm --6809 --format=raw from src/core/mods/bench_tight.asm */
static const uint8_t s_bench_tight[54] = {
    0x10u, 0xCEu, 0x1Fu, 0x00u, 0x8Eu, 0x01u, 0x00u, 0x4Fu, 0xA7u, 0x80u, 0x4Cu, 0x26u,
    0xFBu, 0x10u, 0x8Eu, 0x13u, 0x57u, 0xCEu, 0x01u, 0x00u, 0x8Eu, 0x01u, 0x00u, 0xC6u,
    0x00u, 0xA6u, 0x84u, 0x8Bu, 0x11u, 0x88u, 0x5Au, 0x48u, 0x89u, 0x00u, 0xA7u, 0x80u,
    0x31u, 0xA6u, 0x5Au, 0x26u, 0xF0u, 0x33u, 0x5Fu, 0x11u, 0x83u, 0x00u, 0x00u, 0x26u,
    0xE3u, 0x1Fu, 0x20u, 0x10u, 0x3Fu, 0x06u,
};

/* Assembled with lwasm --6809 --format=raw from src/core/mods/bench_sweep.asm */
static const uint8_t s_bench_sweep[61] = {
    0x10u, 0xCEu, 0x0Fu, 0x00u, 0x8Eu, 0x10u, 0x00u, 0xCCu, 0xA5u, 0x3Cu, 0xEDu, 0x81u,
    0xC3u, 0x01u, 0x03u, 0x8Cu, 0x80u, 0x00u, 0x25u, 0xF6u, 0x10u, 0x8Eu, 0x24u, 0x68u,
    0xCEu, 0x00u, 0x08u, 0x8Eu, 0x10u, 0x00u, 0xECu, 0x84u, 0xC3u, 0x13u, 0x57u, 0x88u,
    0x5Au, 0xC8u, 0xA5u, 0xEDu, 0x81u, 0x31u, 0xA5u, 0x8Cu, 0x80u, 0x00u, 0x25u, 0xEEu,
    0x33u, 0x5Fu, 0x11u, 0x83u, 0x00u, 0x00u, 0x26u, 0xE3u, 0x1Fu, 0x20u, 0x10u, 0x3Fu,
    0x06u,
};

bool os9_bench_run_vm(os9_vm_t *vm, os9_vm_cpu_mode_t mode, os9_bench_kind_t kind,
                      uint8_t *ram32k, os9_bench_result_t *out) {
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (vm == NULL || ram32k == NULL) return false;

    const uint8_t *code = (kind == OS9_BENCH_SWEEP) ? s_bench_sweep : s_bench_tight;
    size_t         clen = (kind == OS9_BENCH_SWEEP) ? sizeof(s_bench_sweep)
                                                    : sizeof(s_bench_tight);

    memset(ram32k, 0, 256u);
    memcpy(ram32k, code, clen);

    os9_vm_init(vm, mode);
    for (unsigned s = 0u; s < OS9_BENCH_SLOTS; s++) {
        os9_vm_map_slot(vm, s, (uint16_t)s,
                        ram32k + (size_t)s * OS9_BLOCK_SIZE,
                        OS9_DAT_PROT_RW);
    }
    vm->cpu.pc = 0x0000u;
    vm->cpu.dp = 0x00u;
    vm->cpu.cc = MC6809_CC_E;

    uint32_t total_cycles = 0u;
    /* Run in 65536-cycle chunks until SWI2 $06 trap (max ~20M cycles guard). */
    for (unsigned iter = 0u; iter < 512u; iter++) {
        total_cycles += os9_vm_run(vm, 65536u);
        if (vm->stop_reason != OS9_VM_STOP_SLICE) {
            break;
        }
    }

    bool ok = (vm->stop_reason == OS9_VM_STOP_SWI2 && vm->trap_func == 0x06u);
    if (out != NULL) {
        out->ok       = ok;
        out->cycles   = total_cycles;
        out->checksum = (uint16_t)(((uint16_t)vm->cpu.a << 8) | vm->cpu.b);
    }
    return ok;
}
