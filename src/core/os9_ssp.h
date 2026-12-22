/* os9_ssp.h — /ssp, NitrOS-9's device for the Speech/Sound Cartridge
 * (design.md §6.4).
 *
 * What a program meets is Bruce Isted's SSPak driver and SSP descriptor
 * (nitros9 level1/coco1/modules/sspak.asm and ssp.asm): a write-only SCF
 * device that speaks each line sent to it. Bit 7 is dropped, a control
 * character is a space, and a carriage return speaks what came before it, as
 * does a space once 200 characters wait. The write that spoke returns when the
 * speech is over.
 *
 * What speaks is the cartridge itself, its firmware run on a model of the
 * board (ssc.h) from its two ROMs, which the owner supplies. The board runs
 * ahead of the speaker, only while there is something to do: os9_ssp_pump
 * makes samples as long as the output has room, so nothing here is timed.
 *
 * Portable core (no Pico SDK headers, no malloc/free; AGENTS.md).
 */
#ifndef PICO_OS9_SSP_H
#define PICO_OS9_SSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "fm_scf.h"
#include "ssc.h"

/* The two ROMs, by the names pico-coco and pico-coco3 know them by. */
#define OS9_SSP_PIC_NAME  "pic-7040-510.bin"
#define OS9_SSP_AL2_NAME  "sp0256-al2.bin"

/* Where the samples go, at SSC_SAMPLE_HZ. */
typedef struct {
    void     *ctx;
    uint32_t (*room)(void *ctx);
    void     (*push)(void *ctx, const int16_t *pcm, uint32_t n);
    void     (*end)(void *ctx);       /* no more for now */
    bool     (*pending)(void *ctx);   /* some still to be heard */
} os9_ssp_out_t;

typedef enum {
    OS9_SSP_IDLE = 0,   /* nothing to do; the board's time stands still */
    OS9_SSP_BOOT,       /* the firmware is starting after a reset       */
    OS9_SSP_FEED,       /* characters going in                          */
    OS9_SSP_WAIT,       /* told to speak, and has not begun             */
    OS9_SSP_TALK,       /* speaking                                     */
    OS9_SSP_TAIL,       /* finished: the last sound dies away           */
} os9_ssp_state_t;

typedef struct {
    ssc_t           ssc;
    uint8_t         pic[TMS7000_ROM_SIZE];
    uint8_t         al2[SP0256_ROM_SIZE];
    os9_ssp_out_t   out;
    os9_ssp_state_t state;
    uint64_t        samples;    /* the board's time                        */
    uint32_t        in_state;   /* samples since `state` began             */
    uint32_t        opens;

    uint8_t         fifo[OS9_SSP_FIFO];
    uint32_t        head, tail;
    uint8_t         count;      /* SSPak's Count: characters not yet spoken */

    uint32_t        lines;      /* spoken                                  */
    uint32_t        resets;     /* of a board that stopped answering       */
} os9_ssp_t;

/* Whether `rom` is the cartridge's 7040 or its SP0256-AL2, by its CRC-32: any
 * other would run as nonsense. */
bool os9_ssp_is_pic(const uint8_t *rom, size_t len);
bool os9_ssp_is_al2(const uint8_t *rom, size_t len);

/* The driver, with its ROMs copied in, and the SCF device to register as "ssp". */
void os9_ssp_init(os9_ssp_t *d, const uint8_t pic[TMS7000_ROM_SIZE],
                  const uint8_t al2[SP0256_ROM_SIZE], const os9_ssp_out_t *out,
                  os9_scf_dev_t *dev);

/* Call it often, then os9_io_scf_pump_tx on the device. It makes up to 20 ms of
 * speech at most, if the output has room for it. */
void os9_ssp_pump(os9_ssp_t *d);

#endif /* PICO_OS9_SSP_H */
