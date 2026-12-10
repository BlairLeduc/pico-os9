/* kbd.c — southbridge key event SPSC ring (carried from pico-coco3). */

#include "kbd.h"

#include "hardware/sync.h"

#include "config.h"
#include "southbridge.h"

#define SB_FIFO_DEPTH 31u

#define RING OS9_KEY_RING
_Static_assert(RING >= 32u && (RING & (RING - 1u)) == 0,
               "OS9_KEY_RING must hold a full FIFO and be a power of two");

static uint16_t          s_ring[RING];
static volatile uint32_t s_head;       /* Core 1 only */
static volatile uint32_t s_tail;       /* Core 0 only */
static volatile uint32_t s_overflows;

unsigned kbd_poll(void) {
    unsigned n = 0;
    for (; n < SB_FIFO_DEPTH; n++) {
        uint8_t r[2];
        if (sb_read(SB_REG_FIF, r) != SB_OK) break;
        if (r[0] == 0 && r[1] == 0) break;

        uint32_t head = s_head;
        if (head - s_tail >= RING) {
            s_overflows++;
            continue;
        }
        s_ring[head & (RING - 1u)] = (uint16_t)((uint16_t)r[0] << 8 | r[1]);
        __dmb();
        s_head = head + 1u;
    }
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
