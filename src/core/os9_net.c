/* os9_net.c — /N and /N1../N4: NitrOS-9's network channels (design.md §7 M11). */
#include "os9_net.h"

#include <stdio.h>
#include <string.h>

#define HANGUP_MS   250u  /* from the last byte read to S$HUP: `telnet` leaves on it at once,
                           * and has yet to show what it read */
#define TX_HEADROOM 4u

enum {
    ST_COMMAND = 0,
    ST_CONNECTING,
    ST_FAILING,   /* the answer waits until the network's side is idle again */
    ST_UP,
    ST_HUNG_UP,
};

/* ---- Commands ----------------------------------------------------------- */

static void answer(os9_net_chan_t *c, const char *text) {
    os9_scf_push_data(&c->dev, (const uint8_t *)text, strlen(text));
}

static void fail(os9_net_chan_t *c, unsigned code, const char *why) {
    char line[64];
    snprintf(line, sizeof(line), "FAIL %03u %s\r", code, why);
    answer(c, line);
}

static bool word_is(const char *w, const char *lower) {
    for (; *w != '\0' && *lower != '\0'; w++, lower++) {
        char ch = (*w >= 'A' && *w <= 'Z') ? (char)(*w + ('a' - 'A')) : *w;
        if (ch != *lower) return false;
    }
    return *w == *lower;
}

/* 0 if it is no port. */
static uint16_t parse_port(const char *s) {
    uint32_t v = 0u;
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9') return 0u;
        v = v * 10u + (uint32_t)(*s - '0');
        if (v > 65535u) return 0u;
    }
    return (uint16_t)v;
}

static void run_command(os9_net_chan_t *c) {
    char    *word[5];
    unsigned n = 0u;
    bool     too_long = c->cmd_long;
    c->cmd[c->cmd_len] = '\0';
    c->cmd_len         = 0u;
    c->cmd_long        = false;
    for (char *s = c->cmd; *s != '\0';) {
        while (*s == ' ' || *s == '\t') *s++ = '\0';
        if (*s == '\0') break;
        if (n < 5u) word[n] = s;
        n++;
        while (*s != '\0' && *s != ' ' && *s != '\t') s++;
    }
    if (n == 0u && !too_long) return; /* DriveWire says nothing to an empty line */

    if (too_long) {
        fail(c, OS9_NET_E_SYNTAX, "command too long");
    } else if (!word_is(word[0], "tcp")) {
        fail(c, OS9_NET_E_SYNTAX, "unknown command");
    } else if (n == 4u && word_is(word[1], "connect")) {
        c->port = parse_port(word[3]);
        if (c->port == 0u || strlen(word[2]) > OS9_NET_HOST_MAX) {
            fail(c, OS9_NET_E_SYNTAX, c->port == 0u ? "bad port" : "host name too long");
            return;
        }
        snprintf(c->host, sizeof(c->host), "%s", word[2]);
        c->state = ST_CONNECTING;
        c->net->ops.connect(c->net->ops.ctx, c->idx, c->host, c->port);
    } else if (n >= 3u && word_is(word[1], "listen")) {
        fail(c, OS9_NET_E_NET, "cannot listen yet"); /* M11 step 3 */
    } else if (n == 3u && (word_is(word[1], "join") || word_is(word[1], "kill"))) {
        fail(c, OS9_NET_E_CONN, "no such connection");
    } else {
        fail(c, OS9_NET_E_SYNTAX, "syntax error in tcp command");
    }
}

static void command_byte(os9_net_chan_t *c, uint8_t ch) {
    if (ch == OS9_C_CR) {
        run_command(c);
    } else if (ch == OS9_C_BSP) {
        if (c->cmd_len > 0u) c->cmd_len--;
    } else if ((ch >= OS9_C_SPAC && ch < 0x7Fu) || ch == '\t') {
        if (c->cmd_len < OS9_NET_CMD_MAX) c->cmd[c->cmd_len++] = (char)ch;
        else                              c->cmd_long = true;
    }
}

/* ---- The SCF devices ---------------------------------------------------- */

static bool net_tx_ready(void *ctx) {
    os9_net_chan_t *c = ctx;
    return c->state != ST_UP || c->net->ops.room(c->net->ops.ctx, c->idx) >= TX_HEADROOM;
}

/* Between the command and its answer nothing is the host's: with a port given, 3.3.0's
 * `telnet` ends the command with two carriage returns, and DriveWire, which has not
 * connected by the second, takes it for an empty command. */
static uint8_t net_tx(void *ctx, os9_proc_t *proc, uint8_t ch) {
    os9_net_chan_t *c = ctx;
    (void)proc;
    if (c->state == ST_HUNG_UP) return OS9_E_HANGUP;
    if (c->state == ST_COMMAND) {
        command_byte(c, ch);
    } else if (c->state == ST_UP && !(c->ok_unread && ch == OS9_C_CR) &&
               c->net->ops.room(c->net->ops.ctx, c->idx) > 0u) {
        c->net->ops.send(c->net->ops.ctx, c->idx, ch);
    }
    return OS9_E_OK;
}

static bool net_is_idle(const os9_net_chan_t *c) {
    return c->net->ops.status(c->net->ops.ctx, c->idx) == OS9_NET_IDLE;
}

/* Closed, but its last connection is not done with yet. */
static bool net_busy(void *ctx) {
    const os9_net_chan_t *c = ctx;
    return c->refs == 0u && !net_is_idle(c);
}

static void net_open(void *ctx) {
    os9_net_chan_t *c = ctx;
    if (c->refs++ > 0u) return;
    c->state     = ST_COMMAND;
    c->cmd_len   = 0u;
    c->cmd_long  = false;
    c->quiet     = false;
    c->ok_unread = false;
    os9_scf_reset(&c->dev);
}

static void net_close(void *ctx) {
    os9_net_chan_t *c = ctx;
    if (c->refs == 0u || --c->refs > 0u) return;
    c->net->ops.close(c->net->ops.ctx, c->idx);
}

static int net_alloc(void *ctx) {
    os9_net_t *net = ctx;
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) {
        if (net->chan[i].refs == 0u && net_is_idle(&net->chan[i])) return (int)i;
    }
    return -1;
}

bool os9_net_init(os9_net_t *net, const os9_net_ops_t *ops, os9_io_t *io) {
    memset(net, 0, sizeof(*net));
    net->ops = *ops;
    int first = -1;
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) {
        os9_net_chan_t *c = &net->chan[i];
        os9_scf_dev_t  *d = &c->dev;
        c->net = net;
        c->idx = (uint8_t)i;
        os9_scf_dev_init(d, NULL, c, 80u, 24u, false);
        d->drv_ctx    = c;
        d->tx_byte_ex = net_tx;
        d->tx_ready   = net_tx_ready;
        d->on_open    = net_open;
        d->on_close   = net_close;
        d->is_busy    = net_busy;
        d->driver     = "scdwv";
        d->port       = 0x07FF01u + i;
        d->default_opts[OS9_SCF_EKO] = 0u; /* scdwvdesc.asm's, for /N1 to /N13 */
        d->default_opts[OS9_SCF_ALF] = 0u;
        char name[4];
        snprintf(name, sizeof(name), "N%u", i + 1u);
        int idx = os9_io_register_scf(io, name, d);
        if (idx < 0) return false;
        if (i == 0u) first = idx;
        if (idx != first + (int)i) return false; /* os9_io counts from the first */
    }
    return os9_io_register_scf_wildcard(io, "N", first, net_alloc, net);
}

/* ---- What the network brought ------------------------------------------- */

static void pump_connecting(os9_net_chan_t *c) {
    os9_net_status_t st = c->net->ops.status(c->net->ops.ctx, c->idx);
    if (c->state == ST_FAILING) {
        if (st != OS9_NET_IDLE) return;
        c->state = ST_COMMAND;
        switch (c->why) {
        case OS9_NET_NO_NET:  fail(c, OS9_NET_E_NET, "no network"); break;
        case OS9_NET_NO_HOST: fail(c, OS9_NET_E_HOST, "unknown host"); break;
        case OS9_NET_TIMEOUT: fail(c, OS9_NET_E_IO, "no answer"); break;
        default:              fail(c, OS9_NET_E_IO, "connection refused"); break;
        }
    } else if (st == OS9_NET_OPEN || st == OS9_NET_CLOSED) { /* or closed already */
        char line[OS9_NET_HOST_MAX + 32u];
        c->state     = ST_UP;
        c->ok_unread = true;
        snprintf(line, sizeof(line), "OK connected to %s:%u\r", c->host, (unsigned)c->port);
        answer(c, line);
    } else if (st != OS9_NET_BUSY) {
        c->why   = (uint8_t)st;
        c->state = ST_FAILING;
        c->net->ops.close(c->net->ops.ctx, c->idx);
    }
}

void os9_net_pump(os9_net_t *net, os9_io_t *io, os9_kernel_t *k, uint32_t now_ms) {
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) {
        os9_net_chan_t *c = &net->chan[i];
        if (c->refs == 0u) continue;
        if (c->state == ST_CONNECTING || c->state == ST_FAILING) pump_connecting(c);
        if (c->ok_unread && c->dev.rx_count == 0u) c->ok_unread = false;
        if (c->state == ST_UP && !c->ok_unread) {
            /* Its state before its bytes: closed, then none, is the end. */
            os9_net_status_t st = net->ops.status(net->ops.ctx, i);
            uint8_t          buf[OS9_SCF_RX_SIZE];
            size_t           room = OS9_SCF_RX_SIZE - c->dev.rx_count;
            size_t           n    = (room > 0u) ? net->ops.recv(net->ops.ctx, i, buf, room) : 0u;
            os9_scf_push_data(&c->dev, buf, n);
            if (st != OS9_NET_CLOSED || c->dev.rx_count > 0u) {
                c->quiet = false;
            } else if (!c->quiet) {
                c->quiet    = true;
                c->quiet_ms = now_ms;
            } else if (now_ms - c->quiet_ms >= HANGUP_MS) {
                c->state = ST_HUNG_UP;
                os9_io_scf_hangup(io, k, &c->dev);
            }
        }
        os9_io_scf_wake(io, k, &c->dev);
    }
}
