/* ssc.c — the Speech/Sound Cartridge's board (ssc.h; CoCo3 §12.9). */

#include "ssc.h"

#include <stddef.h>
#include <string.h>

#include "hot.h"

static inline ssc_t *board_of_cpu(tms7000_t *c) {
    return (ssc_t *)((char *)c - offsetof(ssc_t, cpu));
}

static inline uint16_t ram_addr(const ssc_t *s, uint8_t c) {
    return (uint16_t)(((unsigned)(c & 0x07u) << 8 | s->portb) & (SSC_RAM_SIZE - 1u));
}

static void sp_catch_up(ssc_t *s, uint64_t tick);

/* ---- the sound ----------------------------------------------------------- */

int16_t ssc_mix(int32_t sp) {
    int32_t d = sp * SSC_SP_GAIN;
    int32_t a = d < 0 ? -d : d;
    if (a > SSC_KNEE) {
        /* Above the knee, k + r.e/(r + e): its slope 1 at the knee,
         * falling, and short of the rail however large e grows. */
        int64_t r = SSC_HALF - SSC_KNEE, e = a - SSC_KNEE;
        a = (int32_t)(SSC_KNEE + r * e / (r + e));
    }
    return (int16_t)(d < 0 ? -a : a);
}

static inline void put_pcm(ssc_t *s, int16_t v) {
    if (s->n_pcm < SSC_PCM_MAX) s->pcm[s->n_pcm++] = v;
}

/* ---- the 7040's ports --------------------------------------------------- */

uint8_t tms7000_port_in(tms7000_t *c, unsigned port) {
    ssc_t *s = board_of_cpu(c);
    switch (port) {
    case TMS7000_PORT_A:
        if (c->line[TMS7000_INT3]) s->effects++;
        tms7000_set_line(c, TMS7000_INT3, false);   /* reading takes the byte */
        return s->porta;
    case TMS7000_PORT_C:
        return s->portc;
    case TMS7000_PORT_D: {
        uint8_t pc = s->portc;
        /* The RAM selected and reading. */
        if (!(pc & SSC_C_RCS) && (pc & SSC_C_RW)) s->portd = s->ram[ram_addr(s, pc)];
        return s->portd;
    }
    default:
        return 0xFFu;
    }
}

void tms7000_port_out(tms7000_t *c, unsigned port, uint8_t v) {
    ssc_t *s = board_of_cpu(c);
    switch (port) {
    case TMS7000_PORT_B:
        if (v != s->portb) s->effects++;
        s->portb = v;
        break;
    case TMS7000_PORT_C: {
        uint8_t was = s->portc;
        bool ram_write = !(v & SSC_C_RCS) && !(v & SSC_C_RW);
        if (v == was) {
            /* The same lines: only a held RAM write can do anything, of a
             * byte the bus has changed since. */
            if (ram_write && s->ram[ram_addr(s, v)] != s->portd) {
                s->ram[ram_addr(s, v)] = s->portd;
                s->effects++;
            }
            break;
        }
        s->effects++;
        /* The SP0256 up to now, before it is touched. */
        sp_catch_up(s, s->cpu.cycles * SSC_TICKS_PER_CYCLE);
        if (ram_write) s->ram[ram_addr(s, v)] = s->portd;
        /* ALD*'s fall loads an allophone, 0 to 63 (MAME drops others). */
        if ((was & SSC_C_ALD) && !(v & SSC_C_ALD) && s->portd < 64u) {
            sp0256_ald(&s->sp, s->portd);
            tms7000_set_line(c, TMS7000_INT1, s->sp.lrq);   /* LRQ falls at once */
            c->stop = true;   /* the SP0256 is busy: ssc_run interleaves it */
            s->allophones++;
        }
        /* BUSY's latch is cleared on its line's rise. */
        if (!(was & SSC_C_BUSY) && (v & SSC_C_BUSY)) s->busy = false;
        s->portc = v;
        break;
    }
    case TMS7000_PORT_D:
        if (v != s->portd) s->effects++;
        s->portd = v;
        break;
    default:
        break;
    }
}

/* ---- running ------------------------------------------------------------ */

static inline void sp_schedule(ssc_t *s) {
    s->sp_next += SSC_SP_TICKS_NUM / SSC_SP_TICKS_DEN;
    s->sp_frac += SSC_SP_TICKS_NUM % SSC_SP_TICKS_DEN;
    if (s->sp_frac >= SSC_SP_TICKS_DEN) {
        s->sp_frac -= SSC_SP_TICKS_DEN;
        s->sp_next++;
    }
}

/* The SP0256's samples due by `tick`, each LRQ onto INT1 after it. */
static void OS9_HOT1(sp_catch_up)(ssc_t *s, uint64_t tick) {
    const uint8_t *al2 = s->al2_now;
    if (!al2) return;
    if (s->sp_next <= tick && !s->exact && sp0256_settled(&s->sp)) {
        /* Standing by, its filter at rest: the samples are silence and
         * LRQ stays high, and only the pitch counter moves. All but the
         * last one or two at once; those the usual way, exactly. */
        uint64_t k = (tick - s->sp_next) * SSC_SP_TICKS_DEN / SSC_SP_TICKS_NUM;
        if (k > 1u) {
            k--;
            sp0256_skip_settled(&s->sp, (uint32_t)k);
            for (uint64_t i = 0; i < k; i++) put_pcm(s, 0);
            uint64_t frac = s->sp_frac + k * (SSC_SP_TICKS_NUM % SSC_SP_TICKS_DEN);
            s->sp_next += k * (SSC_SP_TICKS_NUM / SSC_SP_TICKS_DEN) + frac / SSC_SP_TICKS_DEN;
            s->sp_frac = (uint32_t)(frac % SSC_SP_TICKS_DEN);
        }
    }
    while (s->sp_next <= tick) {
        put_pcm(s, ssc_mix(sp0256_sample(&s->sp, al2)));
        tms7000_set_line(&s->cpu, TMS7000_INT1, s->sp.lrq);
        sp_schedule(s);
    }
}

/* The 7040's state for the repeat test: everything an instruction reads
 * or writes but the timer's count, which a skip runs on (tms7000_skip). */
static void idle_regs(const ssc_t *s, uint8_t r[12]) {
    const tms7000_t *c = &s->cpu;
    r[0] = c->st; r[1] = c->sp; r[2] = c->iocnt0; r[3] = c->t1_ctl;
    r[4] = c->latch[1]; r[5] = c->latch[2]; r[6] = c->latch[3];
    r[7] = c->ddr[2]; r[8] = c->ddr[3];
    r[9] = (uint8_t)(c->line[0] | c->line[2] << 1 | c->idle << 2);
    r[10] = (uint8_t)c->pc; r[11] = (uint8_t)(c->pc >> 8);
}

/* Run the 7040 to `until` while the SP0256 stands by, skipping passes
 * the firmware repeats exactly. At a point it returns to (idle_pc), its
 * state is kept; coming back with the same state, the outside untouched
 * and no interrupt taken (one taken makes the pass longer than the next,
 * which will not have it), the pass in between is a cycle, and as many
 * more as fit before the timer's next interrupt are added at once
 * (tms7000_skip): the state after them is the same. Ends early when the
 * SP0256 is woken (stop). */
static void OS9_HOT1(run_quiet)(ssc_t *s, const uint8_t *rom, uint64_t until) {
    tms7000_t *c = &s->cpu;
    c->stop = false;
    while (c->cycles < until && !c->stop) {
        if (c->pc == s->idle_pc && !s->exact) {
            uint8_t r[12];
            idle_regs(s, r);
            uint64_t period = c->cycles - s->idle_cycles;
            if (s->idle_effects == s->effects && s->idle_entries == c->entries && period &&
                memcmp(r, s->idle_regs, sizeof r) == 0 &&
                memcmp(c->rf, s->idle_rf, sizeof c->rf) == 0) {
                uint64_t room = until - c->cycles, horizon = tms7000_timer_horizon(c);
                if (horizon != UINT64_MAX) room = room < horizon ? room : horizon;
                /* Short of the limit by a margin, so what ends the cycle
                 * happens by stepping. */
                uint64_t n = room > 64u ? (room - 64u) / period : 0;
                if (n) {
                    uint64_t insns = c->instructions - s->idle_insns;
                    tms7000_skip(c, n * period, n * insns);
                    s->skipped += (uint32_t)n;
                }
                s->idle_cycles = c->cycles;
                s->idle_insns = c->instructions;
                s->idle_period = period;
                s->idle_entries = c->entries;
            } else if (period > 8192u || s->idle_effects != s->effects || s->idle_entries != c->entries ||
                       (s->idle_period && period >= s->idle_period)) {
                /* No repeat within a long pass, or the outside touched:
                 * a new snapshot here. A mismatch sooner is the inside of
                 * a pass, and the snapshot stands. */
                memcpy(s->idle_rf, c->rf, sizeof c->rf);
                memcpy(s->idle_regs, r, sizeof r);
                s->idle_cycles = c->cycles;
                s->idle_insns = c->instructions;
                s->idle_effects = s->effects;
                s->idle_entries = c->entries;
            }
        } else if (c->cycles - s->idle_cycles > 16384u) {
            /* Not back in a while: watch where it is now. */
            s->idle_pc = c->pc;
            s->idle_cycles = c->cycles - 16384u;   /* snapshot at the next visit */
            s->idle_effects = s->effects - 1u;
            continue;
        }
        tms7000_step(c, rom);
    }
}

#define SSC_AHEAD 64u   /* samples the SP0256 may run ahead, LRQ low */

void OS9_HOT1(ssc_run)(ssc_t *s, const uint8_t *rom, const uint8_t *al2, uint64_t now) {
    s->n_pcm = 0;
    s->al2_now = al2;
    uint64_t until = now / SSC_TICKS_PER_CYCLE;
    while (s->cpu.cycles < until) {
        if (s->exact) {
            /* Every sample in turn, the 7040 to each (the tests' control). */
            uint64_t to = s->sp_next < now ? s->sp_next : now;
            uint64_t u = to / SSC_TICKS_PER_CYCLE;
            if (s->cpu.cycles < u) tms7000_run(&s->cpu, rom, u);
            if (s->sp_next <= now) sp_catch_up(s, s->sp_next);
            else break;
            continue;
        }
        if (s->sp.lrq) {
            /* LRQ high moves nothing the 7040 sees until the 7040 loads
             * an allophone: the 7040 alone, the SP0256 caught up before it
             * is touched (stop, at a load). */
            run_quiet(s, rom, until);
            continue;
        }
        /* LRQ low: only the sequencer taking the allophone raises it. The
         * SP0256 ahead to that, or SSC_AHEAD samples, or now; then the
         * 7040 to the same moment, and INT1 then. */
        uint64_t limit = now;
        uint64_t ahead = s->sp_next + (uint64_t)SSC_AHEAD * SSC_SP_TICKS_NUM / SSC_SP_TICKS_DEN;
        if (ahead < limit) limit = ahead;
        uint64_t rise = UINT64_MAX;
        while (s->sp_next <= limit) {
            /* The sample that raises LRQ is taken back, and taken again
             * once the 7040 has come to it: before it, a load the 7040
             * writes finds LRQ low and is dropped, as the chip drops it. */
            static sp0256_t before;
            before = s->sp;
            uint64_t at = s->sp_next;
            uint32_t frac = s->sp_frac;
            int16_t v = sp0256_sample(&s->sp, al2);
            sp_schedule(s);
            if (s->sp.lrq) {
                s->sp = before;
                s->sp_next = at;
                s->sp_frac = frac;
                rise = at;
                break;
            }
            put_pcm(s, ssc_mix(v));
        }
        uint64_t to = rise != UINT64_MAX ? rise : (limit < now ? limit : now);
        uint64_t u = to / SSC_TICKS_PER_CYCLE;
        /* A load written now is dropped (LRQ low) but stops the run: on to
         * the mark regardless. */
        while (s->cpu.cycles < u) run_quiet(s, rom, u);
        if (rise != UINT64_MAX) sp_catch_up(s, rise);   /* LRQ onto INT1 with it */
        else tms7000_set_line(&s->cpu, TMS7000_INT1, s->sp.lrq);
        if (rise == UINT64_MAX && s->sp_next > now) {
            while (s->cpu.cycles < until) run_quiet(s, rom, until);
            break;
        }
    }
    sp_catch_up(s, now);
    s->al2_now = NULL;
}

void ssc_init(ssc_t *s, const uint8_t rom[TMS7000_ROM_SIZE]) {
    memset(s, 0, sizeof *s);
    sp0256_reset(&s->sp);
    tms7000_init(&s->cpu);
    tms7000_set_line(&s->cpu, TMS7000_INT1, s->sp.lrq);
    tms7000_reset(&s->cpu, rom);
}

void ssc_reset(ssc_t *s, const uint8_t rom[TMS7000_ROM_SIZE]) {
    sp0256_reset(&s->sp);
    tms7000_set_line(&s->cpu, TMS7000_INT1, s->sp.lrq);
    tms7000_set_line(&s->cpu, TMS7000_INT3, false);
    /* The 7040's reset leaves its ports undriven, which the board reads as low,
     * ALD* too: nothing on port D for the SP0256 to take as an allophone. */
    s->portd = 0xFFu;
    tms7000_reset(&s->cpu, rom);
    s->busy = false;
}

uint8_t ssc_status(const ssc_t *s) {
    uint8_t v = 0xFFu;
    if (s->busy) v &= (uint8_t)~SSC_ST_BUSY;
    if (!s->sp.sby) v &= (uint8_t)~SSC_ST_SPEAK;
    return v;
}

void ssc_write(ssc_t *s, uint8_t v) {
    s->porta = v;
    s->busy = true;
    tms7000_set_line(&s->cpu, TMS7000_INT3, true);
}
