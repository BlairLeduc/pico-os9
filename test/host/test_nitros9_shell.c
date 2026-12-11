/* test_nitros9_shell.c — Real NitrOS-9 3.3.0 Level 2 Shell integration test (M3).
 *
 * Boots official NitrOS-9 3.3.0 Level 2 images (both 6809 and 6309) from roms/
 * into in-memory read/write copies and runs the full M3 command & pipeline suite
 * (design.md §7 M3 gate):
 *   echo, cputype, dir, dir -e, procs, mdir, mfree, free, tmode, ident,
 *   makdir, chd, pwd, chx, pxd, copy, merge, list, del, and pipelines (!).
 *
 * Exits 77 (CTest SKIP) if roms/ disks have not been fetched (AGENTS.md).
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "os9_io.h"
#include "os9_kernel.h"
#include "test_util.h"

#ifndef PICO_OS9_ROMS_DIR
#define PICO_OS9_ROMS_DIR "roms"
#endif

typedef struct {
    uint8_t *data;
    uint32_t sectors;
} mem_img_t;

static bool img_read(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_img_t *m = (mem_img_t *)ctx;
    if (lsn >= m->sectors) {
        return false;
    }
    memcpy(buf, &m->data[lsn * OS9_SECTOR_SIZE], OS9_SECTOR_SIZE);
    return true;
}

static bool img_write(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_img_t *m = (mem_img_t *)ctx;
    if (lsn >= m->sectors) {
        return false;
    }
    memcpy(&m->data[lsn * OS9_SECTOR_SIZE], buf, OS9_SECTOR_SIZE);
    return true;
}

static bool load_disk_to_mem(const char *path, mem_img_t *out) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long sz = ftell(fp);
    if (sz < (long)(4u * OS9_SECTOR_SIZE)) {
        fclose(fp);
        return false;
    }
    rewind(fp);
    uint8_t *buf = malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return false;
    }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return false;
    }
    fclose(fp);
    out->data    = buf;
    out->sectors = (uint32_t)((size_t)sz / OS9_SECTOR_SIZE);
    return true;
}

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} out_log_t;

static void log_tx_byte(void *ctx, uint8_t ch) {
    out_log_t *log = (out_log_t *)ctx;
    if (ch == 0u) {
        return; /* Ignore NUL padding */
    }
    if (log->len + 1u < log->cap) {
        log->buf[log->len++] = (char)ch;
        log->buf[log->len]   = '\0';
    }
}

static int run_script_on_image(const char *img_name, os9_vm_cpu_mode_t cpu_mode,
                               const char *expect_cpu_str) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_ROMS_DIR, img_name);

    mem_img_t h0_img;
    if (!load_disk_to_mem(path, &h0_img)) {
        fprintf(stderr, "SKIP: %s not found (run ./tools/fetch-os9.sh)\n", path);
        exit(TEST_SKIP_CODE);
    }

    /* Second 128 KB formatted RBF scratch disk mounted as /d0. */
    mem_img_t d0_img;
    d0_img.sectors = 512u;
    d0_img.data    = calloc(d0_img.sectors, OS9_SECTOR_SIZE);
    CHECK(d0_img.data != NULL, "alloc d0");

    uint16_t      ram_blocks = 256u; /* 2 MB */
    uint8_t      *ram        = calloc(ram_blocks, OS9_BLOCK_SIZE);
    os9_kernel_t *k          = calloc(1, sizeof(*k));
    os9_io_t     *io         = calloc(1, sizeof(*io));
    out_log_t     log        = { .buf = calloc(1, 65536u), .len = 0u, .cap = 65536u };
    CHECK(ram && k && io && log.buf, "alloc host buffers");

    os9_kernel_init(k, ram, ram_blocks, cpu_mode);
    os9_mem_mark_not_ram(&k->mem, (uint16_t)(ram_blocks - 1u));
    os9_time_t now = { .year = 126, .month = 12, .day = 10, .hour = 18, .min = 0, .sec = 0 };
    os9_kernel_set_time(k, &now);

    os9_io_init(io);
    os9_io_attach_kernel(io, k);

    os9_scf_dev_t term;
    os9_scf_dev_init(&term, log_tx_byte, &log, 80u, 24u, false);
    CHECK(os9_io_register_scf(io, "term", &term) >= 0, "register term");

    os9_block_dev_t bdev_h0 = {
        .ctx           = &h0_img,
        .total_sectors = h0_img.sectors,
        .read_only     = false,
        .read_sector   = img_read,
        .write_sector  = img_write,
        .flush         = NULL,
    };
    os9_rbf_vol_t vol_h0;
    CHECK(os9_rbf_mount(&vol_h0, &io->rbf_cache, 0u, 0u, &bdev_h0) == OS9_E_OK, "mount h0");
    CHECK(os9_io_register_rbf(io, "h0", &vol_h0, true) >= 0, "register h0");

    os9_block_dev_t bdev_d0 = {
        .ctx           = &d0_img,
        .total_sectors = d0_img.sectors,
        .read_only     = false,
        .read_sector   = img_read,
        .write_sector  = img_write,
        .flush         = NULL,
    };
    os9_rbf_vol_t vol_d0;
    CHECK(os9_rbf_format(&vol_d0, &io->rbf_cache, 1u, 1u, &bdev_d0, 1u, "SCRATCH", &now) == OS9_E_OK,
          "format d0");
    CHECK(os9_io_register_rbf(io, "d0", &vol_d0, false) >= 0, "register d0");

    int shell_mod = OS9_MOD_INVALID;
    CHECK(os9_io_load_module_file(io, k, "/h0/cmds/shell", &shell_mod) == OS9_E_OK, "load shell");
    uint8_t err = OS9_E_OK;
    uint8_t pid = os9_kernel_spawn(k, "Shell", 0u, 0u, "\r", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn shell err=%u", (unsigned)err);
    CHECK(os9_io_init_proc(io, k, pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK, "init shell proc");

    static const char *const cmds[] = {
        "echo hello pico-os9\r",
        "cputype\r",
        "dir\r",
        "dir -e\r",
        "procs\r",
        "mdir\r",
        "mfree\r",
        "free\r",
        "tmode\r",
        "ident /h0/cmds/shell\r",
        "makdir /d0/work\r",
        "chd /d0/work\r",
        "pwd\r",
        "echo alpha >a.txt\r",
        "echo beta >b.txt\r",
        "copy a.txt a2.txt\r",
        "merge a2.txt b.txt >c.txt\r",
        "list c.txt\r",
        "del a.txt\r",
        "del a2.txt\r",
        "del b.txt\r",
        "del c.txt\r",
        "chd /h0\r",
        "chx /h0/cmds\r",
        "pxd\r",
        "dir ! tee\r",
        "dir cmds ! dump\r",
        "ex\r",
    };
    const size_t num_cmds = sizeof(cmds) / sizeof(cmds[0]);
    size_t       cmd_idx  = 0u;
    size_t       cmd_pos  = 0u;

    uint32_t steps = 0u;
    const uint32_t max_steps = 500000u;
    while (os9_kernel_active_procs(k) > 0u && steps < max_steps) {
        bool ran = os9_kernel_step(k, 4096u);
        steps++;
        if ((steps & 31u) == 0u) {
            os9_kernel_tick(k);
        }
        if (!ran) {
            if (cmd_idx < num_cmds && os9_io_scf_has_waiter(io, &term)) {
                const char *line = cmds[cmd_idx];
                while (line[cmd_pos] != '\0') {
                    os9_io_scf_feed(io, k, &term, (uint8_t)line[cmd_pos++]);
                }
                cmd_idx++;
                cmd_pos = 0u;
            } else {
                os9_kernel_tick(k);
            }
        }
    }

    if (os9_kernel_active_procs(k) != 0u || strstr(log.buf, "Error #") != NULL) {
        fprintf(stderr, "=== FAILURE LOG (%s) ===\n%s\n", img_name, log.buf);
    }

    CHECK(os9_kernel_active_procs(k) == 0u, "%s: active procs=%u",
          img_name, os9_kernel_active_procs(k));
    CHECK(cmd_idx == num_cmds, "%s: ran %zu/%zu cmds", img_name, cmd_idx, num_cmds);
    CHECK(k->last_root_exit_status == 0u, "%s: exit=%u",
          img_name, (unsigned)k->last_root_exit_status);
    CHECK(k->last_fault_pid == 0u, "%s: fault pid=%u pc=%04X",
          img_name, (unsigned)k->last_fault_pid, (unsigned)k->last_fault_pc);

    CHECK(strstr(log.buf, "Error #") == NULL, "%s: unexpected OS-9 Error", img_name);
    CHECK(strstr(log.buf, "Shell+ v2.2a") != NULL, "%s: missing banner", img_name);
    CHECK(strstr(log.buf, "hello pico-os9") != NULL, "%s: missing echo", img_name);
    CHECK(strstr(log.buf, expect_cpu_str) != NULL, "%s: missing %s", img_name, expect_cpu_str);
    CHECK(strstr(log.buf, "OS9Boot") != NULL, "%s: missing dir output", img_name);
    CHECK(strstr(log.buf, "Owner  Last modified") != NULL, "%s: missing dir -e", img_name);
    CHECK(strstr(log.buf, "Procs") != NULL, "%s: missing procs", img_name);
    CHECK(strstr(log.buf, "Module Directory") != NULL, "%s: missing mdir", img_name);
    CHECK(strstr(log.buf, "Total:") != NULL, "%s: missing mfree", img_name);
    CHECK(strstr(log.buf, "1FDFFF") != NULL, "%s: missing mfree end addr", img_name);
    CHECK(strstr(log.buf, "Capacity: 1,440 sectors") != NULL, "%s: missing free", img_name);
    CHECK(strstr(log.buf, "eko=01") != NULL, "%s: missing tmode", img_name);
    CHECK(strstr(log.buf, "Header for:  Shell") != NULL, "%s: missing ident", img_name);
    CHECK(strstr(log.buf, "(Good)") != NULL, "%s: missing ident CRC Good", img_name);
    CHECK(strstr(log.buf, "/d0/work") != NULL, "%s: missing pwd /d0/work", img_name);
    CHECK(strstr(log.buf, "alpha") != NULL && strstr(log.buf, "beta") != NULL,
          "%s: missing copy/merge/list output", img_name);
    CHECK(strstr(log.buf, "/h0/CMDS") != NULL, "%s: missing pxd", img_name);
    CHECK(strstr(log.buf, "00000100") != NULL, "%s: missing >256B pipe dump", img_name);

    os9_rbf_unmount(&vol_d0);
    os9_rbf_unmount(&vol_h0);
    free(log.buf);
    free(io);
    free(k);
    free(ram);
    free(d0_img.data);
    free(h0_img.data);
    return 0;
}

static int test_dd_boot_and_startup(const char *img_name, os9_vm_cpu_mode_t cpu_mode) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_ROMS_DIR, img_name);
    mem_img_t h0_img;
    if (!load_disk_to_mem(path, &h0_img)) {
        exit(TEST_SKIP_CODE);
    }

    const uint16_t blocks = 256u;
    uint8_t       *ram    = calloc((size_t)blocks, OS9_BLOCK_SIZE);
    os9_kernel_t  *k      = calloc(1, sizeof(*k));
    os9_io_t      *io     = calloc(1, sizeof(*io));
    out_log_t      log    = { calloc(1, 65536u), 0u, 65536u };
    CHECK(ram && k && io && log.buf, "alloc");

    os9_kernel_init(k, ram, blocks, cpu_mode);
    os9_mem_mark_not_ram(&k->mem, (uint16_t)(blocks - 1u));
    os9_io_init(io);
    os9_io_attach_kernel(io, k);

    os9_scf_dev_t term;
    os9_scf_dev_init(&term, log_tx_byte, &log, 80u, 24u, false);
    os9_io_register_scf(io, "term", &term);

    os9_block_dev_t bdev0 = { &h0_img, h0_img.sectors, true,
                              img_read, img_write, NULL };
    os9_rbf_vol_t vol_h0;
    CHECK(os9_rbf_mount(&vol_h0, &io->rbf_cache, 0u, 0u, &bdev0) == OS9_E_OK, "mount /h0");
    os9_io_register_rbf(io, "h0", &vol_h0, true);
    CHECK(os9_io_get_dd_target_name(io) != NULL &&
          strcmp(os9_io_get_dd_target_name(io), "h0") == 0, "/dd -> h0");
    CHECK(os9_io_file_exists(io, "/dd/startup"), "/dd/startup exists");
    CHECK(os9_io_install_dev_descriptors(io, k), "install device descriptors");

    int shell_mod = OS9_MOD_INVALID;
    CHECK(os9_io_load_module_file(io, k, "/dd/cmds/shell", &shell_mod) == OS9_E_OK,
          "load /dd/cmds/shell");
    char mod_name[OS9_MOD_NAME_MAX + 1u];
    const os9_mod_entry_t *me = &k->moddir.entries[shell_mod];
    memcpy(mod_name, me->name, me->name_len);
    mod_name[me->name_len] = '\0';

    /* 1. Boot /dd/startup just like OS-9 SysGo (`shell startup\r`). */
    uint8_t err = OS9_E_OK;
    uint8_t startup_pid = os9_kernel_spawn(k, mod_name, 0u, 0u, "startup\r", 8u, &err);
    CHECK(startup_pid != 0u && err == OS9_E_OK, "spawn startup shell");
    CHECK(os9_io_init_proc(io, k, startup_pid, "/term", "/dd", "/dd/cmds") == OS9_E_OK,
          "init startup proc");

    /* Stock NitrOS-9 /dd/startup prompts `setime </1`, then interactive shell runs. */
    static const char *const cmds[] = {
        "2026/12/11 14:45:00\r",
        "pwd\r",
        "pxd\r",
        "chd /h0\r",
        "pwd\r",
        "chd /dd\r",
        "pwd\r",
        "mdir\r",
        "xmode /term\r",
        "xmode /term pau=1\r",
        "xmode /term\r",
        "ident -m Term\r",
        "xmode /dd\r",
        "shell i=/term\r",
        "tmode\r",
        "ex\r",
        "ex\r",
    };
    const size_t num_cmds = sizeof(cmds) / sizeof(cmds[0]);
    size_t cmd_idx = 0u;
    unsigned steps = 0u;
    bool spawned_interactive = false;

    while (os9_kernel_active_procs(k) > 0u && steps < 300000u) {
        bool ran = os9_kernel_step(k, 4096u);
        steps++;
        if ((steps & 31u) == 0u) os9_kernel_tick(k);
        if (startup_pid != 0u && os9_kernel_find_proc(k, startup_pid) == NULL) {
            startup_pid = 0u;
            uint8_t ipid = os9_kernel_spawn(k, mod_name, 0u, 0u, "\r", 1u, &err);
            CHECK(ipid != 0u && err == OS9_E_OK, "spawn interactive shell after startup");
            CHECK(os9_io_init_proc(io, k, ipid, "/term", "/dd", "/dd/cmds") == OS9_E_OK,
                  "init interactive proc");
            spawned_interactive = true;
        }
        if (!ran) {
            if (cmd_idx < num_cmds && os9_io_scf_has_waiter(io, &term)) {
                const char *line = cmds[cmd_idx++];
                for (size_t i = 0; line[i] != '\0'; i++) {
                    os9_io_scf_feed(io, k, &term, (uint8_t)line[i]);
                }
            } else {
                os9_kernel_tick(k);
            }
        }
    }

    CHECK(spawned_interactive, "startup must finish and hand off to interactive shell");
    CHECK(os9_kernel_active_procs(k) == 0u, "clean exit");
    CHECK(strstr(log.buf, "Welcome to NitrOS-9 Level 2") != NULL, "missing startup echo");
    CHECK(strstr(log.buf, "December 11, 2026") != NULL, "missing startup date -t");
    CHECK(strstr(log.buf, "}/dd:") != NULL, "Shell+ prompt must show /dd: %s", log.buf);
    CHECK(strstr(log.buf, "\r/dd\r") != NULL || strstr(log.buf, "\n/dd\r") != NULL,
          "pwd must report /dd");
    CHECK(strstr(log.buf, "/dd/CMDS") != NULL, "pxd must report /dd/CMDS");
    CHECK(strstr(log.buf, "}/h0:") != NULL, "chd /h0 must switch prompt to /h0");
    CHECK(strstr(log.buf, "Term") != NULL && strstr(log.buf, "DD") != NULL,
          "mdir must list Term and DD device descriptors");
    CHECK(strstr(log.buf, "nam=Term mgr=SCF") != NULL, "xmode /term output missing");
    CHECK(strstr(log.buf, "pau=01") != NULL, "xmode /term pau=1 did not update descriptor");
    CHECK(strstr(log.buf, "Dev Dsc mod") != NULL && strstr(log.buf, "(Good)") != NULL &&
          strstr(log.buf, "Edition:     $01") != NULL,
          "ident -m Term after xmode edit must show Good CRC and Edition $01");
    CHECK(strstr(log.buf, "Not an SCF descriptor!") != NULL, "xmode /dd check missing");

    os9_rbf_unmount(&vol_h0);
    free(log.buf);
    free(io);
    free(k);
    free(ram);
    free(h0_img.data);
    return 0;
}

int main(void) {
    if (run_script_on_image("nos96809l2v030300coco3_40d_1.dsk",
                            OS9_VM_CPU_6809, "CPU: 6809") != 0) {
        return 1;
    }
    if (run_script_on_image("nos96309l2v030300coco3_40d_1.dsk",
                            OS9_VM_CPU_6309_NAT, "CPU: 6309") != 0) {
        return 1;
    }
    if (test_dd_boot_and_startup("nos96309l2v030300coco3_40d_1.dsk",
                                 OS9_VM_CPU_6309_NAT) != 0) {
        return 1;
    }
    TEST_DONE();
}
