/* test_fm_pcf.c — Unit & real NitrOS-9 3.3.0 integration tests for M5:
 *   - Native SD FAT32 / HostFS File Manager (/sd, DT.PCF, fm_pcf.c)
 *   - 8 MB RBF RAM Disk (/r0, 32,768 sectors, format /r0, dcheck /r0, free /r0)
 *
 * Verifies verbatim binary fidelity (all 256 byte values, no CR/LF mangling),
 * synthetic 32-byte OS-9 directory records, SS.FD / SS.FDInf, chd / pwd,
 * makdir / del / deldir, and the complete design.md §7 M5 gate on unmodified
 * NitrOS-9 3.3.0 6809 and 6309 Shell+ v2.2a.
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fm_pcf.h"
#include "host_pcf.h"
#include "os9_io.h"
#include "os9_kernel.h"
#include "test_util.h"

#ifndef PICO_OS9_ROMS_DIR
#define PICO_OS9_ROMS_DIR "roms"
#endif

static bool make_temp_dir(char out[256]) {
    static unsigned seq = 0u;
    for (unsigned attempt = 0u; attempt < 100u; attempt++) {
        snprintf(out, 256u, "/tmp/pico_os9_pcf_%lu_%u",
                 (unsigned long)getpid(), seq++);
        if (mkdir(out, 0700) == 0) {
            return true;
        }
    }
    return false;
}

static void rm_tree_best_effort(const char *dir) {
    char cmd[320];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    (void)system(cmd);
}

/* ---- Part 1: Direct fm_pcf unit tests (no ROMs required) -------------- */

static int test_pcf_unit(void) {
    char tmpdir[256];
    CHECK(make_temp_dir(tmpdir), "mkdtemp failed");

    host_pcf_ctx_t *hctx = calloc(1, sizeof(*hctx));
    os9_pcf_vol_t  *vol  = calloc(1, sizeof(*vol));
    CHECK(hctx != NULL && vol != NULL, "alloc pcf ctx");

    os9_hostfs_ops_t ops;
    CHECK(host_pcf_init(hctx, tmpdir, false, &ops), "host_pcf_init");
    CHECK(os9_pcf_mount(vol, &ops) == OS9_E_OK, "os9_pcf_mount");

    /* Create subdirectory and test chgdir. */
    CHECK(os9_pcf_makdir(vol, 0u, "sub") == OS9_E_OK, "makdir sub");
    CHECK(os9_pcf_makdir(vol, 0u, "sub") == OS9_E_CEF, "duplicate makdir -> E$CEF");

    uint32_t sub_id = 0u;
    CHECK(os9_pcf_chgdir(vol, 0u, "SUB", &sub_id) == OS9_E_OK, "case-insensitive chgdir");
    CHECK(sub_id > 0u, "sub_id non-zero");

    /* Binary fidelity test: write all 256 byte values including 0x00, 0x0A, 0x0D, 0xFF. */
    os9_pcf_path_t fp;
    CHECK(os9_pcf_create(vol, sub_id, "bin.dat", OS9_MODE_UPDAT, 0x33u, &fp) == OS9_E_OK,
          "create bin.dat");
    CHECK(os9_pcf_create(vol, sub_id, "bin.dat", OS9_MODE_UPDAT, 0x33u, &fp) == OS9_E_CEF,
          "duplicate create -> E$CEF");

    uint8_t tx[256];
    for (unsigned i = 0; i < 256u; i++) {
        tx[i] = (uint8_t)i;
    }
    uint16_t put = 0u;
    CHECK(os9_pcf_write(&fp, tx, 256u, false, &put) == OS9_E_OK && put == 256u,
          "binary write 256 B");
    CHECK(os9_pcf_seek(&fp, 0u) == OS9_E_OK, "seek 0");

    uint8_t rx[256];
    memset(rx, 0, sizeof(rx));
    uint16_t got = 0u;
    CHECK(os9_pcf_read(&fp, rx, 256u, false, &got) == OS9_E_OK && got == 256u,
          "binary read 256 B");
    CHECK(memcmp(tx, rx, 256u) == 0, "exact byte-for-byte binary match");
    CHECK(os9_pcf_read(&fp, rx, 1u, false, &got) == OS9_E_EOF, "read at EOF");
    CHECK(os9_pcf_close(&fp) == OS9_E_OK, "close bin.dat");

    /* Line mode I$WritLn / I$ReadLn test (CR-delimited). */
    CHECK(os9_pcf_create(vol, 0u, "lines.txt", OS9_MODE_UPDAT, 0x33u, &fp) == OS9_E_OK,
          "create lines.txt");
    const char *l1 = "first line\rignored";
    const char *l2 = "second\r";
    CHECK(os9_pcf_write(&fp, (const uint8_t *)l1, (uint16_t)strlen(l1), true, &put) == OS9_E_OK &&
          put == 11u, "writeln stops at CR (put=%u)", (unsigned)put);
    CHECK(os9_pcf_write(&fp, (const uint8_t *)l2, (uint16_t)strlen(l2), true, &put) == OS9_E_OK &&
          put == 7u, "writeln 2");
    CHECK(os9_pcf_seek(&fp, 0u) == OS9_E_OK, "seek 0");
    uint8_t lbuf[32];
    CHECK(os9_pcf_read(&fp, lbuf, sizeof(lbuf), true, &got) == OS9_E_OK && got == 11u &&
          memcmp(lbuf, "first line\r", 11u) == 0, "readln 1 (got=%u)", (unsigned)got);
    CHECK(os9_pcf_read(&fp, lbuf, sizeof(lbuf), true, &got) == OS9_E_OK && got == 7u &&
          memcmp(lbuf, "second\r", 7u) == 0, "readln 2 (got=%u)", (unsigned)got);
    CHECK(os9_pcf_close(&fp) == OS9_E_OK, "close lines.txt");

    /* Directory reading: synthetic ".." and "." followed by entries. */
    os9_pcf_path_t dp;
    CHECK(os9_pcf_open(vol, 0u, "", OS9_MODE_DIR | OS9_MODE_READ, &dp) == OS9_E_OK,
          "open root dir");
    uint8_t rec[OS9_DIR_SZ];
    CHECK(os9_pcf_read(&dp, rec, OS9_DIR_SZ, false, &got) == OS9_E_OK && got == OS9_DIR_SZ,
          "read dir entry 0");
    CHECK(rec[0] == '.' && rec[1] == ('.' | 0x80u) && os9_be24(&rec[OS9_DIR_FD]) == 1u,
          "root '..' entry");
    CHECK(os9_pcf_read(&dp, rec, OS9_DIR_SZ, false, &got) == OS9_E_OK && got == OS9_DIR_SZ,
          "read dir entry 1");
    CHECK(rec[0] == ('.' | 0x80u) && os9_be24(&rec[OS9_DIR_FD]) == 1u,
          "root '.' entry");

    bool saw_sub = false;
    bool saw_lines = false;
    while (os9_pcf_read(&dp, rec, OS9_DIR_SZ, false, &got) == OS9_E_OK && got == OS9_DIR_SZ) {
        char nm[OS9_DIR_NM_MAX + 1u];
        size_t n = 0u;
        while (n < OS9_DIR_NM_MAX) {
            nm[n] = (char)(rec[n] & 0x7Fu);
            bool end = (rec[n] & 0x80u) != 0u;
            n++;
            if (end) break;
        }
        nm[n] = '\0';
        if (strcmp(nm, "sub") == 0) saw_sub = true;
        if (strcmp(nm, "lines.txt") == 0) saw_lines = true;
    }
    CHECK(saw_sub && saw_lines, "root dir contains sub and lines.txt");
    CHECK(os9_pcf_close(&dp) == OS9_E_OK, "close root dir");

    /* Multi-dot parent path resolution on PCF ('...', '....', and past root). */
    CHECK(os9_pcf_makdir(vol, sub_id, "lvl2") == OS9_E_OK, "makdir sub/lvl2");
    uint32_t lvl2_id = 0u;
    CHECK(os9_pcf_chgdir(vol, sub_id, "lvl2", &lvl2_id) == OS9_E_OK, "chgdir sub/lvl2");
    uint32_t back_root = 99u;
    CHECK(os9_pcf_chgdir(vol, lvl2_id, "...", &back_root) == OS9_E_OK && back_root == 0u,
          "PCF '...' from depth 2 reaches root");
    back_root = 99u;
    CHECK(os9_pcf_chgdir(vol, lvl2_id, "....", &back_root) == OS9_E_OK && back_root == 0u,
          "PCF '....' clamps safely at root");
    CHECK(os9_pcf_delete(vol, sub_id, "lvl2") == OS9_E_OK, "delete empty sub/lvl2");

    /* Cannot delete non-empty directory; can delete after emptying. */
    CHECK(os9_pcf_delete(vol, 0u, "sub") == OS9_E_DNE, "delete non-empty dir -> E$DNE");
    CHECK(os9_pcf_delete(vol, sub_id, "bin.dat") == OS9_E_OK, "delete sub/bin.dat");
    CHECK(os9_pcf_delete(vol, 0u, "sub") == OS9_E_OK, "delete empty dir sub");
    CHECK(os9_pcf_delete(vol, 0u, "lines.txt") == OS9_E_OK, "delete lines.txt");

    os9_pcf_unmount(vol);
    host_pcf_shutdown(hctx);
    free(vol);
    free(hctx);
    rm_tree_best_effort(tmpdir);
    return 0;
}

/* ---- Part 2: Real NitrOS-9 3.3.0 Shell+ M5 Gate (/r0 + /sd) ----------- */

typedef struct {
    uint8_t *data;
    uint32_t sectors;
} mem_img_t;

static bool img_read(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_img_t *m = (mem_img_t *)ctx;
    if (lsn >= m->sectors) return false;
    memcpy(buf, &m->data[(size_t)lsn * OS9_SECTOR_SIZE], OS9_SECTOR_SIZE);
    return true;
}

static bool img_write(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_img_t *m = (mem_img_t *)ctx;
    if (lsn >= m->sectors) return false;
    memcpy(&m->data[(size_t)lsn * OS9_SECTOR_SIZE], buf, OS9_SECTOR_SIZE);
    return true;
}

static bool load_disk_to_mem(const char *path, mem_img_t *out) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return false;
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
    if (ch == 0u) return;
    if (log->len + 1u < log->cap) {
        log->buf[log->len++] = (char)ch;
        log->buf[log->len]   = '\0';
    }
}

static int run_m5_shell_gate(const char *img_name, os9_vm_cpu_mode_t cpu_mode) {
    char img_path[512];
    snprintf(img_path, sizeof(img_path), "%s/%s", PICO_OS9_ROMS_DIR, img_name);

    mem_img_t h0_img;
    if (!load_disk_to_mem(img_path, &h0_img)) {
        fprintf(stderr, "SKIP: %s not found (run ./tools/fetch-os9.sh)\n", img_path);
        exit(TEST_SKIP_CODE);
    }

    char sd_dir[256];
    CHECK(make_temp_dir(sd_dir), "mkdtemp for /sd");

    /* Seed /sd/test.txt with OS-9 CR-terminated lines. */
    char test_txt[320];
    snprintf(test_txt, sizeof(test_txt), "%s/test.txt", sd_dir);
    FILE *tf = fopen(test_txt, "wb");
    CHECK(tf != NULL, "create host test.txt");
    const char *seed_str = "Hello from FAT32 /sd!\rLine two on SD.\r";
    CHECK(fwrite(seed_str, 1, strlen(seed_str), tf) == strlen(seed_str), "write test.txt");
    fclose(tf);

    /* 8 MB /r0 RAM disk (32,768 sectors). */
    mem_img_t r0_img;
    r0_img.sectors = OS9_CARRIER_PSRAM_SECTORS;
    r0_img.data    = calloc(r0_img.sectors, OS9_SECTOR_SIZE);
    CHECK(r0_img.data != NULL, "alloc 8 MB /r0");

    uint16_t       ram_blocks = 256u;
    uint8_t       *ram        = calloc(ram_blocks, OS9_BLOCK_SIZE);
    os9_kernel_t  *k          = calloc(1, sizeof(*k));
    os9_io_t      *io         = calloc(1, sizeof(*io));
    host_pcf_ctx_t *sd_ctx    = calloc(1, sizeof(*sd_ctx));
    os9_pcf_vol_t  *sd_vol    = calloc(1, sizeof(*sd_vol));
    out_log_t      log        = { .buf = calloc(1, 65536u), .len = 0u, .cap = 65536u };
    CHECK(ram && k && io && sd_ctx && sd_vol && log.buf, "alloc buffers");

    os9_kernel_init(k, ram, ram_blocks, cpu_mode);
    os9_mem_mark_not_ram(&k->mem, (uint16_t)(ram_blocks - 1u));
    os9_time_t now = { .year = 126, .month = 12, .day = 10, .hour = 19, .min = 30, .sec = 0 };
    os9_kernel_set_time(k, &now);

    os9_io_init(io);
    os9_io_attach_kernel(io, k);

    os9_scf_dev_t term;
    os9_scf_dev_init(&term, log_tx_byte, &log, 80u, 24u, false);
    CHECK(os9_io_register_scf(io, "term", &term) >= 0, "register term");

    os9_block_dev_t bdev_h0 = {
        .ctx = &h0_img, .total_sectors = h0_img.sectors, .read_only = false,
        .read_sector = img_read, .write_sector = img_write, .flush = NULL,
    };
    os9_rbf_vol_t vol_h0;
    CHECK(os9_rbf_mount(&vol_h0, &io->rbf_cache, 0u, 0u, &bdev_h0) == OS9_E_OK, "mount h0");
    CHECK(os9_io_register_rbf(io, "h0", &vol_h0, true) >= 0, "register h0");

    os9_block_dev_t bdev_r0 = {
        .ctx = &r0_img, .total_sectors = r0_img.sectors, .read_only = false,
        .read_sector = img_read, .write_sector = img_write, .flush = NULL,
    };
    os9_rbf_vol_t vol_r0;
    CHECK(os9_rbf_format(&vol_r0, &io->rbf_cache, 1u, 0u, &bdev_r0, 1u, "RAMDISK", &now) == OS9_E_OK,
          "auto-format /r0");
    CHECK(os9_io_register_rbf(io, "r0", &vol_r0, false) >= 0, "register r0");

    os9_hostfs_ops_t sd_ops;
    CHECK(host_pcf_init(sd_ctx, sd_dir, false, &sd_ops), "host_pcf_init /sd");
    CHECK(os9_pcf_mount(sd_vol, &sd_ops) == OS9_E_OK, "mount /sd");
    CHECK(os9_io_register_pcf(io, "sd", sd_vol) >= 0, "register /sd");

    int shell_mod = OS9_MOD_INVALID;
    CHECK(os9_io_load_module_file(io, k, "/h0/cmds/shell", &shell_mod) == OS9_E_OK, "load shell");
    uint8_t err = OS9_E_OK;
    uint8_t pid = os9_kernel_spawn(k, "Shell", 0u, 0u, "\r", 1u, &err);
    CHECK(pid >= 2u && err == OS9_E_OK, "spawn shell");
    CHECK(os9_io_init_proc(io, k, pid, "/term", "/h0", "/h0/cmds") == OS9_E_OK, "init proc");

    /* Full M5 gate script: /r0 auto-format, copy, execute, format /r0, dcheck /r0,
     * /sd dir, dir -e, copy /sd -> /r0, list, binary copy /h0 -> /sd, ident + exec
     * directly from /sd, makdir /sd/work, chd /sd/work, pwd, write, del, deldir! */
    static const char *const cmds[] = {
        "free /r0\r",
        "dcheck /r0\r",
        "copy /h0/cmds/dir /r0/dir\r",
        "ident /r0/dir\r",
        "/r0/dir /r0\r",
        "format /r0\r",
        "yyyRAMDISK2\rn",
        "dcheck /r0\r",
        "free /r0\r",
        "dir /sd\r",
        "dir -e /sd\r",
        "copy /sd/test.txt /r0/test.txt\r",
        "list /r0/test.txt\r",
        "copy /h0/cmds/dir /sd/dircopy\r",
        "ident /sd/dircopy\r",
        "/sd/dircopy /sd\r",
        "makdir /sd/work\r",
        "chd /sd/work\r",
        "pwd\r",
        "echo written_by_os9 >out.txt\r",
        "list out.txt\r",
        "del out.txt\r",
        "chd /sd\r",
        "deldir work\r",
        "d\r",
        "del dircopy\r",
        "chd /h0\r",
        "ex\r",
    };
    const size_t num_cmds = sizeof(cmds) / sizeof(cmds[0]);
    size_t cmd_idx = 0u;

    uint32_t steps = 0u;
    const uint32_t max_steps = 800000u;
    while (os9_kernel_active_procs(k) > 0u && steps < max_steps) {
        bool ran = os9_kernel_step(k, 4096u);
        steps++;
        if ((steps & 31u) == 0u) {
            os9_kernel_tick(k);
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

    if (os9_kernel_active_procs(k) != 0u || strstr(log.buf, "Error #") != NULL) {
        fprintf(stderr, "=== M5 FAILURE LOG (%s) ===\n%s\n", img_name, log.buf);
    }

    CHECK(os9_kernel_active_procs(k) == 0u, "%s: active procs=%u",
          img_name, os9_kernel_active_procs(k));
    CHECK(cmd_idx == num_cmds, "%s: ran %zu/%zu cmds", img_name, cmd_idx, num_cmds);
    CHECK(k->last_root_exit_status == 0u, "%s: exit=%u",
          img_name, (unsigned)k->last_root_exit_status);
    CHECK(strstr(log.buf, "Error #") == NULL, "%s: unexpected OS-9 error", img_name);
    CHECK(strstr(log.buf, "Capacity: 32,768 sectors") != NULL, "%s: /r0 exact 32,768 sectors", img_name);
    CHECK(strstr(log.buf, "'RAMDISK' file structure is intact") != NULL, "%s: dcheck auto-formatted /r0", img_name);
    CHECK(strstr(log.buf, "Number of good sectors: $008000") != NULL, "%s: format /r0 $008000 sectors", img_name);
    CHECK(strstr(log.buf, "'RAMDISK2' file structure is intact") != NULL, "%s: dcheck formatted /r0", img_name);
    CHECK(strstr(log.buf, "Hello from FAT32 /sd!") != NULL, "%s: list /r0/test.txt", img_name);
    CHECK(strstr(log.buf, "Line two on SD.") != NULL, "%s: list /r0/test.txt line 2", img_name);
    CHECK(strstr(log.buf, "Header for:  Dir") != NULL, "%s: ident binary on /r0 & /sd", img_name);
    CHECK(strstr(log.buf, "(Good)") != NULL, "%s: ident CRC Good", img_name);
    CHECK(strstr(log.buf, "Owner  Last modified") != NULL, "%s: dir -e /sd header", img_name);
    CHECK(strstr(log.buf, "/sd/work") != NULL, "%s: pwd /sd/work", img_name);
    CHECK(strstr(log.buf, "written_by_os9") != NULL, "%s: echo/list on /sd", img_name);

    /* Confirm on-host filesystem state: work/ and dircopy deleted, test.txt intact. */
    struct stat sb;
    char check_p[320];
    snprintf(check_p, sizeof(check_p), "%s/work", sd_dir);
    CHECK(stat(check_p, &sb) != 0, "%s: host work/ should be deleted", img_name);
    snprintf(check_p, sizeof(check_p), "%s/dircopy", sd_dir);
    CHECK(stat(check_p, &sb) != 0, "%s: host dircopy should be deleted", img_name);
    snprintf(check_p, sizeof(check_p), "%s/test.txt", sd_dir);
    CHECK(stat(check_p, &sb) == 0 && sb.st_size == (off_t)strlen(seed_str),
          "%s: host test.txt intact", img_name);

    os9_pcf_unmount(sd_vol);
    host_pcf_shutdown(sd_ctx);
    os9_rbf_unmount(&vol_r0);
    os9_rbf_unmount(&vol_h0);
    free(log.buf);
    free(sd_vol);
    free(sd_ctx);
    free(io);
    free(k);
    free(ram);
    free(r0_img.data);
    free(h0_img.data);
    rm_tree_best_effort(sd_dir);
    return 0;
}

int main(void) {
    if (test_pcf_unit() != 0) {
        return 1;
    }
    if (run_m5_shell_gate("nos96809l2v030300coco3_40d_1.dsk", OS9_VM_CPU_6809) != 0) {
        return 1;
    }
    if (run_m5_shell_gate("nos96309l2v030300coco3_40d_1.dsk", OS9_VM_CPU_6309_NAT) != 0) {
        return 1;
    }
    TEST_DONE();
}
