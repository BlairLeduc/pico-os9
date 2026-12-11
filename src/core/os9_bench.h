/* os9_bench.h — Portable deterministic 6809/6309 VM benchmark suite (M9).
 *
 * Pure C11, zero Pico SDK headers, zero malloc/free (AGENTS.md).
 * Executes two real lwasm-assembled 6809/6309 workloads inside a standalone
 * os9_vm_t backed by caller-supplied 32 KB RAM (SRAM or QSPI PSRAM):
 *   - OS9_BENCH_TIGHT : 256-byte scratchpad ALU/indexed loop (fits XIP cache)
 *   - OS9_BENCH_SWEEP : 28 KB 16-bit RMW sweep across 4 x 8 KB DAT slots
 *                       (> 16 KB RP2350 XIP cache, measures SRAM vs PSRAM)
 */
#ifndef PICO_OS9_BENCH_H
#define PICO_OS9_BENCH_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"
#include "os9_vm.h"

#define OS9_BENCH_BYTES      (OS9_BENCH_SLOTS * OS9_BLOCK_SIZE) /* 32 KB */
#define OS9_BENCH_TIGHT_CSUM 0x9357u
#define OS9_BENCH_SWEEP_CSUM 0x4468u

typedef enum {
    OS9_BENCH_TIGHT = 0,
    OS9_BENCH_SWEEP = 1,
} os9_bench_kind_t;

typedef struct {
    bool     ok;
    uint32_t cycles;
    uint16_t checksum;
} os9_bench_result_t;

/* Run workload `kind` under CPU mode `mode` using caller-supplied `vm` and
 * `ram32k` (must be at least OS9_BENCH_BYTES = 32 KB). Returns true if the VM
 * exited cleanly on SWI2 $06. */
bool os9_bench_run_vm(os9_vm_t *vm, os9_vm_cpu_mode_t mode, os9_bench_kind_t kind,
                      uint8_t *ram32k, os9_bench_result_t *out);

#endif /* PICO_OS9_BENCH_H */
