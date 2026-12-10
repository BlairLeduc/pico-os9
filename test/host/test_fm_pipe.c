/* test_fm_pipe.c — Host unit tests for Native ARM OS-9 PipeMan (M3). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fm_pipe.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "test_util.h"

static int load_dummy_mod(os9_kernel_t *k) {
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
    os9_put_be16(&mod[11], 0x1000u);
    mod[16] = 'p'; mod[17] = 'i'; mod[18] = 'p' | 0x80u;
    mod[20] = 0x20u; mod[21] = 0xFEu;
    uint8_t crc[3] = { 0xFFu, 0xFFu, 0xFFu };
    os9_crc_update(crc, mod, sizeof(mod) - 3u);
    mod[sizeof(mod) - 3u] = (uint8_t)~crc[0];
    mod[sizeof(mod) - 2u] = (uint8_t)~crc[1];
    mod[sizeof(mod) - 1u] = (uint8_t)~crc[2];

    int midx = OS9_MOD_INVALID;
    CHECK(os9_mod_load_buffer(&k->moddir, &k->mem, mod, sizeof(mod), true, &midx) == OS9_E_OK,
          "load dummy mod");
    return 0;
}

static int write_guest_str(os9_proc_t *p, uint16_t addr, const char *s) {
    for (size_t i = 0; s[i] != '\0'; i++) {
        CHECK(os9_vm_write8(&p->vm, (uint16_t)(addr + i), (uint8_t)s[i]), "write str");
    }
    CHECK(os9_vm_write8(&p->vm, (uint16_t)(addr + strlen(s)), 0x0Du), "write CR");
    return 0;
}

int main(void) {
    static uint8_t      ram[32u * OS9_BLOCK_SIZE];
    static os9_kernel_t k;
    static os9_io_t     io;

    os9_kernel_init(&k, ram, 32u, OS9_VM_CPU_6809);
    os9_io_init(&io);
    os9_io_attach_kernel(&io, &k);
    if (load_dummy_mod(&k) != 0) return 1;

    uint8_t err = OS9_E_OK;
    uint8_t pid_w = os9_kernel_spawn(&k, "pip", 0u, 0u, "\r", 1u, &err);
    uint8_t pid_r = os9_kernel_spawn(&k, "pip", 0u, 0u, "\r", 1u, &err);
    CHECK(pid_w >= 2u && pid_r >= 2u, "spawn writer/reader");
    os9_proc_t *pw = os9_kernel_find_proc(&k, pid_w);
    os9_proc_t *pr = os9_kernel_find_proc(&k, pid_r);

    /* 1. Unnamed /pipe shared across two processes (blocking write > 1024 B + EOF). */
    if (write_guest_str(pw, 0x0100u, "/pipe") != 0) return 1;
    pw->vm.cpu.a = OS9_MODE_UPDAT;
    pw->vm.cpu.x = 0x0100u;
    CHECK(k.io.on_io_call(&k, pw, OS9_I_OPEN, k.io.ctx), "open /pipe");
    CHECK((pw->vm.cpu.cc & MC6809_CC_C) == 0u, "open /pipe ok");
    uint8_t wpath = pw->vm.cpu.a;

    uint8_t sys_id = pw->paths[wpath];
    CHECK(sys_id > 0u, "sys_id=%u", (unsigned)sys_id);
    os9_path_t *pd = &io.paths[sys_id - 1u];
    pd->refcount++;
    os9_pipe_dup(&pd->u.pipe);
    pr->paths[0] = sys_id;

    /* Writer writes 2000 bytes (> 1024 B ring) -> blocks in WAIT_IO. */
    for (uint16_t i = 0; i < 2000u; i++) {
        CHECK(os9_vm_write8(&pw->vm, (uint16_t)(0x0200u + i), (uint8_t)(i & 0xFFu)), "fill wbuf");
    }
    pw->vm.cpu.a = wpath;
    pw->vm.cpu.x = 0x0200u;
    pw->vm.cpu.y = 2000u;
    CHECK(!k.io.on_io_call(&k, pw, OS9_I_WRITE, k.io.ctx), "write should block");
    CHECK(pw->state == OS9_PROC_WAIT_IO, "writer WAIT_IO");

    /* Reader checks SS.Ready (255) and SS.ScSiz (E$UnkSvc). */
    pr->vm.cpu.a = 0u;
    pr->vm.cpu.b = OS9_SS_READY;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_GETSTT, k.io.ctx), "ss.ready");
    CHECK((pr->vm.cpu.cc & MC6809_CC_C) == 0u && pr->vm.cpu.b == 255u, "ready b=%u", (unsigned)pr->vm.cpu.b);

    pr->vm.cpu.a = 0u;
    pr->vm.cpu.b = OS9_SS_SCSIZ;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_GETSTT, k.io.ctx), "ss.scsiz");
    CHECK((pr->vm.cpu.cc & MC6809_CC_C) != 0u && pr->vm.cpu.b == OS9_E_UNKSVC, "scsiz E$UnkSvc");

    /* Reader reads first 1200 bytes -> wakes writer to finish all 2000 bytes. */
    pr->vm.cpu.a = 0u;
    pr->vm.cpu.x = 0x0200u;
    pr->vm.cpu.y = 1200u;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_READ, k.io.ctx), "read 1200");
    CHECK((pr->vm.cpu.cc & MC6809_CC_C) == 0u && pr->vm.cpu.y == 1200u, "read1 y=%u", (unsigned)pr->vm.cpu.y);
    CHECK(pw->state == OS9_PROC_READY, "writer woken");
    CHECK((pw->vm.cpu.cc & MC6809_CC_C) == 0u && pw->vm.cpu.y == 2000u, "write y=%u", (unsigned)pw->vm.cpu.y);

    /* Writer closes pipe. Reader reads remaining 800 bytes and then gets E$EOF. */
    pw->vm.cpu.a = wpath;
    CHECK(k.io.on_io_call(&k, pw, OS9_I_CLOSE, k.io.ctx), "writer close");

    pr->vm.cpu.a = 0u;
    pr->vm.cpu.x = 0x0200u + 1200u;
    pr->vm.cpu.y = 1000u;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_READ, k.io.ctx), "read remaining");
    CHECK((pr->vm.cpu.cc & MC6809_CC_C) == 0u && pr->vm.cpu.y == 800u, "read2 y=%u", (unsigned)pr->vm.cpu.y);

    for (uint16_t i = 0; i < 2000u; i++) {
        uint8_t b = 0u;
        CHECK(os9_vm_read8(&pr->vm, (uint16_t)(0x0200u + i), &b), "read back");
        CHECK(b == (uint8_t)(i & 0xFFu), "byte %u mismatch", (unsigned)i);
    }

    pr->vm.cpu.a = 0u;
    pr->vm.cpu.x = 0x0200u;
    pr->vm.cpu.y = 16u;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_READ, k.io.ctx), "read eof");
    CHECK((pr->vm.cpu.cc & MC6809_CC_C) != 0u && pr->vm.cpu.b == OS9_E_EOF, "expected E$EOF");

    pr->vm.cpu.a = 0u;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_CLOSE, k.io.ctx), "reader close");

    /* 2. Named pipe /pipe/hello survives writer close while data remains. */
    if (write_guest_str(pw, 0x0100u, "/pipe/hello") != 0) return 1;
    pw->vm.cpu.a = OS9_MODE_UPDAT;
    pw->vm.cpu.x = 0x0100u;
    CHECK(k.io.on_io_call(&k, pw, OS9_I_OPEN, k.io.ctx), "open named pipe");
    uint8_t npw = pw->vm.cpu.a;

    if (write_guest_str(pw, 0x0180u, "named-ok") != 0) return 1;
    pw->vm.cpu.a = npw;
    pw->vm.cpu.x = 0x0180u;
    pw->vm.cpu.y = 9u;
    CHECK(k.io.on_io_call(&k, pw, OS9_I_WRITLN, k.io.ctx), "writln named");
    CHECK((pw->vm.cpu.cc & MC6809_CC_C) == 0u && pw->vm.cpu.y == 9u, "named put=%u", (unsigned)pw->vm.cpu.y);

    pw->vm.cpu.a = npw;
    CHECK(k.io.on_io_call(&k, pw, OS9_I_CLOSE, k.io.ctx), "close named writer");

    if (write_guest_str(pr, 0x0100u, "/pipe/HELLO") != 0) return 1;
    pr->vm.cpu.a = OS9_MODE_READ;
    pr->vm.cpu.x = 0x0100u;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_OPEN, k.io.ctx), "open named reader");
    uint8_t npr = pr->vm.cpu.a;

    pr->vm.cpu.a = npr;
    pr->vm.cpu.x = 0x0180u;
    pr->vm.cpu.y = 32u;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_READLN, k.io.ctx), "readln named");
    CHECK((pr->vm.cpu.cc & MC6809_CC_C) == 0u && pr->vm.cpu.y == 9u, "named got=%u", (unsigned)pr->vm.cpu.y);

    uint8_t out[9];
    for (int i = 0; i < 9; i++) {
        CHECK(os9_vm_read8(&pr->vm, (uint16_t)(0x0180u + i), &out[i]), "read named");
    }
    CHECK(memcmp(out, "named-ok\r", 9u) == 0, "named line mismatch");

    pr->vm.cpu.a = npr;
    CHECK(k.io.on_io_call(&k, pr, OS9_I_CLOSE, k.io.ctx), "close named reader");

    TEST_DONE();
}
