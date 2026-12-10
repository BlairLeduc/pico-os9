/* mc6809.h — Motorola MC6809E and Hitachi HD6309E interpreters for pico-os9.
 *
 * Adapted from BlairLeduc/pico-coco3 (XRoar-verified single-source dual build:
 * mc6809.c compiled once for MC6809 and included by hd6309.c for HD6309).
 * Memory accesses go through os9_vm_t's flat 8x8 KB DAT pointers, and SWI2
 * traps directly into ARM without emulating CoCo 3 hardware.
 */
#ifndef PICO_OS9_MC6809_H
#define PICO_OS9_MC6809_H

#include <stdbool.h>
#include <stdint.h>

struct os9_vm_s;

/* Condition code bits. */
#define MC6809_CC_C 0x01u
#define MC6809_CC_V 0x02u
#define MC6809_CC_Z 0x04u
#define MC6809_CC_N 0x08u
#define MC6809_CC_I 0x10u
#define MC6809_CC_H 0x20u
#define MC6809_CC_F 0x40u
#define MC6809_CC_E 0x80u

/* Hardware vectors (used only if RESET/NMI/IRQ/FIRQ ever invoked directly). */
#define MC6809_VEC_SWI3  0xFFF2u
#define MC6809_VEC_SWI2  0xFFF4u
#define MC6809_VEC_FIRQ  0xFFF6u
#define MC6809_VEC_IRQ   0xFFF8u
#define MC6809_VEC_SWI   0xFFFAu
#define MC6809_VEC_NMI   0xFFFCu
#define MC6809_VEC_RESET 0xFFFEu
#define HD6309_VEC_TRAP  0xFFF0u

/* HD6309 mode register (MD) bits. */
#define HD6309_MD_NM 0x01u   /* native mode: faster cycles, W stacked on E=1 */
#define HD6309_MD_FM 0x02u   /* FIRQ stacks entire state                     */
#define HD6309_MD_IL 0x40u   /* illegal opcode trapped                       */
#define HD6309_MD_D0 0x80u   /* division by zero trapped                     */

/* Execution wait states. */
#define MC6809_RUNNING 0u
#define MC6809_SYNC    1u
#define MC6809_CWAI    2u
#define MC6809_HCF     3u
#define HD6309_TFM     4u

/* Interrupt line bitmasks. */
#define MC6809_LINE_IRQ  0x01u
#define MC6809_LINE_FIRQ 0x02u
#define MC6809_LINE_NMI  0x04u

typedef struct {
    uint16_t pc, x, y, u, s;
    uint8_t  a, b, dp, cc;

    /* HD6309 extended registers (unused by MC6809). */
    uint16_t w, v;
    uint8_t  md, m;

    /* HD6309 TFM in-progress state. */
    uint8_t  tfm_src, tfm_dst, tfm_form;

    uint64_t cycles;
    uint64_t instructions;

    uint8_t  irq, firq;
    bool     nmi_line;
    bool     nmi_pending;
    bool     nmi_armed;
    bool     halt;

    uint8_t  wait;
    uint8_t  latch, active;
    bool     stale;
    uint8_t  attn;

    uint32_t run_limit;

    uint32_t undoc_count;
    uint16_t undoc_pc;
    uint16_t undoc_op;
} mc6809_t;

void     mc6809_init(mc6809_t *c);
void     mc6809_reset(struct os9_vm_s *vm);
void     hd6309_reset(struct os9_vm_s *vm);

uint32_t mc6809_step(struct os9_vm_s *vm);
uint32_t hd6309_step(struct os9_vm_s *vm);

uint32_t mc6809_run(struct os9_vm_s *vm, uint32_t cycles);
uint32_t hd6309_run(struct os9_vm_s *vm, uint32_t cycles);

static inline void mc6809_stop(mc6809_t *c) { c->run_limit = 0u; }

void     mc6809_attn(mc6809_t *c);

/* Convenience 16-bit D/Q accessors. */
static inline uint16_t mc6809_get_d(const mc6809_t *c) {
    return (uint16_t)(((uint16_t)c->a << 8) | c->b);
}
static inline void mc6809_set_d(mc6809_t *c, uint16_t d) {
    c->a = (uint8_t)(d >> 8);
    c->b = (uint8_t)d;
}

#endif /* PICO_OS9_MC6809_H */
