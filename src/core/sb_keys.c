/* sb_keys.c — reading key events from the keyboard firmware (HW §6.1). */

#include "sb_keys.h"

#include <string.h>

bool sbk_can_batch(const sbk_bus_t *bus) {
    uint8_t r[4];

    if (!bus->read(bus->ctx, SBK_REG_VER, r, 2u)) return false;
    if (r[0] != 0u || r[1] != SBK_VER_PKB2) return false;
    if (!bus->read(bus->ctx, SBK_REG_SIG, r, 4u)) return false;
    if (memcmp(r, "PKB2", 4) != 0) return false;

    /* Stop short of the signature's end, as a batch does. A byte left behind
     * in the firmware's I2C would come out at the front of the next reply. */
    if (!bus->read(bus->ctx, SBK_REG_SIG, r, 2u)) return false;
    if (r[0] != 'P' || r[1] != 'K') return false;
    if (!bus->read(bus->ctx, SBK_REG_VER, r, 2u)) return false;
    return r[0] == 0u && r[1] == SBK_VER_PKB2;
}

unsigned sbk_drain(const sbk_bus_t *bus, bool batch,
                   uint8_t ev[SBK_DRAIN_MAX][2]) {
    _Static_assert(SBK_DRAIN_MAX % SBK_EVT_MAX == 0u, "a batch must always fit");
    unsigned n = 0;

    while (n < SBK_DRAIN_MAX) {
        if (batch) {
            int got = bus->read_counted(bus->ctx, SBK_REG_EVT, ev[n], SBK_EVT_MAX);
            if (got < 0) break;
            n += (unsigned)got;
            if ((unsigned)got < SBK_EVT_MAX) break;   /* that was all of them */
        } else {
            if (!bus->read(bus->ctx, SBK_REG_FIF, ev[n], 2u)) break;
            if (ev[n][0] == 0u && ev[n][1] == 0u) break;
            n++;
        }
    }
    return n;
}
