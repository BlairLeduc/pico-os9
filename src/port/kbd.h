/* kbd.h — lock-free SPSC ring of southbridge key events (Core 1 -> Core 0). */
#ifndef PICO_OS9_KBD_H
#define PICO_OS9_KBD_H

#include <stdbool.h>
#include <stdint.h>

/* Southbridge key event states (HW §6.1). */
#define KBD_STATE_PRESS   1u
#define KBD_STATE_HOLD    2u
#define KBD_STATE_RELEASE 3u

/* Core 1: drain southbridge FIFO into SPSC ring. Returns events read. */
unsigned kbd_poll(void);

/* Core 0: pop one key event if available. */
bool     kbd_pop(uint8_t *state, uint8_t *code);

uint32_t kbd_overflows(void);

#endif /* PICO_OS9_KBD_H */
