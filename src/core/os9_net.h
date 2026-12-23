/* os9_net.h — /N and /N1../N4: NitrOS-9's network channels (design.md §7 M11).
 *
 * To a program these are DriveWire's: it opens /N, writes `tcp connect <host> <port>`
 * and a carriage return, and reads a line, `OK ...` or `FAIL <nnn> ...`. After an OK the
 * channel carries the connection. `tcp listen <port> [telnet]` has a line,
 * `<n> <port> <address>`, put on its channel for each caller, for a `tcp join <n>` on
 * another channel or a `tcp kill <n>`: `inetd` works so. The commands and answers are
 * here, and the network is behind a table of functions: lwIP's on the board
 * (src/port/net.c), a fake's in the tests.
 */
#ifndef PICO_OS9_NET_CORE_H
#define PICO_OS9_NET_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "fm_scf.h"
#include "os9_io.h"

/* The server's error numbers, which net.as gives a program as its error (§8 #37). */
#define OS9_NET_E_SYNTAX  10u
#define OS9_NET_E_NET     120u
#define OS9_NET_E_IO      121u
#define OS9_NET_E_HOST    122u
#define OS9_NET_E_CONN    123u

typedef enum {
    OS9_NET_IDLE = 0, /* nothing here: connect() may be called */
    OS9_NET_BUSY,     /* looking up the name, connecting, or closing */
    OS9_NET_OPEN,
    OS9_NET_CLOSED,   /* was open: recv() still gives what came before the end */
    OS9_NET_NO_NET,   /* these four: connect() failed; close() before another */
    OS9_NET_NO_HOST,
    OS9_NET_REFUSED,
    OS9_NET_TIMEOUT,
    OS9_NET_NO_CALLER, /* a join() came too late */
} os9_net_status_t;

typedef struct {
    uint16_t number;  /* 1 to 65534, for join() and kill(); a new caller's is new */
    uint16_t port;    /* the one called */
    char     from[16];
} os9_net_caller_t;

/* None of these waits. */
typedef struct {
    void *ctx;
    void             (*connect)(void *ctx, unsigned ch, const char *host, uint16_t port);
    os9_net_status_t (*status)(void *ctx, unsigned ch);
    size_t           (*room)(void *ctx, unsigned ch);
    void             (*send)(void *ctx, unsigned ch, uint8_t b); /* only where there is room */
    size_t           (*recv)(void *ctx, unsigned ch, uint8_t *buf, size_t cap);
    void             (*close)(void *ctx, unsigned ch); /* what was sent still goes; then IDLE.
                                       * Its listens end, and their callers with them */

    /* Asked again while BUSY; then OPEN, REFUSED if the port cannot be had, or NO_NET. */
    os9_net_status_t (*listen)(void *ctx, unsigned ch, uint16_t port);
    /* The caller waiting in `slot`, below OS9_NET_CALLERS, for a listen of `ch`. */
    bool             (*caller)(void *ctx, unsigned ch, unsigned slot, os9_net_caller_t *out);
    void             (*join)(void *ctx, unsigned ch, uint16_t number); /* as connect() */
    bool             (*kill)(void *ctx, uint16_t number); /* false: no such caller */
} os9_net_ops_t;

typedef struct os9_net os9_net_t;

typedef struct {
    os9_net_t    *net;
    os9_scf_dev_t dev;
    uint8_t       idx;
    uint8_t       state;
    uint8_t       refs;       /* open paths, not counting I$Dup's */
    uint8_t       why;        /* os9_net_status_t of a connect that failed */
    uint8_t       cmd_len;
    bool          cmd_long;   /* the command does not fit */
    bool          ok_unread;  /* the program has yet to read its OK */
    bool          telnet;     /* a caller's, who speaks telnet and whose bytes are keys */
    uint8_t       iac;        /* where in one of telnet's commands */
    uint8_t       iac_cmd;
    uint8_t       last;       /* the last byte from the caller */
    uint8_t       listens;    /* its `tcp listen`s */
    uint8_t       told_len;   /* the last caller's line, while it is unread */
    uint8_t       told_slot;
    uint16_t      number;     /* to join */
    uint32_t      cmd_ms;     /* its last command */
    bool          quiet;      /* the other end closed and all is read, since quiet_ms */
    uint32_t      quiet_ms;
    uint16_t      port;
    char          host[OS9_NET_HOST_MAX + 1u];
    char          cmd[OS9_NET_CMD_MAX + 1u];
} os9_net_chan_t;

struct os9_net {
    os9_net_ops_t  ops;
    os9_net_chan_t chan[OS9_NET_CHANS];
    bool           may_listen; /* `net_listen` in os9.ini */
    uint32_t       now_ms;
    struct {
        uint16_t port;  /* 0: none */
        uint8_t  ch;
        bool     telnet;
    } listens[OS9_NET_LISTENS];
    bool           telnet_caller[OS9_NET_CALLERS];
    uint16_t       told[OS9_NET_CALLERS];     /* the caller last announced, plus 1 */
};

/* Registers /N1../N4 and /N with `io`; false if it has no room for them. */
bool os9_net_init(os9_net_t *net, const os9_net_ops_t *ops, os9_io_t *io);

/* What the network brought, to the programs; often. `now_ms` may wrap. */
void os9_net_pump(os9_net_t *net, os9_io_t *io, os9_kernel_t *k, uint32_t now_ms);

#endif /* PICO_OS9_NET_CORE_H */
