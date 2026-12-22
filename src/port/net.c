/* net.c — the Plus 2 W's radio and lwIP, on Core 1 (design.md §7 M11). */
#include "net.h"

#include <stdio.h>
#include <string.h>

net_status_t g_net;

void net_describe(char *out, size_t cap) {
    static const char *const text[] = {
        [NET_BAD_INI]  = "wifi.ini is wrong (see the log)",
        [NET_NO_RADIO] = "the radio did not start",
        [NET_JOINING]  = "joining",
        [NET_NO_IP]    = "joined, no address yet",
        [NET_NOT_FOUND] = "network not found",
        [NET_BAD_PASS] = "wrong password",
        [NET_FAILED]   = "could not join",
        [NET_LOST]     = "connection lost",
    };
    uint32_t st = g_net.state, ip = g_net.ip;
    if (st == NET_OFF) {
        snprintf(out, cap, "%s", "");
    } else if (st == NET_UP) {
        snprintf(out, cap, "Wi-Fi: %u.%u.%u.%u %lddBm", (unsigned)(ip & 0xFFu),
                 (unsigned)((ip >> 8) & 0xFFu), (unsigned)((ip >> 16) & 0xFFu),
                 (unsigned)(ip >> 24), (long)g_net.rssi);
    } else {
        snprintf(out, cap, "Wi-Fi: %s", text[st]);
    }
}

#if PICO_OS9_WIFI

#include "hardware/clocks.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "pico/async_context_poll.h"
#include "pico/cyw43_arch.h"
#include "pico/cyw43_driver.h"
#include "lwip/dns.h"
#include "lwip/tcp.h"

#include "log.h"
#include "os9_wifi.h"
#include "sd_blk.h"

#define RADIO_BUS_HZ   37500000u /* the SDK's own at 150 MHz: PIO at twice this */
#define CHECK_US       250000u
#define RSSI_US        10000000u
#define JOIN_LIMIT_US  30000000u /* to an address, or start again */
#define RETRY_MIN_US   5000000u
#define RETRY_MAX_US   60000000u

static os9_wifi_cfg_t s_cfg;
static bool           s_on;       /* the radio runs */
static bool           s_trying;   /* a join is under way, or worked */
static uint64_t       s_next_check, s_next_rssi, s_join_start, s_retry_at;
static uint32_t       s_retry_us;

/* ---- The SDK's polled context, less its sleeps -------------------------
 *
 * It waits in sleep_until() and a semaphore's timeout, whose alarms fire on Core 0
 * (HW §9.7). The driver waits only while it starts the radio or asks it something. */

static async_context_poll_t s_ctx;
static async_context_type_t s_ctx_type;

static void ctx_wait_until(async_context_t *self, absolute_time_t until) {
    (void)self;
    busy_wait_until(until);
}

static void ctx_wait_for_work_until(async_context_t *self, absolute_time_t until) {
    absolute_time_t end = absolute_time_min(self->next_time, until);
    while (!sem_try_acquire(&((async_context_poll_t *)self)->sem) && !time_reached(end)) {
        tight_loop_contents();
    }
}

/* ---- Load, for measuring (-DPICO_OS9_NET_TEST=ON) ----------------------
 *
 * Port 9 discards what it is sent, and port 19 sends as fast as it can. */

#if PICO_OS9_NET_TEST
static uint8_t s_junk[TCP_MSS];

static void test_send(struct tcp_pcb *pcb) {
    while (tcp_sndbuf(pcb) >= sizeof(s_junk) &&
           tcp_write(pcb, s_junk, sizeof(s_junk), 0u) == ERR_OK) {
        g_net.test_tx += sizeof(s_junk);
    }
    (void)tcp_output(pcb);
}

static err_t test_sent(void *arg, struct tcp_pcb *pcb, u16_t len) {
    (void)arg; (void)len;
    test_send(pcb);
    return ERR_OK;
}

static err_t test_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg; (void)err;
    if (p == NULL) {
        tcp_sent(pcb, NULL);
        if (tcp_close(pcb) != ERR_OK) {
            tcp_abort(pcb);
            return ERR_ABRT;
        }
        return ERR_OK;
    }
    g_net.test_rx += p->tot_len;
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static err_t test_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    if (err != ERR_OK || pcb == NULL) return ERR_VAL;
    tcp_recv(pcb, test_recv);
    if (arg != NULL) {
        tcp_sent(pcb, test_sent);
        test_send(pcb);
    }
    return ERR_OK;
}

static void test_listen(void) {
    static const u16_t ports[] = { 9u, 19u };
    for (unsigned i = 0; i < 2u; i++) {
        struct tcp_pcb *pcb = tcp_new();
        if (pcb == NULL || tcp_bind(pcb, IP_ANY_TYPE, ports[i]) != ERR_OK) continue;
        pcb = tcp_listen(pcb);
        tcp_arg(pcb, i == 1u ? s_junk : NULL);
        tcp_accept(pcb, test_accept);
    }
    log_core1("net: TEST BUILD: port 9 discards, port 19 sends\n");
}
#endif

/* ---- /N's channels ------------------------------------------------------
 *
 * Core 0 asks with `want`, and Core 1 answers with `state`: a connection is begun only
 * where both are at rest. The rings have one writer and one reader each. */

#define RX_RING        2048u
#define TX_RING        1024u
_Static_assert(RX_RING == TCP_WND, "what the window lets in must fit");
_Static_assert((RX_RING & (RX_RING - 1u)) == 0u && (TX_RING & (TX_RING - 1u)) == 0u,
               "rings are powers of 2");

#define CONNECT_US     20000000u /* the name and the connection */
#define LINGER_US      5000000u  /* after a close, for what was written before it */
#define SHUT_US        2000000u  /* and then for the other end to close too */
#define KEEP_IDLE_MS   30000u    /* then a silent host is asked, and in a minute is gone */
#define KEEP_INTVL_MS  5000u
#define KEEP_CNT       6u
#define CALLER_US      30000000u /* then nobody is going to join this caller */

typedef struct {
    volatile uint32_t want;     /* Core 0's */
    volatile uint32_t state;    /* Core 1's: os9_net_status_t */
    char              host[OS9_NET_HOST_MAX + 1u];
    uint16_t          port;
    volatile uint32_t rx_head, rx_tail, tx_head, tx_tail;
    uint8_t           rx[RX_RING];
    uint8_t           tx[TX_RING];
    /* Core 1 alone. */
    struct tcp_pcb   *pcb;
    uint32_t          rx_acked; /* the window is open again up to here */
    uint32_t          turn;     /* a name looked up for an earlier connect is not this one's */
    uint64_t          deadline;
    bool              closing;
    bool              shut;     /* our end is closed, and the other's is awaited */
    /* Its listens, apart from its connection. Core 0's: */
    uint16_t          number;   /* the caller to join; 0: connect to `host` */
    volatile uint32_t listens;  /* 0: they are to end */
    uint16_t          listen_port;
    volatile uint32_t asked;
    bool              waiting;
    /* Core 1's: */
    volatile uint32_t answered; /* `asked`, once that listen has its answer */
    volatile uint32_t held;     /* listens there are */
    uint32_t          answer;   /* os9_net_status_t */
} net_chan_t;

/* Core 1's alone. */
typedef struct {
    struct tcp_pcb *pcb;
    uint16_t        port;
    uint8_t         ch;
} net_listen_t;

/* A caller nobody has joined. lwIP keeps the first of what it sent. */
typedef struct {
    volatile uint32_t number; /* 0: none. Written last, and cleared first */
    volatile uint32_t kill;   /* Core 0's: the number to hang up on */
    uint16_t          port;
    uint8_t           ch;
    char              from[16];
    struct tcp_pcb   *pcb;    /* Core 1 alone, and the next */
    uint64_t          deadline;
} net_caller_t;

static net_chan_t s_chan[OS9_NET_CHANS];
static net_listen_t s_listen[OS9_NET_LISTENS];
static net_caller_t s_caller[OS9_NET_CALLERS];
static uint32_t     s_last_number;
static bool       s_awake; /* the radio's power saving is off */

/* Core 0. */

static void ch_begin(net_chan_t *c) {
    c->rx_head = c->rx_tail = c->tx_head = c->tx_tail = 0u;
    __dmb();
    c->want = 1u;
}

static void ch_connect(void *ctx, unsigned ch, const char *host, uint16_t port) {
    net_chan_t *c = &s_chan[ch];
    (void)ctx;
    snprintf(c->host, sizeof(c->host), "%s", host);
    c->port   = port;
    c->number = 0u;
    ch_begin(c);
}

static void ch_join(void *ctx, unsigned ch, uint16_t number) {
    (void)ctx;
    s_chan[ch].number = number;
    s_chan[ch].host[0] = '\0';
    ch_begin(&s_chan[ch]);
}

static os9_net_status_t ch_status(void *ctx, unsigned ch) {
    net_chan_t *c  = &s_chan[ch];
    uint32_t    st = c->state;
    (void)ctx;
    __dmb();
    if (st == OS9_NET_IDLE) {
        bool answered = c->answered == c->asked;
        __dmb();
        bool ending = !answered || (c->listens == 0u && c->held != 0u);
        return (c->want != 0u || ending) ? OS9_NET_BUSY : OS9_NET_IDLE;
    }
    return c->want != 0u ? (os9_net_status_t)st : OS9_NET_BUSY;
}

static size_t ch_room(void *ctx, unsigned ch) {
    (void)ctx;
    return TX_RING - (s_chan[ch].tx_head - s_chan[ch].tx_tail);
}

static void ch_send(void *ctx, unsigned ch, uint8_t b) {
    net_chan_t *c = &s_chan[ch];
    (void)ctx;
    c->tx[c->tx_head & (TX_RING - 1u)] = b;
    __dmb();
    c->tx_head = c->tx_head + 1u;
}

static size_t ch_recv(void *ctx, unsigned ch, uint8_t *buf, size_t cap) {
    net_chan_t *c = &s_chan[ch];
    uint32_t    t = c->rx_tail, h = c->rx_head;
    size_t      n = 0u;
    (void)ctx;
    __dmb();
    while (n < cap && t != h) buf[n++] = c->rx[t++ & (RX_RING - 1u)];
    __dmb();
    c->rx_tail = t;
    return n;
}

static void ch_close(void *ctx, unsigned ch) {
    (void)ctx;
    __dmb();
    s_chan[ch].want    = 0u;
    s_chan[ch].listens = 0u;
    s_chan[ch].waiting = false;
}

static os9_net_status_t ch_listen(void *ctx, unsigned ch, uint16_t port) {
    net_chan_t *c = &s_chan[ch];
    (void)ctx;
    if (!c->waiting) {
        c->waiting     = true;
        c->listens     = 1u;
        c->listen_port = port;
        __dmb();
        c->asked = c->asked + 1u;
        return OS9_NET_BUSY;
    }
    if (c->answered != c->asked) return OS9_NET_BUSY;
    __dmb();
    c->waiting = false;
    return (os9_net_status_t)c->answer;
}

static bool ch_caller(void *ctx, unsigned ch, unsigned slot, os9_net_caller_t *out) {
    const net_caller_t *w = &s_caller[slot];
    uint32_t            n = w->number;
    (void)ctx;
    __dmb();
    if (n == 0u || n == w->kill || w->ch != ch) return false;
    out->number = (uint16_t)n;
    out->port   = w->port;
    memcpy(out->from, w->from, sizeof(out->from));
    __dmb();
    return w->number == n; /* or it is another's by now */
}

static bool ch_kill(void *ctx, uint16_t number) {
    (void)ctx;
    for (unsigned i = 0; number != 0u && i < OS9_NET_CALLERS; i++) {
        if (s_caller[i].number != number || s_caller[i].kill == number) continue;
        s_caller[i].kill = number;
        return true;
    }
    return false;
}

os9_net_ops_t net_ops(void) {
    return (os9_net_ops_t){ NULL, ch_connect, ch_status, ch_room, ch_send, ch_recv, ch_close,
                            ch_listen, ch_caller, ch_join, ch_kill };
}

/* Core 1. */

static void chan_state(net_chan_t *c, os9_net_status_t st) {
    __dmb(); /* after the bytes that came before it */
    c->state = (uint32_t)st;
}

static void chan_drop(net_chan_t *c, bool politely) {
    struct tcp_pcb *pcb = c->pcb;
    c->pcb = NULL;
    c->turn++;
    if (pcb == NULL) return;
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_err(pcb, NULL);
    if (!politely || tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
}

static err_t chan_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    net_chan_t *c = arg;
    (void)err;
    if (p == NULL) {
        chan_state(c, OS9_NET_CLOSED); /* it may still be sent to */
        if (c->shut) { /* both ends are: lwIP finishes it alone */
            tcp_arg(pcb, NULL);
            tcp_recv(pcb, NULL);
            tcp_err(pcb, NULL);
            c->pcb = NULL;
        }
        return ERR_OK;
    }
    if (c->want == 0u) {
        tcp_recved(pcb, p->tot_len);
        pbuf_free(p);
        return ERR_OK;
    }
    uint32_t h = c->rx_head;
    if (p->tot_len > RX_RING - (h - c->rx_tail)) return ERR_MEM; /* lwIP keeps it and asks again */
    for (const struct pbuf *q = p; q != NULL; q = q->next) {
        const uint8_t *b = q->payload;
        for (uint32_t i = 0; i < q->len; i++) c->rx[h++ & (RX_RING - 1u)] = b[i];
    }
    __dmb();
    c->rx_head = h;
    g_net.tcp_rx += p->tot_len;
    pbuf_free(p);
    return ERR_OK;
}

static void chan_err(void *arg, err_t err) {
    net_chan_t *c = arg;
    c->pcb = NULL; /* lwIP has freed it */
    if (c->state != OS9_NET_BUSY) chan_state(c, OS9_NET_CLOSED);
    else chan_state(c, err == ERR_RST ? OS9_NET_REFUSED : OS9_NET_TIMEOUT);
}

static err_t chan_connected(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)pcb; (void)err;
    chan_state(arg, OS9_NET_OPEN);
    return ERR_OK;
}

static void chan_keepalive(struct tcp_pcb *pcb) {
    ip_set_option(pcb, SOF_KEEPALIVE);
    pcb->keep_idle  = KEEP_IDLE_MS;
    pcb->keep_intvl = KEEP_INTVL_MS;
    pcb->keep_cnt   = KEEP_CNT;
}

static void chan_dial(net_chan_t *c, const ip_addr_t *ip) {
    struct tcp_pcb *pcb = tcp_new();
    if (pcb == NULL) {
        chan_state(c, OS9_NET_NO_NET);
        return;
    }
    c->pcb = pcb;
    tcp_arg(pcb, c);
    tcp_recv(pcb, chan_recv);
    tcp_err(pcb, chan_err);
    tcp_nagle_disable(pcb); /* a key goes at once */
    chan_keepalive(pcb);
    if (tcp_connect(pcb, ip, c->port, chan_connected) != ERR_OK) {
        chan_drop(c, false);
        chan_state(c, OS9_NET_NO_NET);
    }
}

static void chan_named(const char *name, const ip_addr_t *ip, void *arg) {
    uint32_t    id = (uint32_t)(uintptr_t)arg;
    net_chan_t *c  = &s_chan[id % OS9_NET_CHANS];
    (void)name;
    if (c->turn != id / OS9_NET_CHANS || c->state != OS9_NET_BUSY || c->pcb != NULL) return;
    if (ip == NULL) chan_state(c, OS9_NET_NO_HOST);
    else            chan_dial(c, ip);
}

/* ---- Callers ---- */

/* The caller's connection, which is no longer the slot's. */
static struct tcp_pcb *caller_take(net_caller_t *w) {
    struct tcp_pcb *pcb = w->pcb;
    w->pcb    = NULL;
    w->number = 0u;
    __dmb();
    if (pcb != NULL) {
        tcp_arg(pcb, NULL);
        tcp_recv(pcb, NULL);
        tcp_err(pcb, NULL);
    }
    return pcb;
}

static err_t caller_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)err;
    if (p != NULL) return ERR_MEM; /* lwIP keeps it, for who joins */
    (void)caller_take(arg);        /* gone before anyone did */
    if (tcp_close(pcb) == ERR_OK) return ERR_OK;
    tcp_abort(pcb);
    return ERR_ABRT;
}

static void caller_err(void *arg, err_t err) {
    net_caller_t *w = arg;
    (void)err;
    w->pcb    = NULL;
    w->number = 0u;
}

static err_t caller_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    const net_listen_t *l = arg;
    net_caller_t       *w = NULL;
    if (err != ERR_OK || pcb == NULL) return ERR_VAL;
    for (unsigned i = 0; i < OS9_NET_CALLERS && w == NULL; i++) {
        if (s_caller[i].number == 0u) w = &s_caller[i];
    }
    if (w == NULL) return ERR_MEM; /* lwIP hangs up */
    s_last_number = s_last_number % 65534u + 1u;
    w->pcb        = pcb;
    w->port       = l->port;
    w->ch         = l->ch;
    w->deadline   = time_us_64() + CALLER_US;
    (void)ipaddr_ntoa_r(&pcb->remote_ip, w->from, (int)sizeof(w->from));
    tcp_arg(pcb, w);
    tcp_recv(pcb, caller_recv);
    tcp_err(pcb, caller_err);
    tcp_nagle_disable(pcb);
    chan_keepalive(pcb);
    __dmb();
    w->number   = s_last_number;
    g_net.calls = g_net.calls + 1u;
    return ERR_OK;
}

static bool callers_poll(uint64_t now) {
    bool worked = false;
    for (unsigned i = 0; i < OS9_NET_CALLERS; i++) {
        net_caller_t *w = &s_caller[i];
        if (w->number == 0u) continue;
        if (w->kill != w->number && now < w->deadline && g_net.state == NET_UP) continue;
        struct tcp_pcb *pcb = caller_take(w);
        if (pcb != NULL) tcp_abort(pcb);
        worked = true;
    }
    return worked;
}

static os9_net_status_t listen_begin(net_chan_t *c) {
    net_listen_t *l = NULL;
    if (!s_on) return OS9_NET_NO_NET;
    for (unsigned i = 0; i < OS9_NET_LISTENS && l == NULL; i++) {
        if (s_listen[i].pcb == NULL) l = &s_listen[i];
    }
    struct tcp_pcb *pcb = (l != NULL) ? tcp_new() : NULL;
    if (pcb == NULL) return OS9_NET_REFUSED;
    ip_set_option(pcb, SOF_REUSEADDR);
    struct tcp_pcb *lp = (tcp_bind(pcb, IP_ANY_TYPE, c->listen_port) == ERR_OK)
                             ? tcp_listen_with_backlog(pcb, OS9_NET_CALLERS) : NULL;
    if (lp == NULL) {
        tcp_abort(pcb);
        return OS9_NET_REFUSED;
    }
    l->pcb  = lp;
    l->port = c->listen_port;
    l->ch   = (uint8_t)(c - s_chan);
    tcp_arg(lp, l);
    tcp_accept(lp, caller_accept);
    c->held = c->held + 1u;
    return OS9_NET_OPEN;
}

static bool listens_poll(net_chan_t *c) {
    uint32_t asked = c->asked;
    if (c->answered != asked) {
        __dmb();
        c->answer = (uint32_t)listen_begin(c);
        __dmb();
        c->answered = asked;
        return true;
    }
    if (c->listens != 0u || c->held == 0u) return false;
    unsigned ch = (unsigned)(c - s_chan);
    for (unsigned i = 0; i < OS9_NET_LISTENS; i++) {
        if (s_listen[i].pcb == NULL || s_listen[i].ch != ch) continue;
        (void)tcp_close(s_listen[i].pcb); /* a listener's cannot fail */
        s_listen[i].pcb = NULL;
    }
    for (unsigned i = 0; i < OS9_NET_CALLERS; i++) {
        if (s_caller[i].number == 0u || s_caller[i].ch != ch) continue;
        struct tcp_pcb *pcb = caller_take(&s_caller[i]);
        if (pcb != NULL) tcp_abort(pcb);
    }
    __dmb();
    c->held = 0u;
    return true;
}

static void chan_join(net_chan_t *c) {
    for (unsigned i = 0; i < OS9_NET_CALLERS; i++) {
        net_caller_t *w = &s_caller[i];
        if (w->number != c->number || w->kill == w->number) continue;
        struct tcp_pcb *pcb = caller_take(w);
        if (pcb == NULL) break;
        c->pcb = pcb;
        tcp_arg(pcb, c);
        tcp_recv(pcb, chan_recv); /* what lwIP kept comes with its next timer, in 250 ms */
        tcp_err(pcb, chan_err);
        chan_state(c, OS9_NET_OPEN);
        return;
    }
    chan_state(c, OS9_NET_NO_CALLER);
}

static void chan_start(net_chan_t *c, uint64_t now) {
    ip_addr_t ip;
    c->rx_acked = 0u;
    c->closing  = false;
    c->shut     = false;
    c->deadline = now + CONNECT_US;
    c->turn     = (c->turn + 1u) & 0xFFFFFFu;
    if (g_net.state != NET_UP) {
        chan_state(c, OS9_NET_NO_NET);
        return;
    }
    if (c->number != 0u) {
        chan_join(c);
        return;
    }
    chan_state(c, OS9_NET_BUSY);
    uint32_t id  = c->turn * OS9_NET_CHANS + (uint32_t)(c - s_chan);
    err_t    err = dns_gethostbyname(c->host, &ip, chan_named, (void *)(uintptr_t)id);
    if (err == ERR_OK)               chan_dial(c, &ip);
    else if (err != ERR_INPROGRESS)  chan_state(c, OS9_NET_NO_HOST);
}

/* From the ring to lwIP, as much as it takes; true if any. */
static bool chan_send(net_chan_t *c) {
    bool     sent = false;
    uint32_t t = c->tx_tail, h = c->tx_head;
    __dmb();
    while (t != h) {
        uint32_t at = t & (TX_RING - 1u), n = h - t;
        if (n > TX_RING - at) n = TX_RING - at;
        if (n > tcp_sndbuf(c->pcb)) n = tcp_sndbuf(c->pcb);
        if (n == 0u || tcp_write(c->pcb, &c->tx[at], (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) break;
        t += n;
        g_net.tcp_tx += n;
        sent = true;
    }
    if (sent) {
        __dmb();
        c->tx_tail = t;
        (void)tcp_output(c->pcb);
    }
    return sent;
}

/* The window opens again for the bytes up to `to`; true if there were any. */
static bool chan_window(net_chan_t *c, uint32_t to) {
    uint32_t n = to - c->rx_acked;
    if (n == 0u) return false;
    c->rx_acked = to;
    tcp_recved(c->pcb, (u16_t)n);
    return true;
}

static bool chan_poll(net_chan_t *c, uint64_t now) {
    uint32_t st = c->state;
    if (st == OS9_NET_IDLE) {
        if (c->want == 0u) return false;
        __dmb();
        chan_start(c, now);
        return true;
    }
    if (g_net.state != NET_UP && (st == OS9_NET_BUSY || st == OS9_NET_OPEN)) {
        chan_drop(c, false);
        chan_state(c, st == OS9_NET_OPEN ? OS9_NET_CLOSED : OS9_NET_NO_NET);
        return true;
    }
    if (c->want == 0u) {
        if (!c->closing) {
            c->closing  = true;
            c->deadline = now + LINGER_US;
        }
        if (c->pcb != NULL && st != OS9_NET_BUSY) {
            /* Closed with bytes unread, or more to come, lwIP resets the connection, and
             * the other end can lose what it has not read: `httpd` leaves most of a
             * request unread. So they are taken, and our end is closed first. */
            chan_window(c, c->rx_head);
            if (!c->shut) (void)chan_send(c);
            if (c->tx_tail != c->tx_head && now < c->deadline) return true;
            if (c->tx_tail == c->tx_head && st == OS9_NET_OPEN) {
                if (!c->shut && tcp_shutdown(c->pcb, 0, 1) == ERR_OK) {
                    c->shut     = true;
                    c->deadline = now + SHUT_US;
                }
                if (c->shut && now < c->deadline) return false;
            }
        }
        chan_drop(c, st != OS9_NET_BUSY && c->tx_tail == c->tx_head);
        chan_state(c, OS9_NET_IDLE);
        return true;
    }
    if (st == OS9_NET_BUSY) {
        if (now < c->deadline) return false;
        chan_drop(c, false);
        chan_state(c, OS9_NET_TIMEOUT);
        return true;
    }
    if (c->pcb == NULL) return false;
    bool read = chan_window(c, c->rx_tail);
    return chan_send(c) || read;
}

static bool chans_poll(uint64_t now) {
    bool     worked = callers_poll(now);
    uint32_t open   = 0u;
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) {
        worked |= listens_poll(&s_chan[i]);
        worked |= chan_poll(&s_chan[i], now);
        if (s_chan[i].state != OS9_NET_IDLE) open++;
    }
    g_net.open = open;
    /* A radio that sleeps between beacons would hold each key's echo up. */
    if (g_net.state == NET_UP && (open > 0u) != s_awake) {
        s_awake = open > 0u;
        (void)cyw43_wifi_pm(&cyw43_state, s_awake ? CYW43_NONE_PM : CYW43_PERFORMANCE_PM);
    }
    return worked;
}

/* ---- Joining ----------------------------------------------------------- */

static void set_state(net_state_t st) {
    if (g_net.state == (uint32_t)st) return;
    g_net.state = (uint32_t)st;
    char line[64];
    net_describe(line, sizeof(line));
    if (st == NET_UP) log_core1("net: %s, joined in %lu ms\n", line, (unsigned long)g_net.join_ms);
    else              log_core1("net: %s\n", line);
}

static void join(uint64_t now) {
    static const uint32_t auth[] = {
        [OS9_WIFI_OPEN] = CYW43_AUTH_OPEN,
        [OS9_WIFI_WPA2] = CYW43_AUTH_WPA2_AES_PSK,
        [OS9_WIFI_WPA3] = CYW43_AUTH_WPA3_WPA2_AES_PSK,
    };
    s_join_start = now;
    s_trying     = true;
    g_net.joins++;
    set_state(NET_JOINING);
    (void)cyw43_arch_wifi_connect_async(s_cfg.ssid, s_cfg.pass[0] != '\0' ? s_cfg.pass : NULL,
                                        auth[s_cfg.auth]);
}

static void retry_later(net_state_t why, uint64_t now) {
    s_trying   = false;
    s_retry_at = now + s_retry_us;
    s_retry_us = (s_retry_us * 2u > RETRY_MAX_US) ? RETRY_MAX_US : s_retry_us * 2u;
    g_net.ip   = 0u;
    set_state(why);
}

/* True if it asked the radio for something, and so waited for its answer. */
static bool check_link(uint64_t now) {
    if (!s_trying) {
        if (now < s_retry_at) return false;
        join(now);
        return true;
    }
    int link = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    if (link == CYW43_LINK_UP) {
        if (g_net.state != NET_UP) {
            g_net.ip      = ip4_addr_get_u32(netif_ip4_addr(&cyw43_state.netif[CYW43_ITF_STA]));
            g_net.join_ms = (uint32_t)((now - s_join_start) / 1000u);
            s_retry_us    = RETRY_MIN_US;
            s_next_rssi   = now;
        }
        bool asked = false;
        if (now >= s_next_rssi) {
            int32_t rssi = 0;
            s_next_rssi  = now + RSSI_US;
            if (cyw43_wifi_get_rssi(&cyw43_state, &rssi) == 0) g_net.rssi = rssi;
            asked = true;
        }
        set_state(NET_UP);
        return asked;
    }
    if (g_net.state == NET_UP)            retry_later(NET_LOST, now);
    else if (link == CYW43_LINK_NONET)    retry_later(NET_NOT_FOUND, now);
    else if (link == CYW43_LINK_BADAUTH)  retry_later(NET_BAD_PASS, now);
    else if (link == CYW43_LINK_FAIL || link == CYW43_LINK_DOWN ||
             now - s_join_start > JOIN_LIMIT_US) {
        (void)cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        retry_later(NET_FAILED, now);
        return true;
    } else {
        set_state(link == CYW43_LINK_NOIP ? NET_NO_IP : NET_JOINING);
    }
    return false;
}

/* ---- Core 1 ------------------------------------------------------------- */

static bool read_ini(void) {
    /* A disk image is at least 1024 bytes, so `mount /d0 /os9/wifi.ini` cannot
     * read a file that fits here. */
    static char text[1024];
    uint32_t    len = 0u;
    int         got = sd_blk_core1_read_text(OS9_WIFI_INI, text, sizeof(text) - 1u, &len);
    const char *err = (got < 0) ? "it is over 1023 bytes"
                    : (got > 0) ? os9_wifi_parse(&s_cfg, text, len) : NULL;
    memset(text, 0, sizeof(text));
#if PICO_OS9_NET_TEST
    if (got == 0) { /* start the radio all the same, and look for what is not there */
        snprintf(s_cfg.ssid, sizeof(s_cfg.ssid), "pico-os9 test");
        return true;
    }
#endif
    if (got == 0) {
        log_core1("  wi-fi        : off (no %s)\n", OS9_WIFI_INI);
        return false;
    }
    if (err != NULL) {
        log_core1("  wi-fi        : off: %s: %s\n", OS9_WIFI_INI, err);
        g_net.state = NET_BAD_INI;
        return false;
    }
    return true;
}

void net_core1_init(void) {
    if (!read_ini()) return;

    uint32_t t0  = time_us_32();
    uint32_t div = clock_get_hz(clk_sys) / 2u; /* of the PIO's 2 cycles a bit, in 1/256ths */
    div          = (uint32_t)(((uint64_t)div * 256u + RADIO_BUS_HZ - 1u) / RADIO_BUS_HZ);
    cyw43_set_pio_clkdiv_int_frac8(div >> 8, (uint8_t)(div & 0xFFu));

    (void)async_context_poll_init_with_defaults(&s_ctx);
    s_ctx_type                     = *s_ctx.core.type;
    s_ctx_type.wait_until          = ctx_wait_until;
    s_ctx_type.wait_for_work_until = ctx_wait_for_work_until;
    s_ctx.core.type                = &s_ctx_type;
    cyw43_arch_set_async_context(&s_ctx.core);

    uint32_t country = (s_cfg.country[0] != '\0')
                           ? CYW43_COUNTRY(s_cfg.country[0], s_cfg.country[1], 0)
                           : CYW43_COUNTRY_WORLDWIDE;
    bool ok = cyw43_arch_init_with_country(country) == 0;
    if (ok) {
        cyw43_arch_enable_sta_mode(); /* powers it and loads its firmware; says nothing */
        ok = (cyw43_state.itf_state & (1u << CYW43_ITF_STA)) != 0u;
    }
    g_net.start_us = time_us_32() - t0;
    if (!ok) {
        g_net.state = NET_NO_RADIO;
        log_core1("  wi-fi        : FAIL: the radio did not start (%lu us)\n",
                  (unsigned long)g_net.start_us);
        return;
    }
    log_core1("  wi-fi        : on, %lu us, bus %lu kHz\n", (unsigned long)g_net.start_us,
              (unsigned long)((uint64_t)clock_get_hz(clk_sys) * 128u / div / 1000u));
#if PICO_OS9_NET_TEST
    test_listen();
#endif
    s_on        = true;
    s_retry_us  = RETRY_MIN_US;
    g_net.state = NET_JOINING;
}

bool net_core1_poll(void) {
    if (!s_on) return chans_poll(time_us_64()); /* which says there is no network */
    uint32_t t0     = time_us_32();
    bool     worked = sem_available(&s_ctx.sem) > 0 || time_reached(s_ctx.core.next_time);
    if (worked) {
        (void)sem_try_acquire(&s_ctx.sem);
        cyw43_arch_poll();
        uint32_t us = time_us_32() - t0;
        if (us > g_net.poll_us) g_net.poll_us = us;
    }
    uint64_t now = time_us_64();
    if (now >= s_next_check) {
        s_next_check = now + CHECK_US;
        if (check_link(now)) {
            uint32_t us = (uint32_t)(time_us_64() - now);
            if (us > g_net.ctl_us) g_net.ctl_us = us;
        }
    }
    return chans_poll(now) || worked;
}

#endif /* PICO_OS9_WIFI */
