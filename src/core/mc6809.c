/* mc6809.c — Motorola MC6809E interpreter (CoCo §7).
 *
 * Switch-dispatched with explicit cycle accounting, in the family's style
 * (EL §3.2): one switch per opcode page, the indexed postbyte decoded by
 * one inlined function that adds its own cycles, and each flag rule
 * written once in a small helper.
 *
 * Written from the MC6809E datasheet. Where the datasheet leaves a flag
 * undefined the core does what XRoar does, since XRoar is the oracle it
 * is held to (CoCo3 D2, CoCo §7.4), and each such choice is marked "undefined:" in a
 * comment. XRoar's own choices there come from measurements of real
 * chips (hoglet67, tlindner), which it cites.
 *
 * Bus behaviour inside an instruction is not modelled (CoCo §7.1): no dummy
 * reads, no dead cycles' addresses. Every read and write that reaches
 * memory is made, in the chip's order, so a read-modify-write on a PIA
 * reads before it writes, CLR included, and a 16-bit store writes its high
 * byte first.
 *
 * The HD6309 (design.md §4.2). hd6309.c includes this file with
 * OS9_HD6309 set, and gets a second interpreter, hd6309_run: the
 * 6809's opcodes as the 6309 runs them in emulation mode (MD's NM clear)
 * and native mode, its own in the slots the 6809 leaves undocumented,
 * and a trap through $FFF0 for every opcode it has not. Native mode
 * picks the other half of each cycle table and indexed mode's extra
 * cycles, and stacks W with the entire state. The behaviour is XRoar's
 * model, which follows the datasheet and hoglet67's and Tim Lindner's
 * measurements of real chips, held by test_hd6309_oracle (CoCo3
 * D2, §7). The 6809's build carries none of this.
 */

#include "mc6809.h"

#include "os9_vm.h"
#include "hot.h"

#define CC_C MC6809_CC_C
#define CC_V MC6809_CC_V
#define CC_Z MC6809_CC_Z
#define CC_N MC6809_CC_N
#define CC_I MC6809_CC_I
#define CC_H MC6809_CC_H
#define CC_F MC6809_CC_F
#define CC_E MC6809_CC_E

#define INLINE static inline __attribute__((always_inline))

#ifndef OS9_HD6309
#define OS9_HD6309 0
#endif

/* The interpreter's public names: mc6809_run or hd6309_run. */
#if OS9_HD6309
#define CPU_(name) hd6309_##name
#define NATIVE(c) (((c)->md & HD6309_MD_NM) != 0u)
#else
#define CPU_(name) mc6809_##name
#endif

#if !OS9_HD6309

/* Cycles per opcode, page 1, before the indexed postbyte's extra cycles,
 * a long branch taken, and PSH/PUL's and RTI's registers. Zero marks the
 * prefixes $10 and $11, which go to their own pages. SYNC and CWAI count
 * up to the start of their wait, and HCF ($14, $15, $CD) to the start of
 * its lock. The undocumented opcodes' counts are XRoar's, held by the
 * oracle (CoCo3 D12). */
static const uint8_t OS9_HOT2_DATA(cycles_p1)[256] = {
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  3,  6,
/*1x*/   0,  0,  2,  2,  1,  1,  5,  9,  3,  2,  3,  2,  3,  2,  8,  6,
/*2x*/   3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,
/*3x*/   4,  4,  4,  4,  5,  5,  5,  5,  4,  5,  3,  6, 18, 11, 19, 19,
/*4x*/   2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,
/*5x*/   2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,
/*6x*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  3,  6,
/*7x*/   7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  4,  7,
/*8x*/   2,  2,  2,  4,  2,  2,  2,  2,  2,  2,  2,  2,  4,  7,  3,  3,
/*9x*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  6,  7,  5,  5,
/*Ax*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  6,  7,  5,  5,
/*Bx*/   5,  5,  5,  7,  5,  5,  5,  5,  5,  5,  5,  5,  7,  8,  6,  6,
/*Cx*/   2,  2,  2,  4,  2,  2,  2,  2,  2,  2,  2,  2,  3,  1,  3,  3,
/*Dx*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,
/*Ex*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,
/*Fx*/   5,  5,  5,  7,  5,  5,  5,  5,  5,  5,  5,  5,  6,  6,  6,  6,
};

/* Page 1's undocumented opcodes, and the two prefixes (CoCo3 D12). */
static bool p1_documented(uint8_t op) {
    switch (op) {
    case 0x01: case 0x02: case 0x05: case 0x0B:
    case 0x10: case 0x11: case 0x14: case 0x15: case 0x18: case 0x1B:
    case 0x38: case 0x3E:
    case 0x41: case 0x42: case 0x45: case 0x4B: case 0x4E:
    case 0x51: case 0x52: case 0x55: case 0x5B: case 0x5E:
    case 0x61: case 0x62: case 0x65: case 0x6B:
    case 0x71: case 0x72: case 0x75: case 0x7B:
    case 0x87: case 0x8F: case 0xC7: case 0xCD: case 0xCF:
        return false;
    default:
        return true;
    }
}

/* Pages 2 and 3, the prefix's cycle included. */
static const uint8_t OS9_HOT2_DATA(cycles_p2)[256] = {
    [0x21] = 5, [0x22] = 5, [0x23] = 5, [0x24] = 5, [0x25] = 5,
    [0x26] = 5, [0x27] = 5, [0x28] = 5, [0x29] = 5, [0x2A] = 5,
    [0x2B] = 5, [0x2C] = 5, [0x2D] = 5, [0x2E] = 5, [0x2F] = 5,
    [0x3F] = 20,
    [0x83] = 5, [0x8C] = 5, [0x8E] = 4,
    [0x93] = 7, [0x9C] = 7, [0x9E] = 6, [0x9F] = 6,
    [0xA3] = 7, [0xAC] = 7, [0xAE] = 6, [0xAF] = 6,
    [0xB3] = 8, [0xBC] = 8, [0xBE] = 7, [0xBF] = 7,
    [0xCE] = 4,
    [0xDE] = 6, [0xDF] = 6,
    [0xEE] = 6, [0xEF] = 6,
    [0xFE] = 7, [0xFF] = 7,
};

static const uint8_t OS9_HOT2_DATA(cycles_p3)[256] = {
    [0x3F] = 20,
    [0x83] = 5, [0x8C] = 5,
    [0x93] = 7, [0x9C] = 7,
    [0xA3] = 7, [0xAC] = 7,
    [0xB3] = 8, [0xBC] = 8,
};

static bool mc6809_documented(uint16_t op) {
    switch (op >> 8) {
    case 0x00: return p1_documented((uint8_t)op);
    case 0x10: return cycles_p2[op & 0xFFu] != 0;
    case 0x11: return cycles_p3[op & 0xFFu] != 0;
    default:   return false;
    }
}

#define CYC1(op) cycles_p1[op]
#define CYC2(lo) cycles_p2[lo]
#define CYC3(lo) cycles_p3[lo]

#else /* OS9_HD6309 */

/* The HD6309's cycles per opcode, emulation mode then native, on the
 * same terms as the 6809's: before the indexed postbyte's extra cycles,
 * a long branch taken in emulation mode, PSH/PUL's and RTI's registers,
 * a TFM's bytes, and what a division's data adds or saves; pages 2 and 3
 * with the prefix. An opcode the 6309 does not have counts its trap.
 * Printed by test/host/xroar_hd6309_cycles.c from XRoar's HD6309
 * (CoCo3 §6, §7); the oracle holds every entry in both modes. */
static const uint8_t OS9_HOT2_DATA(h_cycles_p1)[2][256] = {
  { /* emulation */
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  3,  6,
/*1x*/   0,  0,  2,  2,  4, 20,  5,  9, 20,  2,  3, 20,  3,  2,  8,  6,
/*2x*/   3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,
/*3x*/   4,  4,  4,  4,  5,  5,  5,  5, 20,  5,  3,  6, 18, 11, 20, 19,
/*4x*/   2, 20, 20,  2,  2, 20,  2,  2,  2,  2,  2, 20,  2,  2, 20,  2,
/*5x*/   2, 20, 20,  2,  2, 20,  2,  2,  2,  2,  2, 20,  2,  2, 20,  2,
/*6x*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  3,  6,
/*7x*/   7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  7,  4,  7,
/*8x*/   2,  2,  2,  4,  2,  2,  2, 20,  2,  2,  2,  2,  4,  7,  3, 20,
/*9x*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  6,  7,  5,  5,
/*Ax*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  6,  7,  5,  5,
/*Bx*/   5,  5,  5,  7,  5,  5,  5,  5,  5,  5,  5,  5,  7,  8,  6,  6,
/*Cx*/   2,  2,  2,  4,  2,  2,  2, 20,  2,  2,  2,  2,  3,  5,  3, 20,
/*Dx*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,
/*Ex*/   4,  4,  4,  6,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,
/*Fx*/   5,  5,  5,  7,  5,  5,  5,  5,  5,  5,  5,  5,  6,  6,  6,  6,
  },
  { /* native */
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/   5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  4,  2,  5,
/*1x*/   0,  0,  1,  1,  4, 22,  4,  7, 22,  1,  2, 22,  2,  1,  5,  4,
/*2x*/   3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,  3,
/*3x*/   4,  4,  4,  4,  4,  4,  4,  4, 22,  4,  1,  6, 20, 10, 22, 21,
/*4x*/   1, 22, 22,  1,  1, 22,  1,  1,  1,  1,  1, 22,  1,  1, 22,  1,
/*5x*/   1, 22, 22,  1,  1, 22,  1,  1,  1,  1,  1, 22,  1,  1, 22,  1,
/*6x*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  5,  3,  6,
/*7x*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  5,  3,  6,
/*8x*/   2,  2,  2,  3,  2,  2,  2, 22,  2,  2,  2,  2,  3,  6,  3, 22,
/*9x*/   3,  3,  3,  4,  3,  3,  3,  3,  3,  3,  3,  3,  4,  6,  4,  4,
/*Ax*/   4,  4,  4,  5,  4,  4,  4,  4,  4,  4,  4,  4,  5,  7,  5,  5,
/*Bx*/   4,  4,  4,  5,  4,  4,  4,  4,  4,  4,  4,  4,  5,  7,  5,  5,
/*Cx*/   2,  2,  2,  3,  2,  2,  2, 22,  2,  2,  2,  2,  3,  5,  3, 22,
/*Dx*/   3,  3,  3,  4,  3,  3,  3,  3,  3,  3,  3,  3,  4,  4,  4,  4,
/*Ex*/   4,  4,  4,  5,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,
/*Fx*/   4,  4,  4,  5,  4,  4,  4,  4,  4,  4,  4,  4,  5,  5,  5,  5,
  },
};

static const uint8_t OS9_HOT2_DATA(h_cycles_p2)[2][256] = {
  { /* emulation */
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*1x*/   0,  0, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*2x*/  21,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
/*3x*/   4,  4,  4,  4,  4,  4,  4,  4,  6,  6,  6,  6, 21, 21, 21, 20,
/*4x*/   3, 21, 21,  3,  3, 21,  3,  3,  3,  3,  3, 21,  3,  3, 21,  3,
/*5x*/  21, 21, 21,  3,  3, 21,  3, 21, 21,  3,  3, 21,  3,  3, 21,  3,
/*6x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*7x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*8x*/   5,  5,  5,  5,  5,  5,  4, 21,  5,  5,  5,  5,  5, 21,  4, 21,
/*9x*/   7,  7,  7,  7,  7,  7,  6,  6,  7,  7,  7,  7,  7, 21,  6,  6,
/*Ax*/   7,  7,  7,  7,  7,  7,  6,  6,  7,  7,  7,  7,  7, 21,  6,  6,
/*Bx*/   8,  8,  8,  8,  8,  8,  7,  7,  8,  8,  8,  8,  8, 21,  7,  7,
/*Cx*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,  4, 21,
/*Dx*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,  8,  8,  6,  6,
/*Ex*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,  8,  8,  6,  6,
/*Fx*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,  9,  9,  7,  7,
  },
  { /* native */
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*1x*/   0,  0, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*2x*/  23,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,
/*3x*/   4,  4,  4,  4,  4,  4,  4,  4,  6,  6,  6,  6, 23, 23, 23, 22,
/*4x*/   2, 23, 23,  2,  2, 23,  2,  2,  2,  2,  2, 23,  2,  2, 23,  2,
/*5x*/  23, 23, 23,  2,  2, 23,  2, 23, 23,  2,  2, 23,  2,  2, 23,  2,
/*6x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*7x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*8x*/   4,  4,  4,  4,  4,  4,  4, 23,  4,  4,  4,  4,  4, 23,  4, 23,
/*9x*/   5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5,  5, 23,  5,  5,
/*Ax*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6, 23,  6,  6,
/*Bx*/   6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6,  6, 23,  6,  6,
/*Cx*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  4, 23,
/*Dx*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  7,  7,  5,  5,
/*Ex*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  8,  8,  6,  6,
/*Fx*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,  8,  8,  6,  6,
  },
};

static const uint8_t OS9_HOT2_DATA(h_cycles_p3)[2][256] = {
  { /* emulation */
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*1x*/   0,  0, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*2x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*3x*/   7,  7,  7,  7,  7,  7,  7,  8,  6,  6,  6,  6,  4,  5, 21, 20,
/*4x*/  21, 21, 21,  3, 21, 21, 21, 21, 21, 21,  3, 21,  3,  4, 21,  3,
/*5x*/  21, 21, 21,  3, 21, 21, 21, 21, 21, 21,  3, 21,  3,  4, 21,  3,
/*6x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*7x*/  21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21, 21,
/*8x*/   3,  3, 21,  5, 21, 21,  3, 21, 21, 21, 21,  3,  5, 25, 34, 28,
/*9x*/   5,  5, 21,  7, 21, 21,  5,  5, 21, 21, 21,  5,  7, 27, 36, 30,
/*Ax*/   5,  5, 21,  7, 21, 21,  5,  5, 21, 21, 21,  5,  7, 27, 36, 30,
/*Bx*/   6,  6, 21,  8, 21, 21,  6,  6, 21, 21, 21,  6,  8, 28, 37, 31,
/*Cx*/   3,  3, 21, 21, 21, 21,  3, 21, 21, 21, 21,  3, 21, 21, 21, 21,
/*Dx*/   5,  5, 21, 21, 21, 21,  5,  5, 21, 21, 21,  5, 21, 21, 21, 21,
/*Ex*/   5,  5, 21, 21, 21, 21,  5,  5, 21, 21, 21,  5, 21, 21, 21, 21,
/*Fx*/   6,  6, 21, 21, 21, 21,  6,  6, 21, 21, 21,  6, 21, 21, 21, 21,
  },
  { /* native */
/*      x0  x1  x2  x3  x4  x5  x6  x7  x8  x9  xA  xB  xC  xD  xE  xF */
/*0x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*1x*/   0,  0, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*2x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*3x*/   6,  6,  6,  6,  6,  6,  6,  7,  6,  6,  6,  6,  4,  5, 23, 22,
/*4x*/  23, 23, 23,  2, 23, 23, 23, 23, 23, 23,  2, 23,  2,  3, 23,  2,
/*5x*/  23, 23, 23,  2, 23, 23, 23, 23, 23, 23,  2, 23,  2,  3, 23,  2,
/*6x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*7x*/  23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23,
/*8x*/   3,  3, 23,  4, 23, 23,  3, 23, 23, 23, 23,  3,  4, 25, 34, 28,
/*9x*/   4,  4, 23,  5, 23, 23,  4,  4, 23, 23, 23,  4,  5, 26, 35, 29,
/*Ax*/   5,  5, 23,  6, 23, 23,  5,  5, 23, 23, 23,  5,  6, 27, 36, 30,
/*Bx*/   5,  5, 23,  6, 23, 23,  5,  5, 23, 23, 23,  5,  6, 27, 36, 30,
/*Cx*/   3,  3, 23, 23, 23, 23,  3, 23, 23, 23, 23,  3, 23, 23, 23, 23,
/*Dx*/   4,  4, 23, 23, 23, 23,  4,  4, 23, 23, 23,  4, 23, 23, 23, 23,
/*Ex*/   5,  5, 23, 23, 23, 23,  5,  5, 23, 23, 23,  5, 23, 23, 23, 23,
/*Fx*/   5,  5, 23, 23, 23, 23,  5,  5, 23, 23, 23,  5, 23, 23, 23, 23,
  },
};

/* Indexed mode's extra cycles by the postbyte's low nibble, emulation
 * then native, for the modes with a register (bit 7 set); n5,R is one
 * in both, and the W modes are decoded apart. */
static const uint8_t OS9_HOT2_DATA(h_idx_extra)[2][16] = {
/*     ,R+ ,R++ ,-R ,--R ,R  B,R A,R E,R n8 n16 F,R D,R n8P n16P W,R [n] */
    {  2,  3,  2,  3,  0,  1,  1,  1,  1,  4,  1,  4,  1,  5,  1,  2 },
    {  1,  2,  1,  2,  0,  1,  1,  1,  1,  3,  1,  2,  1,  3,  1,  1 },
};

#define CYC1(op) h_cycles_p1[NATIVE(c)][op]
#define CYC2(lo) h_cycles_p2[NATIVE(c)][lo]
#define CYC3(lo) h_cycles_p3[NATIVE(c)][lo]

#endif /* OS9_HD6309 */

/* ---- state ----------------------------------------------------------- */

/* The interrupt lines as the chip's input latch would take them: NMI only
 * once armed (CoCo §7.1). */
INLINE uint8_t lines(const mc6809_t *c) {
    return (uint8_t)((c->irq ? MC6809_LINE_IRQ : 0u) |
                     (c->firq ? MC6809_LINE_FIRQ : 0u) |
                     ((c->nmi_pending && c->nmi_armed) ? MC6809_LINE_NMI : 0u));
}

/* What both CPUs share is built once, with the 6809. */
#if !OS9_HD6309
void mc6809_init(mc6809_t *c) {
    *c = (mc6809_t){0};
}

void OS9_HOT1(mc6809_attn)(mc6809_t *c) {
    c->attn = (uint8_t)((c->irq | c->firq) != 0 || c->nmi_pending ||
                        c->halt || c->wait != MC6809_RUNNING || c->stale);
}
#endif /* !OS9_HD6309 */

/* ---- memory ---------------------------------------------------------- */

#define RD(a)         os9_vm_read(m, (uint16_t)(a))
#define WR(a, v)      os9_vm_write(m, (uint16_t)(a), (uint8_t)(v))
#define RDA(a, at)    ((void)(at), os9_vm_read(m, (uint16_t)(a)))
#define WRA(a, v, at) ((void)(at), os9_vm_write(m, (uint16_t)(a), (uint8_t)(v)))
#ifndef MC6809_IO_LAST
#define MC6809_IO_LAST 0x80u
#endif

INLINE uint8_t fetch8(os9_vm_t *m, mc6809_t *c) {
    return RD(c->pc++);
}

INLINE uint16_t fetch16(os9_vm_t *m, mc6809_t *c) {
    uint16_t hi = fetch8(m, c);
    return (uint16_t)((hi << 8) | fetch8(m, c));
}

INLINE uint16_t rd16(os9_vm_t *m, uint16_t a) {
    uint16_t hi = RD(a);
    return (uint16_t)((hi << 8) | RD(a + 1u));
}

INLINE uint16_t rd16_at(os9_vm_t *m, uint16_t a, uint32_t at, uint32_t last) {
    (void)at; (void)last;
    return rd16(m, a);
}

INLINE void wr16_at(os9_vm_t *m, uint16_t a, uint16_t v, uint32_t at) {
    (void)at;
    WR(a, v >> 8);
    WR(a + 1u, v);
}

#define LAST(n) ((n) | MC6809_IO_LAST)

/* Stacks grow down; a word goes low byte first, so it lies high byte at
 * the lower address. */
INLINE void push8(os9_vm_t *m, uint16_t *sp, uint8_t v) {
    *sp = (uint16_t)(*sp - 1u);
    WR(*sp, v);
}

INLINE void push16(os9_vm_t *m, uint16_t *sp, uint16_t v) {
    push8(m, sp, (uint8_t)v);
    push8(m, sp, (uint8_t)(v >> 8));
}

INLINE uint8_t pull8(os9_vm_t *m, uint16_t *sp) {
    uint8_t v = RD(*sp);
    *sp = (uint16_t)(*sp + 1u);
    return v;
}

INLINE uint16_t pull16(os9_vm_t *m, uint16_t *sp) {
    uint16_t hi = pull8(m, sp);
    return (uint16_t)((hi << 8) | pull8(m, sp));
}

INLINE uint16_t get_d(const mc6809_t *c) {
    return (uint16_t)((c->a << 8) | c->b);
}

INLINE void set_d(mc6809_t *c, uint16_t v) {
    c->a = (uint8_t)(v >> 8);
    c->b = (uint8_t)v;
}

/* ---- flags ----------------------------------------------------------- */

INLINE void nz8(mc6809_t *c, uint8_t r) {
    c->cc = (uint8_t)((c->cc & ~(CC_N | CC_Z)) | ((r & 0x80u) ? CC_N : 0u) |
                      (r == 0u ? CC_Z : 0u));
}

INLINE void nz16(mc6809_t *c, uint16_t r) {
    c->cc = (uint8_t)((c->cc & ~(CC_N | CC_Z)) | ((r & 0x8000u) ? CC_N : 0u) |
                      (r == 0u ? CC_Z : 0u));
}

/* Loads, stores and the logical operations: N, Z, V cleared. */
INLINE uint8_t ld8(mc6809_t *c, uint8_t v) {
    c->cc = (uint8_t)(c->cc & ~CC_V);
    nz8(c, v);
    return v;
}

INLINE uint16_t ld16(mc6809_t *c, uint16_t v) {
    c->cc = (uint8_t)(c->cc & ~CC_V);
    nz16(c, v);
    return v;
}

/* Undefined: H after a subtraction or compare; left alone. */
INLINE uint8_t sub8(mc6809_t *c, uint8_t a, uint8_t b, unsigned borrow) {
    unsigned r = (unsigned)a - b - borrow;
    c->cc = (uint8_t)((c->cc & ~(CC_V | CC_C)) |
                      ((((a ^ b) & (a ^ r)) & 0x80u) ? CC_V : 0u) |
                      ((r & 0x100u) ? CC_C : 0u));
    nz8(c, (uint8_t)r);
    return (uint8_t)r;
}

INLINE uint8_t add8(mc6809_t *c, uint8_t a, uint8_t b, unsigned carry) {
    unsigned r = (unsigned)a + b + carry;
    c->cc = (uint8_t)((c->cc & ~(CC_H | CC_V | CC_C)) |
                      (((a ^ b ^ r) & 0x10u) ? CC_H : 0u) |
                      (((~(a ^ b) & (a ^ r)) & 0x80u) ? CC_V : 0u) |
                      ((r & 0x100u) ? CC_C : 0u));
    nz8(c, (uint8_t)r);
    return (uint8_t)r;
}

INLINE uint16_t sub16(mc6809_t *c, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a - b;
    c->cc = (uint8_t)((c->cc & ~(CC_V | CC_C)) |
                      ((((a ^ b) & (a ^ r)) & 0x8000u) ? CC_V : 0u) |
                      ((r & 0x10000u) ? CC_C : 0u));
    nz16(c, (uint16_t)r);
    return (uint16_t)r;
}

INLINE uint16_t add16(mc6809_t *c, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b;
    c->cc = (uint8_t)((c->cc & ~(CC_V | CC_C)) |
                      (((~(a ^ b) & (a ^ r)) & 0x8000u) ? CC_V : 0u) |
                      ((r & 0x10000u) ? CC_C : 0u));
    nz16(c, (uint16_t)r);
    return (uint16_t)r;
}

INLINE void set_c(mc6809_t *c, bool on) {
    c->cc = (uint8_t)((c->cc & ~CC_C) | (on ? CC_C : 0u));
}

INLINE void set_v(mc6809_t *c, bool on) {
    c->cc = (uint8_t)((c->cc & ~CC_V) | (on ? CC_V : 0u));
}

/* The unary group: memory, A and B alike. */
INLINE uint8_t op_neg(mc6809_t *c, uint8_t v) { return sub8(c, 0, v, 0); }

INLINE uint8_t op_com(mc6809_t *c, uint8_t v) {
    v = ld8(c, (uint8_t)~v);
    c->cc |= CC_C;
    return v;
}

/* LSR, ROR and ASR leave V alone; undefined: H after ASR, left alone. */
INLINE uint8_t op_lsr(mc6809_t *c, uint8_t v) {
    set_c(c, v & 1u);
    v = (uint8_t)(v >> 1);
    nz8(c, v);
    return v;
}

INLINE uint8_t op_ror(mc6809_t *c, uint8_t v) {
    uint8_t cin = (uint8_t)((c->cc & CC_C) ? 0x80u : 0u);
    set_c(c, v & 1u);
    v = (uint8_t)((v >> 1) | cin);
    nz8(c, v);
    return v;
}

INLINE uint8_t op_asr(mc6809_t *c, uint8_t v) {
    set_c(c, v & 1u);
    v = (uint8_t)((v >> 1) | (v & 0x80u));
    nz8(c, v);
    return v;
}

/* ASL and ROL: V is bit 7 xor bit 6 of the operand. Undefined: H after
 * ASL, left alone. */
INLINE uint8_t op_asl(mc6809_t *c, uint8_t v) {
    set_c(c, v & 0x80u);
    set_v(c, ((v >> 7) ^ (v >> 6)) & 1u);
    v = (uint8_t)(v << 1);
    nz8(c, v);
    return v;
}

INLINE uint8_t op_rol(mc6809_t *c, uint8_t v) {
    uint8_t cin = (uint8_t)(c->cc & CC_C);
    set_c(c, v & 0x80u);
    set_v(c, ((v >> 7) ^ (v >> 6)) & 1u);
    v = (uint8_t)((v << 1) | cin);
    nz8(c, v);
    return v;
}

INLINE uint8_t op_dec(mc6809_t *c, uint8_t v) {
    v--;
    set_v(c, v == 0x7Fu);
    nz8(c, v);
    return v;
}

INLINE uint8_t op_inc(mc6809_t *c, uint8_t v) {
    v++;
    set_v(c, v == 0x80u);
    nz8(c, v);
    return v;
}

INLINE uint8_t op_tst(mc6809_t *c, uint8_t v) { return ld8(c, v); }

INLINE uint8_t op_clr(mc6809_t *c, uint8_t v) {
    (void)v;
    c->cc = (uint8_t)((c->cc & ~(CC_N | CC_V | CC_C)) | CC_Z);
    return 0;
}

/* The undocumented forms (CoCo3 D12), as XRoar has them from hoglet67's
 * measurements: NGC, NEG with the carry in, $x2; DEC that sets C when it
 * borrows, $xB; CLR that leaves C, $4E and $5E. */
INLINE uint8_t op_ngc(mc6809_t *c, uint8_t v) { return sub8(c, 0, v, c->cc & CC_C); }

INLINE uint8_t op_xdec(mc6809_t *c, uint8_t v) {
    uint8_t r = (uint8_t)(v - 1u);
    c->cc = (uint8_t)((c->cc & ~(CC_V | CC_C)) | (r == 0x7Fu ? CC_V : 0u) | (v == 0 ? CC_C : 0u));
    nz8(c, r);
    return r;
}

INLINE uint8_t op_xclr(mc6809_t *c, uint8_t v) {
    (void)v;
    c->cc = (uint8_t)((c->cc & ~(CC_N | CC_V)) | CC_Z);
    return 0;
}

/* DAA: C is set when the high digit is corrected and never cleared.
 * Undefined: V, which XRoar takes from hoglet67's measurements as bit 7
 * of the result xor the new C. */
INLINE uint8_t op_daa(mc6809_t *c, uint8_t a) {
    unsigned adj = 0;
    if ((a & 0x0Fu) > 9u || (c->cc & CC_H)) adj |= 0x06u;
    if (a > 0x99u || (c->cc & CC_C))        adj |= 0x60u;
    unsigned r = a + adj;
    if (r & 0x100u) c->cc |= CC_C;
    nz8(c, (uint8_t)r);
    set_v(c, ((r >> 7) ^ c->cc) & 1u);
    return (uint8_t)r;
}

INLINE bool branch_taken(const mc6809_t *c, uint8_t op) {
    uint8_t cc = c->cc;
    bool n = (cc & CC_N) != 0, z = (cc & CC_Z) != 0;
    bool v = (cc & CC_V) != 0, cy = (cc & CC_C) != 0;
    bool t;
    switch ((op >> 1) & 7u) {
    case 0:  t = true;            break;  /* BRA, BRN   */
    case 1:  t = !(cy || z);      break;  /* BHI, BLS   */
    case 2:  t = !cy;             break;  /* BCC, BCS   */
    case 3:  t = !z;              break;  /* BNE, BEQ   */
    case 4:  t = !v;              break;  /* BVC, BVS   */
    case 5:  t = !n;              break;  /* BPL, BMI   */
    case 6:  t = (n == v);        break;  /* BGE, BLT   */
    default: t = !z && (n == v);  break;  /* BGT, BLE   */
    }
    return (op & 1u) ? !t : t;
}

#if OS9_HD6309
/* ---- the HD6309's registers and 16-bit operations -------------------- */

INLINE uint8_t get_e(const mc6809_t *c) { return (uint8_t)(c->w >> 8); }
INLINE uint8_t get_f(const mc6809_t *c) { return (uint8_t)c->w; }
INLINE void set_e(mc6809_t *c, uint8_t v) { c->w = (uint16_t)((c->w & 0x00FFu) | (v << 8)); }
INLINE void set_f(mc6809_t *c, uint8_t v) { c->w = (uint16_t)((c->w & 0xFF00u) | v); }

/* With a carry or borrow in: ADCD, SBCD, ADCR, SBCR. */
INLINE uint16_t sbc16(mc6809_t *c, uint16_t a, uint16_t b, unsigned borrow) {
    uint32_t r = (uint32_t)a - b - borrow;
    c->cc = (uint8_t)((c->cc & ~(CC_V | CC_C)) |
                      ((((a ^ b) & (a ^ r)) & 0x8000u) ? CC_V : 0u) |
                      ((r & 0x10000u) ? CC_C : 0u));
    nz16(c, (uint16_t)r);
    return (uint16_t)r;
}

INLINE uint16_t adc16(mc6809_t *c, uint16_t a, uint16_t b, unsigned carry) {
    uint32_t r = (uint32_t)a + b + carry;
    c->cc = (uint8_t)((c->cc & ~(CC_V | CC_C)) |
                      (((~(a ^ b) & (a ^ r)) & 0x8000u) ? CC_V : 0u) |
                      ((r & 0x10000u) ? CC_C : 0u));
    nz16(c, (uint16_t)r);
    return (uint16_t)r;
}

/* The unary group on D and W, with the 8-bit group's flag rules. */
INLINE uint16_t op_neg16(mc6809_t *c, uint16_t v) { return sbc16(c, 0, v, 0); }

INLINE uint16_t op_com16(mc6809_t *c, uint16_t v) {
    v = ld16(c, (uint16_t)~v);
    c->cc |= CC_C;
    return v;
}

INLINE uint16_t op_lsr16(mc6809_t *c, uint16_t v) {
    set_c(c, v & 1u);
    v = (uint16_t)(v >> 1);
    nz16(c, v);
    return v;
}

INLINE uint16_t op_ror16(mc6809_t *c, uint16_t v) {
    uint16_t cin = (uint16_t)((c->cc & CC_C) ? 0x8000u : 0u);
    set_c(c, v & 1u);
    v = (uint16_t)((v >> 1) | cin);
    nz16(c, v);
    return v;
}

INLINE uint16_t op_asr16(mc6809_t *c, uint16_t v) {
    set_c(c, v & 1u);
    v = (uint16_t)((v >> 1) | (v & 0x8000u));
    nz16(c, v);
    return v;
}

INLINE uint16_t op_asl16(mc6809_t *c, uint16_t v) {
    set_c(c, v & 0x8000u);
    set_v(c, ((v >> 15) ^ (v >> 14)) & 1u);
    v = (uint16_t)(v << 1);
    nz16(c, v);
    return v;
}

INLINE uint16_t op_rol16(mc6809_t *c, uint16_t v) {
    uint16_t cin = (uint16_t)(c->cc & CC_C);
    set_c(c, v & 0x8000u);
    set_v(c, ((v >> 15) ^ (v >> 14)) & 1u);
    v = (uint16_t)((v << 1) | cin);
    nz16(c, v);
    return v;
}

INLINE uint16_t op_dec16(mc6809_t *c, uint16_t v) {
    v--;
    set_v(c, v == 0x7FFFu);
    nz16(c, v);
    return v;
}

INLINE uint16_t op_inc16(mc6809_t *c, uint16_t v) {
    v++;
    set_v(c, v == 0x8000u);
    nz16(c, v);
    return v;
}

INLINE uint16_t op_tst16(mc6809_t *c, uint16_t v) { return ld16(c, v); }

INLINE uint16_t op_clr16(mc6809_t *c, uint16_t v) {
    (void)v;
    c->cc = (uint8_t)((c->cc & ~(CC_N | CC_V | CC_C)) | CC_Z);
    return 0;
}

/* N from D, Z from all of Q: LDQ and STQ from memory, SEXW. */
INLINE void nz32(mc6809_t *c, uint16_t d, uint16_t w) {
    c->cc = (uint8_t)((c->cc & ~(CC_N | CC_Z)) | ((d & 0x8000u) ? CC_N : 0u) |
                      ((d | w) == 0u ? CC_Z : 0u));
}
#endif /* OS9_HD6309 */

/* ---- trap ------------------------------------------------------------ */

static void OS9_HOT1(undocumented)(mc6809_t *c, uint16_t pc0, uint16_t op) {
    c->undoc_count++;
    c->undoc_pc = pc0;
    c->undoc_op = op;
}

/* ---- addressing ------------------------------------------------------ */

#if !OS9_HD6309

/* The indexed postbyte: the effective address, with the mode's cycles
 * added to *cyc. Undocumented postbytes are decoded as the chip decodes
 * them and counted (CoCo3 D12): $x7 as $x6, $xA as PC | $FF, $xE as $FFFF,
 * indirect ,R+ and ,-R, extended without indirection, and extended
 * indirect with register bits set. */
/* PICO_OS9_IDX_OUTLINE, the default: one copy of the decoder, called, in
 * place of one inlined into each indexed opcode. On the RP2350 at tier 2,
 * 34 KiB of interpreter in SRAM against 88, for 6-8 % more host cycles an
 * instruction (M2's gate, CoCo §7.5). */
#if PICO_OS9_IDX_OUTLINE
static uint16_t __attribute__((noinline)) OS9_HOT2(ea_indexed)(os9_vm_t *m, mc6809_t *c,
        uint32_t *cyc, uint16_t pc0, uint16_t op) {
#else
INLINE uint16_t ea_indexed(os9_vm_t *m, mc6809_t *c, uint32_t *cyc,
                           uint16_t pc0, uint16_t op) {
#endif
    uint8_t pb = fetch8(m, c);
    uint16_t *r;
    switch ((pb >> 5) & 3u) {
    case 0:  r = &c->x; break;
    case 1:  r = &c->y; break;
    case 2:  r = &c->u; break;
    default: r = &c->s; break;
    }

    if (!(pb & 0x80u)) {                          /* n5,R */
        *cyc += 1u;
        return (uint16_t)(*r + (uint16_t)((pb & 0x0Fu) - (pb & 0x10u)));
    }

    uint16_t ea;
    bool undoc = false;
    switch (pb & 0x0Fu) {
    case 0x0: ea = *r; *r = (uint16_t)(*r + 1u); *cyc += 2u; undoc = (pb & 0x10u) != 0; break;
    case 0x1: ea = *r; *r = (uint16_t)(*r + 2u); *cyc += 3u; break;
    case 0x2: *r = (uint16_t)(*r - 1u); ea = *r; *cyc += 2u; undoc = (pb & 0x10u) != 0; break;
    case 0x3: *r = (uint16_t)(*r - 2u); ea = *r; *cyc += 3u; break;
    case 0x4: ea = *r; break;
    case 0x5: ea = (uint16_t)(*r + (int8_t)c->b); *cyc += 1u; break;
    case 0x7: undoc = true; __attribute__((fallthrough));
    case 0x6: ea = (uint16_t)(*r + (int8_t)c->a); *cyc += 1u; break;
    case 0x8: ea = (uint16_t)(*r + (int8_t)fetch8(m, c)); *cyc += 1u; break;
    case 0x9: ea = (uint16_t)(*r + fetch16(m, c)); *cyc += 4u; break;
    case 0xA: ea = (uint16_t)(c->pc | 0xFFu); *cyc += 3u; undoc = true; break;
    case 0xB: ea = (uint16_t)(*r + get_d(c)); *cyc += 4u; break;
    case 0xC: { int8_t o = (int8_t)fetch8(m, c); ea = (uint16_t)(c->pc + o); *cyc += 1u; break; }
    case 0xD: { uint16_t o = fetch16(m, c); ea = (uint16_t)(c->pc + o); *cyc += 5u; break; }
    case 0xE: ea = 0xFFFFu; *cyc += 4u; undoc = true; break;
    default:  ea = fetch16(m, c); *cyc += 2u; undoc = (pb & 0x70u) != 0x10u; break;
    }

    /* Auto-increment and -decrement on S arm NMI, as any load of S. */
    if (r == &c->s && (pb & 0x0Eu) <= 0x02u) c->nmi_armed = true;

    if (pb & 0x10u) {                             /* indirect */
        ea = rd16(m, ea);
        *cyc += 3u;
    }
    if (__builtin_expect(undoc, 0)) undocumented(c, pc0, op);
    return ea;
}

#else /* OS9_HD6309 */

/* The HD6309's indexed postbyte. The 6809's undocumented slots are its
 * own modes: $x7 E,R, $xA F,R, $xE W,R, and W as the register in the four
 * slots where ,R+ would be indirect and ,R would be extended without
 * indirection: $8F ,W, $AF n16,W, $CF ,W++, $EF ,--W, and $90, $B0, $D0,
 * $F0 the same, indirect. Native mode saves cycles on the modes that
 * move a register or add a long offset (h_idx_extra). The postbytes the
 * datasheet leaves undefined decode as XRoar decodes them. */
#if PICO_OS9_IDX_OUTLINE
static uint16_t __attribute__((noinline)) OS9_HOT2(ea_indexed)(os9_vm_t *m, mc6809_t *c,
        uint32_t *cyc, uint16_t pc0, uint16_t op) {
#else
INLINE uint16_t ea_indexed(os9_vm_t *m, mc6809_t *c, uint32_t *cyc,
                           uint16_t pc0, uint16_t op) {
#endif
    (void)pc0;
    (void)op;
    uint8_t pb = fetch8(m, c);
    uint16_t *r;
    switch ((pb >> 5) & 3u) {
    case 0:  r = &c->x; break;
    case 1:  r = &c->y; break;
    case 2:  r = &c->u; break;
    default: r = &c->s; break;
    }

    if (!(pb & 0x80u)) {                          /* n5,R */
        *cyc += 1u;
        return (uint16_t)(*r + (uint16_t)((pb & 0x0Fu) - (pb & 0x10u)));
    }

    uint16_t ea;
    switch (pb) {
    case 0x8F: case 0x90: ea = c->w; break;
    case 0xAF: case 0xB0: ea = (uint16_t)(c->w + fetch16(m, c)); *cyc += 2u; break;
    case 0xCF: case 0xD0: ea = c->w; c->w = (uint16_t)(c->w + 2u); *cyc += 1u; break;
    case 0xEF: case 0xF0: c->w = (uint16_t)(c->w - 2u); ea = c->w; *cyc += 1u; break;
    default:
        switch (pb & 0x0Fu) {
        case 0x0: ea = *r; *r = (uint16_t)(*r + 1u); break;
        case 0x1: ea = *r; *r = (uint16_t)(*r + 2u); break;
        case 0x2: *r = (uint16_t)(*r - 1u); ea = *r; break;
        case 0x3: *r = (uint16_t)(*r - 2u); ea = *r; break;
        case 0x4: ea = *r; break;
        case 0x5: ea = (uint16_t)(*r + (int8_t)c->b); break;
        case 0x6: ea = (uint16_t)(*r + (int8_t)c->a); break;
        case 0x7: ea = (uint16_t)(*r + (int8_t)get_e(c)); break;
        case 0x8: ea = (uint16_t)(*r + (int8_t)fetch8(m, c)); break;
        case 0x9: ea = (uint16_t)(*r + fetch16(m, c)); break;
        case 0xA: ea = (uint16_t)(*r + (int8_t)get_f(c)); break;
        case 0xB: ea = (uint16_t)(*r + get_d(c)); break;
        case 0xC: { int8_t o = (int8_t)fetch8(m, c); ea = (uint16_t)(c->pc + o); break; }
        case 0xD: { uint16_t o = fetch16(m, c); ea = (uint16_t)(c->pc + o); break; }
        case 0xE: ea = (uint16_t)(*r + c->w); break;
        default:  ea = fetch16(m, c); break;
        }
        *cyc += h_idx_extra[NATIVE(c)][pb & 0x0Fu];
        /* Auto-increment and -decrement on S arm NMI, as any load of S. */
        if (r == &c->s && (pb & 0x0Eu) <= 0x02u) c->nmi_armed = true;
        break;
    }

    if (pb & 0x10u) {                             /* indirect */
        ea = rd16(m, ea);
        *cyc += 3u;
    }
    return ea;
}
#endif /* OS9_HD6309 */

/* ---- TFR and EXG ----------------------------------------------------- */

#if !OS9_HD6309

/* A register as TFR's and EXG's source. Mixed sizes are undefined in the
 * datasheet; the chip as measured (tlindner, which XRoar follows) reads
 * an 8-bit accumulator as $FF in the high byte, CC and DP as themselves in
 * both bytes, and an unused code as $FFFF. */
INLINE uint16_t xfr_src(const mc6809_t *c, unsigned code) {
    switch (code) {
    case 0x0: return get_d(c);
    case 0x1: return c->x;
    case 0x2: return c->y;
    case 0x3: return c->u;
    case 0x4: return c->s;
    case 0x5: return c->pc;
    case 0x8: return (uint16_t)(0xFF00u | c->a);
    case 0x9: return (uint16_t)(0xFF00u | c->b);
    case 0xA: return (uint16_t)((c->cc << 8) | c->cc);
    case 0xB: return (uint16_t)((c->dp << 8) | c->dp);
    default:  return 0xFFFFu;
    }
}

/* EXG reads its destination differently: CC and DP as $FF in the high
 * byte, like the accumulators. */
INLINE uint16_t xfr_dst_old(const mc6809_t *c, unsigned code) {
    switch (code) {
    case 0xA: return (uint16_t)(0xFF00u | c->cc);
    case 0xB: return (uint16_t)(0xFF00u | c->dp);
    default:  return xfr_src(c, code);
    }
}

INLINE void xfr_set(mc6809_t *c, unsigned code, uint16_t v) {
    switch (code) {
    case 0x0: set_d(c, v); break;
    case 0x1: c->x = v; break;
    case 0x2: c->y = v; break;
    case 0x3: c->u = v; break;
    case 0x4: c->s = v; c->nmi_armed = true; break;
    case 0x5: c->pc = v; break;
    case 0x8: c->a = (uint8_t)v; break;
    case 0x9: c->b = (uint8_t)v; break;
    case 0xA: c->cc = (uint8_t)v; break;
    case 0xB: c->dp = (uint8_t)v; break;
    default: break;
    }
}

/* Both 16-bit (0-5) or both 8-bit (8-B): anything else is undefined. */
INLINE bool xfr_documented(uint8_t pb) {
    unsigned s = pb >> 4, d = pb & 0x0Fu;
    return (s <= 5u && d <= 5u) || (s >= 8u && s <= 0xBu && d >= 8u && d <= 0xBu);
}

#else /* OS9_HD6309 */

/* The HD6309's register codes add W (6), V (7), E (E), F (F) and the
 * zero register (C and D, which read 0 and drop what is written). An
 * 8-bit register reads as itself in both bytes; written from 16 bits, A,
 * DP and E take the high byte and B, CC and F the low, as XRoar has the
 * chip. A transfer to S arms NMI. */
INLINE uint16_t xfr_src(const mc6809_t *c, unsigned code) {
    switch (code) {
    case 0x0: return get_d(c);
    case 0x1: return c->x;
    case 0x2: return c->y;
    case 0x3: return c->u;
    case 0x4: return c->s;
    case 0x5: return c->pc;
    case 0x6: return c->w;
    case 0x7: return c->v;
    case 0x8: return (uint16_t)(c->a * 0x0101u);
    case 0x9: return (uint16_t)(c->b * 0x0101u);
    case 0xA: return (uint16_t)(c->cc * 0x0101u);
    case 0xB: return (uint16_t)(c->dp * 0x0101u);
    case 0xE: return (uint16_t)(get_e(c) * 0x0101u);
    case 0xF: return (uint16_t)(get_f(c) * 0x0101u);
    default:  return 0;
    }
}

INLINE void xfr_set(mc6809_t *c, unsigned code, uint16_t v) {
    switch (code) {
    case 0x0: set_d(c, v); break;
    case 0x1: c->x = v; break;
    case 0x2: c->y = v; break;
    case 0x3: c->u = v; break;
    case 0x4: c->s = v; c->nmi_armed = true; break;
    case 0x5: c->pc = v; break;
    case 0x6: c->w = v; break;
    case 0x7: c->v = v; break;
    case 0x8: c->a = (uint8_t)(v >> 8); break;
    case 0x9: c->b = (uint8_t)v; break;
    case 0xA: c->cc = (uint8_t)v; break;
    case 0xB: c->dp = (uint8_t)(v >> 8); break;
    case 0xE: set_e(c, (uint8_t)(v >> 8)); break;
    case 0xF: set_f(c, (uint8_t)v); break;
    default: break;
    }
}

/* ---- the inter-register operations, $1030-$1037 ---------------------- */

/* The destination's size decides the operation's. CMPR writes its
 * destination back as it was, so CMPR to CC leaves CC unchanged. At 16 bits an 8-bit
 * source reads as its pair (A and B as D, E and F as W), CC as itself
 * zero-extended, and DP over the hidden M; at 8 bits a 16-bit source
 * gives its low byte. XRoar's model, from hoglet67's measurements. A
 * result written to S does not arm NMI. */
INLINE uint16_t rr_src16(const mc6809_t *c, unsigned code) {
    switch (code) {
    case 0x0: case 0x8: case 0x9: return get_d(c);
    case 0x1: return c->x;
    case 0x2: return c->y;
    case 0x3: return c->u;
    case 0x4: return c->s;
    case 0x5: return c->pc;
    case 0x6: case 0xE: case 0xF: return c->w;
    case 0x7: return c->v;
    case 0xA: return c->cc;
    case 0xB: return (uint16_t)((c->dp << 8) | c->m);
    default:  return 0;
    }
}

INLINE uint8_t rr_get8(const mc6809_t *c, unsigned code) {
    switch (code) {
    case 0x8: return c->a;
    case 0x9: return c->b;
    case 0xA: return c->cc;
    case 0xB: return c->dp;
    case 0xE: return get_e(c);
    case 0xF: return get_f(c);
    case 0xC: case 0xD: return 0;
    default:  return (uint8_t)rr_src16(c, code);
    }
}

INLINE void rr_set8(mc6809_t *c, unsigned code, uint8_t v) {
    switch (code) {
    case 0x8: c->a = v; break;
    case 0x9: c->b = v; break;
    case 0xA: c->cc = v; break;
    case 0xB: c->dp = v; break;
    case 0xE: set_e(c, v); break;
    case 0xF: set_f(c, v); break;
    default: break;
    }
}

static void OS9_HOT2(regop)(mc6809_t *c, uint8_t lo, uint8_t pb) {
    unsigned s = pb >> 4, d = pb & 0x0Fu;
    if (!(d & 0x8u)) {
        uint16_t a = rr_src16(c, d), b = rr_src16(c, s), r;
        switch (lo & 7u) {
        case 0:  r = adc16(c, a, b, 0); break;                      /* ADDR */
        case 1:  r = adc16(c, a, b, c->cc & CC_C); break;           /* ADCR */
        case 2:  r = sbc16(c, a, b, 0); break;                      /* SUBR */
        case 3:  r = sbc16(c, a, b, c->cc & CC_C); break;           /* SBCR */
        case 4:  r = ld16(c, a & b); break;                         /* ANDR */
        case 5:  r = ld16(c, a | b); break;                         /* ORR  */
        case 6:  r = ld16(c, a ^ b); break;                         /* EORR */
        default: (void)sbc16(c, a, b, 0); return;                   /* CMPR */
        }
        switch (d) {
        case 0x0: set_d(c, r); break;
        case 0x1: c->x = r; break;
        case 0x2: c->y = r; break;
        case 0x3: c->u = r; break;
        case 0x4: c->s = r; break;
        case 0x5: c->pc = r; break;
        case 0x6: c->w = r; break;
        default:  c->v = r; break;
        }
    } else {
        uint8_t a = rr_get8(c, d), b = rr_get8(c, s), r;
        switch (lo & 7u) {
        case 0:  r = add8(c, a, b, 0); break;
        case 1:  r = add8(c, a, b, c->cc & CC_C); break;
        case 2:  r = sub8(c, a, b, 0); break;
        case 3:  r = sub8(c, a, b, c->cc & CC_C); break;
        case 4:  r = ld8(c, a & b); break;
        case 5:  r = ld8(c, a | b); break;
        case 6:  r = ld8(c, a ^ b); break;
        default: (void)sub8(c, a, b, 0); r = a; break;     /* CC put back */
        }
        rr_set8(c, d, r);
    }
}
#endif /* OS9_HD6309 */

/* ---- interrupts ------------------------------------------------------ */

/* The whole state, E set: an IRQ, an NMI, an SWI, CWAI. */
/* Every register, as an interrupt stacks them, E as it stands: the
 * undocumented $3E, $103E and $113E (CoCo3 D12). */
INLINE void push_entire(os9_vm_t *m, mc6809_t *c) {
    push16(m, &c->s, c->pc);
    push16(m, &c->s, c->u);
    push16(m, &c->s, c->y);
    push16(m, &c->s, c->x);
    push8(m, &c->s, c->dp);
    push8(m, &c->s, c->b);
    push8(m, &c->s, c->a);
    push8(m, &c->s, c->cc);
}

INLINE void stack_entire(os9_vm_t *m, mc6809_t *c) {
    c->cc |= CC_E;
    push16(m, &c->s, c->pc);
    push16(m, &c->s, c->u);
    push16(m, &c->s, c->y);
    push16(m, &c->s, c->x);
    push8(m, &c->s, c->dp);
#if OS9_HD6309
    if (NATIVE(c)) push16(m, &c->s, c->w);     /* F, then E */
#endif
    push8(m, &c->s, c->b);
    push8(m, &c->s, c->a);
    push8(m, &c->s, c->cc);
}

/* FIRQ: PC and CC, E clear. */
INLINE void stack_fast(os9_vm_t *m, mc6809_t *c) {
    c->cc = (uint8_t)(c->cc & ~CC_E);
    push16(m, &c->s, c->pc);
    push8(m, &c->s, c->cc);
}

/* Which lines CC lets through: NMI always, FIRQ unless F, IRQ unless I. */
INLINE uint8_t unmasked(uint8_t cc) {
    return (uint8_t)(MC6809_LINE_NMI | ((cc & CC_F) ? 0u : MC6809_LINE_FIRQ) |
                     ((cc & CC_I) ? 0u : MC6809_LINE_IRQ));
}

/* The vector of the highest-priority line in `take`, with its masks set;
 * the state is already stacked. Taking NMI consumes its edge, and the
 * next boundary decides on what was latched before the entry (stale). */
INLINE void vector_to(os9_vm_t *m, mc6809_t *c, uint8_t take) {
    uint16_t vec;
    c->stale = true;
    if (take & MC6809_LINE_NMI) {
        c->nmi_pending = false;
        c->active = (uint8_t)(c->active & ~MC6809_LINE_NMI);
        c->cc |= CC_F | CC_I;
        vec = MC6809_VEC_NMI;
    } else if (take & MC6809_LINE_FIRQ) {
        c->cc |= CC_F | CC_I;
        vec = MC6809_VEC_FIRQ;
    } else {
        c->cc |= CC_I;
        vec = MC6809_VEC_IRQ;
    }
    c->pc = rd16(m, vec);
}

#if OS9_HD6309
/* ---- the HD6309's traps and TFM -------------------------------------- */

/* An illegal opcode: MD's IL set, and the process stopped where the chip
 * would go through $FFF0 (design.md §4.3). A division by zero does the same
 * with D0. The reason is given, not read back from MD, whose bits stay set. */
static void OS9_HOT2(illegal)(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint16_t op) {
    undocumented(c, pc0, op);
    c->md |= HD6309_MD_IL;
    os9_vm_trap_hw(m, pc0, OS9_VM_STOP_TRAP_ILL);
}

/* TFM's registers by postbyte code: D, X, Y, U or S. */
INLINE uint16_t tfm_get(const mc6809_t *c, unsigned code) {
    switch (code) {
    case 0:  return get_d(c);
    case 1:  return c->x;
    case 2:  return c->y;
    case 3:  return c->u;
    default: return c->s;
    }
}

INLINE void tfm_step(mc6809_t *c, unsigned code, int delta) {
    switch (code) {
    case 0:  set_d(c, (uint16_t)(get_d(c) + delta)); break;
    case 1:  c->x = (uint16_t)(c->x + delta); break;
    case 2:  c->y = (uint16_t)(c->y + delta); break;
    case 3:  c->u = (uint16_t)(c->u + delta); break;
    default: c->s = (uint16_t)(c->s + delta); break;
    }
}

/* A TFM's bytes: each a read, a dead cycle and a write, three cycles,
 * until W is zero or the slice is spent. An interrupt is taken between
 * the read and the write: the byte read is dropped, PC still holds the
 * TFM's address, and the TFM starts again after RTI with the registers
 * as they stand. The lines are those latched as the last byte ended; for
 * the first byte, those before the TFM (stale), since the TFM's own
 * cycles latch nothing. XRoar's model (hd6309.c), held by the oracle. */
static uint32_t OS9_HOT2(tfm)(os9_vm_t *m, mc6809_t *c, uint32_t budget) {
    static const int8_t dsrc[4] = { 1, -1, 1, 0 }, ddst[4] = { 1, -1, 0, 1 };
    uint8_t avail = c->stale ? c->active : lines(c);
    c->stale = false;
    uint32_t n = 0;
    for (;;) {
        uint8_t v = RD(tfm_get(c, c->tfm_src));
        c->m = v;
        n++;
        if (avail & unmasked(c->cc)) {
            c->wait = MC6809_RUNNING;
            break;
        }
        WR(tfm_get(c, c->tfm_dst), v);
        n += 2u;
        tfm_step(c, c->tfm_src, dsrc[c->tfm_form]);
        tfm_step(c, c->tfm_dst, ddst[c->tfm_form]);
        if (--c->w == 0) {
            c->pc = (uint16_t)(c->pc + 3u);
            c->cc |= CC_Z;
            c->wait = MC6809_RUNNING;
            break;
        }
        if (n >= budget) break;
        avail = lines(c);
    }
    mc6809_attn(c);
    c->cycles += n;
    return n;
}
#endif /* OS9_HD6309 */

/* What comes before an instruction when attn is set: HALT, a wait, or an
 * interrupt. Returns the cycles taken, or 0 to go on and execute.
 *
 * `remaining` is how much of the slice is left. A HALT, or a wait whose
 * polls would change nothing, takes all of it: lines change only between
 * slices, so each skipped poll would have cost one cycle and seen what
 * the last one saw (CoCo §7.1, EL §3.4). A stepping caller passes 1 and gets
 * the polls one at a time; test_mc6809_behaviour holds the two equal. */
static uint32_t OS9_HOT1(attention)(os9_vm_t *m, uint32_t remaining) {
    mc6809_t *c = &m->cpu;
    uint8_t now = lines(c);
    uint32_t all = remaining ? remaining : 1u;

#if OS9_HD6309
    /* A TFM moves its bytes whether HALT is asserted or not, as XRoar has
     * it. */
    if (c->wait == HD6309_TFM) return tfm(m, c, all);
#endif

    /* HALT: the CPU stands, and what it acts on stays as it was when it
     * stopped: on release the boundary decides on the lines as they
     * stood before the halt, so a line raised during it is taken only
     * after one instruction more. XRoar's model, held by the oracle
     * (CoCo §7.1); the RS-DOS cartridge's read loop stores its last byte only
     * so, as INTRQ releases HALT and raises NMI together (rsdos.h). */
    if (c->halt) {
        if (!c->stale) {
            c->active = now;
            c->stale = true;
        }
        c->latch = now;
        c->cycles += all;
        return all;
    }

    /* HCF: locked, every line ignored, until RESET (CoCo3 D12). */
    if (c->wait == MC6809_HCF) {
        c->cycles += all;
        return all;
    }

    /* SYNC: each cycle samples the latch, then latches the lines. Any line
     * ends the wait, masked or not, two cycles after the poll that sees
     * it; an unmasked one is then taken at the boundary. */
    if (c->wait == MC6809_SYNC) {
        if (c->latch == 0 && now == 0) {
            c->cycles += all;
            return all;
        }
        uint8_t seen = c->latch;
        c->latch = now;
        if (seen) {
            c->wait = MC6809_RUNNING;
            c->active = seen;
            c->stale = true;
            mc6809_attn(c);
            c->cycles += 2u;
            return 2u;
        }
        c->cycles += 1u;
        return 1u;
    }

    /* CWAI: the state is stacked. Dispatch on what the last poll saw; if
     * nothing unmasked, poll another cycle. The vector costs four. */
    if (c->wait == MC6809_CWAI) {
        uint8_t take = c->active & unmasked(c->cc);
        if (take) {
            c->wait = MC6809_RUNNING;
            vector_to(m, c, take);
            mc6809_attn(c);
            c->cycles += 4u;
            return 4u;
        }
        if (c->active == c->latch && c->latch == now) {
            c->cycles += all;
            return all;
        }
        c->active = c->latch;
        c->latch = now;
        c->cycles += 1u;
        return 1u;
    }

    /* At an instruction boundary: NMI, then FIRQ, then IRQ, from the lines
     * now, or straight after an entry or SYNC from those latched before. */
    uint8_t avail = c->stale ? c->active : now;
    c->stale = false;
    uint8_t take = avail & unmasked(c->cc);
    if (!take) {
        mc6809_attn(c);
        return 0;
    }
    c->active = avail;
    uint32_t n;
#if OS9_HD6309
    /* Native mode stacks W too; FM has FIRQ stack the entire state. */
    uint32_t entire = NATIVE(c) ? 21u : 19u;
    if ((take & MC6809_LINE_NMI) || !(take & MC6809_LINE_FIRQ) || (c->md & HD6309_MD_FM)) {
        stack_entire(m, c);
        n = entire;
    } else {
        stack_fast(m, c);
        n = 10u;
    }
#else
    if (take & MC6809_LINE_NMI) {
        stack_entire(m, c);
        n = 19u;
    } else if (take & MC6809_LINE_FIRQ) {
        stack_fast(m, c);
        n = 10u;
    } else {
        stack_entire(m, c);
        n = 19u;
    }
#endif
    vector_to(m, c, take);
    mc6809_attn(c);
    c->cycles += n;
    return n;
}

void CPU_(reset)(os9_vm_t *m) {
    mc6809_t *c = &m->cpu;
#if OS9_HD6309
    c->md = 0;
#endif
    c->dp = 0;
    c->cc |= CC_F | CC_I;
    c->nmi_armed = false;
    c->nmi_pending = false;
    c->wait = MC6809_RUNNING;
    c->latch = c->active = 0;
    c->stale = false;
    c->pc = rd16(m, MC6809_VEC_RESET);
    c->cycles += 4u;
    mc6809_attn(c);
}

/* ---- the interpreter ------------------------------------------------- */

#define IMM8()  fetch8(m, c)
#define IMM16() fetch16(m, c)
#define DIR()   ((uint16_t)((c->dp << 8) | fetch8(m, c)))
#define EXT()   fetch16(m, c)
#define IDX()   ea_indexed(m, c, &cyc, pc0, op)

/* An 8-bit operand in each mode, at base + $00, $10, $20, $30. */
#define OP8(base, stmt)                                                  \
    case (base):        v = IMM8();        stmt; break;                  \
    case (base) + 0x10: ea = DIR(); v = RDA(ea, LAST(cyc)); stmt; break; \
    case (base) + 0x20: ea = IDX(); v = RDA(ea, LAST(cyc)); stmt; break; \
    case (base) + 0x30: ea = EXT(); v = RDA(ea, LAST(cyc)); stmt; break;

/* ADDD, SUBD and the compares: a dead cycle after the word, but for the
 * HD6309 in native mode. */
#if OS9_HD6309
#define RD16_OP(ea) rd16_at(m, (ea), NATIVE(c) ? cyc - 1u : cyc - 2u, \
                            NATIVE(c) ? MC6809_IO_LAST : 0u)
#else
#define RD16_OP(ea) rd16_at(m, (ea), cyc - 2u, 0)
#endif
#define OP16(base, stmt)                                                 \
    case (base):        w = IMM16();          stmt; break;               \
    case (base) + 0x10: ea = DIR(); w = RD16_OP(ea); stmt; break;        \
    case (base) + 0x20: ea = IDX(); w = RD16_OP(ea); stmt; break;        \
    case (base) + 0x30: ea = EXT(); w = RD16_OP(ea); stmt; break;

/* The 16-bit loads: the word is the last two cycles. */
#define LD16(base, stmt)                                                 \
    case (base):        w = IMM16();          stmt; break;               \
    case (base) + 0x10: ea = DIR(); w = rd16_at(m, ea, cyc - 1u, MC6809_IO_LAST); stmt; break; \
    case (base) + 0x20: ea = IDX(); w = rd16_at(m, ea, cyc - 1u, MC6809_IO_LAST); stmt; break; \
    case (base) + 0x30: ea = EXT(); w = rd16_at(m, ea, cyc - 1u, MC6809_IO_LAST); stmt; break;

/* Stores, at base (direct) + $00, $10, $20. The value is read after the
 * address, so STX ,X++ stores the incremented X, as the chip does. */
#define ST8(base, reg)                                                   \
    case (base):        ea = DIR(); goto st8_##base;                     \
    case (base) + 0x10: ea = IDX(); goto st8_##base;                     \
    case (base) + 0x20: ea = EXT();                                      \
    st8_##base: WRA(ea, ld8(c, (reg)), LAST(cyc)); break;

#define ST16(base, reg)                                                  \
    case (base):        ea = DIR(); goto st16_##base;                    \
    case (base) + 0x10: ea = IDX(); goto st16_##base;                    \
    case (base) + 0x20: ea = EXT();                                      \
    st16_##base: wr16_at(m, ea, ld16(c, (reg)), cyc - 1u); break;

/* The unary group in memory, at $0n, $6n, $7n: read, then write. The
 * HD6309 leaves the result in M. */
#if OS9_HD6309
#define KEEP_M(x) (c->m = (x))
#else
#define KEEP_M(x) (x)
#endif
#define MEM(n, fn)                                                       \
    case (n):        ea = DIR(); goto mem_##n;                           \
    case 0x60 + (n): ea = IDX(); goto mem_##n;                           \
    case 0x70 + (n): ea = EXT();                                         \
    mem_##n: WRA(ea, KEEP_M(fn(c, RDA(ea, cyc - 2u))), LAST(cyc)); break;

#define INH(n, fn)                                                       \
    case 0x40 + (n): c->a = fn(c, c->a); break;                          \
    case 0x50 + (n): c->b = fn(c, c->b); break;

/* The undocumented unary forms: counted, then as their documented twins. */
#define MEMU(n, fn)                                                      \
    case (n):        undocumented(c, pc0, op); ea = DIR(); goto memu_##n; \
    case 0x60 + (n): undocumented(c, pc0, op); ea = IDX(); goto memu_##n; \
    case 0x70 + (n): undocumented(c, pc0, op); ea = EXT();               \
    memu_##n: WRA(ea, fn(c, RDA(ea, cyc - 2u)), LAST(cyc)); break;

#define INHU(n, fn)                                                      \
    case 0x40 + (n): undocumented(c, pc0, op); c->a = fn(c, c->a); break; \
    case 0x50 + (n): undocumented(c, pc0, op); c->b = fn(c, c->b); break;

#if OS9_HD6309
/* OIM, AIM, EIM and TIM, at $0n, $6n, $7n: the immediate byte, then the
 * address, then read and, but for TIM, write; the byte is left in M. */
#define IMEM(n, expr, store)                                             \
    case (n):        c->m = IMM8(); ea = DIR(); goto imem_##n;           \
    case 0x60 + (n): c->m = IMM8(); ea = IDX(); goto imem_##n;           \
    case 0x70 + (n): c->m = IMM8(); ea = EXT();                          \
    imem_##n: v = RDA(ea, cyc - 1u); v = ld8(c, (expr));                 \
              if (store) WRA(ea, v, LAST(cyc));                          \
              break;
#endif

#if !OS9_HD6309
/* Pages 2 and 3, after `n` prefix bytes, the first of which chose the
 * page: each later one is a cycle and nothing else. Each returns the
 * instruction's cycles, or 0 when the opcode is not the page's, and page
 * 1's instruction runs instead, a cycle later for each prefix (CoCo3 D12, as
 * XRoar has it). An opcode XRoar has neither page give is a dead cycle. */
static uint32_t OS9_HOT2(page2)(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint8_t lo, uint32_t n) {
    uint16_t op = (uint16_t)(0x1000u | lo);
    uint32_t cyc = cycles_p2[lo] ? cycles_p2[lo] + n - 1u : cycles_p1[lo] + n;
    uint16_t ea, w;

    switch (lo) {
    case 0x20:                                          /* LBRA, undocumented */
        undocumented(c, pc0, op);
        cyc = 5u + n - 1u;
        __attribute__((fallthrough));
    case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26:
    case 0x27: case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C:
    case 0x2D: case 0x2E: case 0x2F: {                  /* LBcc */
        uint16_t o = IMM16();
        if (branch_taken(c, lo)) {
            c->pc = (uint16_t)(c->pc + o);
            cyc++;
        }
        break;
    }

    case 0x3E:                                          /* SWI2's, E as it is */
        undocumented(c, pc0, op);
        push_entire(m, c);
        c->pc = rd16(m, MC6809_VEC_SWI2);
        cyc = 20u + n - 1u;
        break;

    case 0x3F:                                          /* SWI2 */
        if (m->swi_vec[1] == 0u) {
            uint8_t func = IMM8();
            os9_vm_trap_swi2(m, pc0, func);
        } else {
            stack_entire(m, c);
            c->pc = m->swi_vec[1];
        }
        break;

    OP16(0x83, (void)sub16(c, get_d(c), w))             /* CMPD */
    OP16(0x8C, (void)sub16(c, c->y, w))                 /* CMPY */

    LD16(0x8E, c->y = ld16(c, w))                       /* LDY  */
    ST16(0x9F, c->y)                                    /* STY  */

    LD16(0xCE, { c->s = ld16(c, w); c->nmi_armed = true; })    /* LDS */
    ST16(0xDF, c->s)                                    /* STS  */

    case 0x8D:                                          /* LBRA, undocumented */
        undocumented(c, pc0, op);
        w = IMM16();
        c->pc = (uint16_t)(c->pc + w);
        cyc = 5u + n;
        break;

    OP16(0xC3, { undocumented(c, pc0, op); (void)add16(c, get_d(c), w); })   /* XADDD */

    case 0x30: case 0x31: case 0x32: case 0x33:
    case 0xCC: case 0xDC: case 0xDD: case 0xEC: case 0xED: case 0xFC: case 0xFD:
        undocumented(c, pc0, op);
        cyc = n + 2u;
        break;

    default:
        return 0;
    }
    return cyc;
}

static uint32_t OS9_HOT2(page3)(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint8_t lo, uint32_t n) {
    uint16_t op = (uint16_t)(0x1100u | lo);
    uint32_t cyc = cycles_p3[lo] ? cycles_p3[lo] + n - 1u : cycles_p1[lo] + n;
    uint16_t ea, w;

    switch (lo) {
    case 0x3E:                                          /* FIRQ's vector, E as it is */
        undocumented(c, pc0, op);
        push_entire(m, c);
        c->pc = rd16(m, MC6809_VEC_FIRQ);
        cyc = 20u + n - 1u;
        break;

    case 0x3F:                                          /* SWI3 */
        if (m->swi_vec[2] != 0u) {
            stack_entire(m, c);
            c->pc = m->swi_vec[2];
        } else {
            os9_vm_trap_swi_unset(m, pc0);
        }
        break;

    OP16(0x83, (void)sub16(c, c->u, w))                 /* CMPU */
    OP16(0x8C, (void)sub16(c, c->s, w))                 /* CMPS */

    case 0x8D:                                          /* LBRA, undocumented */
        undocumented(c, pc0, op);
        w = IMM16();
        c->pc = (uint16_t)(c->pc + w);
        cyc = 5u + n;
        break;

    OP16(0xC3, { undocumented(c, pc0, op); (void)add16(c, (uint16_t)(c->u | 0xFF00u), w); })  /* XADDU */

    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x2F:
    case 0x30: case 0x31: case 0x32: case 0x33:
    case 0x8E: case 0x9E: case 0x9F: case 0xAE: case 0xAF: case 0xBE: case 0xBF:
    case 0xCC: case 0xCE: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
    case 0xEC: case 0xED: case 0xEE: case 0xEF: case 0xFC: case 0xFD: case 0xFE: case 0xFF:
        undocumented(c, pc0, op);
        cyc = n + 2u;
        break;

    default:
        return 0;
    }
    return cyc;
}

#else /* OS9_HD6309 */

/* The 6309's unary group on D and W, $1040-$105F. */
#define INH16(n, fn)                                                     \
    case 0x40 + (n): set_d(c, fn(c, get_d(c))); break;

/* The divisions: what the data does to the count, from the table's,
 * which is the unsigned path that ends in range (h_cycles_p3). The
 * operand is read first; then three cycles, a cycle to negate each
 * negative operand, six, and a range check that can end the division
 * there; then twelve cycles more for DIVD, and one if the quotient fits
 * in eight bits signed, or twenty-one for DIVQ. A zero divisor traps
 * after the three. Flags and the half-done results as XRoar has them
 * from hoglet67's and Tim Lindner's measurements; H is left alone. Out
 * of line and left in flash: rare, and slow on the chip as well. */
static uint32_t __attribute__((noinline)) divd(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint8_t divisor, uint32_t cyc) {
    uint32_t pre = cyc - 19u;
    if (divisor == 0) {
        c->md |= HD6309_MD_D0;
        c->cc = (uint8_t)((c->cc & ~(CC_N | CC_V)) | CC_Z);
        os9_vm_trap_hw(m, pc0, OS9_VM_STOP_TRAP_DIV0);
        return pre + (NATIVE(c) ? 15u : 13u) + 4u;
    }
    uint16_t dividend = get_d(c);
    bool nsign = (dividend & 0x8000u) != 0, vsign = (divisor & 0x80u) != 0;
    if (nsign) { dividend = (uint16_t)-dividend; set_d(c, dividend); pre++; }
    if (vsign) { divisor = (uint8_t)-divisor; pre++; }
    uint16_t q = (uint16_t)(dividend / divisor);
    uint8_t r = (uint8_t)(dividend % divisor);
    c->cc = (uint8_t)(c->cc & ~(CC_N | CC_Z | CC_V | CC_C));
    if (q >> 8) {                                /* out of range: stops */
        c->cc |= CC_V | (nsign ? CC_N : 0u);
        return pre + 6u;
    }
    if (nsign) r = (uint8_t)-r;
    if (nsign != vsign) {
        uint16_t nq = (uint16_t)-q;
        if ((nq & 0x80u) && !(q & 0x80u)) q = nq;
        c->m = 0xFF;
    } else {
        c->m = 0;
    }
    c->a = r;
    c->b = (uint8_t)q;
    c->cc |= c->b & CC_C;
    if ((((q >> 15) ^ (c->b >> 7)) & 1u) == 0) {
        nz8(c, c->b);
        return pre + 19u;
    }
    c->cc |= CC_N | CC_V;                        /* two's complement overflow */
    return pre + 18u;
}

static uint32_t __attribute__((noinline)) divq(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint16_t divisor, uint32_t cyc) {
    uint32_t pre = cyc - 27u;
    if (divisor == 0) {
        c->md |= HD6309_MD_D0;
        c->cc = (uint8_t)((c->cc & ~(CC_N | CC_V)) | CC_Z);
        os9_vm_trap_hw(m, pc0, OS9_VM_STOP_TRAP_DIV0);
        return pre + (NATIVE(c) ? 15u : 13u) + 4u;
    }
    uint32_t dividend = ((uint32_t)get_d(c) << 16) | c->w;
    bool nsign = (dividend & 0x80000000u) != 0, vsign = (divisor & 0x8000u) != 0;
    if (nsign) {
        dividend = (uint32_t)-dividend;
        set_d(c, (uint16_t)(dividend >> 16));
        c->w = (uint16_t)dividend;
        pre++;
    }
    if (vsign) { divisor = (uint16_t)-divisor; pre++; }
    uint32_t q = dividend / divisor;
    uint16_t r = (uint16_t)(dividend % divisor);
    c->cc = (uint8_t)(c->cc & ~(CC_N | CC_Z | CC_V | CC_C));
    if (q >> 16) {
        c->cc |= CC_V | (nsign ? CC_N : 0u);
        return pre + 6u;
    }
    if (nsign) r = (uint16_t)-r;
    if (nsign != vsign) {
        uint32_t nq = (uint32_t)-q;
        if ((nq & 0x8000u) && !(q & 0x8000u)) q = nq;
        c->m = 0xFF;
    } else {
        c->m = 0;
    }
    set_d(c, r);
    c->w = (uint16_t)q;
    c->cc |= c->w & CC_C;
    if ((((q >> 31) ^ (c->w >> 15)) & 1u) == 0) nz16(c, c->w);
    else c->cc |= CC_N | CC_V;
    return pre + 27u;
}

/* Pages 2 and 3, after `n` prefix bytes, the first of which chose the
 * page and each later one a cycle (CoCo3 D12, as XRoar has it). An opcode the
 * page does not have traps. */
static uint32_t OS9_HOT2(page2)(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint8_t lo, uint32_t n) {
    uint16_t op = (uint16_t)(0x1000u | lo);
    uint32_t cyc = CYC2(lo) + n - 1u;
    uint16_t ea, w;

    switch (lo) {
    case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26:
    case 0x27: case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C:
    case 0x2D: case 0x2E: case 0x2F: {                  /* LBcc */
        uint16_t o = IMM16();
        if (branch_taken(c, lo)) {
            c->pc = (uint16_t)(c->pc + o);
            if (!NATIVE(c)) cyc++;
        }
        break;
    }

    case 0x30: case 0x31: case 0x32: case 0x33:         /* ADDR ... CMPR */
    case 0x34: case 0x35: case 0x36: case 0x37:
        regop(c, lo, IMM8());
        break;

    case 0x38: push16(m, &c->s, c->w); break;           /* PSHSW */
    case 0x39: c->w = pull16(m, &c->s); break;          /* PULSW */
    case 0x3A: push16(m, &c->u, c->w); break;           /* PSHUW */
    case 0x3B: c->w = pull16(m, &c->u); break;          /* PULUW */

    case 0x3F:                                          /* SWI2 */
        if (m->swi_vec[1] == 0u) {
            uint8_t func = IMM8();
            os9_vm_trap_swi2(m, pc0, func);
        } else {
            stack_entire(m, c);
            c->pc = m->swi_vec[1];
        }
        break;

    INH16(0x0, op_neg16)                                /* NEGD */
    INH16(0x3, op_com16)                                /* COMD */
    INH16(0x4, op_lsr16)                                /* LSRD */
    INH16(0x6, op_ror16)                                /* RORD */
    INH16(0x7, op_asr16)                                /* ASRD */
    INH16(0x8, op_asl16)                                /* ASLD */
    INH16(0x9, op_rol16)                                /* ROLD */
    INH16(0xA, op_dec16)                                /* DECD */
    INH16(0xC, op_inc16)                                /* INCD */
    case 0x4D: (void)op_tst16(c, get_d(c)); break;      /* TSTD */
    INH16(0xF, op_clr16)                                /* CLRD */

    case 0x53: c->w = op_com16(c, c->w); break;         /* COMW */
    case 0x54: c->w = op_lsr16(c, c->w); break;         /* LSRW */
    case 0x56: c->w = op_ror16(c, c->w); break;         /* RORW */
    case 0x59: c->w = op_rol16(c, c->w); break;         /* ROLW */
    case 0x5A: c->w = op_dec16(c, c->w); break;         /* DECW */
    case 0x5C: c->w = op_inc16(c, c->w); break;         /* INCW */
    case 0x5D: (void)op_tst16(c, c->w); break;          /* TSTW */
    case 0x5F: c->w = op_clr16(c, c->w); break;         /* CLRW */

    OP16(0x80, c->w = sbc16(c, c->w, w, 0))                     /* SUBW */
    OP16(0x81, (void)sbc16(c, c->w, w, 0))                      /* CMPW */
    OP16(0x82, set_d(c, sbc16(c, get_d(c), w, c->cc & CC_C)))   /* SBCD */
    OP16(0x83, (void)sub16(c, get_d(c), w))                     /* CMPD */
    OP16(0x84, set_d(c, ld16(c, get_d(c) & w)))                 /* ANDD */
    OP16(0x85, (void)ld16(c, get_d(c) & w))                     /* BITD */
    LD16(0x86, c->w = ld16(c, w))                               /* LDW  */
    OP16(0x88, set_d(c, ld16(c, get_d(c) ^ w)))                 /* EORD */
    OP16(0x89, set_d(c, adc16(c, get_d(c), w, c->cc & CC_C)))   /* ADCD */
    OP16(0x8A, set_d(c, ld16(c, get_d(c) | w)))                 /* ORD  */
    OP16(0x8B, c->w = adc16(c, c->w, w, 0))                     /* ADDW */
    OP16(0x8C, (void)sub16(c, c->y, w))                         /* CMPY */
    LD16(0x8E, c->y = ld16(c, w))                               /* LDY  */

    ST16(0x97, c->w)                                            /* STW  */
    ST16(0x9F, c->y)                                            /* STY  */
    LD16(0xCE, { c->s = ld16(c, w); c->nmi_armed = true; })     /* LDS  */
    ST16(0xDF, c->s)                                            /* STS  */

    case 0xDC: ea = DIR(); goto ldq;                            /* LDQ  */
    case 0xEC: ea = IDX(); goto ldq;
    case 0xFC: ea = EXT();
    ldq:
        w = rd16_at(m, ea, cyc - 3u, 0);
        c->w = rd16_at(m, (uint16_t)(ea + 2u), cyc - 1u, MC6809_IO_LAST);
        set_d(c, w);
        c->cc = (uint8_t)(c->cc & ~CC_V);
        nz32(c, w, c->w);
        break;

    case 0xDD: ea = DIR(); goto stq;                            /* STQ  */
    case 0xED: ea = IDX(); goto stq;
    case 0xFD: ea = EXT();
    stq:
        WRA(ea, c->a, cyc - 3u);
        WRA(ea + 1u, c->b, cyc - 2u);
        wr16_at(m, (uint16_t)(ea + 2u), c->w, cyc - 1u);
        c->cc = (uint8_t)(c->cc & ~CC_V);
        nz32(c, get_d(c), c->w);
        break;

    default:
        illegal(m, c, pc0, op);
        break;
    }
    return cyc;
}

static uint32_t OS9_HOT2(page3)(os9_vm_t *m, mc6809_t *c, uint16_t pc0, uint8_t lo, uint32_t n) {
    uint16_t op = (uint16_t)(0x1100u | lo);
    uint32_t cyc = CYC3(lo) + n - 1u;
    uint16_t ea, w;
    uint8_t  v;

    switch (lo) {
    case 0x30: case 0x31: case 0x32: case 0x33:         /* BAND ... STBT */
    case 0x34: case 0x35: case 0x36: case 0x37: {
        uint8_t pb = IMM8();
        ea = DIR();
        uint8_t mem = RDA(ea, lo == 0x37u ? cyc - 2u : cyc - 1u);
        unsigned sb = (pb >> 3) & 7u, db = pb & 7u;
        uint8_t reg;
        switch (pb >> 6) {
        case 0:  reg = c->cc; break;
        case 1:  reg = c->a; break;
        case 2:  reg = c->b; break;
        default: reg = 0; break;                        /* no trap: as XRoar */
        }
        unsigned bit;
        switch (lo & 7u) {
        case 0:  bit = (unsigned)(mem >> sb) & (unsigned)(reg >> db); break;    /* BAND  */
        case 1:  bit = (unsigned)(~mem >> sb) & (unsigned)(reg >> db); break;   /* BIAND */
        case 2:  bit = (unsigned)(mem >> sb) | (unsigned)(reg >> db); break;    /* BOR   */
        case 3:  bit = (unsigned)(~mem >> sb) | (unsigned)(reg >> db); break;   /* BIOR  */
        case 4:  bit = (unsigned)(mem >> sb) ^ (unsigned)(reg >> db); break;    /* BEOR  */
        case 5:  bit = (unsigned)(~mem >> sb) ^ (unsigned)(reg >> db); break;   /* BIEOR */
        case 6:  bit = (unsigned)(mem >> sb); break;                            /* LDBT  */
        default: bit = (unsigned)(reg >> sb); break;                            /* STBT  */
        }
        bit &= 1u;
        uint8_t mask = (uint8_t)(1u << db);
        if (lo == 0x37u) {
            WRA(ea, (uint8_t)((mem & ~mask) | (bit << db)), LAST(cyc));
        } else {
            switch (pb >> 6) {
            case 1:  c->a = (uint8_t)((c->a & ~mask) | (bit << db)); break;
            case 2:  c->b = (uint8_t)((c->b & ~mask) | (bit << db)); break;
            default: c->cc = (uint8_t)((c->cc & ~mask) | (bit << db)); break;  /* the fourth too */
            }
        }
        break;
    }

    case 0x38: case 0x39: case 0x3A: case 0x3B: {       /* TFM */
        uint8_t pb = IMM8();
        c->cc = (uint8_t)(c->cc & ~CC_Z);
        if ((pb >> 4) > 4u || (pb & 0x0Fu) > 4u) {      /* no IL: as XRoar */
            undocumented(c, pc0, op);
            os9_vm_trap_hw(m, pc0, OS9_VM_STOP_TRAP_ILL);
            cyc += NATIVE(c) ? 19u : 17u;
            break;
        }
        c->pc = (uint16_t)(c->pc - 3u);
        if (c->w == 0) {
            c->pc = (uint16_t)(c->pc + 3u);
            c->cc |= CC_Z;
            break;
        }
        c->tfm_src = (uint8_t)(pb >> 4);
        c->tfm_dst = (uint8_t)(pb & 0x0Fu);
        c->tfm_form = (uint8_t)(lo & 3u);
        c->wait = HD6309_TFM;
        c->active = lines(c);                           /* the lines before it */
        c->stale = true;
        c->attn = 1;
        break;
    }

    case 0x3C: {                                        /* BITMD */
        uint8_t mask = (uint8_t)((c->m = IMM8()) & (HD6309_MD_D0 | HD6309_MD_IL));
        c->cc = (uint8_t)((c->cc & ~CC_Z) | ((c->md & mask) ? 0u : CC_Z));
        c->md = (uint8_t)(c->md & ~mask);
        break;
    }

    case 0x3D:                                          /* LDMD */
        c->md = (uint8_t)((c->md & ~(HD6309_MD_FM | HD6309_MD_NM)) |
                          (IMM8() & (HD6309_MD_FM | HD6309_MD_NM)));
        break;

    case 0x3F:                                          /* SWI3 */
        if (m->swi_vec[2] != 0u) {
            stack_entire(m, c);
            c->pc = m->swi_vec[2];
        } else {
            os9_vm_trap_swi_unset(m, pc0);
        }
        break;

    case 0x43: set_e(c, op_com(c, get_e(c))); break;    /* COME */
    case 0x4A: set_e(c, op_dec(c, get_e(c))); break;    /* DECE */
    case 0x4C: set_e(c, op_inc(c, get_e(c))); break;    /* INCE */
    case 0x4D: (void)op_tst(c, get_e(c)); break;        /* TSTE */
    case 0x4F: set_e(c, op_clr(c, get_e(c))); break;    /* CLRE */
    case 0x53: set_f(c, op_com(c, get_f(c))); break;    /* COMF */
    case 0x5A: set_f(c, op_dec(c, get_f(c))); break;    /* DECF */
    case 0x5C: set_f(c, op_inc(c, get_f(c))); break;    /* INCF */
    case 0x5D: (void)op_tst(c, get_f(c)); break;        /* TSTF */
    case 0x5F: set_f(c, op_clr(c, get_f(c))); break;    /* CLRF */

    OP8(0x80, set_e(c, sub8(c, get_e(c), v, 0)))        /* SUBE */
    OP8(0x81, (void)sub8(c, get_e(c), v, 0))            /* CMPE */
    OP8(0x86, set_e(c, ld8(c, v)))                      /* LDE  */
    OP8(0x8B, set_e(c, add8(c, get_e(c), v, 0)))        /* ADDE */
    OP8(0xC0, set_f(c, sub8(c, get_f(c), v, 0)))        /* SUBF */
    OP8(0xC1, (void)sub8(c, get_f(c), v, 0))            /* CMPF */
    OP8(0xC6, set_f(c, ld8(c, v)))                      /* LDF  */
    OP8(0xCB, set_f(c, add8(c, get_f(c), v, 0)))        /* ADDF */
    ST8(0x97, get_e(c))                                 /* STE  */
    ST8(0xD7, get_f(c))                                 /* STF  */

    OP16(0x83, (void)sub16(c, c->u, w))                 /* CMPU */
    OP16(0x8C, (void)sub16(c, c->s, w))                 /* CMPS */

    case 0x8D: v = IMM8(); goto divd;                   /* DIVD */
    case 0x9D: v = RD(DIR()); goto divd;
    case 0xAD: v = RD(IDX()); goto divd;
    case 0xBD: v = RD(EXT());
    divd:
        cyc = divd(m, c, pc0, v, cyc);
        break;

    case 0x8E: w = IMM16(); goto divq;                  /* DIVQ */
    case 0x9E: w = rd16(m, DIR()); goto divq;
    case 0xAE: w = rd16(m, IDX()); goto divq;
    case 0xBE: w = rd16(m, EXT());
    divq:
        cyc = divq(m, c, pc0, w, cyc);
        break;

    case 0x8F: w = IMM16(); goto muld;                  /* MULD */
    case 0x9F: w = rd16(m, DIR()); goto muld;
    case 0xAF: w = rd16(m, IDX()); goto muld;
    case 0xBF: w = rd16(m, EXT());
    muld: {
        int32_t p = (int32_t)(int16_t)get_d(c) * (int16_t)w;
        c->m = p < 0 ? 0xFFu : 0u;
        set_d(c, (uint16_t)((uint32_t)p >> 16));
        c->w = (uint16_t)p;
        /* N and Z from D alone, V and C left: hoglet67's measurements.
         * XRoar 1.13 sets N where it means Z; the oracle allows for it. */
        nz16(c, get_d(c));
        break;
    }

    default:
        illegal(m, c, pc0, op);
        break;
    }
    return cyc;
}
#endif /* OS9_HD6309 */

INLINE uint32_t step(os9_vm_t *m, uint32_t remaining) {
    mc6809_t *c = &m->cpu;

    if (__builtin_expect(c->attn, 0)) {
        uint32_t n = attention(m, remaining);
        if (n) return n;
    }

    uint16_t pc0 = c->pc;
    uint16_t op = fetch8(m, c);
    uint32_t cyc = CYC1(op);
    uint16_t ea, w;
    uint8_t  v;

#if !OS9_HD6309
dispatch:
#endif
    switch (op) {
    /* ---- the unary group ------------------------------------------- */
    MEM(0x00, op_neg)
    MEM(0x03, op_com)
    MEM(0x04, op_lsr)
    MEM(0x06, op_ror)
    MEM(0x07, op_asr)
    MEM(0x08, op_asl)
    MEM(0x09, op_rol)
    MEM(0x0A, op_dec)
    MEM(0x0C, op_inc)
    MEM(0x0F, op_clr)          /* reads first, as the chip does */

    case 0x0D: ea = DIR(); (void)KEEP_M(op_tst(c, RDA(ea, cyc - 2u))); break;  /* TST: no write */
    case 0x6D: ea = IDX(); (void)KEEP_M(op_tst(c, RDA(ea, cyc - 2u))); break;
    case 0x7D: ea = EXT(); (void)KEEP_M(op_tst(c, RDA(ea, cyc - 2u))); break;

    case 0x0E: c->pc = DIR(); break;   /* JMP */
    case 0x6E: c->pc = IDX(); break;
    case 0x7E: c->pc = EXT(); break;

    INH(0x0, op_neg)
    INH(0x3, op_com)
    INH(0x4, op_lsr)
    INH(0x6, op_ror)
    INH(0x7, op_asr)
    INH(0x8, op_asl)
    INH(0x9, op_rol)
    INH(0xA, op_dec)
    INH(0xC, op_inc)
    INH(0xD, op_tst)
    INH(0xF, op_clr)

#if !OS9_HD6309
    /* ---- undocumented, as the NMOS chip runs them (CoCo3 D12) ------------- */
    MEMU(0x01, op_neg)
    MEMU(0x02, op_ngc)
    MEMU(0x05, op_lsr)
    MEMU(0x0B, op_xdec)
    INHU(0x1, op_neg)
    INHU(0x2, op_ngc)
    INHU(0x5, op_lsr)
    INHU(0xB, op_xdec)
    INHU(0xE, op_xclr)

    case 0x14: case 0x15: case 0xCD:                  /* HCF: trap cleanly in VM */
        undocumented(c, pc0, op);
        os9_vm_trap_hw(m, pc0, OS9_VM_STOP_TRAP_ILL);
        break;

    case 0x18: {                                      /* CC shifted under a mask */
        undocumented(c, pc0, op);
        uint8_t cc = (uint8_t)((c->cc & RD(c->pc)) << 1);   /* the operand is not consumed */
        c->cc = (uint8_t)(cc | ((cc >> 2) & 0x02u));
        break;
    }

    case 0x1B: undocumented(c, pc0, op); break;       /* NOP */
    case 0x38: undocumented(c, pc0, op); c->cc &= IMM8(); break;   /* ANDCC, a cycle longer */

    case 0x3E:                                        /* RESET's vector, E as it is */
        undocumented(c, pc0, op);
        push_entire(m, c);
        c->pc = rd16(m, MC6809_VEC_RESET);
        break;

    case 0x87: case 0xC7:                             /* a store, immediate: flags only */
        undocumented(c, pc0, op);
        (void)IMM8();
        c->cc = (uint8_t)((c->cc & ~(CC_Z | CC_V)) | CC_N);
        break;

    case 0x8F: case 0xCF: {                           /* STX, STU immediate: one byte */
        undocumented(c, pc0, op);
        uint16_t r = op == 0x8Fu ? c->x : c->u;
        (void)RD(c->pc);
        c->pc++;
        WR(c->pc, (uint8_t)r);
        c->pc++;
        c->cc = (uint8_t)((c->cc & ~(CC_Z | CC_V)) | CC_N);
        break;
    }
#else
    /* ---- the HD6309's, in the 6809's undocumented slots ------------- */
    IMEM(0x01, v | c->m, true)                        /* OIM */
    IMEM(0x02, v & c->m, true)                        /* AIM */
    IMEM(0x05, v ^ c->m, true)                        /* EIM */
    IMEM(0x0B, v & c->m, false)                       /* TIM */

    case 0x14:                                        /* SEXW: V left alone */
        set_d(c, (c->w & 0x8000u) ? 0xFFFFu : 0u);
        nz32(c, get_d(c), c->w);
        break;

    case 0xCD:                                        /* LDQ immediate */
        set_d(c, IMM16());
        c->w = IMM16();
        nz16(c, get_d(c));    /* N, Z from D; V left: hoglet67, as XRoar */
        break;
#endif

    /* ---- page 1's $1x ---------------------------------------------- */
    case 0x10: case 0x11: {                           /* the prefixes */
        uint32_t n = 1;
        uint8_t lo = fetch8(m, c);
        while (lo == 0x10u || lo == 0x11u) {
            n++;
            lo = fetch8(m, c);
        }
        uint16_t full = (uint16_t)(op << 8 | lo);
#if OS9_HD6309
        if (n > 1u) undocumented(c, pc0, full);
        cyc = op == 0x10u ? page2(m, c, pc0, lo, n) : page3(m, c, pc0, lo, n);
        break;
#else
        uint32_t r = op == 0x10u ? page2(m, c, pc0, lo, n) : page3(m, c, pc0, lo, n);
        if (r) {
            if (n > 1u && mc6809_documented(full)) undocumented(c, pc0, full);
            cyc = r;
            break;
        }
        /* Page 1's instruction, a cycle later for each prefix; one that
         * is undocumented on page 1 too is counted there. */
        if (p1_documented(lo)) undocumented(c, pc0, full);
        op = lo;
        cyc = cycles_p1[lo] + n;
        goto dispatch;
#endif
    }

    case 0x12: break;                                 /* NOP */

    case 0x13:                                        /* SYNC */
        c->wait = MC6809_SYNC;
        c->latch = lines(c);
        c->attn = 1;
        break;

    case 0x16: w = IMM16(); c->pc = (uint16_t)(c->pc + w); break;   /* LBRA */

    case 0x17:                                        /* LBSR */
        w = IMM16();
        push16(m, &c->s, c->pc);
        c->pc = (uint16_t)(c->pc + w);
       
        break;

    case 0x19: c->a = op_daa(c, c->a); break;         /* DAA */
    case 0x1A: c->cc |= IMM8(); break;                /* ORCC */
    case 0x1C: c->cc &= IMM8(); break;                /* ANDCC */

    case 0x1D:                                        /* SEX: V left alone */
        c->a = (c->b & 0x80u) ? 0xFFu : 0x00u;
        nz16(c, get_d(c));
        break;

#if OS9_HD6309
    case 0x1E: {                                      /* EXG */
        uint8_t pb = IMM8();
        unsigned s = pb >> 4, d = pb & 0x0Fu;
        uint16_t from = xfr_src(c, s), to = xfr_src(c, d);
        xfr_set(c, d, from);
        xfr_set(c, s, to);
        break;
    }

    case 0x1F: {                                      /* TFR */
        uint8_t pb = IMM8();
        xfr_set(c, pb & 0x0Fu, xfr_src(c, pb >> 4));
        break;
    }
#else
    case 0x1E: {                                      /* EXG */
        uint8_t pb = IMM8();
        unsigned s = pb >> 4, d = pb & 0x0Fu;
        uint16_t from = xfr_src(c, s), to = xfr_dst_old(c, d);
        xfr_set(c, d, from);
        xfr_set(c, s, to);
        if (!xfr_documented(pb)) undocumented(c, pc0, op);
        break;
    }

    case 0x1F: {                                      /* TFR */
        uint8_t pb = IMM8();
        xfr_set(c, pb & 0x0Fu, xfr_src(c, pb >> 4));
        if (!xfr_documented(pb)) undocumented(c, pc0, op);
        break;
    }
#endif

    /* ---- short branches -------------------------------------------- */
    case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25:
    case 0x26: case 0x27: case 0x28: case 0x29: case 0x2A: case 0x2B:
    case 0x2C: case 0x2D: case 0x2E: case 0x2F: {
        int8_t o = (int8_t)IMM8();
        if (branch_taken(c, (uint8_t)op)) c->pc = (uint16_t)(c->pc + o);
        break;
    }

    /* ---- $3x ------------------------------------------------------- */
    case 0x30: c->x = IDX();                          /* LEAX: Z only */
               c->cc = (uint8_t)((c->cc & ~CC_Z) | (c->x ? 0u : CC_Z)); break;
    case 0x31: c->y = IDX();                          /* LEAY: Z only */
               c->cc = (uint8_t)((c->cc & ~CC_Z) | (c->y ? 0u : CC_Z)); break;
    case 0x32: c->s = IDX(); c->nmi_armed = true; break;   /* LEAS */
    case 0x33: c->u = IDX(); break;                        /* LEAU */

    case 0x34: {                                      /* PSHS */
        uint8_t pb = IMM8();
        if (pb & 0x80u) { push16(m, &c->s, c->pc); cyc += 2u; }
        if (pb & 0x40u) { push16(m, &c->s, c->u);  cyc += 2u; }
        if (pb & 0x20u) { push16(m, &c->s, c->y);  cyc += 2u; }
        if (pb & 0x10u) { push16(m, &c->s, c->x);  cyc += 2u; }
        if (pb & 0x08u) { push8(m, &c->s, c->dp);  cyc++; }
        if (pb & 0x04u) { push8(m, &c->s, c->b);   cyc++; }
        if (pb & 0x02u) { push8(m, &c->s, c->a);   cyc++; }
        if (pb & 0x01u) { push8(m, &c->s, c->cc);  cyc++; }
        c->nmi_armed = true;
        break;
    }

    case 0x35: {                                      /* PULS */
        uint8_t pb = IMM8();
        if (pb & 0x01u) { c->cc = pull8(m, &c->s);  cyc++; }
        if (pb & 0x02u) { c->a  = pull8(m, &c->s);  cyc++; }
        if (pb & 0x04u) { c->b  = pull8(m, &c->s);  cyc++; }
        if (pb & 0x08u) { c->dp = pull8(m, &c->s);  cyc++; }
        if (pb & 0x10u) { c->x  = pull16(m, &c->s); cyc += 2u; }
        if (pb & 0x20u) { c->y  = pull16(m, &c->s); cyc += 2u; }
        if (pb & 0x40u) { c->u  = pull16(m, &c->s); cyc += 2u; }
        if (pb & 0x80u) { c->pc = pull16(m, &c->s); cyc += 2u; }
        c->nmi_armed = true;
        break;
    }

    case 0x36: {                                      /* PSHU */
        uint8_t pb = IMM8();
        if (pb & 0x80u) { push16(m, &c->u, c->pc); cyc += 2u; }
        if (pb & 0x40u) { push16(m, &c->u, c->s);  cyc += 2u; }
        if (pb & 0x20u) { push16(m, &c->u, c->y);  cyc += 2u; }
        if (pb & 0x10u) { push16(m, &c->u, c->x);  cyc += 2u; }
        if (pb & 0x08u) { push8(m, &c->u, c->dp);  cyc++; }
        if (pb & 0x04u) { push8(m, &c->u, c->b);   cyc++; }
        if (pb & 0x02u) { push8(m, &c->u, c->a);   cyc++; }
        if (pb & 0x01u) { push8(m, &c->u, c->cc);  cyc++; }
        break;
    }

    case 0x37: {                                      /* PULU */
        uint8_t pb = IMM8();
        if (pb & 0x01u) { c->cc = pull8(m, &c->u);  cyc++; }
        if (pb & 0x02u) { c->a  = pull8(m, &c->u);  cyc++; }
        if (pb & 0x04u) { c->b  = pull8(m, &c->u);  cyc++; }
        if (pb & 0x08u) { c->dp = pull8(m, &c->u);  cyc++; }
        if (pb & 0x10u) { c->x  = pull16(m, &c->u); cyc += 2u; }
        if (pb & 0x20u) { c->y  = pull16(m, &c->u); cyc += 2u; }
        if (pb & 0x40u) { c->s  = pull16(m, &c->u); cyc += 2u; c->nmi_armed = true; }
        if (pb & 0x80u) { c->pc = pull16(m, &c->u); cyc += 2u; }
        break;
    }

    case 0x39: c->pc = pull16(m, &c->s); break;       /* RTS */
    case 0x3A: c->x = (uint16_t)(c->x + c->b); break; /* ABX */

    case 0x3B:                                        /* RTI: by E */
        c->cc = pull8(m, &c->s);
        if (c->cc & CC_E) {
            c->a  = pull8(m, &c->s);
            c->b  = pull8(m, &c->s);
#if OS9_HD6309
            if (NATIVE(c)) { c->w = pull16(m, &c->s); cyc += 2u; }
#endif
            c->dp = pull8(m, &c->s);
            c->x  = pull16(m, &c->s);
            c->y  = pull16(m, &c->s);
            c->u  = pull16(m, &c->s);
            cyc += 9u;
        }
        c->pc = pull16(m, &c->s);
        c->nmi_armed = true;
        break;

    case 0x3C:                                        /* CWAI */
        c->cc &= IMM8();
        stack_entire(m, c);
        c->wait = MC6809_CWAI;
        c->latch = c->active = lines(c);
        c->attn = 1;
        break;

    case 0x3D:                                        /* MUL: C is bit 7 */
        (void)KEEP_M(c->b);
        w = (uint16_t)(c->a * c->b);
        set_d(c, w);
        c->cc = (uint8_t)((c->cc & ~(CC_Z | CC_C)) |
                          (w ? 0u : CC_Z) | ((w & 0x80u) ? CC_C : 0u));
        break;

    case 0x3F:                                        /* SWI */
        if (m->swi_vec[0] != 0u) {
            stack_entire(m, c);
            c->cc |= CC_F | CC_I;
            c->pc = m->swi_vec[0];
        } else {
            os9_vm_trap_swi_unset(m, pc0);
        }
        break;

    /* ---- A and B arithmetic ---------------------------------------- */
    OP8(0x80, c->a = sub8(c, c->a, v, 0))                     /* SUBA */
    OP8(0x81, (void)sub8(c, c->a, v, 0))                      /* CMPA */
    OP8(0x82, c->a = sub8(c, c->a, v, c->cc & CC_C))          /* SBCA */
    OP8(0x84, c->a = ld8(c, c->a & v))                        /* ANDA */
    OP8(0x85, (void)ld8(c, c->a & v))                         /* BITA */
    OP8(0x86, c->a = ld8(c, v))                               /* LDA  */
    OP8(0x88, c->a = ld8(c, c->a ^ v))                        /* EORA */
    OP8(0x89, c->a = add8(c, c->a, v, c->cc & CC_C))          /* ADCA */
    OP8(0x8A, c->a = ld8(c, c->a | v))                        /* ORA  */
    OP8(0x8B, c->a = add8(c, c->a, v, 0))                     /* ADDA */

    OP8(0xC0, c->b = sub8(c, c->b, v, 0))                     /* SUBB */
    OP8(0xC1, (void)sub8(c, c->b, v, 0))                      /* CMPB */
    OP8(0xC2, c->b = sub8(c, c->b, v, c->cc & CC_C))          /* SBCB */
    OP8(0xC4, c->b = ld8(c, c->b & v))                        /* ANDB */
    OP8(0xC5, (void)ld8(c, c->b & v))                         /* BITB */
    OP8(0xC6, c->b = ld8(c, v))                               /* LDB  */
    OP8(0xC8, c->b = ld8(c, c->b ^ v))                        /* EORB */
    OP8(0xC9, c->b = add8(c, c->b, v, c->cc & CC_C))          /* ADCB */
    OP8(0xCA, c->b = ld8(c, c->b | v))                        /* ORB  */
    OP8(0xCB, c->b = add8(c, c->b, v, 0))                     /* ADDB */

    ST8(0x97, c->a)                                           /* STA  */
    ST8(0xD7, c->b)                                           /* STB  */

    /* ---- 16-bit ---------------------------------------------------- */
    OP16(0x83, set_d(c, sub16(c, get_d(c), w)))               /* SUBD */
    OP16(0xC3, set_d(c, add16(c, get_d(c), w)))               /* ADDD */
    OP16(0x8C, (void)sub16(c, c->x, w))                       /* CMPX */
    LD16(0xCC, set_d(c, ld16(c, w)))                          /* LDD  */
    LD16(0x8E, c->x = ld16(c, w))                             /* LDX  */
    LD16(0xCE, c->u = ld16(c, w))                             /* LDU  */

    ST16(0xDD, get_d(c))                                      /* STD  */
    ST16(0x9F, c->x)                                          /* STX  */
    ST16(0xDF, c->u)                                          /* STU  */

    case 0x8D: {                                              /* BSR  */
        int8_t o = (int8_t)IMM8();
        push16(m, &c->s, c->pc);
        c->pc = (uint16_t)(c->pc + o);
       
        break;
    }
    case 0x9D: ea = DIR(); goto jsr;                          /* JSR  */
    case 0xAD: ea = IDX(); goto jsr;
    case 0xBD: ea = EXT();
    jsr:
        push16(m, &c->s, c->pc);
        c->pc = ea;
        break;

    default:
#if OS9_HD6309
        illegal(m, c, pc0, op);                      /* cyc is the trap's */
#else
        /* Every opcode has its case; the compiler wants the default. */
        undocumented(c, pc0, op);
        cyc = 2u;
#endif
        break;
    }

    c->cycles += cyc;
    c->instructions++;
    return cyc;
}

uint32_t OS9_HOT2(CPU_(run))(os9_vm_t *m, uint32_t cycles) {
    /* The limit is a field, so the machine can end the run by zeroing it
     * (mc6809_stop): one load a step, measured cheaper than a flag. */
    uint32_t done = 0;
    m->cpu.run_limit = cycles;
    while (done < m->cpu.run_limit) done += step(m, m->cpu.run_limit - done);
    return done;
}



/* One step is a run of one cycle: the first step meets it. Not a second
 * copy of the interpreter, which the inlined step would otherwise make. */
uint32_t CPU_(step)(os9_vm_t *m) {
    return CPU_(run)(m, 1u);
}
