/* test_os9_ini.c — Host unit tests for /os9/os9.ini parser & serializer (M9). */
#include "test_util.h"

#include <string.h>

#include "os9_bench.h"
#include "os9_defs.h"
#include "os9_ini.h"

static int test_defaults(void) {
    os9_ini_t cfg;
    os9_ini_defaults(&cfg);
    CHECK(!cfg.loaded, "default loaded should be false");
    CHECK(cfg.boot_disk[0] == '\0', "default boot_disk should be empty");
    for (unsigned i = 0; i < OS9_INI_DRIVES; i++) {
        CHECK(cfg.drives[i][0] == '\0', "default drive %u should be empty", i);
        CHECK(!cfg.drives_explicit[i], "default drive %u explicit should be false", i);
    }
    CHECK(cfg.cpu_mode == OS9_VM_CPU_6309_NAT, "default cpu_mode should be 6309_nat");
    CHECK(cfg.console_sty == OS9_STY_PC_53X32, "default console_sty should be 53x32");
    CHECK(cfg.status_bar == true, "default status_bar should be on");
    CHECK(cfg.ramdisk_mode == OS9_RAMDISK_PRESERVE, "default ramdisk_mode should be preserve");
    CHECK(cfg.ramdisk_path[0] == '\0', "default ramdisk_path should be empty");
    CHECK(cfg.clock_mhz == 0u, "default clock_mhz should be 0 (build default)");
    CHECK(cfg.lcd_bkl == 0u, "default lcd_bkl should be 0 (unchanged)");
    CHECK(cfg.kbd_bkl == OS9_INI_KBD_UNSET, "default kbd_bkl should be unset");
    return 0;
}

static int test_parse_full(void) {
    const char *txt =
        "# Leading comment\r\n"
        "; Semicolon comment\n"
        "[pico-os9]\n"
        "  boot_disk = /os9/nitros9.vhd  # inline comment\r\n"
        "d0 = \"/os9/work.dsk\"\n"
        "D1 = none\n"
        "d2 = /os9/apps.dsk ; trailing\n"
        "d3 = auto\n"
        "cpu = 6809\n"
        "console_sty = 64\n"
        "status_bar = off\n"
        "ramdisk = /os9/ram_preload.dsk\n"
        "clock_mhz = 300\n"
        "lcd_bkl = 192\n"
        "kbd_bkl = 48\n"
        "unknown_key = ignored\n"
        "malformed_line_without_equals\n"
        "clock_mhz = 999\n"      /* invalid -> rejected, keeps 300 */
        "lcd_bkl = 5\n";         /* out of range -> rejected, keeps 192 */

    os9_ini_t cfg;
    os9_ini_defaults(&cfg);
    unsigned n = os9_ini_parse(&cfg, txt, strlen(txt));
    CHECK(cfg.loaded, "loaded should be true");
    CHECK(n == 12u, "expected 12 keys applied, got %u", n);
    CHECK(strcmp(cfg.boot_disk, "/os9/nitros9.vhd") == 0, "boot_disk mismatch: %s", cfg.boot_disk);
    CHECK(strcmp(cfg.drives[0], "/os9/work.dsk") == 0, "d0 mismatch: %s", cfg.drives[0]);
    CHECK(cfg.drives_explicit[0] == true, "d0 should be explicit");
    CHECK(cfg.drives[1][0] == '\0', "d1 should be empty");
    CHECK(cfg.drives_explicit[1] == true, "d1=none should be explicit");
    CHECK(strcmp(cfg.drives[2], "/os9/apps.dsk") == 0, "d2 mismatch: %s", cfg.drives[2]);
    CHECK(cfg.drives_explicit[2] == true, "d2 should be explicit");
    CHECK(cfg.drives[3][0] == '\0', "d3 should be empty");
    CHECK(cfg.drives_explicit[3] == false, "d3=auto should not be explicit");
    CHECK(cfg.cpu_mode == OS9_VM_CPU_6809, "cpu_mode should be 6809");
    CHECK(cfg.console_sty == OS9_STY_PC_64X32, "console_sty should be 64x32");
    CHECK(cfg.status_bar == false, "status_bar should be off");
    CHECK(cfg.ramdisk_mode == OS9_RAMDISK_PRELOAD, "ramdisk_mode should be preload");
    CHECK(strcmp(cfg.ramdisk_path, "/os9/ram_preload.dsk") == 0, "ramdisk_path mismatch");
    CHECK(cfg.clock_mhz == 300u, "clock_mhz should stay 300");
    CHECK(cfg.lcd_bkl == 192u, "lcd_bkl should stay 192");
    CHECK(cfg.kbd_bkl == 48u, "kbd_bkl should be 48");
    return 0;
}

static int test_aliases_and_roundtrip(void) {
    const char *txt =
        "h0 = /os9/boot.dsk\n"
        "cpu_mode = 6309_emu\n"
        "font = 19\n"   /* OS9_STY_PC_80X32 */
        "bar = 1\n"
        "r0 = format\n"
        "clock = 150\n"
        "backlight = 128\n"
        "key_backlight = 0\n";

    os9_ini_t a;
    os9_ini_defaults(&a);
    unsigned n = os9_ini_parse(&a, txt, strlen(txt));
    CHECK(n == 8u, "expected 8 alias keys, got %u", n);
    CHECK(strcmp(a.boot_disk, "/os9/boot.dsk") == 0, "h0 alias mismatch");
    CHECK(a.cpu_mode == OS9_VM_CPU_6309_EMU, "cpu_mode 6309_emu mismatch");
    CHECK(a.console_sty == OS9_STY_PC_80X32, "font 19 should map to 80x32");
    CHECK(a.status_bar == true, "bar=1 should be on");
    CHECK(a.ramdisk_mode == OS9_RAMDISK_FORMAT, "r0=format mismatch");
    CHECK(a.clock_mhz == 150u, "clock=150 mismatch");
    CHECK(a.lcd_bkl == 128u, "backlight=128 mismatch");
    CHECK(a.kbd_bkl == 0u, "key_backlight=0 mismatch");

    char buf[OS9_INI_MAX_BYTES];
    size_t len = os9_ini_format(&a, buf, sizeof(buf));
    CHECK(len > 0u && len < sizeof(buf), "formatted length out of range");
    CHECK(strstr(buf, "boot_disk = /os9/boot.dsk\n") != NULL, "missing boot_disk");
    CHECK(strstr(buf, "cpu = 6309_emu\n") != NULL, "missing cpu");
    CHECK(strstr(buf, "console_sty = 80\n") != NULL, "missing console_sty");
    CHECK(strstr(buf, "status_bar = on\n") != NULL, "missing status_bar");
    CHECK(strstr(buf, "ramdisk = format\n") != NULL, "missing ramdisk");
    CHECK(strstr(buf, "clock_mhz = 150\n") != NULL, "missing clock_mhz");
    CHECK(strstr(buf, "lcd_bkl = 128\n") != NULL, "missing lcd_bkl");
    CHECK(strstr(buf, "kbd_bkl = 0\n") != NULL, "missing kbd_bkl");

    /* Round-trip parse must yield identical config. */
    os9_ini_t b;
    os9_ini_defaults(&b);
    unsigned n2 = os9_ini_parse(&b, buf, len);
    CHECK(n2 == 8u, "round-trip expected 8 keys, got %u", n2);
    CHECK(strcmp(a.boot_disk, b.boot_disk) == 0, "round-trip boot_disk");
    CHECK(a.cpu_mode == b.cpu_mode, "round-trip cpu_mode");
    CHECK(a.console_sty == b.console_sty, "round-trip console_sty");
    CHECK(a.status_bar == b.status_bar, "round-trip status_bar");
    CHECK(a.ramdisk_mode == b.ramdisk_mode, "round-trip ramdisk_mode");
    CHECK(a.clock_mhz == b.clock_mhz, "round-trip clock_mhz");
    CHECK(a.lcd_bkl == b.lcd_bkl, "round-trip lcd_bkl");
    CHECK(a.kbd_bkl == b.kbd_bkl, "round-trip kbd_bkl");
    return 0;
}

static int test_os9_cr_line_endings(void) {
    /* Native OS-9 editors (edit, build, minted) write bare CR ($0D) endings. */
    const char *txt =
        "# OS-9 CR file\r"
        "clock_mhz = 300\r"
        "console_sty = 64\r"
        "t1_shell = on\r";
    os9_ini_t cfg;
    os9_ini_defaults(&cfg);
    unsigned n = os9_ini_parse(&cfg, txt, strlen(txt));
    CHECK(n == 3u, "expected 3 keys from CR-only INI, got %u", n);
    CHECK(cfg.clock_mhz == 300u, "CR clock_mhz mismatch");
    CHECK(cfg.console_sty == OS9_STY_PC_64X32, "CR console_sty mismatch");
    CHECK(cfg.t1_shell == true, "CR t1_shell mismatch");
    return 0;
}

static int test_small_buffer_truncation(void) {
    os9_ini_t cfg;
    os9_ini_defaults(&cfg);
    char small[24];
    size_t n = os9_ini_format(&cfg, small, sizeof(small));
    CHECK(n == sizeof(small) - 1u, "expected truncated length 23, got %zu", n);
    CHECK(small[sizeof(small) - 1u] == '\0', "expected NUL termination");
    return 0;
}

static int test_bench_determinism(void) {
    static uint8_t ram[OS9_BENCH_BYTES];
    static os9_vm_t vm;
    os9_bench_result_t t68, t63, s68, s63;

    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6809, OS9_BENCH_TIGHT, ram, &t68),
          "6809 tight bench failed");
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6309_NAT, OS9_BENCH_TIGHT, ram, &t63),
          "6309 tight bench failed");
    CHECK(t68.checksum == t63.checksum,
          "tight checksum mismatch: 6809=0x%04X 6309=0x%04X", t68.checksum, t63.checksum);
    CHECK(t68.cycles > 1000000u && t63.cycles > 1000000u && t63.cycles < t68.cycles,
          "tight cycle counts unexpected: 6809=%lu 6309=%lu",
          (unsigned long)t68.cycles, (unsigned long)t63.cycles);

    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6809, OS9_BENCH_SWEEP, ram, &s68),
          "6809 sweep bench failed");
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6309_NAT, OS9_BENCH_SWEEP, ram, &s63),
          "6309 sweep bench failed");
    CHECK(s68.checksum == s63.checksum,
          "sweep checksum mismatch: 6809=0x%04X 6309=0x%04X", s68.checksum, s63.checksum);
    CHECK(s68.cycles > 2000000u && s63.cycles > 2000000u && s63.cycles < s68.cycles,
          "sweep cycle counts unexpected: 6809=%lu 6309=%lu",
          (unsigned long)s68.cycles, (unsigned long)s63.cycles);

    fprintf(stderr, "bench oracle: tight 6809=%lu 6309=%lu csum=0x%04X | "
                    "sweep 6809=%lu 6309=%lu csum=0x%04X\n",
            (unsigned long)t68.cycles, (unsigned long)t63.cycles, t68.checksum,
            (unsigned long)s68.cycles, (unsigned long)s63.cycles, s68.checksum);
    return 0;
}

int main(void) {
    if (test_defaults()) return 1;
    if (test_parse_full()) return 1;
    if (test_aliases_and_roundtrip()) return 1;
    if (test_os9_cr_line_endings()) return 1;
    if (test_small_buffer_truncation()) return 1;
    if (test_bench_determinism()) return 1;
    TEST_DONE();
}
