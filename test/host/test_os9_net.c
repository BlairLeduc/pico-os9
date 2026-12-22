/* test_os9_net.c — /N and NitrOS-9's own telnet (os9_net.h, design.md §7 M11), over a
 * network of the test's own.
 *
 *   - the commands and their answers, right, wrong, too long and corrected;
 *   - real `telnet` from NitrOS-9 3.3.0's DriveWire disk: a session, `$03` and `$05` from
 *     the host as data, typing and data together, a slow connection, a long flood, and
 *     Ctrl+Y and Q; refused, unknown, unanswered and no network, each its error;
 *   - the other end's close: all it sent is shown, then S$HUP, and telnet says so;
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
    for (unsigned i = 0; i < OS9_NET_CHANS; i++) g_net_fake[i].tx_limit = sizeof(g_net_fake[i].tx);
    os9_kernel_init(&r->k, r->ram, BLOCKS, cpu);
    os9_mem_mark_not_ram(&r->k.mem, BLOCKS - 1u);
    os9_time_t now = { .year = 126, .month = 12, .day = 22, .hour = 18 };
    os9_kernel_set_time(&r->k, &now);
    os9_io_init(&r->io);
    os9_io_attach_kernel(&r->io, &r->k);
    os9_scf_dev_init(&r->term, t_tx, r, 80u, 24u, false);
    (void)os9_io_register_scf(&r->io, "term", &r->term);
    const os9_net_ops_t ops = { g_net_fake, f_connect, f_status, f_room, f_send, f_recv, f_close };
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
    r->sectors = (uint32_t)(n / OS9_SECTOR_SIZE);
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
        CHECK(g_net_fake[0].unasked == 0u, "%u calls out of turn", g_net_fake[0].unasked);
    }
    TEST_DONE();
}
