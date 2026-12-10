/* test_vm_trap.c — M1 host test: SWI/SWI2/SWI3 & signal E=1 frames + RTI
 * verified on both MC6809 (12-byte frame) and HD6309-native (14-byte frame). */

#include <stdio.h>
#include <string.h>

#include "os9_vm.h"
#include "test_util.h"

static uint8_t s_ram0[OS9_BLOCK_SIZE];
static uint8_t s_code[OS9_BLOCK_SIZE];

static bool load_bin(const char *path, uint8_t *dst, size_t max_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(dst, 1, max_len, f);
    fclose(f);
    return n > 0;
}

static uint16_t rd_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static bool swi2_cb(os9_vm_t *vm, uint8_t func, void *ctx) {
    unsigned *count = (unsigned *)ctx;
    (*count)++;
    if (func == 0x25u) {
        mc6809_set_d(&vm->cpu, 60u);
        vm->cpu.cc = (uint8_t)(vm->cpu.cc & ~MC6809_CC_C);
        return true;
    }
    if (func == 0x06u) {
        return false;
    }
    return false;
}

static int run_for_mode(os9_vm_cpu_mode_t mode, const char *label) {
    uint16_t v_swi_all       = rd_be16(s_code + 0x0000);
    uint16_t v_swi_handler   = rd_be16(s_code + 0x0002);
    uint16_t v_swi3_handler  = rd_be16(s_code + 0x0004);
    uint16_t v_sig_loop      = rd_be16(s_code + 0x0006);
    uint16_t v_sig_handler   = rd_be16(s_code + 0x0008);
    uint16_t v_swi2_override = rd_be16(s_code + 0x000A);
    uint16_t v_swi2_custom   = rd_be16(s_code + 0x000C);
    uint16_t v_swi_unset     = rd_be16(s_code + 0x000E);

    /* 1. Test SWI, SWI3, and SWI2 (continue + yield) + RTI. */
    memset(s_ram0, 0, sizeof(s_ram0));
    os9_vm_t vm;
    os9_vm_init(&vm, mode);
    os9_vm_map_slot(&vm, 0u, 0u, s_ram0, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 7u, 7u, s_code, OS9_DAT_PROT_RO);

    CHECK(os9_vm_set_swi_vec(&vm, 1u, v_swi_handler), "%s: set SWI vec", label);
    CHECK(os9_vm_set_swi_vec(&vm, 3u, v_swi3_handler), "%s: set SWI3 vec", label);
    CHECK(!os9_vm_set_swi_vec(&vm, 0u, 0x1000u) && !os9_vm_set_swi_vec(&vm, 4u, 0x1000u),
          "%s: invalid SWI code must be rejected", label);

    unsigned swi2_calls = 0;
    os9_vm_set_swi2_handler(&vm, swi2_cb, &swi2_calls);
    vm.cpu.w  = 0xBEEFu;
    vm.cpu.pc = v_swi_all;

    os9_vm_run(&vm, 20000u);

    CHECK(vm.stop_reason == OS9_VM_STOP_YIELD, "%s: expected YIELD, got %d", label, vm.stop_reason);
    CHECK(s_ram0[0x40] == 1u && s_ram0[0x41] == 1u,
          "%s: SWI/SWI3 handlers did not run (%u, %u)", label, s_ram0[0x40], s_ram0[0x41]);
    CHECK((s_ram0[0x42] & (MC6809_CC_I | MC6809_CC_F)) == (MC6809_CC_I | MC6809_CC_F),
          "%s: SWI must set I and F in handler (cc=$%02X)", label, s_ram0[0x42]);
    CHECK((s_ram0[0x43] & (MC6809_CC_I | MC6809_CC_F)) == 0u,
          "%s: SWI3 must not set I/F (cc=$%02X)", label, s_ram0[0x43]);
    CHECK((s_ram0[0x5A] & (MC6809_CC_I | MC6809_CC_F)) == 0u,
          "%s: RTI after SWI must restore clear I/F (cc=$%02X)", label, s_ram0[0x5A]);
    CHECK(rd_be16(s_ram0 + 0x50) == 0x1122u && rd_be16(s_ram0 + 0x52) == 0x3344u &&
          rd_be16(s_ram0 + 0x54) == 0x5566u && rd_be16(s_ram0 + 0x56) == 0x7788u &&
          rd_be16(s_ram0 + 0x58) == 0x1F00u,
          "%s: registers/S corrupted across SWI+RTI", label);
    CHECK(rd_be16(s_ram0 + 0x60) == 0x1122u && rd_be16(s_ram0 + 0x68) == 0x1F00u,
          "%s: registers/S corrupted across SWI3+RTI", label);
    CHECK(swi2_calls == 2u && rd_be16(s_ram0 + 0x6A) == 60u,
          "%s: SWI2 continue/yield failed (calls=%u, D=%u)",
          label, swi2_calls, rd_be16(s_ram0 + 0x6A));
    if (mode == OS9_VM_CPU_6309_NAT) {
        CHECK(vm.cpu.w == 0xBEEFu, "%s: W must survive SWI/SWI3+RTI: got $%04X", label, vm.cpu.w);
    }

    /* 2. Test signal delivery mid-loop + RTI (12 B on 6809, 14 B with W on 6309-nat). */
    memset(s_ram0, 0, sizeof(s_ram0));
    os9_vm_init(&vm, mode);
    os9_vm_map_slot(&vm, 0u, 0u, s_ram0, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 7u, 7u, s_code, OS9_DAT_PROT_RO);
    os9_vm_set_swi2_handler(&vm, swi2_cb, &swi2_calls);

    vm.cpu.pc = v_sig_loop;
    vm.cpu.w  = 0xA55Au;
    /* Run partway through the 200-iteration loop. */
    os9_vm_run(&vm, 300u);
    CHECK(vm.stop_reason == OS9_VM_STOP_SLICE, "%s: expected mid-loop SLICE", label);

    uint16_t s_before = vm.cpu.s;
    CHECK(os9_vm_deliver_signal(&vm, 0x83u, v_sig_handler, 0x0400u),
          "%s: os9_vm_deliver_signal failed", label);
    uint16_t expected_frame = (mode == OS9_VM_CPU_6309_NAT) ? 14u : 12u;
    CHECK((uint16_t)(s_before - vm.cpu.s) == expected_frame,
          "%s: signal frame size expected %u, got %u",
          label, expected_frame, (uint16_t)(s_before - vm.cpu.s));

    /* Resume: signal handler runs, clobbers regs, executes RTI, loop finishes! */
    os9_vm_run(&vm, 20000u);
    CHECK(vm.stop_reason == OS9_VM_STOP_YIELD,
          "%s: loop after signal RTI did not finish (stop=%d)", label, vm.stop_reason);
    CHECK(s_ram0[0x80] == 0x83u && rd_be16(s_ram0 + 0x82) == 0x0400u && s_ram0[0x84] == 1u,
          "%s: signal handler saw wrong sig/U/count ($%02X, $%04X, %u)",
          label, s_ram0[0x80], rd_be16(s_ram0 + 0x82), s_ram0[0x84]);
    CHECK(rd_be16(s_ram0 + 0x70) == 600u && rd_be16(s_ram0 + 0x72) == 0x5678u &&
          rd_be16(s_ram0 + 0x74) == 0x1234u && rd_be16(s_ram0 + 0x76) == 0x1F00u,
          "%s: interrupted loop corrupted after signal RTI (sum=%u Y=$%04X U=$%04X S=$%04X)",
          label, rd_be16(s_ram0 + 0x70), rd_be16(s_ram0 + 0x72),
          rd_be16(s_ram0 + 0x74), rd_be16(s_ram0 + 0x76));
    if (mode == OS9_VM_CPU_6309_NAT) {
        CHECK(vm.cpu.w == 0xA55Au, "%s: W corrupted across signal+RTI: got $%04X", label, vm.cpu.w);
    }

    /* 3. Signal delivery onto unmapped stack fails safely without modifying PC/S. */
    vm.cpu.s  = 0x4000u;
    uint16_t saved_pc = vm.cpu.pc;
    CHECK(!os9_vm_deliver_signal(&vm, 0x03u, v_sig_handler, 0x0400u),
          "%s: signal delivery to unmapped stack must return false", label);
    CHECK(vm.cpu.s == 0x4000u && vm.cpu.pc == saved_pc,
          "%s: failed signal delivery must not alter S/PC", label);

    /* 4. SWI2 without callback stops with OS9_VM_STOP_SWI2. */
    os9_vm_set_swi2_handler(&vm, NULL, NULL);
    vm.cpu.pc = v_swi_all;
    os9_vm_set_swi_vec(&vm, 1u, v_swi_handler);
    os9_vm_set_swi_vec(&vm, 3u, v_swi3_handler);
    os9_vm_run(&vm, 5000u);
    CHECK(vm.stop_reason == OS9_VM_STOP_SWI2 && vm.trap_func == 0x25u,
          "%s: callback-less SWI2 expected STOP_SWI2 func=$25, got %d/$%02X",
          label, vm.stop_reason, vm.trap_func);

    /* 5. Custom F$SSWI A=2 overrides SWI2 into guest vector + RTI. */
    memset(s_ram0, 0, sizeof(s_ram0));
    os9_vm_init(&vm, mode);
    os9_vm_map_slot(&vm, 0u, 0u, s_ram0, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 7u, 7u, s_code, OS9_DAT_PROT_RO);
    os9_vm_set_swi_vec(&vm, 2u, v_swi2_custom);
    vm.cpu.pc = v_swi2_override;
    os9_vm_run(&vm, 500u);
    CHECK(s_ram0[0x94] == 1u && rd_be16(s_ram0 + 0x90) == 0x4242u &&
          rd_be16(s_ram0 + 0x92) == 0x1F00u,
          "%s: custom SWI2 vector failed (cnt=%u D=$%04X S=$%04X)",
          label, s_ram0[0x94], rd_be16(s_ram0 + 0x90), rd_be16(s_ram0 + 0x92));

    /* 6. Unset SWI vector stops cleanly with OS9_VM_STOP_SWI_UNSET. */
    os9_vm_init(&vm, mode);
    os9_vm_map_slot(&vm, 0u, 0u, s_ram0, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 7u, 7u, s_code, OS9_DAT_PROT_RO);
    vm.cpu.pc = v_swi_unset;
    os9_vm_run(&vm, 200u);
    CHECK(vm.stop_reason == OS9_VM_STOP_SWI_UNSET,
          "%s: unset SWI expected STOP_SWI_UNSET, got %d", label, vm.stop_reason);

    return 0;
}

int main(void) {
    memset(s_code, 0, sizeof(s_code));
    if (!load_bin(PICO_OS9_TEST_BIN_DIR "/vm_trap.bin", s_code, sizeof(s_code))) {
        fprintf(stderr, "SKIP: vm_trap.bin not built (lwasm missing?)\n");
        return TEST_SKIP_CODE;
    }

    if (run_for_mode(OS9_VM_CPU_6809, "6809") != 0) return 1;
    if (run_for_mode(OS9_VM_CPU_6309_EMU, "6309-emu") != 0) return 1;
    if (run_for_mode(OS9_VM_CPU_6309_NAT, "6309-nat") != 0) return 1;

    TEST_DONE();
}
