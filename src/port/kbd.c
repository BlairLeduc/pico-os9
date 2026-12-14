/* kbd.c — southbridge key event SPSC ring (carried from pico-coco3). */

#include "kbd.h"

#include <stddef.h>

#include "hardware/sync.h"
#include "pico/time.h"

#include "config.h"
#include "sb_keys.h"
#include "southbridge.h"

#define RING OS9_KEY_RING
_Static_assert(RING >= SBK_DRAIN_MAX && (RING & (RING - 1u)) == 0,
               "OS9_KEY_RING must hold a full FIFO and be a power of two");

static uint16_t          s_ring[RING];
static volatile uint32_t s_head;       /* Core 1 only */
static volatile uint32_t s_tail;       /* Core 0 only */
static volatile uint32_t s_overflows;
static volatile uint32_t s_events;
static volatile uint32_t s_longest_us;
static bool              s_batch;      /* Core 1 only */
static bool              s_polled;     /* Core 1 only */

static bool bus_read(void *ctx, uint8_t reg, uint8_t *dst, unsigned n) {
    (void)ctx;
    return sb_read_n(reg, dst, n) == SB_OK;
}

static int bus_read_counted(void *ctx, uint8_t reg, uint8_t *dst, unsigned max) {
    (void)ctx;
    unsigned n;
    return sb_read_counted(reg, dst, max, &n) == SB_OK ? (int)n : -1;
}

static const sbk_bus_t s_bus = { bus_read, bus_read_counted, NULL };

bool kbd_init(void) {
    s_batch = sbk_can_batch(&s_bus);
    return s_batch;
}

unsigned kbd_poll(void) {
    uint8_t  ev[SBK_DRAIN_MAX][2];
    uint32_t t0 = time_us_32();
    unsigned n  = sbk_drain(&s_bus, s_batch, ev);
    uint32_t us = time_us_32() - t0;

    if (s_polled && us > s_longest_us) s_longest_us = us;
    s_polled = true;                /* the first takes what waited for boot */
    for (unsigned i = 0; i < n; i++) {
        uint32_t head = s_head;
        if (head - s_tail >= RING) {
            s_overflows++;
            continue;
        }
        s_ring[head & (RING - 1u)] = (uint16_t)((uint16_t)ev[i][0] << 8 | ev[i][1]);
        __dmb();
        s_head = head + 1u;
    }
    s_events += n;
    return n;
}

bool kbd_pop(uint8_t *state, uint8_t *code) {
    uint32_t tail = s_tail;
    if (tail == s_head) return false;
    __dmb();
    uint16_t e = s_ring[tail & (RING - 1u)];
    __dmb();
    s_tail = tail + 1u;
    *state = (uint8_t)(e >> 8);
    *code  = (uint8_t)e;
    return true;
}

uint32_t kbd_overflows(void) {
    return s_overflows;
}

uint32_t kbd_events(void) {
    return s_events;
}

uint32_t kbd_longest_poll_us(void) {
    return s_longest_us;
}
