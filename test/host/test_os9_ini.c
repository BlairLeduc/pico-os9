/* test_os9_ini.c — Host unit tests for /os9/os9.ini parser & serializer (M9). */
#include "test_util.h"

#include <string.h>

#include "fm_rbf.h"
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
    CHECK(cfg.console_sty == OS9_STY_PC_64X32, "default console_sty should be 64x32");
    CHECK(cfg.status_bar == true, "default status_bar should be on");
    CHECK(cfg.subpixel, "default view should be by sub-pixel");
    CHECK(cfg.artifacts == OS9_ARTIFACTS_SIMPLE && cfg.artifact_phase == OS9_PHASE_BLUE,
          "default artifacts should be simple and blue");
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
        "console_sty = 53\n"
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
    CHECK(cfg.console_sty == OS9_STY_PC_53X32, "console_sty should be 53x32");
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
        "key_backlight = 0\n"
        "view = Averaged\n"
        "artifacts = Full\n"
        "artifact_phase = random\n"
        "artifacts = some\n"
        "artifact_phase = green\n"
        "view = sideways\n"; /* not one: the last stays */

    os9_ini_t a;
    os9_ini_defaults(&a);
    unsigned n = os9_ini_parse(&a, txt, strlen(txt));
    CHECK(n == 11u, "expected 11 alias keys, got %u", n);
    CHECK(!a.subpixel, "view = averaged");
    CHECK(a.artifacts == OS9_ARTIFACTS_FULL && a.artifact_phase == OS9_PHASE_RANDOM,
          "artifacts = full, artifact_phase = random");
    (void)os9_ini_parse(&a, "view = SubPixel\n", 16u);
    CHECK(a.subpixel, "view = subpixel");
    (void)os9_ini_parse(&a, "view = averaged\n", 16u);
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
    CHECK(strstr(buf, "view = averaged\n") != NULL, "missing view");
    CHECK(strstr(buf, "artifacts = full\nartifact_phase = random\n") != NULL, "missing artifacts");
    CHECK(strstr(buf, "ramdisk = format\n") != NULL, "missing ramdisk");
    CHECK(strstr(buf, "clock_mhz = 150\n") != NULL, "missing clock_mhz");
    CHECK(strstr(buf, "lcd_bkl = 128\n") != NULL, "missing lcd_bkl");
    CHECK(strstr(buf, "kbd_bkl = 0\n") != NULL, "missing kbd_bkl");

    /* Round-trip parse must yield identical config. */
    os9_ini_t b;
    os9_ini_defaults(&b);
    unsigned n2 = os9_ini_parse(&b, buf, len);
    CHECK(n2 == 12u, "round-trip expected 12 keys, got %u", n2);
    CHECK(strcmp(a.boot_disk, b.boot_disk) == 0, "round-trip boot_disk");
    CHECK(a.cpu_mode == b.cpu_mode, "round-trip cpu_mode");
    CHECK(a.console_sty == b.console_sty, "round-trip console_sty");
    CHECK(a.status_bar == b.status_bar, "round-trip status_bar");
    CHECK(a.subpixel == b.subpixel, "round-trip view");
    CHECK(a.artifacts == b.artifacts && a.artifact_phase == b.artifact_phase, "round-trip artifacts");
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

static int test_net_listen(void) {
    /* Off unless it is asked for, by a word that means it. */
    os9_ini_t a, b;
    char      buf[OS9_INI_MAX_BYTES];
    os9_ini_defaults(&a);
    CHECK(!a.net_listen, "on by default");
    CHECK(os9_ini_parse(&a, "net_listen = maybe\n", 19u) == 0u && !a.net_listen, "maybe is on");
    size_t len = os9_ini_format(&a, buf, sizeof(buf));
    CHECK(strstr(buf, "net_listen") == NULL, "written though off");
    CHECK(os9_ini_parse(&a, "net_listen = on\n", 16u) == 1u && a.net_listen, "on is off");
    len = os9_ini_format(&a, buf, sizeof(buf));
    os9_ini_defaults(&b);
    (void)os9_ini_parse(&b, buf, len);
    CHECK(b.net_listen, "lost when the file is saved");
    CHECK(os9_ini_parse(&b, "net_listen = off\n", 17u) == 1u && !b.net_listen, "off is on");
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

static int test_edge_cases_and_quoting(void) {
    /* M1: FAT paths containing ';', '#', and edge spaces must round-trip intact. */
    os9_ini_t a;
    os9_ini_defaults(&a);
    snprintf(a.boot_disk, sizeof(a.boot_disk), "%s", "/os9/boot #1;v2.dsk");
    snprintf(a.drives[0], sizeof(a.drives[0]), "%s", " /os9/games;v2 #1.dsk ");
    a.drives_explicit[0] = true;
    a.ramdisk_mode = OS9_RAMDISK_PRELOAD;
    snprintf(a.ramdisk_path, sizeof(a.ramdisk_path), "%s", "/os9/ram#0;img.dsk");

    char buf[OS9_INI_MAX_BYTES];
    size_t len = os9_ini_format(&a, buf, sizeof(buf));
    CHECK(strstr(buf, "boot_disk = \"/os9/boot #1;v2.dsk\"\n") != NULL, "M1 boot_disk quote");
    CHECK(strstr(buf, "d0 = \" /os9/games;v2 #1.dsk \"\n") != NULL, "M1 d0 quote");
    CHECK(strstr(buf, "ramdisk = \"/os9/ram#0;img.dsk\"\n") != NULL, "M1 ramdisk quote");

    os9_ini_t b;
    os9_ini_defaults(&b);
    (void)os9_ini_parse(&b, buf, len);
    CHECK(strcmp(a.boot_disk, b.boot_disk) == 0, "M1 boot_disk roundtrip: %s", b.boot_disk);
    CHECK(strcmp(a.drives[0], b.drives[0]) == 0, "M1 d0 roundtrip: '%s'", b.drives[0]);
    CHECK(strcmp(a.ramdisk_path, b.ramdisk_path) == 0, "M1 ramdisk roundtrip: %s", b.ramdisk_path);

    /* L1: reject signed and overflowing integers (64-bit & 32-bit wrap). */
    const char *bad_nums =
        "[other]\n"
        "clock_mhz = 4294967446\n"
        "clock_mhz = +150\n"
        "clock_mhz = -150\n"
        "clock_mhz = -4294967146\n"
        "lcd_bkl = -18446744073709551456\n"
        "lcd_bkl = 99999999999999999999\n"
        "kbd_bkl = -1\n"
        "d0 = \n";
    os9_ini_t c;
    os9_ini_defaults(&c);
    unsigned applied = os9_ini_parse(&c, bad_nums, strlen(bad_nums));
    CHECK(applied == 1u, "only d0= empty should apply, got %u", applied);
    CHECK(c.clock_mhz == 0u, "L1 clock_mhz must stay 0, got %u", c.clock_mhz);
    CHECK(c.lcd_bkl == 0u, "L1 lcd_bkl must stay 0, got %u", c.lcd_bkl);
    CHECK(c.kbd_bkl == OS9_INI_KBD_UNSET, "L1 kbd_bkl must stay unset, got %u", c.kbd_bkl);
    CHECK(c.drives_explicit[0] && c.drives[0][0] == '\0', "d0= empty should be explicit empty");

    /* L2: long quoted path (>= 95 chars) strips quotes BEFORE clamping (no leading '"'). */
    char long_ini[256];
    snprintf(long_ini, sizeof(long_ini),
             "boot_disk = \"/os9/%0100d.dsk\"\n"
             "d1 = /os9/%0100d.dsk\n", 1, 2);
    os9_ini_t d;
    os9_ini_defaults(&d);
    (void)os9_ini_parse(&d, long_ini, strlen(long_ini));
    CHECK(d.boot_disk[0] == '/' && d.boot_disk[0] != '"',
          "L2 long quoted path must not retain opening quote: %s", d.boot_disk);
    CHECK(strlen(d.boot_disk) == OS9_INI_PATH_MAX - 1u, "L2 long quoted clamped len");
    CHECK(strlen(d.drives[1]) == OS9_INI_PATH_MAX - 1u, "L2 long unquoted clamped len");

    /* Large (>2048 B) input with trailing valid key parses safely. */
    static char big[3000];
    memset(big, ' ', sizeof(big));
    for (size_t off = 0; off < 2500u; off += 50u) {
        memcpy(big + off, "# padding comment line for large ini test\n", 42u);
    }
    memcpy(big + 2600u, "\nclock_mhz = 300\n", 17u);
    os9_ini_t e;
    os9_ini_defaults(&e);
    (void)os9_ini_parse(&e, big, 2617u);
    CHECK(e.clock_mhz == 300u, "large ini input should parse cleanly");

    /* L1: vm_speed key parsing & round-trip formatting. */
    const char *spd_ini = "vm_speed = 1.79\n";
    os9_ini_t sp;
    os9_ini_defaults(&sp);
    CHECK(os9_ini_parse(&sp, spd_ini, strlen(spd_ini)) == 1u, "parse vm_speed=1.79");
    CHECK(sp.vm_speed_khz == 1790u, "vm_speed=1.79 -> 1790 kHz");
    size_t slen = os9_ini_format(&sp, buf, sizeof(buf));
    CHECK(strstr(buf, "vm_speed = 1790\n") != NULL, "format vm_speed=1790");
    os9_ini_t sp2;
    os9_ini_defaults(&sp2);
    (void)os9_ini_parse(&sp2, buf, slen);
    CHECK(sp2.vm_speed_khz == 1790u, "vm_speed round-trip");
    (void)os9_ini_parse(&sp2, "vm_speed = max\n", 15u);
    CHECK(sp2.vm_speed_khz == 0u, "vm_speed=max -> 0");
    return 0;
}

static int test_bench_determinism(void) {
    static uint8_t ram[OS9_BENCH_BYTES];
    static os9_vm_t vm;
    os9_bench_result_t t68, t63e, t63n, s68, s63e, s63n;

    /* M4: verify exact shared checksum constants across all 3 CPU modes. */
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6809,     OS9_BENCH_TIGHT, ram, &t68),  "6809 tight");
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6309_EMU, OS9_BENCH_TIGHT, ram, &t63e), "6309_emu tight");
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6309_NAT, OS9_BENCH_TIGHT, ram, &t63n), "6309_nat tight");
    CHECK(t68.checksum  == OS9_BENCH_TIGHT_CSUM, "6809 tight csum 0x%04X", t68.checksum);
    CHECK(t63e.checksum == OS9_BENCH_TIGHT_CSUM, "6309_emu tight csum 0x%04X", t63e.checksum);
    CHECK(t63n.checksum == OS9_BENCH_TIGHT_CSUM, "6309_nat tight csum 0x%04X", t63n.checksum);
    CHECK(t68.cycles > 1000000u && t63n.cycles > 1000000u && t63n.cycles < t68.cycles,
          "tight cycle counts unexpected: 6809=%lu 6309=%lu",
          (unsigned long)t68.cycles, (unsigned long)t63n.cycles);

    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6809,     OS9_BENCH_SWEEP, ram, &s68),  "6809 sweep");
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6309_EMU, OS9_BENCH_SWEEP, ram, &s63e), "6309_emu sweep");
    CHECK(os9_bench_run_vm(&vm, OS9_VM_CPU_6309_NAT, OS9_BENCH_SWEEP, ram, &s63n), "6309_nat sweep");
    CHECK(s68.checksum  == OS9_BENCH_SWEEP_CSUM, "6809 sweep csum 0x%04X", s68.checksum);
    CHECK(s63e.checksum == OS9_BENCH_SWEEP_CSUM, "6309_emu sweep csum 0x%04X", s63e.checksum);
    CHECK(s63n.checksum == OS9_BENCH_SWEEP_CSUM, "6309_nat sweep csum 0x%04X", s63n.checksum);
    CHECK(s68.cycles > 2000000u && s63n.cycles > 2000000u && s63n.cycles < s68.cycles,
          "sweep cycle counts unexpected: 6809=%lu 6309=%lu",
          (unsigned long)s68.cycles, (unsigned long)s63n.cycles);
    return 0;
}

/* Fake block device + preload source for M2 /r0 ramdisk boot tests. */
typedef struct {
    uint8_t *data;
    uint32_t sectors;
} fake_disk_t;

static bool fake_read_sec(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    fake_disk_t *d = (fake_disk_t *)ctx;
    if (lsn >= d->sectors) return false;
    memcpy(buf, d->data + (size_t)lsn * OS9_SECTOR_SIZE, OS9_SECTOR_SIZE);
    return true;
}

static bool fake_write_sec(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    fake_disk_t *d = (fake_disk_t *)ctx;
    if (lsn >= d->sectors) return false;
    memcpy(d->data + (size_t)lsn * OS9_SECTOR_SIZE, buf, OS9_SECTOR_SIZE);
    return true;
}

static bool fake_preload_chunk(void *ctx, uint32_t lsn, uint32_t count, uint8_t *buf) {
    fake_disk_t *d = (fake_disk_t *)ctx;
    if (lsn + count > d->sectors) return false;
    memcpy(buf, d->data + (size_t)lsn * OS9_SECTOR_SIZE, (size_t)count * OS9_SECTOR_SIZE);
    return true;
}

static int test_ramdisk_boot_bounds(void) {
    static uint8_t r0_mem[64u * OS9_SECTOR_SIZE];
    static uint8_t img_small[32u * OS9_SECTOR_SIZE];
    static uint8_t img_equal[64u * OS9_SECTOR_SIZE];
    static uint8_t img_big[80u * OS9_SECTOR_SIZE];
    static uint8_t chunk[16u * OS9_SECTOR_SIZE];

    os9_rbf_cache_t cache;
    os9_rbf_vol_t   vol;
    os9_time_t      now = { 126, 12, 11, 12, 0, 0, 0 };

    fake_disk_t r0_fd = { r0_mem, 64u };
    os9_block_dev_t r0_bdev = {
        .ctx = &r0_fd, .total_sectors = 64u, .read_only = false,
        .read_sector = fake_read_sec, .write_sector = fake_write_sec, .flush = NULL,
    };

    /* 1. Format fresh blank RAM disk when try_preserve=false. */
    memset(r0_mem, 0xAA, sizeof(r0_mem));
    os9_rbf_cache_init(&cache);
    bool oversize = false;
    uint8_t err = 0u;
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               false, NULL, &now, &oversize, &err) == OS9_R0_FORMATTED,
          "fresh format expected");
    CHECK(!oversize && err == OS9_E_OK && vol.dd_tot == 64u, "fresh format dd_tot");

    /* 2. Soft reboot with valid RBF preserves it. */
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               true, NULL, &now, &oversize, &err) == OS9_R0_PRESERVED,
          "valid RBF should preserve");

    /* 3. M2: Soft reboot with corrupt dd_tot > bdev->total_sectors must NOT preserve. */
    r0_mem[0] = 0x00u; r0_mem[1] = 0x00u; r0_mem[2] = 0x80u; /* dd_tot = 128 > 64 */
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               true, NULL, &now, &oversize, &err) == OS9_R0_FORMATTED,
          "M2 corrupt dd_tot>total_sectors must fall back to format");
    CHECK(vol.dd_tot == 64u, "M2 re-formatted dd_tot must be 64");

    /* Build valid 32-sector (smaller), 64-sector (equal), and 80-sector (oversized) images. */
    fake_disk_t d_sm = { img_small, 32u };
    os9_block_dev_t b_sm = { &d_sm, 32u, false, fake_read_sec, fake_write_sec, NULL };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_format(&vol, &cache, 6u, 0u, &b_sm, 1u, "SMALL", &now) == OS9_E_OK, "fmt small");

    fake_disk_t d_eq = { img_equal, 64u };
    os9_block_dev_t b_eq = { &d_eq, 64u, false, fake_read_sec, fake_write_sec, NULL };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_format(&vol, &cache, 7u, 0u, &b_eq, 1u, "EQUAL", &now) == OS9_E_OK, "fmt equal");

    fake_disk_t d_bg = { img_big, 80u };
    os9_block_dev_t b_bg = { &d_bg, 80u, false, fake_read_sec, fake_write_sec, NULL };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_format(&vol, &cache, 8u, 0u, &b_bg, 1u, "TOOBIG", &now) == OS9_E_OK, "fmt big");

    /* 4. Preload smaller image (32 <= 64) succeeds. */
    os9_r0_preload_src_t ps_sm = { &d_sm, 32u, chunk, 16u, fake_preload_chunk };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               false, &ps_sm, &now, &oversize, &err) == OS9_R0_PRELOADED,
          "preload smaller image should succeed");
    CHECK(!oversize && vol.dd_tot == 32u, "smaller preload dd_tot == 32");

    /* 5. Preload equal image (64 == 64) succeeds. */
    os9_r0_preload_src_t ps_eq = { &d_eq, 64u, chunk, 16u, fake_preload_chunk };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               false, &ps_eq, &now, &oversize, &err) == OS9_R0_PRELOADED,
          "preload equal image should succeed");
    CHECK(!oversize && vol.dd_tot == 64u, "equal preload dd_tot == 64");

    /* 6. M2: Preload oversized image (80 > 64) is refused and formats blank. */
    os9_r0_preload_src_t ps_bg = { &d_bg, 80u, chunk, 16u, fake_preload_chunk };
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               false, &ps_bg, &now, &oversize, &err) == OS9_R0_FORMATTED,
          "M2 oversized preload must be refused and formatted");
    CHECK(oversize && vol.dd_tot == 64u, "M2 oversize flag must be set");

    /* 7. M2: Preload image with file size <= 64 but LSN0 dd_tot > 64 is rejected. */
    img_small[0] = 0x00u; img_small[1] = 0x00u; img_small[2] = 0x90u; /* dd_tot = 144 > 64 */
    os9_rbf_cache_init(&cache);
    CHECK(os9_rbf_ramdisk_boot(&vol, &cache, 5u, 0u, &r0_bdev,
                               false, &ps_sm, &now, &oversize, &err) == OS9_R0_FORMATTED,
          "M2 preload with dd_tot>bdev must be rejected and formatted");
    CHECK(!oversize && vol.dd_tot == 64u, "M2 corrupt preload dd_tot fallback");
    return 0;
}

static int test_dd_and_startup_keys(void) {
    os9_ini_t cfg;
    os9_ini_defaults(&cfg);
    CHECK(cfg.dd_dev[0] == '\0', "default dd_dev should be empty (h0)");
    CHECK(cfg.startup == true, "default startup should be on");

    const char *txt =
        "dd = /R0\n"
        "startup = off\n";
    unsigned n = os9_ini_parse(&cfg, txt, strlen(txt));
    CHECK(n == 2u, "expected 2 keys (dd + startup), got %u", n);
    CHECK(strcmp(cfg.dd_dev, "r0") == 0, "dd = /R0 should normalize to r0");
    CHECK(cfg.startup == false, "startup = off mismatch");

    char buf[OS9_INI_MAX_BYTES];
    size_t len = os9_ini_format(&cfg, buf, sizeof(buf));
    CHECK(strstr(buf, "dd = r0\n") != NULL, "formatted INI missing dd = r0");
    CHECK(strstr(buf, "startup = off\n") != NULL, "formatted INI missing startup = off");

    os9_ini_t rt;
    os9_ini_defaults(&rt);
    (void)os9_ini_parse(&rt, buf, len);
    CHECK(strcmp(rt.dd_dev, "r0") == 0 && rt.startup == false, "dd/startup round-trip");

    /* Invalid dd values are ignored; default_drive = h0 resets to default. */
    const char *txt2 = "dd = term\ndefault_drive = /h0\nstartup = on\n";
    unsigned n2 = os9_ini_parse(&rt, txt2, strlen(txt2));
    CHECK(n2 == 2u, "expected 2 valid keys (term rejected), got %u", n2);
    CHECK(rt.dd_dev[0] == '\0' && rt.startup == true, "reset to default h0/startup=on");

    /* tz_offset parsing: hours, ±HH:MM, UTC prefix, minutes, default, invalid. */
    CHECK(!cfg.tz_offset_set && cfg.tz_offset_min == 0, "default tz_offset unset/0");

    os9_ini_t tz;
    os9_ini_defaults(&tz);
    CHECK(os9_ini_parse(&tz, "tz_offset = -5\n", 15u) == 1u &&
          tz.tz_offset_set && tz.tz_offset_min == -300, "tz_offset = -5 -> -300m");
    len = os9_ini_format(&tz, buf, sizeof(buf));
    CHECK(strstr(buf, "tz_offset = -05:00\n") != NULL, "formatted tz_offset = -05:00");
    os9_ini_defaults(&rt);
    (void)os9_ini_parse(&rt, buf, len);
    CHECK(rt.tz_offset_set && rt.tz_offset_min == -300, "round-trip -05:00");

    os9_ini_defaults(&tz);
    CHECK(os9_ini_parse(&tz, "tz = UTC+05:30\n", 15u) == 1u &&
          tz.tz_offset_set && tz.tz_offset_min == 330, "tz = UTC+05:30 -> +330m");
    len = os9_ini_format(&tz, buf, sizeof(buf));
    CHECK(strstr(buf, "tz_offset = +05:30\n") != NULL, "formatted tz_offset = +05:30");

    os9_ini_defaults(&tz);
    CHECK(os9_ini_parse(&tz, "timezone = -300m\n", 17u) == 1u &&
          tz.tz_offset_set && tz.tz_offset_min == -300, "timezone = -300m");
    CHECK(os9_ini_parse(&tz, "tz_offset = UTC\n", 16u) == 1u &&
          tz.tz_offset_set && tz.tz_offset_min == 0, "tz_offset = UTC -> 0");
    CHECK(os9_ini_parse(&tz, "tz_offset = default\n", 20u) == 1u &&
          !tz.tz_offset_set && tz.tz_offset_min == 0, "tz_offset = default -> unset");

    /* Invalid tz_offset values rejected without mutating state. */
    CHECK(os9_ini_parse(&tz, "tz_offset = -15\ntz_offset = 5:75\ntz_offset = 900m\ntz_offset = foo\n",
                        65u) == 0u,
          "invalid tz_offset values must be ignored");
    return 0;
}

int main(void) {
    if (test_defaults()) return 1;
    if (test_parse_full()) return 1;
    if (test_aliases_and_roundtrip()) return 1;
    if (test_os9_cr_line_endings()) return 1;
    if (test_small_buffer_truncation()) return 1;
    if (test_net_listen()) return 1;
    if (test_edge_cases_and_quoting()) return 1;
    if (test_dd_and_startup_keys()) return 1;
    if (test_bench_determinism()) return 1;
    if (test_ramdisk_boot_bounds()) return 1;
    TEST_DONE();
}
