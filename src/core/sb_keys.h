/* sb_keys.h — how to read key events from the PicoCalc's keyboard firmware
 * (HW §6.1). Pure C11: the bus is two callbacks, so it runs on the host.
 *
 * The stock firmware gives one event for each read of FIF (0x09). PKB2
 * (github.com/BlairLeduc/picocalc-pkb2) also has EVT (0x11): a count, then up
 * to eight events, zero-filled to 17 bytes. All 17 take longer at 10 kHz than
 * three reads of FIF, so only the count and its events are read.
 */
#ifndef PICO_OS9_SB_KEYS_H
#define PICO_OS9_SB_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#define SBK_REG_VER    0x01u
#define SBK_REG_FIF    0x09u
#define SBK_REG_EVT    0x11u
#define SBK_REG_SIG    0x12u

#define SBK_VER_PKB2   0x20u   /* VER's second byte; the stock one says 0x00 */
#define SBK_EVT_MAX    8u
#define SBK_DRAIN_MAX  32u     /* whole batches, and the firmware's FIFO of 31 */

typedef struct {
    /* Select `reg` and read `n` bytes. False on any bus error. */
    bool (*read)(void *ctx, uint8_t reg, uint8_t *dst, unsigned n);
    /* Select `reg`, read a count, then `2 * count` bytes into `dst` and stop.
     * Returns the count, or -1 on a bus error or a count above `max`. */
    int  (*read_counted)(void *ctx, uint8_t reg, uint8_t *dst, unsigned max);
    void *ctx;
} sbk_bus_t;

/* True when the firmware is PKB2 and is right after a read that stops short.
 * Loses no key events, and reads nothing longer than two bytes from a stock
 * firmware, which has no more to give. */
bool sbk_can_batch(const sbk_bus_t *bus);

/* Read the events waiting, oldest first, as `[state, code]` pairs, at most
 * SBK_DRAIN_MAX of them. Returns how many. */
unsigned sbk_drain(const sbk_bus_t *bus, bool batch,
                   uint8_t ev[SBK_DRAIN_MAX][2]);

#endif /* PICO_OS9_SB_KEYS_H */
