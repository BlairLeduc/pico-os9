/* kbd.h — lock-free SPSC ring of southbridge key events (Core 1 -> Core 0). */
#ifndef PICO_OS9_KBD_H
#define PICO_OS9_KBD_H

#include <stdbool.h>
#include <stdint.h>

/* Southbridge key event states (HW §6.1). */
#define KBD_STATE_PRESS   1u
#define KBD_STATE_HOLD    2u
#define KBD_STATE_RELEASE 3u

/* Core 1, before the first poll: see whether the keyboard firmware gives its
 * events in batches (PKB2), and say so. Until then they are read one by one. */
bool     kbd_init(void);

/* Core 1: drain southbridge FIFO into SPSC ring. Returns events read. */
unsigned kbd_poll(void);

/* Core 0: pop one key event if available. */
bool     kbd_pop(uint8_t *state, uint8_t *code);

uint32_t kbd_overflows(void);

/* Events read since boot, and the longest poll but the first. */
uint32_t kbd_events(void);
uint32_t kbd_longest_poll_us(void);

#endif /* PICO_OS9_KBD_H */
