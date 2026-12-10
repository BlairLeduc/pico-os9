/* os9_mod.h — OS-9 module validator (CRC-24), name helpers & Module Directory.
 *
 * Implements:
 *   - OS-9 24-bit CRC-24 (fcrc.asm, poly $800063, check constant $800FE3).
 *   - Module header validation ($87CD sync, header parity, optional CRC-24).
 *   - OS-9 name parsing & case-insensitive comparison (fprsnam.asm / fcmpnam.asm).
 *   - Level 2 Module Directory with shared physical 8 KB blocks, revision rules,
 *     re-entrancy enforcement, and exact F$GModDr 2 KB buffer synthesis (§8 #6).
 */
#ifndef PICO_OS9_MOD_H
#define PICO_OS9_MOD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_mem.h"

#define OS9_MOD_NAME_MAX     32u
#define OS9_MOD_INVALID      (-1)
#define OS9_GMODDR_SIZE      2048u  /* standard Level 2 D.ModDir buffer size */
#define OS9_GMODDR_SYS_BASE  0x0800u

typedef struct {
    uint16_t size;
    uint16_t name_off;
    uint8_t  type_lang;
    uint8_t  attr_rev;
    uint8_t  parity;
    uint16_t exec_off;
    uint16_t mem_req;
} os9_mod_hdr_t;

typedef struct {
    bool     used;
    bool     resident;                    /* never freed when link_cnt == 0 */
    uint16_t blocks[OS9_DAT_SLOTS];       /* physical 8 KB block IDs        */
    uint8_t  n_blocks;                    /* 1..8                           */
    uint16_t offset;                      /* byte offset in blocks[0]       */
    uint16_t size;                        /* M$Size                         */
    uint16_t block_size;                  /* MD$MBSiz (group size in bytes) */
    uint16_t name_off;                    /* M$Name                         */
    uint16_t exec_off;                    /* M$Exec                         */
    uint16_t mem_req;                     /* M$Mem                          */
    uint8_t  type_lang;                   /* M$Type                         */
    uint8_t  attr_rev;                    /* M$Revs                         */
    uint16_t link_cnt;                    /* MD$Link (saturates at 0xFFFF)  */
    uint8_t  name_len;
    char     name[OS9_MOD_NAME_MAX];      /* NUL-terminated ASCII copy      */
} os9_mod_entry_t;

typedef struct {
    os9_mod_entry_t entries[OS9_MAX_MODS];
    bool            crc_enabled;          /* D.CRC flag (F$CRCMod)          */
} os9_moddir_t;

/* ---- CRC-24 & header validation --------------------------------------- */

/* Accumulate OS-9 24-bit CRC over `data[0..len-1]` into 3-byte `accum`. */
void os9_crc_update(uint8_t accum[3], const uint8_t *data, size_t len);

/* Check OS-9 24-bit CRC over a full module image (including trailing 3 CRC B). */
bool os9_crc_check(const uint8_t *mod, size_t len);

/* Compute header parity XOR over bytes 0..8 (valid iff result == 0xFF). */
uint8_t os9_mod_header_parity(const uint8_t hdr[9]);

/* Validate a module image in contiguous memory. Returns OS9_E_OK or error. */
uint8_t os9_mod_validate(const uint8_t *data, size_t buf_len,
                         bool check_crc, os9_mod_hdr_t *out_hdr);

/* ---- OS-9 name helpers (fprsnam.asm / fcmpnam.asm) -------------------- */

bool os9_is_first_name_char(uint8_t c);
bool os9_is_valid_name_char(uint8_t c);

/* Case-insensitive match of `name1[0..len1-1]` against high-bit-terminated
 * `name2_hibit` (at most `max2` bytes examined). */
bool os9_cmp_name_hibit(const uint8_t *name1, uint8_t len1,
                        const uint8_t *name2_hibit, size_t max2);

/* Case-insensitive match of `name1[0..len1-1]` against NUL-terminated ASCII. */
bool os9_cmp_name_ascii(const uint8_t *name1, uint8_t len1, const char *ascii);

/* ---- Module Directory operations -------------------------------------- */

void os9_moddir_init(os9_moddir_t *md);

/* Load 1 or more concatenated OS-9 modules from `buf[0..len-1]` into physical
 * 8 KB blocks in `mem` and register them in `md`.
 * On success, writes the index of the primary (first) module to `*primary_idx`
 * (if non-NULL) and returns OS9_E_OK. Note: if the primary module is already
 * in memory at >= revision, returns OS9_E_KWNMOD and still sets `*primary_idx`
 * to the existing module index so F$Load/F$Fork can link to it. */
uint8_t os9_mod_load_buffer(os9_moddir_t *md, os9_mem_t *mem,
                            const uint8_t *buf, size_t len,
                            bool resident, int *primary_idx);

/* Validate and enter a module already residing in physical 8 KB blocks
 * (`blocks[0..n_blocks-1]`, starting at `offset` in `blocks[0]`). Retains
 * the blocks on success. Used by F$VModul. */
uint8_t os9_mod_vmodul(os9_moddir_t *md, os9_mem_t *mem,
                       const uint16_t *blocks, uint8_t n_blocks,
                       uint16_t offset, bool resident, int *out_idx);

/* Find module by name (`name[0..name_len-1]`) and `type_lang` filter
 * (0 high nibble = any type; 0 low nibble = any language).
 * Searches from highest index downward (matching Level 2 F$FModul).
 * Returns entry index or OS9_MOD_INVALID. */
int os9_mod_find(const os9_moddir_t *md, const uint8_t *name, uint8_t name_len,
                 uint8_t type_lang);

/* Increment link count (enforcing ReEnt when link_cnt > 0). */
uint8_t os9_mod_link_inc(os9_moddir_t *md, int idx);

/* Decrement link count; if it reaches 0 and module is non-resident, releases
 * physical blocks and frees the directory entry. */
void os9_mod_link_dec(os9_moddir_t *md, os9_mem_t *mem, int idx);

/* Read `len` bytes from module `idx` starting at byte offset `mod_off`. */
bool os9_mod_read_bytes(const os9_moddir_t *md, const os9_mem_t *mem,
                        int idx, uint16_t mod_off, uint8_t *dst, size_t len);

/* Synthesize exact 2,048-byte Level 2 F$GModDr buffer (§8 #6).
 * Returns byte length of the active entry table (`Y = caller_X + return_val`).
 * `sys_base` is written to `*out_sys_base` (`U = sys_base`). */
uint16_t os9_mod_build_gmoddr(const os9_moddir_t *md, uint8_t out_buf[OS9_GMODDR_SIZE],
                              uint16_t *out_sys_base);

#endif /* PICO_OS9_MOD_H */
