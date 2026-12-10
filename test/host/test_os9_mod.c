/* test_os9_mod.c — host tests for OS-9 CRC-24, module validation & Module Directory. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "os9_mem.h"
#include "os9_mod.h"
#include "test_util.h"

static uint8_t s_ram[16u * OS9_BLOCK_SIZE];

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

int main(void) {
    uint8_t mod_data[1024];
    uint8_t mod_w68[2048];
    uint8_t mod_w63[1024];

    size_t len_data = load_bin("mod_data.os9", mod_data, sizeof(mod_data));
    size_t len_w68  = load_bin("mod_worker6809.os9", mod_w68, sizeof(mod_w68));
    size_t len_w63  = load_bin("mod_worker6309.os9", mod_w63, sizeof(mod_w63));
    if (len_data == 0 || len_w68 == 0 || len_w63 == 0) {
        fprintf(stderr, "skip: lwasm OS-9 test modules not built\n");
        return TEST_SKIP_CODE;
    }

    /* 1. Validate real lwasm-generated OS-9 modules (sync, parity, CRC-24). */
    os9_mod_hdr_t hdr;
    CHECK(os9_mod_validate(mod_data, len_data, true, &hdr) == OS9_E_OK,
          "DataMod validation failed");
    CHECK(hdr.size == len_data, "DataMod size mismatch %u vs %zu", hdr.size, len_data);
    CHECK(hdr.type_lang == OS9_MT_DATA, "DataMod type mismatch $%02X", hdr.type_lang);
    CHECK(hdr.attr_rev == (OS9_MA_REENT | 1u), "DataMod rev mismatch $%02X", hdr.attr_rev);

    CHECK(os9_mod_validate(mod_w68, len_w68, true, &hdr) == OS9_E_OK,
          "Worker6809 validation failed");
    CHECK(os9_mod_validate(mod_w63, len_w63, true, &hdr) == OS9_E_OK,
          "Worker6309 validation failed");

    /* 2. Corrupt sync, header parity, and body CRC-24. */
    uint8_t bad[1024];
    memcpy(bad, mod_data, len_data);
    bad[0] ^= 0x01u;
    CHECK(os9_mod_validate(bad, len_data, true, NULL) == OS9_E_BMID,
          "corrupt sync should return E$BMID");

    memcpy(bad, mod_data, len_data);
    bad[8] ^= 0x01u;
    CHECK(os9_mod_validate(bad, len_data, true, NULL) == OS9_E_BMHP,
          "corrupt parity should return E$BMHP");

    memcpy(bad, mod_data, len_data);
    bad[len_data - 4u] ^= 0x80u;
    CHECK(os9_mod_validate(bad, len_data, true, NULL) == OS9_E_BMCRC,
          "corrupt body should return E$BMCRC");
    CHECK(os9_mod_validate(bad, len_data, false, NULL) == OS9_E_OK,
          "CRC check disabled should accept body mismatch");

    /* 3. Load concatenated multi-module buffer into 1 shared 8 KB block. */
    os9_mem_t    mem;
    os9_moddir_t md;
    os9_mem_init(&mem, s_ram, 16u);
    os9_moddir_init(&md);

    uint8_t combo[3072];
    memcpy(combo, mod_data, len_data);
    memcpy(combo + len_data, mod_w63, len_w63);
    int pri = OS9_MOD_INVALID;
    uint8_t err = os9_mod_load_buffer(&md, &mem, combo, len_data + len_w63,
                                      false, &pri);
    CHECK(err == OS9_E_OK && pri >= 0, "multi-module load failed: err=%u", err);
    CHECK(mem.free_blocks == 15u, "expected 1 block used, free=%u", mem.free_blocks);

    int idx_data = os9_mod_find(&md, (const uint8_t *)"datamod", 7u, 0u);
    int idx_w63  = os9_mod_find(&md, (const uint8_t *)"WORKER6309", 10u,
                                OS9_MT_PRGRM | OS9_ML_OBJ6309);
    CHECK(idx_data == pri && idx_w63 >= 0 && idx_w63 != idx_data,
          "case-insensitive lookup failed: data=%d w63=%d", idx_data, idx_w63);
    CHECK(md.entries[idx_data].blocks[0] == md.entries[idx_w63].blocks[0],
          "concatenated modules should share physical block");

    /* 4. Duplicate same revision returns E$KwnMod without leaking blocks. */
    int dup_idx = OS9_MOD_INVALID;
    err = os9_mod_load_buffer(&md, &mem, mod_data, len_data, false, &dup_idx);
    CHECK(err == OS9_E_KWNMOD && dup_idx == idx_data,
          "duplicate rev should return E$KwnMod (got %u, idx=%d)", err, dup_idx);
    CHECK(mem.free_blocks == 15u, "duplicate load leaked a block");

    /* 5. Higher revision registers cleanly and wins lookup. */
    uint8_t rev2[1024];
    memcpy(rev2, mod_data, len_data);
    rev2[OS9_M_REVS] = (uint8_t)(OS9_MA_REENT | 2u);
    /* Recompute header parity and CRC-24. */
    uint8_t p = 0xFFu;
    for (unsigned i = 0; i < 8u; i++) {
        p ^= rev2[i];
    }
    rev2[OS9_M_PARITY] = p;
    uint8_t acc[3] = {0xFFu, 0xFFu, 0xFFu};
    os9_crc_update(acc, rev2, len_data - 3u);
    rev2[len_data - 3u] = (uint8_t)~acc[0];
    rev2[len_data - 2u] = (uint8_t)~acc[1];
    rev2[len_data - 1u] = (uint8_t)~acc[2];
    CHECK(os9_mod_validate(rev2, len_data, true, NULL) == OS9_E_OK,
          "patched rev2 CRC failed");

    int idx_rev2 = OS9_MOD_INVALID;
    err = os9_mod_load_buffer(&md, &mem, rev2, len_data, false, &idx_rev2);
    CHECK(err == OS9_E_OK && idx_rev2 != idx_data,
          "higher revision load failed: %u", err);
    CHECK(os9_mod_find(&md, (const uint8_t *)"DataMod", 7u, OS9_MT_DATA) == idx_rev2,
          "lookup should prefer higher revision");

    /* 6. Non-reentrant module busy check (E$ModBsy). */
    md.entries[idx_rev2].attr_rev &= (uint8_t)~OS9_MA_REENT;
    CHECK(os9_mod_link_inc(&md, idx_rev2) == OS9_E_OK, "first link should succeed");
    CHECK(os9_mod_link_inc(&md, idx_rev2) == OS9_E_MODBSY,
          "second link to non-ReEnt module must return E$ModBsy");
    os9_mod_link_dec(&md, &mem, idx_rev2);
    CHECK(!md.entries[idx_rev2].used && mem.free_blocks == 15u,
          "unlinked non-resident rev2 should be reclaimed");

    /* 7. Shared block reclaimed only after BOTH concatenated modules unlink. */
    CHECK(os9_mod_link_inc(&md, idx_data) == OS9_E_OK, "link data");
    CHECK(os9_mod_link_inc(&md, idx_w63) == OS9_E_OK, "link w63");

    /* Verify F$GModDr 2 KB synthesis (exact mdir.asm L0308 layout, §8 #6). */
    uint8_t gmoddr[OS9_GMODDR_SIZE];
    uint16_t sys_base = 0;
    uint16_t entry_bytes = os9_mod_build_gmoddr(&md, gmoddr, &sys_base);
    CHECK(entry_bytes == 2u * OS9_MD_ESIZE, "expected 2 entries, got %u B", entry_bytes);
    uint16_t mpdat0 = os9_be16(&gmoddr[0]);
    uint16_t mptr0  = os9_be16(&gmoddr[OS9_MD_MPTR]);
    uint16_t link0  = os9_be16(&gmoddr[OS9_MD_LINK]);
    CHECK(mpdat0 >= sys_base && (uint16_t)(mpdat0 - sys_base) < OS9_GMODDR_SIZE - 16u,
          "invalid MD$MPDAT $%04X", mpdat0);
    uint16_t blk0 = os9_be16(&gmoddr[mpdat0 - sys_base]);
    CHECK(blk0 == md.entries[idx_data].blocks[0] && mptr0 == 0u && link0 == 1u,
          "gmoddr entry 0 mismatch: blk=%u off=%u link=%u", blk0, mptr0, link0);

    os9_mod_link_dec(&md, &mem, idx_data);
    CHECK(mem.free_blocks == 15u, "shared block freed while sibling still linked!");
    os9_mod_link_dec(&md, &mem, idx_w63);
    CHECK(mem.free_blocks == 16u, "shared block not freed after last module unlinked!");

    TEST_DONE();
}
