/* ssc.h — the Speech/Sound Cartridge's board, Tandy 26-3144, as far as it
 * speaks (design.md §6.4; CoCo3 §12.9).
 *
 * pico-coco3's ssc.c without its AY-3-8913 or its place on a CoCo's bus. All
 * that /ssp sends (os9_ssp.h) is text, which the firmware speaks and never
 * plays, so the sound chip would only be silent.
 *
 *   $FF7D write  bit 0 high holds the SP0256 in reset; its fall resets the
 *                TMS7040
 *   $FF7E write  a byte for the TMS7040: its port A, its INT3, and BUSY
 *   $FF7E read   the status, active low: bit 7 BUSY (the last byte not yet
 *                taken), bit 6 speaking (the SP0256's SBY low); the rest high
 *
 * Inside (MAME 0.289's coco_ssc.cpp): a TMS7040 (tms7000.h) running its 4 KB
 * mask ROM, which turns text into allophones, 2 KB of static RAM, and an
 * SP0256-AL2 (sp0256.h). The 7040's ports:
 *   A  the byte written; reading it drops INT3
 *   B  the RAM's A0-A7
 *   C  bits 0-2 A8-A10, 3 the RAM's R/W*, 4 the RAM's CS*, 5 the SP0256's
 *      ALD*, 7 the latch that clears BUSY, on its rise
 *   D  the data bus: the RAM's, and the allophone on ALD*'s fall
 * The SP0256's LRQ (it can take another allophone) is the 7040's INT1.
 *
 * Time is the CoCo's master tick, 14.31818 MHz: the 7040's cycle is 16, and
 * the SP0256 makes a sample every 312 cycles of its 3.12 MHz crystal, about
 * 1,431.8, kept as a rational. ssc_run brings both up to a tick, in time
 * order, and leaves each sample the SP0256 made in `pcm`. Nothing says a tick
 * must pass in real time.
 */
#ifndef PICO_OS9_SSC_H
#define PICO_OS9_SSC_H

#include <stdbool.h>
#include <stdint.h>

#include "sp0256.h"
#include "tms7000.h"

#define SSC_RAM_SIZE        0x800u
#define SSC_TICKS_PER_CYCLE 16u

/* The SP0256's sample period in master ticks. */
#define SSC_SP_TICKS_NUM  1431818u
#define SSC_SP_TICKS_DEN  1000u
#define SSC_SAMPLE_HZ     (SP0256_CLOCK_HZ / SP0256_DIVIDER)   /* 10 kHz */

/* The loudness of a sample (ssc_mix): 32 times it, unchanged to the knee and
 * bent above, short of the rails. The AL2's speech peaks near a third of the
 * SP0256's scale and its body is near a fortieth, so it would clip or be
 * faint. The weight is pico-coco's, which its owner chose by ear. */
#define SSC_SP_GAIN       32
#define SSC_HALF          32767
#define SSC_KNEE          16384

/* The most samples one ssc_run may make. */
#define SSC_PCM_MAX       64u

/* Port C's lines (above). */
#define SSC_C_RW    0x08u
#define SSC_C_RCS   0x10u
#define SSC_C_ALD   0x20u
#define SSC_C_BUSY  0x80u

/* Status bits at $FF7E, active low. */
#define SSC_ST_BUSY   0x80u
#define SSC_ST_SPEAK  0x40u

typedef struct {
    tms7000_t cpu;
    uint8_t   ram[SSC_RAM_SIZE];
    uint8_t   porta;          /* the byte last written at $FF7E          */
    uint8_t   portb;          /* the RAM's low address                   */
    uint8_t   portc;          /* the bus controller, as the pins drive it */
    uint8_t   portd;          /* the data bus                            */
    bool      busy;           /* the BUSY latch                          */

    sp0256_t  sp;
    uint64_t  sp_next;        /* the tick of the SP0256's next sample    */
    uint32_t  sp_frac;        /* its fraction, in 1/SSC_SP_TICKS_DEN     */
    uint32_t  allophones;     /* loaded, since power-on                  */

    int16_t   pcm[SSC_PCM_MAX]; /* the last ssc_run's samples, as ssc_mix */
    uint32_t  n_pcm;

    /* For ssc_run alone: the AL2 while it runs; a count of what the 7040 has
     * done to the outside (a port changed, a byte taken); and the 7040's
     * state at a point it may come back to, to see it repeat (ssc.c). */
    const uint8_t *al2_now;
    uint32_t  effects;
    uint16_t  idle_pc;
    uint32_t  idle_effects, idle_entries;
    uint64_t  idle_cycles, idle_insns, idle_period;
    uint8_t   idle_rf[256];
    uint8_t   idle_regs[12];
    uint32_t  skipped;        /* passes skipped, since power-on          */
    bool      exact;          /* tests: step every pass and every sample */
} ssc_t;

/* Power on, then RESET, the 7040 started from its ROM, at tick 0. */
void ssc_init(ssc_t *s, const uint8_t rom[TMS7000_ROM_SIZE]);

/* $FF7D written 1 then 0, as the driver's SInit does. */
void ssc_reset(ssc_t *s, const uint8_t rom[TMS7000_ROM_SIZE]);

/* $FF7E, as the board stands at the tick it has been run to. */
uint8_t ssc_status(const ssc_t *s);
void    ssc_write(ssc_t *s, uint8_t v);

/* Run to tick `now`, at most SSC_PCM_MAX samples on. The ROMs are the 7040's
 * and the AL2's. */
void ssc_run(ssc_t *s, const uint8_t *rom, const uint8_t *al2, uint64_t now);

/* An SP0256 sample (-8192 to 8191) as sound, within SSC_HALF of 0. */
int16_t ssc_mix(int32_t sp);

#endif /* PICO_OS9_SSC_H */
