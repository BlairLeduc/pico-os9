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

/* $FF00-$FFFF is the CoCo 3's I/O page whatever the DAT maps there, so a
 * program can write to it: Koronis Rift sets a PIA bit at $FF20 on its way to
 * a rift, and its own module is in that slot. There is no hardware here to
 * take the write, but it is no fault, and the module must not change. */
static int test_io_page_writes(os9_vm_cpu_mode_t mode, bool mapped) {
    static const uint8_t code[] = {
        0xB6u, 0xFFu, 0x20u,    /* 0100 lda >$FF20 */
        0x8Au, 0x02u,           /* 0103 ora #2     */
        0xB7u, 0xFFu, 0x20u,    /* 0105 sta >$FF20 */
        0xFDu, 0xFFu, 0x00u,    /* 0108 std >$FF00 */
        0xFDu, 0xFFu, 0xFEu,    /* 010B std >$FFFE */
        0x0Cu, 0x10u,           /* 010E inc <$10   */
        0xB7u, 0xFEu, 0xFFu,    /* 0110 sta >$FEFF: below the page, to the module
                                 *      if one is mapped, else a fault (§8 #29) */
        0x7Eu, 0x40u, 0x00u,    /* 0113 jmp  $4000: a fetch from nothing faults */
    };
    static uint8_t ram[OS9_BLOCK_SIZE], top[OS9_BLOCK_SIZE];
    memset(ram, 0, sizeof(ram));
    memset(top, 0x55, sizeof(top));
    memcpy(ram + 0x0100, code, sizeof(code));

    os9_vm_t vm;
    os9_vm_init(&vm, mode);
    os9_vm_map_slot(&vm, 0u, 0u, ram, OS9_DAT_PROT_RW);
    if (mapped) {
        os9_vm_map_slot(&vm, 7u, 7u, top, OS9_DAT_PROT_RO);
    } else {
        ram[0x0100] = 0x86u;    /* lda #2, ora #2: only writes are let through */
        ram[0x0101] = 0x02u;
        ram[0x0102] = 0x12u;
    }
    vm.cpu.pc = 0x0100u;
    os9_vm_run(&vm, 200u);

    if (mapped) {
        CHECK(ram[0x0010] == 1u && vm.stop_reason == OS9_VM_STOP_FAULT_RD &&
              vm.fault_addr == 0x4000u,
              "mode %d: expected $FEFF to land and the jump to fault, got reason=%d addr=$%04X",
              (int)mode, vm.stop_reason, vm.fault_addr);
    } else {
        CHECK(ram[0x0010] == 1u && vm.stop_reason == OS9_VM_STOP_FAULT_WR &&
              vm.fault_addr == 0xFEFFu,
              "mode %d unmapped: expected only $FEFF to fault, got reason=%d addr=$%04X",
              (int)mode, vm.stop_reason, vm.fault_addr);
    }
    bool same = true;
    for (unsigned i = 0; i < sizeof(top); i++) {
        same = same && top[i] == ((mapped && i == 0x1EFFu) ? 0x57u : 0x55u);
    }
    CHECK(same, "mode %d mapped %d: the I/O page was written to the R/O module, or $FEFF "
          "was not: $1EFF=$%02X", (int)mode, (int)mapped, top[0x1EFF]);
    return 0;
}

static bool count_swi2(os9_vm_t *vm, uint8_t func, void *ctx) {
    (void)vm; (void)func;
    (*(unsigned *)ctx)++;
    return true;
}

/* An instruction whose operand runs on into an empty slot faults on that fetch,
 * and the CPU finishes it with $FF for the byte. What it ends in must not
 * happen: a store to a module that other processes share, a store to RAM, or a
 * system call. */
static int test_fetch_fault(os9_vm_cpu_mode_t mode) {
    static const struct { uint8_t op[2]; const char *what; } k_cases[] = {
        { { 0xB7u, 0xE0u }, "sta >$E0xx, to the module" },
        { { 0xFDu, 0x00u }, "std >$00xx, to RAM" },
        { { 0x10u, 0x3Fu }, "os9 call" },
    };
    static uint8_t ram[OS9_BLOCK_SIZE], top[OS9_BLOCK_SIZE];
    for (unsigned i = 0; i < sizeof(k_cases) / sizeof(k_cases[0]); i++) {
        memset(ram, 0x12, sizeof(ram));
        memset(top, 0x55, sizeof(top));
        ram[0x1FFE] = k_cases[i].op[0];
        ram[0x1FFF] = k_cases[i].op[1];
        unsigned calls = 0;
        os9_vm_t vm;
        os9_vm_init(&vm, mode);
        os9_vm_map_slot(&vm, 0u, 0u, ram, OS9_DAT_PROT_RW);
        os9_vm_map_slot(&vm, 7u, 7u, top, OS9_DAT_PROT_RO);
        os9_vm_set_swi2_handler(&vm, count_swi2, &calls);
        vm.cpu.pc = 0x1FFEu;
        os9_vm_run(&vm, 100u);
        CHECK(vm.stop_reason == OS9_VM_STOP_FAULT_RD && vm.fault_addr == 0x2000u,
              "mode %d, %s: expected a fault fetching $2000, got reason=%d addr=$%04X",
              (int)mode, k_cases[i].what, vm.stop_reason, vm.fault_addr);
        CHECK(top[0x00FF] == 0x55u && ram[0x00FF] == 0x12u && ram[0x0100] == 0x12u &&
              calls == 0u, "mode %d, %s: it happened ($E0FF=$%02X $00FF=$%02X calls=%u)",
              (int)mode, k_cases[i].what, top[0x00FF], ram[0x00FF], calls);
    }
    return 0;
}

/* A 6309 TFM reads with its PC back at the TFM: the bytes it takes from an empty
 * slot are data, $FF, and no fetch, even with the TFM just after that slot. */
static int test_tfm_from_nothing(void) {
    static uint8_t ram[OS9_BLOCK_SIZE];
    memset(ram, 0, sizeof(ram));
    ram[0x0000] = 0x11u; ram[0x0001] = 0x38u; ram[0x0002] = 0x12u; /* 8000 tfm x+,y+ */
    ram[0x0003] = 0x15u;                                             /* 8003 illegal   */
    os9_vm_t vm;
    os9_vm_init(&vm, OS9_VM_CPU_6309_NAT);
    os9_vm_map_slot(&vm, 4u, 4u, ram, OS9_DAT_PROT_RW);
    vm.cpu.pc = 0x8000u;
    vm.cpu.x  = 0x6000u;   /* slot 3, empty */
    vm.cpu.y  = 0x8100u;
    vm.cpu.w  = 4u;
    vm.cpu.s  = 0x9F00u; /* the trap stacks its frame */
    os9_vm_run(&vm, 200u);
    CHECK(vm.stop_reason == OS9_VM_STOP_TRAP_ILL &&
          ram[0x100] == 0xFFu && ram[0x103] == 0xFFu && ram[0x104] == 0u,
          "TFM from an empty slot: reason=%d addr=$%04X, copied $%02X..$%02X",
          vm.stop_reason, vm.fault_addr, ram[0x100], ram[0x103]);
    return 0;
}

int main(void) {
    if (test_fetch_fault(OS9_VM_CPU_6809) != 0 ||
        test_fetch_fault(OS9_VM_CPU_6309_NAT) != 0 ||
        test_tfm_from_nothing() != 0) {
        return 1;
    }
    for (int mapped = 0; mapped < 2; mapped++) {
        if (test_io_page_writes(OS9_VM_CPU_6809, mapped != 0) != 0 ||
            test_io_page_writes(OS9_VM_CPU_6309_NAT, mapped != 0) != 0) {
            return 1;
        }
    }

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

    /* A read from unmapped slot 2 ($4000) goes on with $FF, as NitrOS-9 maps
     * DAT.Free, RAM, there (design.md §8 #29); the jump there faults on the
     * fetch. */
    vm.cpu.pc = entry_fault_read;
    s_ram0[0x0020] = 0u;
    os9_vm_run(&vm, 100u);
    CHECK(vm.stop_reason == OS9_VM_STOP_FAULT_RD && vm.fault_addr == 0x4000u &&
          s_ram0[0x0020] == 0xFFu,
          "expected $FF stored, then FAULT_RD fetching $4000, got reason=%d addr=$%04X "
          "stored=$%02X", vm.stop_reason, vm.fault_addr, s_ram0[0x0020]);

    /* A write to the R/O code slot 7 ($E000) lands, as NitrOS-9 protects
     * nothing and a program may change its own code (§8 #29); it then runs on
     * into the HCF of the next entry. */
    uint8_t orig0 = s_code[0];
    vm.cpu.pc = entry_fault_write;
    os9_vm_run(&vm, 100u);
    CHECK(vm.stop_reason == OS9_VM_STOP_TRAP_ILL && s_code[0] == 0x55u,
          "expected $55 at $E000 and then the HCF, got reason=%d $E000=$%02X",
          vm.stop_reason, s_code[0]);
    s_code[0] = orig0;

    /* Undocumented HCF ($14) traps cleanly instead of hanging. */
    vm.cpu.pc = entry_fault_hcf;
    os9_vm_run(&vm, 100u);
    CHECK(vm.stop_reason == OS9_VM_STOP_TRAP_ILL && vm.fault_pc == entry_fault_hcf,
          "expected TRAP_ILL on HCF, got reason=%d pc=$%04X",
          vm.stop_reason, vm.fault_pc);

    TEST_DONE();
}
