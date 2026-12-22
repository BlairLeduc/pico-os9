/* os9_ssp.c — /ssp (os9_ssp.h). */

#include "os9_ssp.h"

#include <string.h>

#include "os9_defs.h"

_Static_assert((OS9_SSP_FIFO & (OS9_SSP_FIFO - 1u)) == 0, "OS9_SSP_FIFO must be a power of two");

#define PIC_CRC32     0xA8E2EB98u
#define AL2_CRC32     0xB504AC15u

#define SSP_STEP      50u      /* samples made at a time, 5 ms              */
#define SSP_CATCH_UP  4u       /* of those a pump makes, the ring not half full */
#define SSP_BOOT      500u     /* the firmware is ready, and its pause over */
#define SSP_BEGIN     20000u   /* speech begins within this, or never       */
#define SSP_STUCK     20000u   /* a character is taken within this, or never */
#define SSP_TAIL      1000u    /* the filter is at rest within this         */

#define SSP_FLUSH     200u     /* SSPak's BuffCnt                           */
/* The firmware holds 254 characters: a 255th that is no carriage return wedges
 * it. SSPak flushes only at a space, so a long enough word hangs a CoCo. */
#define SSP_FULL      250u

static uint32_t crc32(const uint8_t *p, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

bool os9_ssp_is_pic(const uint8_t *rom, size_t len) {
    return len == TMS7000_ROM_SIZE && crc32(rom, len) == PIC_CRC32;
}

bool os9_ssp_is_al2(const uint8_t *rom, size_t len) {
    return len == SP0256_ROM_SIZE && crc32(rom, len) == AL2_CRC32;
}

/* ---- the board ----------------------------------------------------------- */

static void enter(os9_ssp_t *d, os9_ssp_state_t state) {
    d->state    = state;
    d->in_state = 0u;
}

/* SSPak's SInit and STerm. */
static void reset(os9_ssp_t *d) {
    ssc_reset(&d->ssc, d->pic);
    d->tail  = d->head;
    d->count = 0u;
    enter(d, OS9_SSP_BOOT);
}

static void run(os9_ssp_t *d, uint32_t n) {
    d->samples  += n;
    d->in_state += n;
    ssc_run(&d->ssc, d->pic, d->al2, d->samples * SSC_SP_TICKS_NUM / SSC_SP_TICKS_DEN);
}

/* The next character to the board, by SSPak's SWrite. */
static void feed(os9_ssp_t *d) {
    uint8_t ch = d->fifo[d->tail++ & (OS9_SSP_FIFO - 1u)] & 0x7Fu;
    if (ch != OS9_C_CR) {
        d->count++;
        if (ch < OS9_C_SPAC) ch = OS9_C_SPAC;
        if (d->count >= SSP_FULL) {
            /* Not lost: spoken, and then it. */
            if (ch > OS9_C_SPAC) d->tail--;
            ch = OS9_C_CR;
        } else if (ch == OS9_C_SPAC && d->count >= SSP_FLUSH) {
            ch = OS9_C_CR;
        }
    }
    ssc_write(&d->ssc, ch);
    if (ch == OS9_C_CR) {
        d->count = 0u;
        d->lines++;
        enter(d, OS9_SSP_WAIT);
    } else {
        enter(d, OS9_SSP_FEED);
    }
}

static void pump_step(os9_ssp_t *d) {
    uint32_t made = 0u;
    while (made < SSP_STEP) {
        uint8_t st    = ssc_status(&d->ssc);
        bool    taken = (st & SSC_ST_BUSY) != 0u;
        bool    talks = (st & SSC_ST_SPEAK) == 0u;
        uint32_t n    = SSP_STEP - made;

        switch (d->state) {
        case OS9_SSP_IDLE:
            if (d->head == d->tail) return;
            feed(d);
            continue;

        case OS9_SSP_BOOT:
            if (d->in_state >= SSP_BOOT) {
                enter(d, OS9_SSP_IDLE);
                continue;
            }
            run(d, n);
            made += n;
            continue;   /* its pause is silence, and not worth hearing */

        case OS9_SSP_FEED:
            if (taken) {
                enter(d, OS9_SSP_IDLE);
                continue;
            }
            if (d->in_state >= SSP_STUCK) {
                d->resets++;
                reset(d);
                return;
            }
            run(d, 1u);
            made++;
            continue;

        case OS9_SSP_WAIT:
            if (talks) {
                enter(d, OS9_SSP_TALK);
                continue;
            }
            if (d->in_state >= SSP_BEGIN) {
                d->resets++;
                reset(d);
                return;
            }
            n = 1u;
            break;

        case OS9_SSP_TALK:
            if (!talks) {
                enter(d, OS9_SSP_TAIL);
                continue;
            }
            break;

        case OS9_SSP_TAIL:
            if (sp0256_settled(&d->ssc.sp) || d->in_state >= SSP_TAIL) {
                d->out.end(d->out.ctx);
                enter(d, OS9_SSP_IDLE);
                continue;
            }
            break;
        }

        if (d->out.room(d->out.ctx) < SSC_PCM_MAX) return;
        run(d, n);
        made += n;
        if (d->state != OS9_SSP_WAIT) {
            d->out.push(d->out.ctx, d->ssc.pcm, d->ssc.n_pcm);
        }
    }
}

void os9_ssp_pump(os9_ssp_t *d) {
    /* A caller busy for longer than one step makes up for it here. */
    for (uint32_t i = 0; i < SSP_CATCH_UP; i++) {
        pump_step(d);
        if (d->state == OS9_SSP_IDLE || d->out.room(d->out.ctx) <= OS9_SPEECH_RING / 2u) return;
    }
}

/* ---- the device ----------------------------------------------------------- */

static bool dev_ready(void *ctx) {
    os9_ssp_t *d = (os9_ssp_t *)ctx;
    /* Half of it kept for what SCF sends without asking: F$PErr's text, and what
     * follows a carriage return if `xmode` asks for it. */
    return d->head - d->tail < OS9_SSP_FIFO / 2u;
}

static void dev_byte(void *ctx, uint8_t ch) {
    os9_ssp_t *d = (os9_ssp_t *)ctx;
    if (d->head - d->tail < OS9_SSP_FIFO) {
        d->fifo[d->head++ & (OS9_SSP_FIFO - 1u)] = ch;
    }
}

static bool dev_done(void *ctx) {
    os9_ssp_t *d = (os9_ssp_t *)ctx;
    return d->state == OS9_SSP_IDLE && d->head == d->tail && !d->out.pending(d->out.ctx);
}

static void dev_open(void *ctx) {
    os9_ssp_t *d = (os9_ssp_t *)ctx;
    if (d->opens++ == 0u) reset(d);
}

static void dev_close(void *ctx) {
    os9_ssp_t *d = (os9_ssp_t *)ctx;
    if (d->opens > 0u && --d->opens == 0u) {
        reset(d);
        d->out.end(d->out.ctx);
    }
}

void os9_ssp_init(os9_ssp_t *d, const uint8_t pic[TMS7000_ROM_SIZE],
                  const uint8_t al2[SP0256_ROM_SIZE], const os9_ssp_out_t *out,
                  os9_scf_dev_t *dev) {
    memset(d, 0, sizeof(*d));
    memcpy(d->pic, pic, sizeof(d->pic));
    memcpy(d->al2, al2, sizeof(d->al2));
    d->out = *out;
    ssc_init(&d->ssc, d->pic);
    enter(d, OS9_SSP_BOOT);

    os9_scf_dev_init(dev, dev_byte, d, 80u, 24u, false);
    dev->tx_ready = dev_ready;
    dev->tx_done  = dev_done;
    dev->drv_ctx  = d;
    dev->on_open  = dev_open;
    dev->on_close = dev_close;
    dev->driver   = "SSPak";
    dev->port     = 0x07FF7Du;
    dev->modes    = OS9_MODE_SHARE | OS9_MODE_PWRIT | OS9_MODE_WRITE;

    /* ssp.asm's options, which send a line as it is. */
    uint8_t *o = dev->default_opts;
    memset(o, 0, OS9_PD_OPT_SIZE);
    o[OS9_SCF_DTP] = OS9_DT_SCF;
    o[OS9_SCF_DLO] = 1u;
    o[OS9_SCF_BSP] = OS9_C_BSP;
    o[OS9_SCF_DEL] = OS9_C_DEL;
    o[OS9_SCF_EOR] = OS9_C_CR;
    o[OS9_SCF_RPR] = OS9_C_RPRT;
    o[OS9_SCF_DUP] = OS9_C_RPET;
    dev->int_char = dev->qut_char = dev->psc_char = 0u;
}
