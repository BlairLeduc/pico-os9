/* test_os9_kernel.c — M2 end-to-end host tests executing real lwasm-assembled
 * 6809 and 6309 OS-9 Level 2 modules on the native ARM kernel.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "os9_kernel.h"
#include "test_util.h"

static uint8_t      s_ram[64u * OS9_BLOCK_SIZE];
static os9_kernel_t s_kernel;

static char   s_perr_buf[64];
static size_t s_perr_len = 0;

static void capture_perr(os9_kernel_t *k, os9_proc_t *p,
                         const char *msg, size_t len, void *ctx) {
    (void)k;
    (void)p;
    (void)ctx;
    size_t n = (len < sizeof(s_perr_buf) - 1u) ? len : sizeof(s_perr_buf) - 1u;
    memcpy(s_perr_buf, msg, n);
    s_perr_buf[n] = '\0';
    s_perr_len    = n;
}

static size_t load_bin(const char *name, uint8_t *buf, size_t cap) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_TEST_BIN_DIR, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        return 0;
    }
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

static bool load_resident_module(os9_kernel_t *k, const char *filename) {
    uint8_t buf[4096];
    size_t len = load_bin(filename, buf, sizeof(buf));
    if (len == 0) {
        return false;
    }
    int idx = OS9_MOD_INVALID;
    uint8_t err = os9_mod_load_buffer(&k->moddir, &k->mem, buf, len, true, &idx);
    return err == OS9_E_OK && idx >= 0;
}

/* Drive scheduler + 60 Hz ticks until all processes terminate or timeout. */
static bool run_until_idle(os9_kernel_t *k, unsigned max_rounds,
                           uint8_t watch_pid, uint8_t *out_watch_status) {
    bool watch_alive = (watch_pid != 0u);
    for (unsigned r = 0; r < max_rounds; r++) {
        if (watch_alive && os9_kernel_find_proc(k, watch_pid) == NULL) {
            watch_alive = false;
            if (out_watch_status != NULL && k->last_root_exit_pid == watch_pid) {
                *out_watch_status = k->last_root_exit_status;
            }
        }
        if (os9_kernel_active_procs(k) == 0u) {
            return true;
        }
        for (unsigned s = 0; s < 8u; s++) {
            if (!os9_kernel_step(k, 2000u)) {
                break;
            }
            if (watch_alive && os9_kernel_find_proc(k, watch_pid) == NULL) {
                watch_alive = false;
                if (out_watch_status != NULL && k->last_root_exit_pid == watch_pid) {
                    *out_watch_status = k->last_root_exit_status;
                }
            }
        }
        os9_kernel_tick(k);
    }
    return os9_kernel_active_procs(k) == 0u;
}

/* SYNC and CWAI wait for an interrupt, and the one a program can count on is
 * the clock's: the original Rogue polls the keyboard, then SYNCs. Each must
 * take a tick, use no CPU while it waits, and leave the registers alone. */
static int test_interrupt_waits(os9_vm_cpu_mode_t mode) {
    static const uint8_t code[] = {
        0x8Eu, 0x12u, 0x34u,    /* 0100 ldx  #$1234 */
        0x13u,                  /* 0103 sync        */
        0x0Cu, 0x20u,           /* 0104 inc  <$20   */
        0x3Cu, 0xAFu,           /* 0106 cwai #$AF   */
        0x0Cu, 0x21u,           /* 0108 inc  <$21   */
        0x20u, 0xF7u,           /* 010A bra  $0103  */
    };
    static const uint8_t zero[2] = { 0u, 0u };
    os9_kernel_init(&s_kernel, s_ram, 64u, mode);
    if (!load_resident_module(&s_kernel, "mod_worker6809.os9")) {
        return 1;
    }
    uint8_t     err = 0u;
    uint8_t     pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "K", 1u, &err);
    os9_proc_t *p   = os9_kernel_find_proc(&s_kernel, pid);
    CHECK(p != NULL && os9_vm_copy_to_guest(&p->vm, 0x0100u, code, sizeof(code)) &&
          os9_vm_copy_to_guest(&p->vm, 0x0020u, zero, sizeof(zero)),
          "mode %d: could not set up the waiting process", (int)mode);
    p->vm.cpu.pc = 0x0100u;
    p->vm.cpu.dp = 0u;
    uint16_t sp  = p->vm.cpu.s;

    for (unsigned t = 0u; t < 10u; t++) {
        unsigned steps = 0u;
        while (steps < 50u && os9_kernel_step(&s_kernel, 2000u)) {
            steps++;
        }
        CHECK(steps < 50u, "mode %d: the CPU never went idle in the wait", (int)mode);
        os9_kernel_tick(&s_kernel);
    }
    uint8_t n[2] = { 0u, 0u };
    CHECK(os9_vm_copy_from_guest(&p->vm, 0x0020u, n, sizeof(n)) &&
          n[0] == 5u && n[1] == 4u,
          "mode %d: 10 ticks should end 5 SYNCs and 4 CWAIs, got %u and %u (one due)",
          (int)mode, n[0], n[1]);

    /* A signal is an interrupt too: it ends the tenth wait, then a SYNC. */
    (void)os9_kernel_step(&s_kernel, 2000u);
    CHECK(p->state == OS9_PROC_SLEEP, "mode %d: expected a SYNC", (int)mode);
    CHECK(os9_kernel_send_signal(&s_kernel, pid, OS9_S_WAKE) == OS9_E_OK, "S$Wake");
    (void)os9_kernel_step(&s_kernel, 2000u);
    CHECK(os9_vm_copy_from_guest(&p->vm, 0x0020u, n, sizeof(n)) &&
          n[0] == 6u && n[1] == 5u,
          "mode %d: S$Wake did not end the SYNC: %u and %u", (int)mode, n[0], n[1]);
    os9_kernel_tick(&s_kernel);
    (void)os9_kernel_step(&s_kernel, 2000u);
    CHECK(p->vm.cpu.x == 0x1234u && p->vm.cpu.s == sp,
          "mode %d: a wait changed X=$%04X or S=$%04X (was $%04X)",
          (int)mode, p->vm.cpu.x, p->vm.cpu.s, sp);
    return 0;
}

int main(void) {
    os9_kernel_init(&s_kernel, s_ram, 64u, OS9_VM_CPU_6809);

    os9_io_hooks_t hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.on_perr = capture_perr;
    os9_kernel_set_io_hooks(&s_kernel, &hooks);

    if (!load_resident_module(&s_kernel, "mod_data.os9") ||
        !load_resident_module(&s_kernel, "mod_worker6809.os9") ||
        !load_resident_module(&s_kernel, "mod_worker6309.os9") ||
        !load_resident_module(&s_kernel, "mod_parent.os9")) {
        fprintf(stderr, "skip: lwasm OS-9 test modules not built\n");
        return TEST_SKIP_CODE;
    }

    uint16_t baseline_free = s_kernel.mem.free_blocks;
    CHECK(baseline_free == 60u, "expected 60 free blocks after 4 resident mods, got %u",
          baseline_free);

    /* 1. F$Mem growth across 8 KB boundary, E$DelSP guard, and legal shrink. */
    uint8_t err = 0;
    uint8_t status = 0xFFu;
    uint8_t pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "M", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Worker6809(M) failed: err=%u", err);
    CHECK(run_until_idle(&s_kernel, 200u, pid, &status), "Worker6809(M) did not finish");
    CHECK(status == 0u,
          "Worker6809(M) exit status=%u (expected 0)", status);
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after Worker6809(M): free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 2. Utility syscalls (F$TPS, F$ID, F$SUser, F$Time/STime, F$PrsNam,
     *    F$CmpNam, F$SchBit/AllBit/DelBit, F$Link/NMLink/UnLink/UnLoad, F$PErr). */
    s_perr_len = 0;
    status = 0xFFu;
    pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "U", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Worker6809(U) failed: err=%u", err);
    CHECK(run_until_idle(&s_kernel, 200u, pid, &status), "Worker6809(U) did not finish");
    CHECK(status == 0u,
          "Worker6809(U) exit status=%u (expected 0)", status);
    CHECK(strcmp(s_perr_buf, "Error #221\r") == 0,
          "F$PErr output mismatch: '%s'", s_perr_buf);
    CHECK(s_kernel.time.year == 126u && s_kernel.time.month == 12u &&
          s_kernel.time.day == 10u,
          "F$STime did not persist date");
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after Worker6809(U): free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 3. Kernel inspection (F$GBlkMp, F$GModDr+F$CpyMem, F$GPrDsc+F$CpyMem)
     *    exercising exact mfree, mdir, and procs sequences (§8 #5-#7). */
    status = 0xFFu;
    pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "I", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Worker6809(I) failed: err=%u", err);
    CHECK(run_until_idle(&s_kernel, 200u, pid, &status), "Worker6809(I) did not finish");
    CHECK(status == 0u,
          "Worker6809(I) exit status=%u (expected 0)", status);
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after Worker6809(I): free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 4. Multi-process coordinator (Parent):
     *    - Forks 2 concurrent reentrant Worker6809('E') children
     *    - Forks HD6309 native Worker6309('A') (even with default_cpu_mode=6809!)
     *    - Forks 6809 sleeper with F$Icpt -> parent wakes with F$Send(42) -> RTI
     *    - Forks 6309 native sleeper with F$Icpt -> parent wakes with F$Send(33)
     *      -> verifies W preserved across 14-byte E=1 frame + RTI
     *    - Forks infinite sleeper -> parent kills with S$Kill -> exits E$PrcAbt (228)
     *    - Forks Worker6809('C') -> F$Chain to Worker6309('P') -> exits own PID
     *    - Reaps all 7 via F$Wait + verifies E$NoChld. */
    status = 0xFFu;
    pid = os9_kernel_spawn(&s_kernel, "Parent", 0u, 0u, NULL, 0u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Parent failed: err=%u", err);
    CHECK(run_until_idle(&s_kernel, 500u, pid, &status), "Parent did not finish");
    CHECK(status == 0u,
          "Parent pid=%u exit status=%u (expected 0) last_root=(pid=%u st=%u) fault=(pid=%u reason=%d pc=$%04X addr=$%04X)",
          pid, status, s_kernel.last_root_exit_pid, s_kernel.last_root_exit_status,
          s_kernel.last_fault_pid, (int)s_kernel.last_fault_reason,
          s_kernel.last_fault_pc, s_kernel.last_fault_addr);
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after Parent multi-proc run: free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 5. Extra Tier A coverage: F$CRC, F$SSWI (SWI3+RTI), F$SPrior, F$CRCMod,
     *    and F$VModul (dynamic module validation + registration + F$UnLoad). */
    status = 0xFFu;
    pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "X", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Worker6809(X) failed: err=%u", err);
    CHECK(run_until_idle(&s_kernel, 200u, pid, &status), "Worker6809(X) did not finish");
    CHECK(status == 0u, "Worker6809(X) exit status=%u (expected 0)", status);
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after Worker6809(X): free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 5b. F$MapBlk and F$ClrBlk (fmapblk.asm, fclrblk.asm). The program exits
     *     with a block still mapped: F$Exit lets it go, and the free block it
     *     held and let go is free again. */
    status = 0xFFu;
    pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "B", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Worker6809(B) failed: err=%u", err);
    CHECK(run_until_idle(&s_kernel, 200u, pid, &status), "Worker6809(B) did not finish");
    CHECK(status == 0u, "Worker6809(B) exit status=%u (expected 0)", status);
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after Worker6809(B): free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 5c. F$ClrBlk over a hole in the data area, where a block the process does
     *     not hold has been mapped (as SS.AScrn maps a screen): it is unmapped,
     *     not released. F$Mem $C000 puts data in slots 0-5; slot 5 is emptied,
     *     the "screen" goes in 5-6, and F$ClrBlk empties both. */
    {
        static const uint8_t code[] = {
            0xCCu, 0xC0u, 0x00u,        /* 0100 ldd  #$C000      */
            0x10u, 0x3Fu, 0x07u,        /* 0103 os9  F$Mem       */
            0x25u, 0x19u,               /* 0106 bcs  $0121       */
            0xCEu, 0xA0u, 0x00u,        /* 0108 ldu  #$A000      */
            0xC6u, 0x01u,               /* 010B ldb  #1          */
            0x10u, 0x3Fu, 0x50u,        /* 010D os9  F$ClrBlk    */
            0x25u, 0x0Fu,               /* 0110 bcs  $0121       */
            0x13u,                      /* 0112 sync             */
            0xCEu, 0xA0u, 0x00u,        /* 0113 ldu  #$A000      */
            0xC6u, 0x02u,               /* 0116 ldb  #2          */
            0x10u, 0x3Fu, 0x50u,        /* 0118 os9  F$ClrBlk    */
            0x25u, 0x04u,               /* 011B bcs  $0121       */
            0x5Fu,                      /* 011D clrb             */
            0x10u, 0x3Fu, 0x06u,        /* 011E os9  F$Exit      */
            0x10u, 0x3Fu, 0x06u,        /* 0121 os9  F$Exit (B)  */
        };
        pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "K", 1u, &err);
        os9_proc_t *hp = os9_kernel_find_proc(&s_kernel, pid);
        CHECK(hp != NULL && os9_vm_copy_to_guest(&hp->vm, 0x0100u, code, sizeof(code)),
              "could not set up the F$ClrBlk hole process");
        hp->vm.cpu.pc = 0x0100u;
        for (unsigned i = 0; i < 20u && hp->state != OS9_PROC_SLEEP; i++) {
            (void)os9_kernel_step(&s_kernel, 2000u);
        }
        CHECK(hp->state == OS9_PROC_SLEEP && hp->data_blocks == 6u &&
              hp->vm.dat.block[5] == OS9_DAT_FREE && hp->vm.dat.block[6] == OS9_DAT_FREE,
              "F$Mem and F$ClrBlk did not leave slots 5-6 free");
        uint16_t scr = os9_mem_alloc_contig(&s_kernel.mem, 2u, OS9_BLK_RAM_IN_USE, true);
        CHECK(scr != OS9_DAT_FREE, "no blocks for the screen");
        for (unsigned j = 0; j < 2u; j++) {
            os9_vm_map_slot(&hp->vm, 5u + j, (uint16_t)(scr + j),
                            os9_mem_ptr(&s_kernel.mem, (uint16_t)(scr + j)), OS9_DAT_PROT_RW);
        }
        CHECK(os9_kernel_send_signal(&s_kernel, pid, OS9_S_WAKE) == OS9_E_OK, "S$Wake");
        status = 0xFFu;
        CHECK(run_until_idle(&s_kernel, 100u, pid, &status), "hole process did not finish");
        CHECK(status == 0u, "F$ClrBlk over the hole: exit status=%u", status);
        CHECK(s_kernel.mem.flags[scr] != OS9_BLK_FREE &&
              s_kernel.mem.flags[scr + 1u] != OS9_BLK_FREE &&
              s_kernel.mem.refcnt[scr] == 1u && s_kernel.mem.refcnt[scr + 1u] == 1u,
              "F$ClrBlk released a block it did not hold: flags %u %u refcnt %u %u",
              s_kernel.mem.flags[scr], s_kernel.mem.flags[scr + 1u],
              s_kernel.mem.refcnt[scr], s_kernel.mem.refcnt[scr + 1u]);
        os9_mem_release(&s_kernel.mem, scr);
        os9_mem_release(&s_kernel.mem, (uint16_t)(scr + 1u));
        CHECK(s_kernel.mem.free_blocks == baseline_free,
              "memory leak after F$ClrBlk over the hole: free=%u expected=%u",
              s_kernel.mem.free_blocks, baseline_free);
    }

    /* 5d. F$GBlkMp from a program, into a buffer across a slot boundary: a
     *     screen's block shows as RAM in use ($01), as GrfDrv's F$AlHRAM leaves it
     *     (§8 #5), which is how EOU's Thexder finds its window's screen. */
    {
        static const uint8_t code[] = {
            0xCCu, 0x40u, 0x00u,        /* 0100 ldd  #$4000      */
            0x10u, 0x3Fu, 0x07u,        /* 0103 os9  F$Mem       */
            0x25u, 0x0Du,               /* 0106 bcs  $0115       */
            0x8Eu, 0x1Fu, 0xE0u,        /* 0108 ldx  #$1FE0      */
            0x10u, 0x3Fu, 0x19u,        /* 010B os9  F$GBlkMp    */
            0x25u, 0x05u,               /* 010E bcs  $0115       */
            0x13u,                      /* 0110 sync             */
            0x5Fu,                      /* 0111 clrb             */
            0x10u, 0x3Fu, 0x06u,        /* 0112 os9  F$Exit      */
            0x10u, 0x3Fu, 0x06u,        /* 0115 os9  F$Exit (B)  */
        };
        /* Past the first $20 blocks, so that its byte is in the second slot. */
        static uint16_t pad[0x20];
        unsigned n_pad = 0u;
        uint16_t vid = OS9_DAT_FREE;
        while (n_pad < 0x20u) {
            uint16_t blk = os9_mem_alloc(&s_kernel.mem, OS9_BLK_RAM_IN_USE, false);
            if (blk == OS9_DAT_FREE || blk >= 0x20u) {
                os9_mem_release(&s_kernel.mem, blk);
                break;
            }
            pad[n_pad++] = blk;
        }
        vid = os9_mem_alloc(&s_kernel.mem, OS9_BLK_VID_RAM, false);
        CHECK(vid != OS9_DAT_FREE && vid >= 0x20u,
              "no block for the screen past $20 (%u)", vid);
        pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "K", 1u, &err);
        os9_proc_t *gp = os9_kernel_find_proc(&s_kernel, pid);
        CHECK(gp != NULL && os9_vm_copy_to_guest(&gp->vm, 0x0100u, code, sizeof(code)),
              "could not set up the F$GBlkMp process");
        gp->vm.cpu.pc = 0x0100u;
        for (unsigned i = 0; i < 20u && gp->state != OS9_PROC_SLEEP; i++) {
            (void)os9_kernel_step(&s_kernel, 2000u);
        }
        CHECK(gp->state == OS9_PROC_SLEEP && gp->vm.cpu.y == s_kernel.mem.num_blocks,
              "F$GBlkMp did not return: state %d Y=%u", (int)gp->state, gp->vm.cpu.y);
        bool same = true;
        uint8_t got = 0u;
        for (uint16_t i = 0; i < s_kernel.mem.num_blocks; i++) {
            uint8_t v = 0xEEu;
            (void)os9_vm_read8(&gp->vm, (uint16_t)(0x1FE0u + i), &v);
            same = same && v == os9_mem_blkmap_flag(&s_kernel.mem, i);
            if (i == vid) got = v;
        }
        CHECK(same && got == OS9_BLK_RAM_IN_USE && s_kernel.mem.flags[vid] == OS9_BLK_VID_RAM,
              "F$GBlkMp gave the screen's block $%02X, or another block wrong", got);
        CHECK(os9_kernel_send_signal(&s_kernel, pid, OS9_S_WAKE) == OS9_E_OK, "S$Wake");
        status = 0xFFu;
        CHECK(run_until_idle(&s_kernel, 100u, pid, &status) && status == 0u,
              "F$GBlkMp process: exit status=%u", status);
        os9_mem_release(&s_kernel.mem, vid);
        for (unsigned j = 0; j < n_pad; j++) os9_mem_release(&s_kernel.mem, pad[j]);
        CHECK(s_kernel.mem.free_blocks == baseline_free,
              "memory leak after F$GBlkMp: free=%u expected=%u",
              s_kernel.mem.free_blocks, baseline_free);
    }

    /* 6. External hardware/kernel signal (Ctrl+C -> S$Intrpt) kills unintercepted
     *    sleeping process with exit status == OS9_S_INTRPT (3), and a second
     *    pending signal returns E$USigP (233). */
    pid = os9_kernel_spawn(&s_kernel, "Worker6809", 0u, 0u, "K", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn Worker6809(K) failed");
    /* Let it enter infinite F$Sleep(0). */
    for (unsigned i = 0; i < 5u; i++) {
        os9_kernel_step(&s_kernel, 2000u);
    }
    os9_proc_t *sleeper = os9_kernel_find_proc(&s_kernel, pid);
    CHECK(sleeper != NULL && sleeper->state == OS9_PROC_SLEEP && !sleeper->sleep_timed,
          "Worker6809(K) should be in infinite sleep");
    CHECK(os9_kernel_send_signal(&s_kernel, pid, OS9_S_INTRPT) == OS9_E_OK,
          "kernel send S$Intrpt failed");
    CHECK(os9_kernel_send_signal(&s_kernel, pid, OS9_S_ABORT) == OS9_E_USIGP,
          "second pending signal must return E$USigP");
    status = 0xFFu;
    CHECK(run_until_idle(&s_kernel, 100u, pid, &status), "signalled sleeper did not exit");
    CHECK(status == OS9_S_INTRPT,
          "expected exit status %u, got %u",
          OS9_S_INTRPT, status);
    CHECK(s_kernel.mem.free_blocks == baseline_free,
          "memory leak after S$Intrpt: free=%u expected=%u",
          s_kernel.mem.free_blocks, baseline_free);

    /* 7. Verify 60 Hz calendar rollover (23:59:59 + 60 ticks -> next day 00:00:00). */
    os9_time_t t = { 126u, 12u, 31u, 23u, 59u, 59u, 0u };
    os9_kernel_set_time(&s_kernel, &t);
    for (unsigned i = 0; i < OS9_TPS; i++) {
        os9_kernel_tick(&s_kernel);
    }
    CHECK(s_kernel.time.year == 127u && s_kernel.time.month == 1u &&
          s_kernel.time.day == 1u && s_kernel.time.hour == 0u &&
          s_kernel.time.min == 0u && s_kernel.time.sec == 0u,
          "year rollover failed: %u-%u-%u %u:%u:%u",
          s_kernel.time.year, s_kernel.time.month, s_kernel.time.day,
          s_kernel.time.hour, s_kernel.time.min, s_kernel.time.sec);

    /* 8. SYNC and CWAI wait for the next tick, in both CPU modes. */
    if (test_interrupt_waits(OS9_VM_CPU_6809) != 0 ||
        test_interrupt_waits(OS9_VM_CPU_6309_NAT) != 0) {
        return 1;
    }

    TEST_DONE();
}
