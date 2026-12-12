/* test_fm_scf.c — Host unit tests for Native ARM OS-9 SCF File Manager (M3). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fm_scf.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "test_util.h"

typedef struct {
    uint8_t buf[512];
    size_t  len;
} tx_cap_t;

static void cap_tx(void *ctx, uint8_t ch) {
    tx_cap_t *c = (tx_cap_t *)ctx;
    if (c->len < sizeof(c->buf)) {
        c->buf[c->len++] = ch;
    }
}

static void feed_str(os9_io_t *io, os9_kernel_t *k, os9_scf_dev_t *dev, const char *s) {
    while (*s != '\0') {
        os9_io_scf_feed(io, k, dev, (uint8_t)*s++);
    }
}

static int make_dummy_proc(os9_kernel_t *k, uint8_t *ram, uint8_t *out_pid) {
    os9_kernel_init(k, ram, 16u, OS9_VM_CPU_6809);
    uint8_t mod[32];
    memset(mod, 0, sizeof(mod));
    mod[0] = 0x87u; mod[1] = 0xCDu;
    os9_put_be16(&mod[2], sizeof(mod));
    os9_put_be16(&mod[4], 16u);
    mod[6] = OS9_MT_PRGRM | OS9_ML_OBJCT;
    mod[7] = OS9_MA_REENT | 1u;
    uint8_t par = 0xFFu;
    for (int i = 0; i < 8; i++) {
        par ^= mod[i];
    }
    mod[8] = par;
    os9_put_be16(&mod[9], 20u);
    os9_put_be16(&mod[11], 0x0400u);
    mod[16] = 't'; mod[17] = 's'; mod[18] = 't' | 0x80u;
    mod[20] = 0x20u; mod[21] = 0xFEu;
    uint8_t crc[3] = { 0xFFu, 0xFFu, 0xFFu };
    os9_crc_update(crc, mod, sizeof(mod) - 3u);
    mod[sizeof(mod) - 3u] = (uint8_t)~crc[0];
    mod[sizeof(mod) - 2u] = (uint8_t)~crc[1];
    mod[sizeof(mod) - 1u] = (uint8_t)~crc[2];

    int midx = OS9_MOD_INVALID;
    CHECK(os9_mod_load_buffer(&k->moddir, &k->mem, mod, sizeof(mod), true, &midx) == OS9_E_OK,
          "load dummy mod");
    uint8_t err = OS9_E_OK;
    *out_pid = os9_kernel_spawn(k, "tst", 0u, 0u, "\r", 1u, &err);
    CHECK(*out_pid >= 2u && err == OS9_E_OK, "spawn dummy err=%u", (unsigned)err);
    return 0;
}

int main(void) {
    static uint8_t      ram[16u * OS9_BLOCK_SIZE];
    static os9_kernel_t k;
    static os9_io_t     io;

    uint8_t pid = 0u;
    if (make_dummy_proc(&k, ram, &pid) != 0) return 1;
    os9_io_init(&io);
    os9_io_attach_kernel(&io, &k);

    tx_cap_t tx;
    memset(&tx, 0, sizeof(tx));
    os9_scf_dev_t term;
    os9_scf_dev_init(&term, cap_tx, &tx, 53u, 32u, false);
    CHECK(os9_io_register_scf(&io, "term", &term) >= 0, "reg term");
    CHECK(os9_io_init_proc(&io, &k, pid, "/term", NULL, NULL) == OS9_E_OK, "init proc");

    os9_proc_t *p = os9_kernel_find_proc(&k, pid);
    CHECK(p != NULL, "find proc");

    /* 1. Test I$WritLn cooked (auto-LF after CR). */
    const char *greeting = "Hi!\rSKIP";
    for (size_t i = 0; i < strlen(greeting); i++) {
        CHECK(os9_vm_write8(&p->vm, (uint16_t)(0x0100u + i), (uint8_t)greeting[i]), "vm write");
    }
    p->vm.cpu.a = 1u;
    p->vm.cpu.x = 0x0100u;
    p->vm.cpu.y = (uint16_t)strlen(greeting);
    CHECK(k.io.on_io_call(&k, p, OS9_I_WRITLN, k.io.ctx), "writln call");
    CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "writln carry");
    CHECK(p->vm.cpu.y == 4u, "writln y=%u", (unsigned)p->vm.cpu.y);
    CHECK(tx.len == 5u && memcmp(tx.buf, "Hi!\r\n", 5u) == 0, "writln tx mismatch");

    /* 2. Test I$ReadLn blocking, backspace edit, and wakeup on CR. */
    tx.len = 0u;
    p->vm.cpu.a = 0u;
    p->vm.cpu.x = 0x0200u;
    p->vm.cpu.y = 64u;
    CHECK(!k.io.on_io_call(&k, p, OS9_I_READLN, k.io.ctx), "readln should block");
    CHECK(p->state == OS9_PROC_WAIT_IO, "state WAIT_IO");
    CHECK(os9_io_scf_has_waiter(&io, &term), "has waiter");

    feed_str(&io, &k, &term, "abx\b");
    CHECK(p->state == OS9_PROC_WAIT_IO, "still waiting before CR");
    feed_str(&io, &k, &term, "c\r");
    CHECK(p->state == OS9_PROC_READY, "woken on CR");
    CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "readln ok");
    CHECK(p->vm.cpu.y == 4u, "readln y=%u", (unsigned)p->vm.cpu.y);
    uint8_t got[4];
    for (int i = 0; i < 4; i++) {
        CHECK(os9_vm_read8(&p->vm, (uint16_t)(0x0200u + i), &got[i]), "vm read");
    }
    CHECK(memcmp(got, "abc\r", 4u) == 0, "edited line mismatch");
    CHECK(tx.len == 9u && memcmp(tx.buf, "abx\b \bc\r\n", 9u) == 0, "echo mismatch");

    /* 3. Test SS.ScSiz, SS.DevNm, and SS.Opt round-trip. */
    p->vm.cpu.a = 1u;
    p->vm.cpu.b = OS9_SS_SCSIZ;
    CHECK(k.io.on_io_call(&k, p, OS9_I_GETSTT, k.io.ctx), "scsiz call");
    CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "scsiz ok");
    CHECK(p->vm.cpu.x == 53u && p->vm.cpu.y == 32u, "scsiz %ux%u",
          (unsigned)p->vm.cpu.x, (unsigned)p->vm.cpu.y);

    p->vm.cpu.a = 0u;
    p->vm.cpu.b = OS9_SS_DEVNM;
    p->vm.cpu.x = 0x0280u;
    CHECK(k.io.on_io_call(&k, p, OS9_I_GETSTT, k.io.ctx), "devnm call");
    CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "devnm ok");
    uint8_t dnm[4];
    for (int i = 0; i < 4; i++) {
        CHECK(os9_vm_read8(&p->vm, (uint16_t)(0x0280u + i), &dnm[i]), "read dnm");
    }
    CHECK(dnm[0] == 't' && dnm[1] == 'e' && dnm[2] == 'r' && dnm[3] == ('m' | 0x80u), "dnm mismatch");

    p->vm.cpu.a = 0u;
    p->vm.cpu.b = OS9_SS_OPT;
    p->vm.cpu.x = 0x0300u;
    CHECK(k.io.on_io_call(&k, p, OS9_I_GETSTT, k.io.ctx), "opt get");
    CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "opt get ok");
    uint8_t eko = 0u;
    CHECK(os9_vm_read8(&p->vm, 0x0300u + OS9_SCF_EKO, &eko) && eko == 1u, "eko=1");
    CHECK(os9_vm_write8(&p->vm, 0x0300u + OS9_SCF_EKO, 0u), "set eko=0");
    CHECK(k.io.on_io_call(&k, p, OS9_I_SETSTT, k.io.ctx), "opt set");
    CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "opt set ok");

    /* 4. Test Ctrl-C interrupts blocked ReadLn with S$Intrpt. */
    p->sig_vec = 0x0350u;
    p->vm.cpu.a = 0u;
    p->vm.cpu.x = 0x0200u;
    p->vm.cpu.y = 64u;
    CHECK(!k.io.on_io_call(&k, p, OS9_I_READLN, k.io.ctx), "block before ctrl-c");
    CHECK(p->state == OS9_PROC_WAIT_IO, "state WAIT_IO 2");
    os9_io_scf_feed(&io, &k, &term, OS9_C_INTR);
    CHECK(p->state == OS9_PROC_READY, "woken by ctrl-c");
    CHECK(p->pending_sig == OS9_S_INTRPT, "sig=%u", (unsigned)p->pending_sig);
    p->pending_sig = 0u;
    term.rx_count = term.rx_head = term.rx_tail = 0u;

    /* 5. Test PD.PAU / PD.PAG page pause (`tmode pause`) and Ctrl-W pause. */
    p->vm.cpu.a = 1u;
    p->vm.cpu.b = OS9_SS_OPT;
    p->vm.cpu.x = 0x0300u;
    CHECK(k.io.on_io_call(&k, p, OS9_I_GETSTT, k.io.ctx), "opt get for pau");
    CHECK(os9_vm_write8(&p->vm, 0x0300u + OS9_SCF_PAU, 1u), "set pau=1");
    CHECK(os9_vm_write8(&p->vm, 0x0300u + OS9_SCF_PAG, 3u), "set pag=3");
    CHECK(k.io.on_io_call(&k, p, OS9_I_SETSTT, k.io.ctx), "opt set pau=1 pag=3");

    const char *ln = "row\r";
    for (int i = 0; i < 4; i++) {
        CHECK(os9_vm_write8(&p->vm, (uint16_t)(0x0400u + i), (uint8_t)ln[i]), "write ln");
    }
    /* First 2 lines complete immediately (lines_left 3 -> 2 -> 1). */
    for (int n = 0; n < 2; n++) {
        p->vm.cpu.a = 1u;
        p->vm.cpu.x = 0x0400u;
        p->vm.cpu.y = 4u;
        CHECK(k.io.on_io_call(&k, p, OS9_I_WRITLN, k.io.ctx), "line %d ok", n + 1);
        CHECK((p->vm.cpu.cc & MC6809_CC_C) == 0u, "line %d no err", n + 1);
    }
    /* 3rd line blocks at end-of-page before emitting CR. */
    p->vm.cpu.a = 1u;
    p->vm.cpu.x = 0x0400u;
    p->vm.cpu.y = 4u;
    CHECK(!k.io.on_io_call(&k, p, OS9_I_WRITLN, k.io.ctx), "line 3 pauses");
    CHECK(p->state == OS9_PROC_WAIT_IO && term.paused, "paused on page end");
    /* Pressing space resumes output and consumes the keypress. */
    os9_io_scf_feed(&io, &k, &term, ' ');
    CHECK(p->state == OS9_PROC_READY && !term.paused, "resumed by keypress");
    CHECK(term.rx_count == 0u, "resume key consumed");

    /* Ctrl-W manually pauses subsequent cooked output until next keypress. */
    os9_io_scf_feed(&io, &k, &term, OS9_C_PAUS);
    CHECK(term.paused, "ctrl-w paused");
    p->vm.cpu.a = 1u;
    p->vm.cpu.x = 0x0400u;
    p->vm.cpu.y = 4u;
    CHECK(!k.io.on_io_call(&k, p, OS9_I_WRITLN, k.io.ctx), "blocked by ctrl-w");
    os9_io_scf_feed(&io, &k, &term, ' ');
    CHECK(p->state == OS9_PROC_READY && !term.paused, "resumed after ctrl-w");

    /* M8: Raw input (^W followed by 'x') with no blocked writer preserves both bytes. */
    term.rx_count = term.rx_head = term.rx_tail = 0u;
    os9_io_scf_feed(&io, &k, &term, OS9_C_PAUS);
    os9_io_scf_feed(&io, &k, &term, 'x');
    CHECK(!term.paused && term.rx_count == 2u, "M8: raw ^W + x queued (rx=%u)",
          (unsigned)term.rx_count);

    TEST_DONE();
}
