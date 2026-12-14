/* test_sb_keys.c — reading key events from the stock keyboard firmware and
 * from PKB2, over a model of each (HW §6.1). */
#include "test_util.h"

#include <string.h>

#include "sb_keys.h"

typedef struct {
    bool     pkb2;
    uint8_t  ver;            /* VER's second byte                          */
    const char *sig;         /* what SIG says                              */
    bool     sticky;         /* a short read leaves a byte for the next one */
    int      fail_at;        /* this transaction fails; -1 for none        */
    uint8_t  fifo[64][2];
    unsigned head, tail;
    /* what the host did */
    unsigned transactions;
    unsigned bytes;          /* read, not counting addresses               */
    unsigned overrun;        /* reads past the end of a reply              */
    uint8_t  left;
    bool     has_left;
} fw_t;

static void fw_init(fw_t *f, bool pkb2) {
    memset(f, 0, sizeof(*f));
    f->pkb2    = pkb2;
    f->ver     = pkb2 ? 0x20u : 0x00u;
    f->sig     = "PKB2";
    f->fail_at = -1;
}

static void fw_key(fw_t *f, uint8_t state, uint8_t code) {
    f->fifo[f->head][0]   = state;
    f->fifo[f->head++][1] = code;
}

static void fw_count_up(fw_t *f, unsigned n) {
    for (unsigned i = 0; i < n; i++) fw_key(f, (uint8_t)(1u + i % 3u), (uint8_t)(0x20u + i));
}

/* The reply a select prepares, as PROTOCOL.md has it; FIF and EVT take their
 * events when selected. */
static unsigned fw_select(fw_t *f, uint8_t reg, uint8_t r[17]) {
    memset(r, 0, 17);
    if (reg == 0x01u) {
        r[1] = f->ver;
    } else if (reg == 0x09u) {
        if (f->tail != f->head) memcpy(r, f->fifo[f->tail++], 2);
    } else if (f->pkb2 && reg == 0x11u) {
        while (r[0] < 8u && f->tail != f->head) {
            memcpy(&r[1u + 2u * r[0]], f->fifo[f->tail++], 2);
            r[0]++;
        }
        return 17u;
    } else if (f->pkb2 && reg == 0x12u) {
        memcpy(r, f->sig, 4);
        return 4u;
    }
    return 2u;
}

static bool fw_begin(fw_t *f) {
    return (int)f->transactions++ != f->fail_at;
}

/* Byte `i` of the reply, behind any byte an earlier read left. */
static uint8_t fw_byte(fw_t *f, const uint8_t *r, unsigned len, unsigned i) {
    f->bytes++;
    if (f->has_left) {
        if (i == 0u) return f->left;
        i--;
    }
    if (i >= len) { f->overrun++; return 0xFFu; }
    return r[i];
}

static void fw_end(fw_t *f, const uint8_t *r, unsigned len, unsigned taken) {
    f->has_left = f->sticky && taken < len;
    if (f->has_left) f->left = r[taken];
}

static bool m_read(void *ctx, uint8_t reg, uint8_t *dst, unsigned n) {
    fw_t *f = ctx;
    uint8_t r[17];
    if (!fw_begin(f)) return false;
    unsigned len = fw_select(f, reg, r);
    for (unsigned i = 0; i < n; i++) dst[i] = fw_byte(f, r, len, i);
    fw_end(f, r, len, n);
    return true;
}

static int m_read_counted(void *ctx, uint8_t reg, uint8_t *dst, unsigned max) {
    fw_t *f = ctx;
    uint8_t r[17];
    if (!fw_begin(f)) return -1;
    unsigned len = fw_select(f, reg, r);
    unsigned n = fw_byte(f, r, len, 0);
    if (n > max) return -1;
    unsigned want = n ? 2u * n : 1u;
    for (unsigned i = 0; i < want; i++) {
        uint8_t b = fw_byte(f, r, len, i + 1u);
        if (n) dst[i] = b;
    }
    fw_end(f, r, len, want + 1u);
    return (int)n;
}

static sbk_bus_t bus_of(fw_t *f) {
    sbk_bus_t b = { m_read, m_read_counted, f };
    return b;
}

static int test_detect(void) {
    fw_t f;
    sbk_bus_t b = bus_of(&f);

    fw_init(&f, true);
    fw_count_up(&f, 5);
    CHECK(sbk_can_batch(&b), "PKB2 not found");
    CHECK(f.tail == 0u, "looking took %u events", f.tail);
    unsigned steps = f.transactions;

    fw_init(&f, false);
    CHECK(!sbk_can_batch(&b), "the stock firmware taken for PKB2");
    CHECK(f.overrun == 0u, "read %u bytes past a stock reply", f.overrun);

    /* Says 0x20 as PKB2 does, but has no signature. */
    fw_init(&f, false);
    f.ver = 0x20u;
    CHECK(!sbk_can_batch(&b), "a version alone taken for PKB2");

    fw_init(&f, true);
    f.sig = "PKB3";
    CHECK(!sbk_can_batch(&b), "another signature taken for PKB2");

    /* A later version keeps its own rules until it is looked at. */
    fw_init(&f, true);
    f.ver = 0x30u;
    CHECK(!sbk_can_batch(&b), "an unknown version taken for PKB2");

    /* Goes wrong after a read that stops short: read it the plain way. */
    fw_init(&f, true);
    f.sticky = true;
    CHECK(!sbk_can_batch(&b), "batches used where a short read spoils the next");

    for (unsigned i = 0; i < steps; i++) {
        fw_init(&f, true);
        f.fail_at = (int)i;
        CHECK(!sbk_can_batch(&b), "found PKB2 though transaction %u failed", i);
    }
    return 0;
}

static int test_drain(void) {
    for (unsigned batch = 0; batch < 2u; batch++) {
        for (unsigned n = 0; n <= 31u; n++) {
            fw_t f;
            sbk_bus_t b = bus_of(&f);
            uint8_t ev[SBK_DRAIN_MAX + 1u][2];
            memset(ev, 0xEE, sizeof(ev));
            fw_init(&f, true);
            fw_count_up(&f, n);

            unsigned got = sbk_drain(&b, batch != 0u, ev);
            CHECK(got == n, "batch=%u: %u of %u events", batch, got, n);
            CHECK(memcmp(ev, f.fifo, 2u * n) == 0, "batch=%u n=%u: events differ", batch, n);
            CHECK(ev[SBK_DRAIN_MAX][0] == 0xEEu, "wrote past the end");

            /* The point of it: one transaction for up to seven events, where
             * there is one for each event and one more to find the end. */
            unsigned want = batch ? n / 8u + 1u : n + 1u;
            CHECK(f.transactions == want, "batch=%u n=%u: %u transactions, not %u",
                  batch, n, f.transactions, want);
            if (batch && n < 8u) {
                unsigned bytes = n ? 1u + 2u * n : 2u;
                CHECK(f.bytes == bytes, "n=%u: read %u bytes, not %u", n, f.bytes, bytes);
            }
        }
    }
    return 0;
}

static int test_errors(void) {
    for (unsigned batch = 0; batch < 2u; batch++) {
        fw_t f;
        sbk_bus_t b = bus_of(&f);
        uint8_t ev[SBK_DRAIN_MAX][2];
        fw_init(&f, true);
        fw_count_up(&f, 20);
        f.fail_at = 1;
        unsigned per = batch ? 8u : 1u;
        CHECK(sbk_drain(&b, batch != 0u, ev) == per, "batch=%u: wrong count on an error", batch);
        CHECK(f.transactions == 2u, "batch=%u: went on after an error", batch);
        CHECK(sbk_drain(&b, batch != 0u, ev) == 20u - per, "batch=%u: the rest lost", batch);
    }
    return 0;
}

int main(void) {
    if (test_detect()) return 1;
    if (test_drain()) return 1;
    if (test_errors()) return 1;
    TEST_DONE();
}
