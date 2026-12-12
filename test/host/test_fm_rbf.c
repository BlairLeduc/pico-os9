/* test_fm_rbf.c — Host unit tests for Native ARM OS-9 RBF File Manager (M3). */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fm_rbf.h"
#include "os9_io.h"
#include "test_util.h"

#define MEM_DISK_SECS 512u

typedef struct {
    uint8_t  data[MEM_DISK_SECS * OS9_SECTOR_SIZE];
    uint32_t sectors;
    unsigned flushes;
} mem_disk_t;

static bool mem_read(void *ctx, uint32_t lsn, uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_disk_t *d = (mem_disk_t *)ctx;
    if (lsn >= d->sectors) {
        return false;
    }
    memcpy(buf, &d->data[lsn * OS9_SECTOR_SIZE], OS9_SECTOR_SIZE);
    return true;
}

static bool mem_write(void *ctx, uint32_t lsn, const uint8_t buf[OS9_SECTOR_SIZE]) {
    mem_disk_t *d = (mem_disk_t *)ctx;
    if (lsn >= d->sectors) {
        return false;
    }
    memcpy(&d->data[lsn * OS9_SECTOR_SIZE], buf, OS9_SECTOR_SIZE);
    return true;
}

static void mem_flush(void *ctx) {
    mem_disk_t *d = (mem_disk_t *)ctx;
    d->flushes++;
}

static int test_format_and_crud(uint16_t cluster_size) {
    static mem_disk_t disk;
    memset(&disk, 0, sizeof(disk));
    disk.sectors = MEM_DISK_SECS;

    os9_block_dev_t bdev = {
        .ctx           = &disk,
        .total_sectors = disk.sectors,
        .read_only     = false,
        .read_sector   = mem_read,
        .write_sector  = mem_write,
        .flush         = mem_flush,
    };

    os9_rbf_cache_t cache;
    os9_rbf_cache_init(&cache);

    os9_time_t now = { .year = 126, .month = 12, .day = 10, .hour = 14, .min = 30, .sec = 0 };
    os9_rbf_vol_t vol;
    CHECK(os9_rbf_format(&vol, &cache, 0u, 0u, &bdev, cluster_size, "TESTVOL", &now) == OS9_E_OK,
          "format cluster=%u", (unsigned)cluster_size);
    CHECK(vol.mounted, "mounted");
    CHECK(vol.dd_tot == MEM_DISK_SECS, "dd_tot=%u", (unsigned)vol.dd_tot);
    CHECK(vol.dd_bit == cluster_size, "dd_bit=%u", (unsigned)vol.dd_bit);
    CHECK(vol.dd_dir > 0u, "dd_dir=%u", (unsigned)vol.dd_dir);

    /* Create nested directories: work and work/sub. */
    CHECK(os9_rbf_makdir(&vol, vol.dd_dir, "work", 0x3Fu, 0u, &now) == OS9_E_OK, "makdir work");
    CHECK(os9_rbf_makdir(&vol, vol.dd_dir, "WORK", 0x3Fu, 0u, &now) == OS9_E_CEF, "dup dir E$CEF");
    CHECK(os9_rbf_makdir(&vol, vol.dd_dir, "work/sub", 0x3Fu, 0u, &now) == OS9_E_OK, "makdir sub");

    /* ChgDir down and back up via '..' and '.'. */
    uint32_t work_lsn = 0u, sub_lsn = 0u, back_lsn = 0u;
    CHECK(os9_rbf_chgdir(&vol, vol.dd_dir, "WORK", &work_lsn) == OS9_E_OK, "chd WORK");
    CHECK(os9_rbf_chgdir(&vol, work_lsn, "sub", &sub_lsn) == OS9_E_OK, "chd sub");
    CHECK(os9_rbf_chgdir(&vol, sub_lsn, "..", &back_lsn) == OS9_E_OK, "chd ..");
    CHECK(back_lsn == work_lsn, ".. returned %u want %u", (unsigned)back_lsn, (unsigned)work_lsn);
    CHECK(os9_rbf_chgdir(&vol, work_lsn, ".", &back_lsn) == OS9_E_OK, "chd .");
    CHECK(back_lsn == work_lsn, ". returned %u want %u", (unsigned)back_lsn, (unsigned)work_lsn);

    /* Create and write a multi-sector file (3000 bytes). */
    os9_rbf_path_t p;
    CHECK(os9_rbf_create(&vol, work_lsn, "sub/data.bin", OS9_MODE_UPDAT,
                         OS9_MODE_READ | OS9_MODE_WRITE, 0u, 0u, &now, &p) == OS9_E_OK,
          "create data.bin");
    CHECK(os9_rbf_create(&vol, work_lsn, "sub/DATA.BIN", OS9_MODE_UPDAT,
                         OS9_MODE_READ | OS9_MODE_WRITE, 0u, 0u, &now, &p) == OS9_E_CEF,
          "dup file E$CEF");

    uint8_t wbuf[3000];
    for (size_t i = 0; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)((i * 37u + 11u) & 0xFFu);
    }
    uint16_t put = 0u;
    CHECK(os9_rbf_write(&p, wbuf, (uint16_t)sizeof(wbuf), false, &now, &put) == OS9_E_OK, "write");
    CHECK(put == sizeof(wbuf), "put=%u", (unsigned)put);
    CHECK(p.size == sizeof(wbuf), "size=%u", (unsigned)p.size);
    CHECK(os9_rbf_close(&p, &now) == OS9_E_OK, "close");

    /* Re-open and verify contents + seek + EOF. */
    CHECK(os9_rbf_open(&vol, vol.dd_dir, "work/sub/data.bin", OS9_MODE_READ, &p) == OS9_E_OK, "reopen");
    CHECK(p.size == sizeof(wbuf), "reopen size=%u", (unsigned)p.size);
    uint8_t rbuf[3000];
    uint16_t got = 0u;
    CHECK(os9_rbf_read(&p, rbuf, (uint16_t)sizeof(rbuf), false, &got) == OS9_E_OK, "read");
    CHECK(got == sizeof(wbuf), "got=%u", (unsigned)got);
    CHECK(memcmp(rbuf, wbuf, sizeof(wbuf)) == 0, "data mismatch");
    CHECK(os9_rbf_read(&p, rbuf, 1u, false, &got) == OS9_E_EOF, "expected EOF");

    CHECK(os9_rbf_seek(&p, 1024u) == OS9_E_OK, "seek 1024");
    CHECK(os9_rbf_read(&p, rbuf, 16u, false, &got) == OS9_E_OK, "read after seek");
    CHECK(got == 16u && memcmp(rbuf, &wbuf[1024], 16u) == 0, "seek slice mismatch");
    CHECK(os9_rbf_close(&p, &now) == OS9_E_OK, "close2");

    /* Test I$ReadLn / I$WritLn line mode on RBF. */
    CHECK(os9_rbf_create(&vol, vol.dd_dir, "notes.txt", OS9_MODE_UPDAT,
                         OS9_MODE_READ | OS9_MODE_WRITE, 0u, 0u, &now, &p) == OS9_E_OK,
          "create notes.txt");
    const char *l1 = "hello world\rEXTRA_IGNORED";
    const char *l2 = "second line\r";
    CHECK(os9_rbf_write(&p, (const uint8_t *)l1, (uint16_t)strlen(l1), true, &now, &put) == OS9_E_OK,
          "writln 1");
    CHECK(put == 12u, "writln 1 put=%u", (unsigned)put);
    CHECK(os9_rbf_write(&p, (const uint8_t *)l2, (uint16_t)strlen(l2), true, &now, &put) == OS9_E_OK,
          "writln 2");
    CHECK(put == 12u, "writln 2 put=%u", (unsigned)put);
    CHECK(os9_rbf_seek(&p, 0u) == OS9_E_OK, "seek 0");

    uint8_t line[64];
    CHECK(os9_rbf_read(&p, line, sizeof(line), true, &got) == OS9_E_OK, "readln 1");
    CHECK(got == 12u && memcmp(line, "hello world\r", 12u) == 0, "readln 1 mismatch");
    CHECK(os9_rbf_read(&p, line, sizeof(line), true, &got) == OS9_E_OK, "readln 2");
    CHECK(got == 12u && memcmp(line, "second line\r", 12u) == 0, "readln 2 mismatch");
    CHECK(os9_rbf_read(&p, line, sizeof(line), true, &got) == OS9_E_EOF, "readln EOF");
    CHECK(os9_rbf_close(&p, &now) == OS9_E_OK, "close notes");

    /* Open directory with DIR.|READ. and read 32-byte entries; non-DIR fails E$FNA. */
    CHECK(os9_rbf_open(&vol, vol.dd_dir, "work", OS9_MODE_READ, &p) == OS9_E_FNA, "dir without DIR.");
    CHECK(os9_rbf_open(&vol, vol.dd_dir, "notes.txt", OS9_MODE_DIR | OS9_MODE_READ, &p) == OS9_E_FNA,
          "file with DIR.");
    CHECK(os9_rbf_open(&vol, vol.dd_dir, "work", OS9_MODE_DIR | OS9_MODE_READ, &p) == OS9_E_OK,
          "open work dir");
    uint8_t dirent[OS9_DIR_SZ * 4u];
    CHECK(os9_rbf_read(&p, dirent, sizeof(dirent), false, &got) == OS9_E_OK, "read dir");
    CHECK(got == OS9_DIR_SZ * 3u, "dir bytes=%u want %u", (unsigned)got, (unsigned)(OS9_DIR_SZ * 3u));
    CHECK(os9_rbf_close(&p, &now) == OS9_E_OK, "close dir");

    /* Raw '@' entire-device read verifies LSN 0 matches DD.TOT. */
    CHECK(os9_rbf_open(&vol, vol.dd_dir, "@", OS9_MODE_READ, &p) == OS9_E_OK, "open @");
    uint8_t sec0[OS9_SECTOR_SIZE];
    CHECK(os9_rbf_read(&p, sec0, OS9_SECTOR_SIZE, false, &got) == OS9_E_OK, "read @");
    CHECK(got == OS9_SECTOR_SIZE, "raw got=%u", (unsigned)got);
    CHECK(os9_be24(&sec0[OS9_DD_TOT]) == MEM_DISK_SECS, "raw DD.TOT mismatch");
    CHECK(os9_rbf_close(&p, &now) == OS9_E_OK, "close @");

    /* Multi-dot parent traversal ('...' = '../..', used by Shell+ prompt PWD). */
    uint32_t up2_lsn = 0u;
    CHECK(os9_rbf_chgdir(&vol, sub_lsn, "...", &up2_lsn) == OS9_E_OK, "chgdir ...");
    CHECK(up2_lsn == vol.dd_dir, "... from depth 2 reaches root");
    CHECK(os9_rbf_open(&vol, sub_lsn, ".../notes.txt", OS9_MODE_READ, &p) == OS9_E_OK,
          "open .../notes.txt");
    CHECK(os9_rbf_close(&p, &now) == OS9_E_OK, "close .../notes.txt");

    /* Delete file and verify directory deletion refuses DIR. */
    CHECK(os9_rbf_delete(&vol, work_lsn, "sub") == OS9_E_FNA, "delete dir refused");
    CHECK(os9_rbf_delete(&vol, work_lsn, "sub/data.bin") == OS9_E_OK, "delete file");
    CHECK(os9_rbf_open(&vol, work_lsn, "sub/data.bin", OS9_MODE_READ, &p) == OS9_E_PNNF, "deleted gone");

    os9_rbf_unmount(&vol);
    CHECK(disk.flushes > 0u, "expected flush calls");
    return 0;
}

int main(void) {
    if (test_format_and_crud(1u) != 0) return 1;
    if (test_format_and_crud(4u) != 0) return 1;
    TEST_DONE();
}
