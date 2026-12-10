/* test_vm_6809.c — M1 host test: MC6809 execution, DAT isolation & SWI2 seam. */

#include <stdio.h>
#include <string.h>

#include "os9_vm.h"
#include "test_util.h"

static uint8_t s_ram0[OS9_BLOCK_SIZE];
static uint8_t s_ram1[OS9_BLOCK_SIZE];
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

typedef struct {
    unsigned id_calls;
    unsigned exit_calls;
    uint8_t  exit_code;
    uint16_t sp_at_swi2;
} swi2_state_t;

static bool on_swi2(os9_vm_t *vm, uint8_t func, void *ctx) {
    swi2_state_t *st = (swi2_state_t *)ctx;
    if (func == 0x0Cu) {
        st->id_calls++;
        st->sp_at_swi2 = vm->cpu.s;
        vm->cpu.a  = 0x2Au;
        vm->cpu.y  = 0x1234u;
        vm->cpu.cc = (uint8_t)(vm->cpu.cc & ~MC6809_CC_C);
        return true;  /* continue executing slice */
    }
    if (func == 0x06u) {
        st->exit_calls++;
        st->exit_code = vm->cpu.b;
        return false; /* yield / stop */
    }
    vm->cpu.b  = 0xD0u;
    vm->cpu.cc |= MC6809_CC_C;
    return true;
}

int main(void) {
    memset(s_ram0, 0, sizeof(s_ram0));
    memset(s_ram1, 0, sizeof(s_ram1));
    memset(s_code, 0, sizeof(s_code));

    if (!load_bin(PICO_OS9_TEST_BIN_DIR "/vm_6809.bin", s_code, sizeof(s_code))) {
        fprintf(stderr, "SKIP: vm_6809.bin not built (lwasm missing?)\n");
        return TEST_SKIP_CODE;
    }

    uint16_t entry_start       = rd_be16(s_code + 0x0000);
    uint16_t entry_fault_read  = rd_be16(s_code + 0x0002);
    uint16_t entry_fault_write = rd_be16(s_code + 0x0004);
    uint16_t entry_fault_hcf   = rd_be16(s_code + 0x0006);

    os9_vm_t vm;
    os9_vm_init(&vm, OS9_VM_CPU_6809);
    os9_vm_map_slot(&vm, 0u, 0u, s_ram0, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 1u, 1u, s_ram1, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 7u, 7u, s_code, OS9_DAT_PROT_RO);

    swi2_state_t st = { 0 };
    os9_vm_set_swi2_handler(&vm, on_swi2, &st);
    vm.cpu.pc = entry_start;

    os9_vm_run(&vm, 50000u);

    CHECK(vm.stop_reason == OS9_VM_STOP_YIELD, "expected YIELD on F$Exit, got %d", vm.stop_reason);
    CHECK(st.id_calls == 1u && st.exit_calls == 1u && st.exit_code == 0u,
          "syscall counts/exit mismatch: id=%u exit=%u code=%u",
          st.id_calls, st.exit_calls, st.exit_code);
    CHECK(st.sp_at_swi2 == 0x1F00u,
          "SWI2 must not push onto guest S: got $%04X", st.sp_at_swi2);
    CHECK(rd_be16(s_ram0 + 0x0010) == 5050u,
          "sum(1..100) expected 5050, got %u", rd_be16(s_ram0 + 0x0010));
    CHECK(rd_be16(s_ram1 + 0x0010) == 0x0A78u,
          "cross-slot sum expected $0A78, got $%04X", rd_be16(s_ram1 + 0x0010));
    CHECK(s_ram0[0x0012] == 0x2Au && rd_be16(s_ram0 + 0x0014) == 0x1234u &&
          rd_be16(s_ram0 + 0x0016) == 0xBEEFu,
          "SWI2 register handoff mismatch: A=$%02X Y=$%04X X=$%04X",
          s_ram0[0x0012], rd_be16(s_ram0 + 0x0014), rd_be16(s_ram0 + 0x0016));

    /* Verify cross-slot guest copy helper across $1FF8..$2007. */
    uint8_t cross[16];
    CHECK(os9_vm_copy_from_guest(&vm, 0x1FF8u, cross, sizeof(cross)),
          "copy_from_guest across slot 0/1 boundary failed");
    for (unsigned i = 0; i < 16u; i++) {
        CHECK(cross[i] == (uint8_t)(0xA0u + i), "cross[%u]=$%02X", i, cross[i]);
    }
    CHECK(!os9_vm_copy_from_guest(&vm, 0x4000u, cross, 4u),
          "copy_from_guest on unmapped slot must fail");
    CHECK(!os9_vm_copy_to_guest(&vm, 0xE000u, cross, 4u),
          "copy_to_guest on R/O code slot must fail");

    /* Fault read from unmapped slot 2 ($4000). */
    vm.cpu.pc = entry_fault_read;
    os9_vm_run(&vm, 100u);
    CHECK(vm.stop_reason == OS9_VM_STOP_FAULT_RD && vm.fault_addr == 0x4000u,
          "expected FAULT_RD at $4000, got reason=%d addr=$%04X",
          vm.stop_reason, vm.fault_addr);

    /* Fault write to read-only slot 7 ($E000). */
    uint8_t orig0 = s_code[0];
    vm.cpu.pc = entry_fault_write;
    os9_vm_run(&vm, 100u);
    CHECK(vm.stop_reason == OS9_VM_STOP_FAULT_WR && vm.fault_addr == 0xE000u,
          "expected FAULT_WR at $E000, got reason=%d addr=$%04X",
          vm.stop_reason, vm.fault_addr);
    CHECK(s_code[0] == orig0, "read-only code slot was mutated!");

    /* Undocumented HCF ($14) traps cleanly instead of hanging. */
    vm.cpu.pc = entry_fault_hcf;
    os9_vm_run(&vm, 100u);
    CHECK(vm.stop_reason == OS9_VM_STOP_TRAP_ILL && vm.fault_pc == entry_fault_hcf,
          "expected TRAP_ILL on HCF, got reason=%d pc=$%04X",
          vm.stop_reason, vm.fault_pc);

    TEST_DONE();
}
