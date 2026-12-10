/* test_vm_6309.c — M1 host test: HD6309 native-mode opcodes, TFM, DIV0 & ILL. */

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

static uint32_t rd_be32(const uint8_t *p) {
    return ((uint32_t)rd_be16(p) << 16) | rd_be16(p + 2);
}

static bool on_swi2(os9_vm_t *vm, uint8_t func, void *ctx) {
    (void)ctx;
    if (func == 0x0Cu) {
        vm->cpu.a  = 0x07u;
        vm->cpu.cc = (uint8_t)(vm->cpu.cc & ~MC6809_CC_C);
        return true;
    }
    return false;
}

int main(void) {
    memset(s_ram0, 0, sizeof(s_ram0));
    memset(s_ram1, 0, sizeof(s_ram1));
    memset(s_code, 0, sizeof(s_code));

    if (!load_bin(PICO_OS9_TEST_BIN_DIR "/vm_6309.bin", s_code, sizeof(s_code))) {
        fprintf(stderr, "SKIP: vm_6309.bin not built (lwasm missing?)\n");
        return TEST_SKIP_CODE;
    }

    uint16_t entry_start = rd_be16(s_code + 0x0000);
    uint16_t entry_div0  = rd_be16(s_code + 0x0002);
    uint16_t entry_ill   = rd_be16(s_code + 0x0004);

    os9_vm_t vm;
    os9_vm_init(&vm, OS9_VM_CPU_6309_NAT);
    os9_vm_map_slot(&vm, 0u, 0u, s_ram0, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 1u, 1u, s_ram1, OS9_DAT_PROT_RW);
    os9_vm_map_slot(&vm, 7u, 7u, s_code, OS9_DAT_PROT_RO);
    os9_vm_set_swi2_handler(&vm, on_swi2, NULL);

    vm.cpu.pc = entry_start;
    os9_vm_run(&vm, 50000u);

    CHECK(vm.stop_reason == OS9_VM_STOP_YIELD, "expected YIELD, got %d", vm.stop_reason);
    CHECK((vm.cpu.md & HD6309_MD_NM) != 0u, "HD6309 native mode must be set");
    CHECK(rd_be32(s_ram0 + 0x0020) == 500000u,
          "MULD 1000*500 expected 500000, got %lu", (unsigned long)rd_be32(s_ram0 + 0x0020));
    CHECK(rd_be16(s_ram0 + 0x0024) == 200u && rd_be16(s_ram0 + 0x0026) == 714u,
          "DIVQ 500000/700 expected rem=200 quot=714, got rem=%u quot=%u",
          rd_be16(s_ram0 + 0x0024), rd_be16(s_ram0 + 0x0026));
    CHECK(s_ram0[0x0028] == 12u && s_ram0[0x0029] == 76u,
          "DIVD 1000/13 expected rem=12 quot=76, got rem=%u quot=%u",
          s_ram0[0x0028], s_ram0[0x0029]);
    CHECK(rd_be16(s_ram0 + 0x002A) == 0xCAFEu,
          "W register must survive SWI2 intact: got $%04X", rd_be16(s_ram0 + 0x002A));

    /* Verify TFM X+,Y+ copied all 32 bytes cleanly across slot 0 -> slot 1. */
    for (unsigned i = 0; i < 32u; i++) {
        CHECK(s_ram1[0x0010u + i] == (uint8_t)(0x10u + i),
              "TFM byte %u mismatch: got $%02X", i, s_ram1[0x0010u + i]);
    }

    /* DIVD #0 -> OS9_VM_STOP_TRAP_DIV0 with MD.D0 set. */
    vm.cpu.pc = entry_div0;
    os9_vm_run(&vm, 200u);
    CHECK(vm.stop_reason == OS9_VM_STOP_TRAP_DIV0 && (vm.cpu.md & HD6309_MD_D0) != 0u,
          "expected TRAP_DIV0 with MD.D0, got reason=%d md=$%02X",
          vm.stop_reason, vm.cpu.md);

    /* Illegal opcode ($10 $FF) -> OS9_VM_STOP_TRAP_ILL with MD.IL set. */
    vm.cpu.md = HD6309_MD_NM;
    vm.cpu.pc = entry_ill;
    os9_vm_run(&vm, 200u);
    CHECK(vm.stop_reason == OS9_VM_STOP_TRAP_ILL && (vm.cpu.md & HD6309_MD_IL) != 0u &&
          vm.fault_pc == entry_ill,
          "expected TRAP_ILL at $%04X, got reason=%d md=$%02X pc=$%04X",
          entry_ill, vm.stop_reason, vm.cpu.md, vm.fault_pc);

    TEST_DONE();
}
