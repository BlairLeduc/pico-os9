/* traced_cpu.h — the core with its memory traced (traced_cpu.c). */
#ifndef PICO_OS9_TRACED_CPU_H
#define PICO_OS9_TRACED_CPU_H

#include <stdint.h>

#include "os9_vm.h"

/* One instruction, or one byte of a TFM. */
uint32_t traced_step(os9_vm_t *vm);

/* Provided by the test: the memory, as the core's every access sees it. */
uint8_t  traced_read(uint16_t a);
void     traced_write(uint16_t a, uint8_t v);

/* The rest of mc6809.c's public names, renamed so that the library's can
 * be linked beside them. Not called. */
uint32_t traced_run(os9_vm_t *vm, uint32_t cycles);
void     traced_reset(os9_vm_t *vm);
void     traced_init(mc6809_t *c);
void     traced_attn(mc6809_t *c);

#endif /* PICO_OS9_TRACED_CPU_H */
