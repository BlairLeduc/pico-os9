/* test_os9_net.c — /N and NitrOS-9's own telnet (os9_net.h, design.md §7 M11), over a
 * network of the test's own.
 *
 *   - the commands and their answers, right, wrong, too long and corrected;
 *   - real `telnet` from NitrOS-9 3.3.0's DriveWire disk: a session, `$03` and `$05` from
 *     the host as data, typing and data together, a slow connection, a long flood, and
 *     Ctrl+Y and Q; refused, unknown, unanswered and no network, each its error;
 *   - the other end's close: all it sent is shown, then S$HUP, and telnet says so;
 *   - real `inetd` with the disk's own inetd.conf: `login` and its shell for a caller, and
 *     another; Ctrl+C from one; a caller who goes; a page from `httpd`; more callers than
 *     channels;
 *   - by hand: `tcp listen`, `join` and `kill`, callers' lines one at a time and never in
 *     an answer's place, and what telnet's own bytes become;
 *   - by hand: E$HangUp after a close, a writer held while the network is full, /N's
 *     choice of channel, and one still closing.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os9_io.h"
#include "os9_kernel.h"
#include "os9_net.h"
#include "test_util.h"

#ifndef PICO_OS9_ROMS_DIR
#define PICO_OS9_ROMS_DIR "roms"
#endif

#define BLOCKS 96u

/* ---- The network -------------------------------------------------------- */

typedef struct {
    os9_net_status_t st, next;  /* `next` after `delay` more looks */
    unsigned delay;
    char     host[80];
    uint16_t port;
    unsigned connects, closes, unasked;
    uint8_t  tx[70000];         /* from the program */
    size_t   tx_len, tx_limit;  /* it takes no more than this */
    uint8_t  rx[70000];         /* for the program */
    size_t   rx_len, rx_at, rx_step; /* at most rx_step a call; 0: all */
} fake_t;

static fake_t g_net_fake[OS9_NET_CHANS];

static void f_connect(void *c, unsigned ch, const char *host, uint16_t port) {
    fake_t *f = &((fake_t *)c)[ch];
    if (f->st != OS9_NET_IDLE) f->unasked++;
    snprintf(f->host, sizeof(f->host), "%s", host);
    f->port = port;
    f->connects++;
    f->st    = OS9_NET_BUSY;
    f->next  = strcmp(host, "nowhere") == 0  ? OS9_NET_NO_HOST
             : strcmp(host, "shut") == 0     ? OS9_NET_REFUSED
             : strcmp(host, "silent") == 0   ? OS9_NET_TIMEOUT
             : strcmp(host, "offline") == 0  ? OS9_NET_NO_NET
             : strcmp(host, "brief") == 0    ? OS9_NET_CLOSED
             : strcmp(host, "forever") == 0  ? OS9_NET_BUSY : OS9_NET_OPEN;
    f->delay = 5u;
}
static os9_net_status_t f_status(void *c, unsigned ch) {
    fake_t *f = &((fake_t *)c)[ch];
    if (f->st == OS9_NET_BUSY && f->delay > 0u && --f->delay == 0u) f->st = f->next;
    return f->st;
}
static size_t f_room(void *c, unsigned ch) {
    fake_t *f = &((fake_t *)c)[ch];
    return f->tx_limit - f->tx_len;
}
static void f_send(void *c, unsigned ch, uint8_t b) {
    fake_t *f = &((fake_t *)c)[ch];
    if (f->st != OS9_NET_OPEN && f->st != OS9_NET_CLOSED) f->unasked++;
    if (f->tx_len < f->tx_limit) f->tx[f->tx_len++] = b;
    else f->unasked++;
}
static size_t f_recv(void *c, unsigned ch, uint8_t *buf, size_t cap) {
    fake_t *f = &((fake_t *)c)[ch];
    size_t  n = f->rx_len - f->rx_at;
    if (n > cap) n = cap;
    if (f->rx_step != 0u && n > f->rx_step) n = f->rx_step;
    memcpy(buf, f->rx + f->rx_at, n);
    f->rx_at += n;
    return n;
}
static void f_close(void *c, unsigned ch) {
    fake_t *f = &((fake_t *)c)[ch];
    f->closes++;
    if (f->st != OS9_NET_IDLE) {
        f->st    = OS9_NET_BUSY;
        f->next  = OS9_NET_IDLE;
        f->delay = 5u;
    }
}

/* Callers: `ch` is the listening channel, plus 1. */
static struct {
    unsigned         ch;
    os9_net_caller_t who;
    const char      *says; /* before anyone answers */
} g_call[OS9_NET_CALLERS];
static struct { unsigned ch; uint16_t port; } g_listen[8];
static unsigned g_looks, g_killed;
static uint16_t g_number;

/* Port 1 is another's, and with port 2 there is no network. */
static os9_net_status_t f_listen(void *c, unsigned ch, uint16_t port) {
    (void)c;
    if (++g_looks % 4u != 0u) return OS9_NET_BUSY;
    if (port == 2u) return OS9_NET_NO_NET;
    unsigned at = 8u;
    for (unsigned i = 0; i < 8u; i++) {
        if (g_listen[i].ch != 0u && g_listen[i].port == port) return OS9_NET_REFUSED;
        if (g_listen[i].ch == 0u && at == 8u) at = i;
    }
    if (port == 1u || at == 8u) return OS9_NET_REFUSED;
    g_listen[at].ch   = ch + 1u;
    g_listen[at].port = port;
    return OS9_NET_OPEN;
}
static bool f_caller(void *c, unsigned ch, unsigned slot, os9_net_caller_t *out) {
    (void)c;
    if (g_call[slot].ch != ch + 1u) return false;
    *out = g_call[slot].who;
    return true;
}
static void f_join(void *c, unsigned ch, uint16_t number) {
    fake_t *f = &((fake_t *)c)[ch];
    if (f->st != OS9_NET_IDLE || number == 0u || number == 65535u) f->unasked++;
    f->st    = OS9_NET_BUSY;
    f->next  = OS9_NET_NO_CALLER;
    f->delay = 5u;
    f->port  = number;
    f->rx_len = f->rx_at = f->tx_len = 0u;
    for (unsigned i = 0; i < OS9_NET_CALLERS; i++) {
        if (g_call[i].ch == 0u || g_call[i].who.number != number) continue;
        f->next = OS9_NET_OPEN;
        if (g_call[i].says != NULL) {
            f->rx_len = strlen(g_call[i].says);
            memcpy(f->rx, g_call[i].says, f->rx_len);
        }
        g_call[i].ch = 0u;
    }
}
static bool f_kill(void *c, uint16_t number) {
    (void)c;
    for (unsigned i = 0; i < OS9_NET_CALLERS; i++) {
        if (g_call[i].ch == 0u || g_call[i].who.number != number) continue;
        g_call[i].ch = 0u;
        g_killed++;
        return true;
    }
    return false;
}
static void f_close_all(void *c, unsigned ch) {
    for (unsigned i = 0; i < 8u; i++) {
        if (g_listen[i].ch == ch + 1u) g_listen[i].ch = 0u;
    }
    for (unsigned i = 0; i < OS9_NET_CALLERS; i++) {
        if (g_call[i].ch == ch + 1u) g_call[i].ch = 0u;
    }
    f_close(c, ch);
}
/* Someone calls; the number, or 0 if nobody answers. */
static uint16_t f_call(uint16_t port, const char *says) {
    unsigned l = 0u, s = 0u;
    while (l < 8u && (g_listen[l].ch == 0u || g_listen[l].port != port)) l++;
    while (s < OS9_NET_CALLERS && g_call[s].ch != 0u) s++;
    if (l == 8u || s == OS9_NET_CALLERS) return 0u;
    g_call[s].who = (os9_net_caller_t){ ++g_number, port, "192.168.100.200" };
    g_call[s].says = says;
    g_call[s].ch   = g_listen[l].ch;
    return g_number;
}

/* ---- The machine -------------------------------------------------------- */

typedef struct {
    os9_kernel_t   k;
    os9_io_t       io;
    os9_scf_dev_t  term;
    os9_net_t      net;
    os9_rbf_vol_t  vol;
    uint8_t        ram[BLOCKS * OS9_BLOCK_SIZE];
    uint8_t        disk[720u * 1024u];
    uint32_t       sectors;
    char           out[200000];
    size_t         out_len;
    unsigned       ticks;
} rig_t;

static rig_t g_rig;

static bool d_read(void *c, uint32_t lsn, uint8_t b[OS9_SECTOR_SIZE]) {
    rig_t *r = c;
    if (lsn >= r->sectors) return false;
    memcpy(b, r->disk + (size_t)lsn * OS9_SECTOR_SIZE, OS9_SECTOR_SIZE);
    return true;
}
static bool d_write(void *c, uint32_t lsn, const uint8_t b[OS9_SECTOR_SIZE]) {
    rig_t *r = c;
    if (lsn >= r->sectors) return false;
    memcpy(r->disk + (size_t)lsn * OS9_SECTOR_SIZE, b, OS9_SECTOR_SIZE);
    return true;
}
static void t_tx(void *c, uint8_t ch) {
    rig_t *r = c;
    if (ch != 0u && r->out_len + 1u < sizeof(r->out)) r->out[r->out_len++] = (char)ch;
}

static int rig_init(rig_t *r, os9_vm_cpu_mode_t cpu) {
    memset(r, 0, sizeof(*r));
    memset(g_net_fake, 0, sizeof(g_net_fake));
    memset(g_call, 0, sizeof(g_call));
    memset(g_listen, 0, sizeof(g_listen));
    g_number = 6u;
    g_killed = 0u;
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) g_net_fake[i].tx_limit = sizeof(g_net_fake[i].tx);
    os9_kernel_init(&r->k, r->ram, BLOCKS, cpu);
    os9_mem_mark_not_ram(&r->k.mem, BLOCKS - 1u);
    os9_time_t now = { .year = 126, .month = 12, .day = 22, .hour = 18 };
    os9_kernel_set_time(&r->k, &now);
    os9_io_init(&r->io);
    os9_io_attach_kernel(&r->io, &r->k);
    os9_scf_dev_init(&r->term, t_tx, r, 80u, 24u, false);
    (void)os9_io_register_scf(&r->io, "term", &r->term);
    const os9_net_ops_t ops = { g_net_fake, f_connect, f_status, f_room, f_send, f_recv,
                                f_close_all, f_listen, f_caller, f_join, f_kill };
    CHECK(os9_net_init(&r->net, &ops, &r->io), "/N not registered");
    return 0;
}

static void rig_pump(rig_t *r) {
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) (void)f_status(g_net_fake, i);
    os9_net_pump(&r->net, &r->io, &r->k, r->ticks * 50u / 3u);
}

static bool rig_step(rig_t *r) {
    static unsigned n;
    bool ran = os9_kernel_step(&r->k, 4096u);
    rig_pump(r);
    if (!ran || (++n & 15u) == 0u) {
        os9_kernel_tick(&r->k);
        r->ticks++;
    }
    return ran;
}

static bool rig_shell(rig_t *r) {
    FILE *f = fopen(PICO_OS9_ROMS_DIR "/nos96809l2v030300coco3_dw.dsk", "rb");
    if (f == NULL) return false;
    size_t n = fread(r->disk, 1, sizeof(r->disk), f);
    fclose(f);
    if (n == 0u) return false;
    r->sectors = (uint32_t)(sizeof(r->disk) / OS9_SECTOR_SIZE); /* DriveWire's file grows */
    os9_block_dev_t bd = { .ctx = r, .total_sectors = r->sectors,
                           .read_sector = d_read, .write_sector = d_write };
    uint8_t err = OS9_E_OK;
    int     mod = OS9_MOD_INVALID;
    if (os9_rbf_mount(&r->vol, &r->io.rbf_cache, 0u, 0u, &bd) != OS9_E_OK) return false;
    (void)os9_io_register_rbf(&r->io, "h0", &r->vol, true);
    if (!os9_io_install_dev_descriptors(&r->io, &r->k)) return false;
    if (os9_io_load_module_file(&r->io, &r->k, "/h0/cmds/shell", &mod) != OS9_E_OK) return false;
    uint8_t pid = os9_kernel_spawn(&r->k, "Shell", 0u, 0u, "\r", 1u, &err);
    return pid != 0u && os9_io_init_proc(&r->io, &r->k, pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK;
}

static void type(rig_t *r, const char *s) {
    for (; *s; s++) os9_io_scf_feed(&r->io, &r->k, &r->term, (uint8_t)*s);
}
static void start(rig_t *r, const char *line) {
    r->out_len = 0u;
    memset(r->out, 0, sizeof(r->out));
    type(r, line);
}
/* Until all that is left to run waits, for `quiet` ticks together. */
static void settle(rig_t *r, unsigned quiet) {
    unsigned idle = 0u;
    for (unsigned i = 0; i < 400000u && idle < quiet; i++) idle = rig_step(r) ? 0u : idle + 1u;
}
static bool shows(const rig_t *r, const char *s) { return strstr(r->out, s) != NULL; }
static bool telnet_runs(const rig_t *r) { return os9_kernel_active_procs(&r->k) == 2u; }

static int host_says(fake_t *f, const void *p, size_t n) {
    if (f->rx_at == f->rx_len) f->rx_at = f->rx_len = 0u;
    CHECK(f->rx_len + n <= sizeof(f->rx), "the fake's buffer is full");
    memcpy(f->rx + f->rx_len, p, n);
    f->rx_len += n;
    return 0;
}

/* ---- Real telnet -------------------------------------------------------- */

static int test_refused(rig_t *r) {
    static const struct { const char *line, *err; } bad[] = {
        { "telnet nowhere\r", "Error #122" }, { "telnet shut 6400\r", "Error #121" },
        { "telnet silent\r", "Error #121" },  { "telnet offline\r", "Error #120" },
        { "telnet bbs 99999\r", "Error #010" },
    };
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        start(r, bad[i].line);
        settle(r, 60u);
        CHECK(shows(r, "Trying...") && shows(r, bad[i].err) && !telnet_runs(r), "%s: %s",
              bad[i].line, r->out);
        CHECK(g_net_fake[0].st == OS9_NET_IDLE && r->net.chan[0].refs == 0u,
              "%s: the channel was not given back", bad[i].line);
    }
    return 0;
}

static int test_session(rig_t *r) {
    fake_t *f = &g_net_fake[0];
    start(r, "telnet bbs.example.org 6400\r");
    /* The first bytes with the OK: DO 24 and WILL 3, whose 3 is no Ctrl+C. */
    (void)host_says(f, "\xFF\xFD\x18\xFF\xFB\x03", 6u);
    settle(r, 60u);
    CHECK(shows(r, "Escape character is '^Y'."), "no session: %s", r->out);
    CHECK(strcmp(f->host, "bbs.example.org") == 0 && f->port == 6400u, "to %s:%u", f->host, f->port);
    CHECK(f->tx_len == 6u && memcmp(f->tx, "\xFF\xFC\x18\xFF\xFE\x03", 6u) == 0,
          "%zu bytes answer the options, the first %02x", f->tx_len, f->tx[0]);

    start(r, "");
    f->tx_len = 0u;
    (void)host_says(f, "Welcome\x03\x05\x17 login: ", 18u);
    settle(r, 60u);
    CHECK(shows(r, "Welcome\x03\x05\x17 login: "), "shown: %s", r->out);
    CHECK(telnet_runs(r), "the host's bytes ended telnet");
    type(r, "guest\r");
    settle(r, 60u);
    CHECK(f->tx_len == 6u && memcmp(f->tx, "guest\r", 6u) == 0, "sent %zu", f->tx_len);
    CHECK(!shows(r, "guest"), "echoed here as well");

    /* Ctrl+C and Ctrl+E go to the host. */
    f->tx_len = 0u;
    type(r, "\x03");
    settle(r, 60u);
    CHECK(f->tx_len >= 1u && f->tx[0] == 3u && telnet_runs(r), "Ctrl+C: sent %zu", f->tx_len);

    /* It is in the keyboard's buffer too (vtio.asm), until the next key. */
    type(r, "\r");
    settle(r, 60u);

    /* A flood, the slow end being the screen's, with a key in every slice. */
    static uint8_t flood[60000];
    for (size_t i = 0; i < sizeof(flood); i++) flood[i] = (uint8_t)('!' + i % 93u);
    start(r, "");
    f->tx_len = 0u;
    (void)host_says(f, flood, sizeof(flood));
    unsigned keys = 0u;
    for (unsigned i = 0; i < 400000u && r->out_len < sizeof(flood); i++) {
        (void)rig_step(r);
        if (keys < 200u) { /* telnet reads the network first: they wait their turn */
            type(r, "k");
            keys++;
        }
    }
    settle(r, 60u);
    CHECK(r->out_len == sizeof(flood) && memcmp(r->out, flood, sizeof(flood)) == 0,
          "%zu of the flood's bytes", r->out_len);
    CHECK(keys == 200u && f->tx_len == keys, "%zu of %u keys", f->tx_len, keys);

    /* Three bytes at a time. */
    start(r, "");
    f->rx_step = 3u;
    (void)host_says(f, flood, 500u);
    settle(r, 60u);
    CHECK(r->out_len == 500u && memcmp(r->out, flood, 500u) == 0, "slow: %zu", r->out_len);
    f->rx_step = 0u;

    start(r, "\x19");
    settle(r, 60u);
    CHECK(shows(r, "telnet>"), "Ctrl+Y: %s", r->out);
    type(r, "q\r");
    settle(r, 60u);
    CHECK(!telnet_runs(r) && !shows(r, "Error") && f->st == OS9_NET_IDLE, "Q: %s; %u procs, state %u", r->out, os9_kernel_active_procs(&r->k), f->st);
    return 0;
}

static int test_peer_close(rig_t *r) {
    fake_t *f = &g_net_fake[0];
    static char bye[700];
    for (unsigned round = 0; round < 3u; round++) {
        start(r, "telnet bbs\r");
        settle(r, 60u);
        CHECK(f->port == 23u && telnet_runs(r), "port %u: %s", f->port, r->out);
        start(r, "");
        memset(bye, 'z', sizeof(bye));
        memcpy(bye + sizeof(bye) - 5u, "Bye!\r", 5u);
        if (round > 0u) (void)host_says(f, bye, sizeof(bye));
        if (round == 2u) type(r, "x"); /* a signal pending as S$HUP comes */
        f->st = OS9_NET_CLOSED;
        unsigned t0 = r->ticks;
        settle(r, 60u);
        CHECK(!telnet_runs(r) && shows(r, "Connection closed by foreign host."), "%u: %s", round,
              r->out);
        CHECK(round == 0u || shows(r, "zzBye!"), "%u: the last bytes: %s", round, r->out);
        CHECK(r->ticks - t0 < 200u, "%u ticks to hang up", r->ticks - t0);
        CHECK(f->st == OS9_NET_IDLE && r->net.chan[0].refs == 0u, "not given back");
    }
    /* Shut before the program has the OK. */
    start(r, "telnet bbs\r");
    (void)host_says(f, "Busy\r", 5u);
    for (unsigned i = 0; i < 200000u && f->st != OS9_NET_OPEN; i++) (void)rig_step(r);
    f->st = OS9_NET_CLOSED;
    settle(r, 60u);
    CHECK(!telnet_runs(r) && shows(r, "Busy") && shows(r, "closed by foreign"), "at once: %s", r->out);
    return 0;
}

static int test_stop_connecting(rig_t *r) {
    start(r, "telnet forever\r");
    settle(r, 60u);
    CHECK(telnet_runs(r) && g_net_fake[0].st == OS9_NET_BUSY, "%s", r->out);
    type(r, "\x03");
    settle(r, 60u);
    CHECK(!telnet_runs(r) && g_net_fake[0].st == OS9_NET_IDLE, "Ctrl+C: %s", r->out);
    return 0;
}

/* ---- By hand ------------------------------------------------------------ */

static os9_proc_t *make_proc(rig_t *r, unsigned slot, uint8_t sig_vec) {
    os9_proc_t *p = &r->k.procs[slot];
    p->state = OS9_PROC_READY;
    p->pid   = (uint8_t)(slot + 2u);
    os9_vm_init(&p->vm, OS9_VM_CPU_6809);
    uint16_t blk = os9_mem_alloc(&r->k.mem, OS9_BLK_RAM_IN_USE, true);
    os9_vm_map_slot(&p->vm, 0u, blk, os9_mem_ptr(&r->k.mem, blk), OS9_DAT_PROT_RW);
    p->sig_vec = sig_vec;
    return p;
}

/* An I$ call; its error, or 0. `p` may be waiting after it. */
static uint8_t call(rig_t *r, os9_proc_t *p, uint8_t fn, uint8_t a, uint16_t x, uint16_t y) {
    p->vm.cpu.a = a;
    p->vm.cpu.x = x;
    p->vm.cpu.y = y;
    p->vm.cpu.cc &= (uint8_t)~1u;
    (void)r->k.io.on_io_call(&r->k, p, fn, r->k.io.ctx);
    return (p->vm.cpu.cc & 1u) != 0u ? p->vm.cpu.b : 0u;
}
static uint8_t result(const os9_proc_t *p) {
    return (p->vm.cpu.cc & 1u) != 0u ? p->vm.cpu.b : 0u;
}
static uint8_t open_path(rig_t *r, os9_proc_t *p, const char *name) {
    (void)os9_vm_copy_to_guest(&p->vm, 0x100u, name, (uint16_t)strlen(name));
    return call(r, p, OS9_I_OPEN, OS9_MODE_UPDAT, 0x100u, 0u);
}
static uint8_t write_str(rig_t *r, os9_proc_t *p, uint8_t path, const char *s) {
    (void)os9_vm_copy_to_guest(&p->vm, 0x200u, s, (uint16_t)strlen(s));
    return call(r, p, OS9_I_WRITE, path, 0x200u, (uint16_t)strlen(s));
}
/* A command, and the line that answers it. */
static const char *ask(rig_t *r, os9_proc_t *p, uint8_t path, const char *cmd) {
    static char line[257];
    memset(line, 0, sizeof(line));
    if (write_str(r, p, path, cmd) != 0u) return "write failed";
    if (call(r, p, OS9_I_READLN, path, 0x800u, 200u) != 0u) return "read failed";
    for (unsigned i = 0; i < 50u && p->state == OS9_PROC_WAIT_IO; i++) rig_pump(r);
    if (p->state == OS9_PROC_WAIT_IO) return "no answer";
    for (unsigned i = 0; i < p->vm.cpu.y && i < 256u; i++)
        (void)os9_vm_read8(&p->vm, (uint16_t)(0x800u + i), (uint8_t *)&line[i]);
    return line;
}

static int test_commands(rig_t *r) {
    static const struct { const char *cmd, *say; } t[] = {
        { "tcp connect shut 23\r", "FAIL 121 " }, { "tcp connect nowhere 23\r", "FAIL 122 " },
        { "tcp connect offline 1\r", "FAIL 120 " }, { "tcp connect bbs\r", "FAIL 010 " },
        { "tcp connect bbs 0\r", "FAIL 010 " },   { "tcp connect bbs 65536\r", "FAIL 010 " },
        { "tcp connect bbs 2x\r", "FAIL 010 " },  { "tcp connect a b 23\r", "FAIL 010 " },
        { "tcp\r", "FAIL 010 " },                 { "dw server dir\r", "FAIL 010 " },
        { "tcp join 3\r", "FAIL 123 " },          { "tcp kill 3\r", "FAIL 123 " },
        { "tcp listen 23 telnet\r", "FAIL 120 " },
        { "\r\r  \rtcp nonsense x\r", "FAIL 010 " },
        { "TCP  Conx\x08nect\tbbs  23 \r", "OK connected to bbs:23\r" },
    };
    (void)rig_init(r, OS9_VM_CPU_6809);
    os9_proc_t *p = make_proc(r, 0u, 0u);
    CHECK(open_path(r, p, "/n\r") == 0u, "open /n");
    uint8_t path = p->vm.cpu.a;
    char    longer[202];
    memset(longer, 'a', sizeof(longer));
    memcpy(longer, "tcp connect ", 12u);
    longer[90] = '\0';
    strcat(longer, " 23\r");
    CHECK(strncmp(ask(r, p, path, longer), "FAIL 010 ", 9u) == 0, "a long name");
    memset(longer + 12, 'a', sizeof(longer) - 12u);
    longer[200] = '\r';
    longer[201] = '\0';
    CHECK(strncmp(ask(r, p, path, longer), "FAIL 010 ", 9u) == 0, "a long line");
    memset(longer, ' ', sizeof(longer)); /* what fits of it is a command */
    memcpy(longer, "tcp connect bbs 23", 18u);
    memcpy(longer + 198, "x\r", 3u);
    CHECK(strncmp(ask(r, p, path, longer), "FAIL 010 ", 9u) == 0, "a long line of spaces");
    CHECK(g_net_fake[0].connects == 0u, "it connected");
    for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        const char *got = ask(r, p, path, t[i].cmd);
        CHECK(strncmp(got, t[i].say, strlen(t[i].say)) == 0, "%s: %s", t[i].cmd, got);
        CHECK(r->net.chan[0].dev.rx_count == 0u, "%s: more than a line", t[i].cmd);
    }
    CHECK(g_net_fake[0].tx_len == 0u && g_net_fake[0].unasked == 0u, "a command reached the host");
    return 0;
}

static void wait_ticks(rig_t *r, unsigned n) {
    for (; n > 0u; n--) { r->ticks++; rig_pump(r); }
}
/* What is there to read, as a string. */
static const char *waiting(rig_t *r, os9_proc_t *p, uint8_t path, unsigned ch) {
    static char got[OS9_SCF_RX_SIZE + 1u];
    unsigned    n = 0u;
    memset(got, 0, sizeof(got));
    while (r->net.chan[ch].dev.rx_count > 0u) { /* I$Read stops at a carriage return */
        if (call(r, p, OS9_I_READ, path, 0x800u, r->net.chan[ch].dev.rx_count) != 0u) return "read failed";
        for (unsigned i = 0; i < p->vm.cpu.y; i++)
            (void)os9_vm_read8(&p->vm, (uint16_t)(0x800u + i), (uint8_t *)&got[n++]);
    }
    return got;
}
#define SAYS(p, path, cmd, want) do { \
        const char *got_ = ask(r, p, path, cmd); \
        CHECK(strncmp(got_, want, strlen(want)) == 0, "%s: %s", cmd, got_); \
    } while (0)
#define WAITING(p, path, ch, want) do { \
        const char *got_ = waiting(r, p, path, ch); \
        CHECK(strcmp(got_, want) == 0, "waiting: \"%s\", not \"%s\"", got_, want); \
    } while (0)

static int test_listen(rig_t *r) {
    (void)rig_init(r, OS9_VM_CPU_6809);
    os9_proc_t *p = make_proc(r, 0u, 1u), *q = make_proc(r, 1u, 1u);
    fake_t     *f = g_net_fake;
    CHECK(open_path(r, p, "/N\r") == 0u, "/N");
    CHECK(open_path(r, q, "/N\r") == 0u, "/N for the caller");
    SAYS(p, 0u, "tcp listen 6809 telnet\r", "FAIL 120 ");
    CHECK(g_looks == 0u, "it listened with net_listen off");
    r->net.may_listen = true;
    SAYS(p, 0u, "tcp listen 0\r", "FAIL 010 ");
    SAYS(p, 0u, "tcp listen\r", "FAIL 010 ");
    SAYS(p, 0u, "tcp listen 1\r", "FAIL 121 ");
    SAYS(p, 0u, "tcp listen 2\r", "FAIL 120 ");
    SAYS(p, 0u, "tcp listen 6809 telnet protect banner\r", "OK listening on port 6809\r");
    SAYS(p, 0u, "tcp listen 6809\r", "FAIL 121 ");

    /* Callers between one command and the next: not in the answer's place. */
    CHECK(f_call(6809u, NULL) == 7u, "nobody listens");
    rig_pump(r);
    CHECK(r->net.chan[0].dev.rx_count == 0u, "a caller's line at once");
    SAYS(p, 0u, "tcp listen 8809\r", "OK listening on port 8809\r");
    wait_ticks(r, 14u);
    CHECK(r->net.chan[0].dev.rx_count == 0u, "a caller's line in under 250 ms");
    CHECK(f_call(8809u, "GET /\r\n\xFF\xFB\x01\n") == 8u, "nobody listens on the second");
    wait_ticks(r, 3u);
    WAITING(p, 0u, 0u, "7 6809 192.168.100.200\r");
    rig_pump(r);
    /* The second is not read, and a command goes: its answer first, and then the line. */
    CHECK(r->net.chan[0].dev.rx_count > 0u, "the second caller's line");
    SAYS(p, 0u, "tcp kill 99\r", "FAIL 123 ");
    CHECK(r->net.chan[0].dev.rx_count == 0u, "more than the answer");
    CHECK(write_str(r, p, 0u, "tcp ki") == 0u, "half a command");
    wait_ticks(r, 60u);
    CHECK(r->net.chan[0].dev.rx_count == 0u, "a line within a command");
    SAYS(p, 0u, "ll x\r", "FAIL 010 ");
    wait_ticks(r, 20u);
    WAITING(p, 0u, 0u, "8 8809 192.168.100.200\r");
    wait_ticks(r, 60u);
    CHECK(r->net.chan[0].dev.rx_count == 0u, "told twice");

    /* Numbers that are nobody's, and a channel that cannot join. */
    SAYS(q, 0u, "tcp join 0\r", "FAIL 123 ");
    SAYS(q, 0u, "tcp join 9\r", "FAIL 123 ");
    SAYS(q, 0u, "tcp join 65535\r", "FAIL 123 ");
    SAYS(q, 0u, "tcp join 65543\r", "FAIL 010 ");
    SAYS(q, 0u, "tcp join 7x\r", "FAIL 010 ");
    SAYS(p, 0u, "tcp join 7\r", "FAIL 010 ");
    SAYS(p, 0u, "tcp connect bbs 23\r", "FAIL 010 ");

    /* A caller who speaks telnet. */
    SAYS(q, 0u, "tcp join 7\r", "OK attaching to connection 7\r");
    CHECK(f[1].tx_len == 6u && memcmp(f[1].tx, "\xFF\xFB\x01\xFF\xFB\x03", 6u) == 0,
          "%zu bytes of hello", f[1].tx_len);
    f[1].tx_len = 0u;
    f[1].rx_step = 1u; /* its commands in pieces */
    static const char mix[] = "\xFF\xFD\x01\xFF\xFD\x03\xFF\xFB\x18\xFF\xFD\x05"
                              "\xFF\xFA\x18\x03\xFF\xFF\xF0z\xFF\xF0"
                              "a\r\nb\r\0c\xFF\xF1\n\xFF\xFF";
    (void)host_says(&f[1], mix, sizeof(mix) - 1u);
    wait_ticks(r, 45u);
    CHECK(f[1].tx_len == 6u && memcmp(f[1].tx, "\xFF\xFE\x18\xFF\xFC\x05", 6u) == 0,
          "%zu bytes answer the options", f[1].tx_len);
    WAITING(q, 0u, 1u, "a\rb\rc\n\xFF");
    CHECK(q->pending_sig == 0u, "signal %u from an option", q->pending_sig);
    f[1].tx_len = 0u;
    CHECK(write_str(r, q, 0u, "x\xFFy") == 0u && f[1].tx_len == 4u &&
          memcmp(f[1].tx, "x\xFF\xFFy", 4u) == 0, "$FF: %zu sent", f[1].tx_len);
    (void)host_says(&f[1], "\x03", 1u);
    rig_pump(r);
    CHECK(q->pending_sig == OS9_S_INTRPT && p->pending_sig == 0u, "Ctrl+C: %u", q->pending_sig);
    q->pending_sig = 0u;
    (void)waiting(r, q, 0u, 1u);
    /* A program that takes every byte has both. */
    r->net.chan[1].dev.int_char = r->net.chan[1].dev.qut_char = 0u;
    (void)host_says(&f[1], "\r\n", 2u);
    wait_ticks(r, 3u);
    WAITING(q, 0u, 1u, "\r\n");
    f[1].rx_step = 0u;
    (void)host_says(&f[1], "\r\xFF", 2u); /* and the rest never comes */
    rig_pump(r);
    CHECK(call(r, q, OS9_I_CLOSE, 0u, 0u, 0u) == 0u, "close");
    wait_ticks(r, 10u);

    /* And one who does not: every byte is as it came. */
    CHECK(open_path(r, q, "/N\r") == 0u, "/N again");
    f[1].tx_len = 0u;
    SAYS(q, q->vm.cpu.a, "tcp join 8\r", "OK attaching to connection 8\r");
    CHECK(f[1].tx_len == 0u, "telnet's hello to a browser");
    rig_pump(r);
    WAITING(q, 0u, 1u, "GET /\r\n\xFF\xFB\x01\n");

    /* Kill, which ends one and only one. */
    CHECK(f_call(6809u, NULL) == 9u && f_call(6809u, NULL) == 10u, "calls");
    SAYS(p, 0u, "tcp kill 9\r", "OK killed connection 9\r");
    SAYS(p, 0u, "tcp kill 9\r", "FAIL 123 ");
    CHECK(g_killed == 1u, "%u killed", g_killed);
    wait_ticks(r, 20u);
    WAITING(p, 0u, 0u, "10 6809 192.168.100.200\r");

    CHECK(call(r, q, OS9_I_CLOSE, 0u, 0u, 0u) == 0u, "close");
    wait_ticks(r, 10u);
    CHECK(open_path(r, q, "/N\r") == 0u, "/N for the third");
    SAYS(q, 0u, "tcp join 10\r", "OK attaching to connection 10\r");
    (void)host_says(&f[1], "\nx", 2u);
    rig_pump(r);
    WAITING(q, 0u, 1u, "\nx");

    /* As many as there is room for; and all given back by a close. */
    SAYS(p, 0u, "tcp listen 10\r", "OK ");
    SAYS(p, 0u, "tcp listen 11\r", "OK ");
    SAYS(p, 0u, "tcp listen 12\r", "FAIL 120 ");
    CHECK(call(r, p, OS9_I_CLOSE, 0u, 0u, 0u) == 0u, "close");
    CHECK(f_call(6809u, NULL) == 0u, "still listening");
    wait_ticks(r, 10u);
    CHECK(open_path(r, p, "/N\r") == 0u, "/N once more");
    SAYS(p, 0u, "tcp join 99\r", "FAIL 123 "); /* it does not listen now */
    wait_ticks(r, 3u);
    for (unsigned i = 0; i < OS9_NET_LISTENS; i++) {
        SAYS(p, 0u, "tcp listen 1\r", "FAIL 121 ");
    }
    SAYS(p, 0u, "tcp listen 6809\r", "OK ");
    CHECK(f[0].unasked == 0u && f[1].unasked == 0u, "calls out of turn");
    return 0;
}

/* ---- Real inetd --------------------------------------------------------- */

static bool sent(const fake_t *f, const char *s) {
    size_t n = strlen(s);
    for (size_t i = 0; i + n <= f->tx_len; i++) {
        if (memcmp(f->tx + i, s, n) == 0) return true;
    }
    return false;
}

static unsigned procs(const rig_t *r) { return os9_kernel_active_procs(&r->k); }

static void caller_types(rig_t *r, unsigned ch, const char *s) {
    g_net_fake[ch].tx_len = 0u;
    (void)host_says(&g_net_fake[ch], s, strlen(s));
    settle(r, 90u);
}

/* A caller who gets as far as the shell, on channel `ch`. */
static int log_in(rig_t *r, unsigned ch) {
    fake_t *f = &g_net_fake[ch];
    CHECK(f_call(6809u, "\xFF\xFD\x01\xFF\xFD\x03\xFF\xFB\x1F") != 0u, "nobody answers");
    settle(r, 90u);
    CHECK(sent(f, "\xFF\xFB\x01\xFF\xFB\x03") && sent(f, "User name?: "), "no login: %s", r->out);
    CHECK(sent(f, "\xFF\xFE\x1F") && !sent(f, "Who?"), "telnet's bytes were read as a name");
    caller_types(r, ch, "USER1\r\n");
    CHECK(sent(f, "USER1") && sent(f, "Shell+") && sent(f, "/h0:"), "no shell");
    return 0;
}

static int hang_up(rig_t *r, unsigned ch, unsigned left, const char *when) {
    g_net_fake[ch].st = OS9_NET_CLOSED;
    settle(r, 90u);
    CHECK(procs(r) == left, "%s: %u processes, not %u", when, procs(r), left);
    CHECK(g_net_fake[ch].st == OS9_NET_IDLE && r->net.chan[ch].refs == 0u, "%s: not given back", when);
    return 0;
}

static int test_inetd(rig_t *r) {
    fake_t *f = g_net_fake;
    type(r, "\r"); /* after the Ctrl+C in the keyboard's buffer */
    settle(r, 60u);
    start(r, "inetd&\r");
    settle(r, 60u);
    CHECK(shows(r, "Got netpath and setup ports") && procs(r) == 2u, "inetd: %s", r->out);

    /* Two callers at once, and a shell for each. */
    if (log_in(r, 1u) || log_in(r, 2u)) return 1;
    CHECK(procs(r) == 4u, "%u processes", procs(r));
    f[2].tx_len = 0u;
    caller_types(r, 1u, "date\r\n");
    CHECK(sent(&f[1], "December 22, 2026") && sent(&f[1], "/h0:") && f[2].tx_len == 0u, "the first caller's");
    f[1].tx_len = 0u;
    caller_types(r, 2u, "date\r");
    CHECK(sent(&f[2], "December 22, 2026") && f[1].tx_len == 0u, "the second caller's");

    /* Ctrl+C ends what one runs, and nothing else. */
    caller_types(r, 1u, "tee\r\n");
    CHECK(procs(r) == 5u && !sent(&f[1], "/h0:"), "%u processes with tee", procs(r));
    caller_types(r, 1u, "\x03");
    CHECK(procs(r) == 4u && sent(&f[1], "/h0:"), "%u processes after Ctrl+C", procs(r));
    caller_types(r, 1u, "\r\ndate\r\n");
    CHECK(sent(&f[1], "December 22, 2026"), "no shell after Ctrl+C");

    /* Channel 3 is the last: the caller after it is told to go. */
    CHECK(f_call(6809u, NULL) != 0u, "a third");
    settle(r, 90u);
    CHECK(procs(r) == 5u && g_killed == 0u, "a third caller: %u processes", procs(r));
    CHECK(f_call(6809u, NULL) != 0u, "a fourth");
    settle(r, 90u);
    CHECK(procs(r) == 5u && g_killed == 1u, "a fourth caller: %u killed", g_killed);

    /* They go: from login, from a shell, and from what a shell runs. */
    if (hang_up(r, 3u, 4u, "at login")) return 1;
    if (hang_up(r, 2u, 3u, "at the prompt")) return 1;
    caller_types(r, 1u, "tee\r\n");
    if (hang_up(r, 1u, 2u, "in a program")) return 1;

    /* One who leaves with Esc, and the connection is closed from here. */
    if (log_in(r, 1u)) return 1;
    caller_types(r, 1u, "\x1B");
    CHECK(procs(r) == 2u && f[1].st == OS9_NET_IDLE, "%u processes after Esc", procs(r));

    /* Pages. httpd reads one line, and leaves the rest of the request. */
    start(r, "makdir /h0/WWWROOT\r");
    settle(r, 60u);
    type(r, "echo A page from NitrOS-9 >/h0/WWWROOT/index.html\r");
    settle(r, 60u);
    CHECK(!shows(r, "Error"), "WWWROOT: %s", r->out);
    CHECK(f_call(8809u, "GET /index.html HTTP/1.1\r\nHost: x\r\nAccept: */*\r\n\r\n") != 0u, "httpd");
    settle(r, 90u);
    CHECK(sent(&f[1], "HTTP/1.1 200 OK") && sent(&f[1], "A page from NitrOS-9"), "the page: %.*s",
          (int)f[1].tx_len, f[1].tx);
    CHECK(f[1].tx[0] == 'H' && f[1].st == OS9_NET_IDLE && procs(r) == 2u, "after the page");
    CHECK(f_call(8809u, "GET /none HTTP/1.1\r\n\r\n") != 0u, "httpd again");
    settle(r, 90u);
    CHECK(sent(&f[1], "404 Not Found") && procs(r) == 2u, "no such page: %.*s", (int)f[1].tx_len, f[1].tx);
    return 0;
}

static int test_by_hand(rig_t *r) {
    (void)rig_init(r, OS9_VM_CPU_6809);
    os9_proc_t *p = make_proc(r, 0u, 1u), *q = make_proc(r, 1u, 1u);
    fake_t     *f = g_net_fake;

    /* /N takes the first that is free, and /N2 is itself. */
    CHECK(open_path(r, q, "/N2\r") == 0u && r->net.chan[1].refs == 1u, "/N2");
    CHECK(open_path(r, p, "/N\r") == 0u && r->net.chan[0].refs == 1u, "/N is /N1");
    CHECK(open_path(r, p, "/N\r") == 0u && r->net.chan[2].refs == 1u, "/N is /N3");
    CHECK(open_path(r, p, "/N\r") == 0u && r->net.chan[3].refs == 1u, "/N is /N4");
    CHECK(open_path(r, p, "/N\r") == OS9_E_MNF, "a fifth: %u", result(p));
    CHECK(call(r, p, OS9_I_CLOSE, 2u, 0u, 0u) == 0u, "close");

    /* A full network holds the writer, and nothing is lost. */
    CHECK(strncmp(ask(r, p, 0u, "tcp connect bbs 23\r"), "OK ", 3u) == 0, "connect");
    f[0].tx_limit = 10u;
    CHECK(write_str(r, p, 0u, "abcdefghijklmnopqrstuvwxyz") == 0u && p->state == OS9_PROC_WAIT_IO,
          "a full network took it");
    for (unsigned i = 0; i < 9u; i++) {
        rig_pump(r);
        CHECK(p->state == OS9_PROC_WAIT_IO, "went on too soon");
    }
    f[0].tx_limit = 1000u;
    rig_pump(r);
    CHECK(p->state == OS9_PROC_READY && p->vm.cpu.y == 26u && f[0].tx_len == 26u &&
          memcmp(f[0].tx, "abcdefghijklmnopqrstuvwxyz", 26u) == 0, "%zu written", f[0].tx_len);

    /* A read of more than comes before the end gets what there is; then E$HangUp, and a
     * blocked read ends with the signal. */
    (void)host_says(&f[0], "last\rwords", 10u);
    f[0].st = OS9_NET_CLOSED;
    CHECK(call(r, p, OS9_I_READLN, 0u, 0x800u, 80u) == 0u, "read");
    rig_pump(r);
    CHECK(p->state == OS9_PROC_READY && p->vm.cpu.y == 5u, "a line of %u", p->vm.cpu.y);
    for (unsigned i = 0; i < 100u; i++) { r->ticks++; rig_pump(r); }
    CHECK(p->pending_sig == 0u, "hung up with bytes unread");
    CHECK(call(r, p, OS9_I_READ, 0u, 0x800u, 5u) == 0u && p->vm.cpu.y == 5u, "the rest");
    (void)call(r, p, OS9_I_READ, 0u, 0x800u, 5u);
    CHECK(p->state == OS9_PROC_WAIT_IO, "read past the end: %u", result(p));
    rig_pump(r);
    r->ticks += 10u;
    rig_pump(r);
    CHECK(p->pending_sig == 0u, "hung up after 10 ticks");
    p->pending_sig = 33u; /* telnet's own, for a key */
    r->ticks += 10u;
    rig_pump(r);
    CHECK(p->pending_sig == OS9_S_HUP && p->state == OS9_PROC_READY, "signal %u", p->pending_sig);
    CHECK(q->pending_sig == 0u, "another channel's process had S$HUP");
    r->k.io.on_io_cancel(&r->k, p, OS9_S_HUP, r->k.io.ctx);
    p->pending_sig = 0u;
    CHECK(call(r, p, OS9_I_READ, 0u, 0x800u, 5u) == OS9_E_HANGUP, "read after: %u", result(p));
    CHECK(call(r, p, OS9_I_READLN, 0u, 0x800u, 5u) == OS9_E_HANGUP, "readln after: %u", result(p));
    CHECK(write_str(r, p, 0u, "x") == OS9_E_HANGUP, "write after: %u", result(p));
    CHECK(f[0].tx_len == 26u, "it was sent");

    /* Closed, and not to be had until the network is done with it. */
    f[0].closes = 0u;
    CHECK(call(r, p, OS9_I_CLOSE, 0u, 0u, 0u) == 0u && f[0].closes == 1u, "%u closes", f[0].closes);
    f[0].delay = 1000u;
    CHECK(open_path(r, p, "/N1\r") == OS9_E_DEVBSY, "/N1 while it closes: %u", result(p));
    CHECK(open_path(r, p, "/N\r") == 0u && r->net.chan[2].refs == 1u, "/N took one that closes");
    f[0].delay = 1u;
    CHECK(open_path(r, p, "/N1\r") == 0u, "/N1 after: %u", result(p));
    CHECK(strncmp(ask(r, p, p->vm.cpu.a, "tcp connect bbs 23\r"), "OK ", 3u) == 0, "again");
    CHECK(f[0].unasked == 0u, "%u calls out of turn", f[0].unasked);

    /* A carriage return before the OK is read is the command's, and after it the host's. */
    (void)rig_init(r, OS9_VM_CPU_6809);
    q = make_proc(r, 1u, 1u);
    CHECK(open_path(r, q, "/N4\r") == 0u, "/N4: %u", result(q));
    uint8_t path = q->vm.cpu.a;
    CHECK(write_str(r, q, path, "tcp connect bbs 23\r") == 0u, "command");
    for (unsigned i = 0; i < 20u; i++) rig_pump(r);
    CHECK(write_str(r, q, path, "\r") == 0u && f[3].tx_len == 0u, "the command's own return was sent");
    CHECK(call(r, q, OS9_I_READLN, path, 0x800u, 80u) == 0u && q->vm.cpu.y == 23u, "%u", q->vm.cpu.y);
    rig_pump(r);
    CHECK(write_str(r, q, path, "\r") == 0u && f[3].tx_len == 1u, "a return was not sent");
    CHECK(call(r, q, OS9_I_CLOSE, path, 0u, 0u) == 0u, "close");
    for (unsigned i = 0; i < 20u; i++) rig_pump(r);

    /* Over before anyone looked: still an OK. */
    CHECK(open_path(r, q, "/N4\r") == 0u, "/N4 again: %u", result(q));
    const char *got = ask(r, q, q->vm.cpu.a, "tcp connect brief 7\r");
    CHECK(strncmp(got, "OK ", 3u) == 0, "brief: %s", got);
    return 0;
}

int main(void) {
    rig_t *r = &g_rig;
    if (test_commands(r)) return 1;
    if (test_by_hand(r)) return 1;
    if (test_listen(r)) return 1;
    for (int cpu = 0; cpu < 2; cpu++) {
        (void)rig_init(r, cpu ? OS9_VM_CPU_6309_NAT : OS9_VM_CPU_6809);
        if (!rig_shell(r)) {
            printf("skip: no nos96809l2v030300coco3_dw.dsk (tools/fetch-os9.sh)\n");
            return TEST_SKIP_CODE;
        }
        settle(r, 60u);
        if (test_refused(r)) return 1;
        if (test_session(r)) return 1;
        if (test_peer_close(r)) return 1;
        if (test_stop_connecting(r)) return 1;
        r->net.may_listen = true;
        if (test_inetd(r)) return 1;
        CHECK(g_net_fake[0].unasked == 0u, "%u calls out of turn", g_net_fake[0].unasked);
    }
    TEST_DONE();
}
