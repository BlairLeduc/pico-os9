/* os9_mod.c — OS-9 CRC-24, module validator, name helpers & Module Directory. */
#include "os9_mod.h"

#include <string.h>

/* ---- OS-9 24-bit CRC-24 (nitros9 level1/modules/kernel/fcrc.asm) ------ */

void os9_crc_update(uint8_t accum[3], const uint8_t *data, size_t len) {
    uint8_t c0 = accum[0];
    uint8_t c1 = accum[1];
    uint8_t c2 = accum[2];

    for (size_t i = 0; i < len; i++) {
        uint8_t a = (uint8_t)(data[i] ^ c0);
        c0 = c1;
        c1 = c2;

        /* Shift left 1 into (c1, c2) */
        c1 ^= (uint8_t)(a >> 7);
        c2  = (uint8_t)(a << 1);

        /* Shift right 2 into (c1, c2) */
        c1 ^= (uint8_t)(a >> 2);
        c2 ^= (uint8_t)(a << 6);

        /* Parity of `a` (odd parity -> flip bit 7 of c0 and $21 of c2) */
        uint8_t p = a;
        p ^= (uint8_t)(p << 1);
        p ^= (uint8_t)(p << 2);
        p ^= (uint8_t)(p << 4);
        if (p & 0x80u) {
            c0 ^= 0x80u;
            c2 ^= 0x21u;
        }
    }

    accum[0] = c0;
    accum[1] = c1;
    accum[2] = c2;
}

bool os9_crc_check(const uint8_t *mod, size_t len) {
    if (mod == NULL || len < 12u) {
        return false;
    }
    uint8_t acc[3] = {0xFFu, 0xFFu, 0xFFu};
    os9_crc_update(acc, mod, len);
    return acc[0] == OS9_CRC_CON1 &&
           acc[1] == OS9_CRC_CON2 &&
           acc[2] == OS9_CRC_CON3;
}

uint8_t os9_mod_header_parity(const uint8_t hdr[9]) {
    uint8_t p = 0;
    for (unsigned i = 0; i < 9u; i++) {
        p ^= hdr[i];
    }
    return p;
}

uint8_t os9_mod_validate(const uint8_t *data, size_t buf_len,
                         bool check_crc, os9_mod_hdr_t *out_hdr) {
    if (data == NULL || buf_len < OS9_M_IDSIZE) {
        return OS9_E_BMID;
    }
    if (data[0] != OS9_M_ID1 || data[1] != OS9_M_ID2) {
        return OS9_E_BMID;
    }
    if (os9_mod_header_parity(data) != 0xFFu) {
        return OS9_E_BMHP;
    }
    uint16_t msize = os9_be16(&data[OS9_M_SIZE]);
    if (msize < 12u || (size_t)msize > buf_len) {
        return OS9_E_BMID;
    }
    uint16_t name_off = os9_be16(&data[OS9_M_NAME]);
    if (name_off < OS9_M_IDSIZE || name_off >= msize) {
        return OS9_E_BMID;
    }
    if (check_crc && !os9_crc_check(data, msize)) {
        return OS9_E_BMCRC;
    }
    if (out_hdr != NULL) {
        out_hdr->size      = msize;
        out_hdr->name_off  = name_off;
        out_hdr->type_lang = data[OS9_M_TYPE];
        out_hdr->attr_rev  = data[OS9_M_REVS];
        out_hdr->parity    = data[OS9_M_PARITY];
        out_hdr->exec_off  = (msize >= 11u) ? os9_be16(&data[OS9_M_EXEC]) : 0u;
        out_hdr->mem_req   = (msize >= 13u) ? os9_be16(&data[OS9_M_MEM])  : 0u;
    }
    return OS9_E_OK;
}

/* ---- OS-9 name helpers (fprsnam.asm / fcmpnam.asm) -------------------- */

bool os9_is_first_name_char(uint8_t c) {
    uint8_t ch = (uint8_t)(c & 0x7Fu);
    if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
        (ch >= '0' && ch <= '9') || ch == '_' || ch == '$') {
        return true;
    }
    return false;
}

bool os9_is_valid_name_char(uint8_t c) {
    uint8_t ch = (uint8_t)(c & 0x7Fu);
    if (ch == '.' || ch == '-') {
        return true;
    }
    return os9_is_first_name_char(ch);
}

bool os9_cmp_name_hibit(const uint8_t *name1, uint8_t len1,
                        const uint8_t *name2_hibit, size_t max2) {
    if (len1 == 0 || max2 == 0) {
        return false;
    }
    for (size_t i = 0; i < max2; i++) {
        uint8_t c2 = name2_hibit[i];
        uint8_t c1 = name1[i];
        if (c2 & 0x80u) {
            if (i + 1u != (size_t)len1) {
                return false;
            }
            return (((c1 ^ c2) & 0x5Fu) == 0u);
        }
        if (i + 1u >= (size_t)len1) {
            return false;
        }
        if (((c1 ^ c2) & 0xDFu) != 0u) {
            return false;
        }
    }
    return false;
}

bool os9_cmp_name_ascii(const uint8_t *name1, uint8_t len1, const char *ascii) {
    if (len1 == 0 || ascii == NULL) {
        return false;
    }
    for (uint8_t i = 0; i < len1; i++) {
        uint8_t c2 = (uint8_t)ascii[i];
        if (c2 == '\0') {
            return false;
        }
        uint8_t c1 = (uint8_t)(name1[i] & 0x7Fu);
        if (((c1 ^ c2) & 0xDFu) != 0u) {
            return false;
        }
    }
    return ascii[len1] == '\0';
}

/* ---- Module Directory ------------------------------------------------- */

void os9_moddir_init(os9_moddir_t *md) {
    memset(md, 0, sizeof(*md));
    md->crc_enabled = true;
}

static bool read_from_blocks(const os9_mem_t *mem, const uint16_t *blocks,
                             uint8_t n_blocks, uint32_t off,
                             uint8_t *dst, size_t len) {
    size_t done = 0;
    while (done < len) {
        uint32_t cur = off + (uint32_t)done;
        uint32_t slot = cur >> 13;
        uint32_t boff = cur & 0x1FFFu;
        if (slot >= n_blocks) {
            return false;
        }
        const uint8_t *p = os9_mem_ptr(mem, blocks[slot]);
        if (p == NULL) {
            return false;
        }
        size_t chunk = OS9_BLOCK_SIZE - boff;
        if (chunk > len - done) {
            chunk = len - done;
        }
        memcpy(dst + done, p + boff, chunk);
        done += chunk;
    }
    return true;
}

static bool crc_check_blocks(const os9_mem_t *mem, const uint16_t *blocks,
                             uint8_t n_blocks, uint32_t off, uint16_t msize) {
    uint8_t acc[3] = {0xFFu, 0xFFu, 0xFFu};
    size_t done = 0;
    while (done < msize) {
        uint32_t cur = off + (uint32_t)done;
        uint32_t slot = cur >> 13;
        uint32_t boff = cur & 0x1FFFu;
        if (slot >= n_blocks) {
            return false;
        }
        const uint8_t *p = os9_mem_ptr(mem, blocks[slot]);
        if (p == NULL) {
            return false;
        }
        size_t chunk = OS9_BLOCK_SIZE - boff;
        if (chunk > (size_t)msize - done) {
            chunk = (size_t)msize - done;
        }
        os9_crc_update(acc, p + boff, chunk);
        done += chunk;
    }
    return acc[0] == OS9_CRC_CON1 &&
           acc[1] == OS9_CRC_CON2 &&
           acc[2] == OS9_CRC_CON3;
}

static bool extract_name_from_blocks(const os9_mem_t *mem,
                                     const uint16_t *blocks, uint8_t n_blocks,
                                     uint32_t name_abs_off,
                                     char out_name[OS9_MOD_NAME_MAX],
                                     uint8_t *out_len) {
    uint8_t len = 0;
    for (uint8_t i = 0; i < OS9_MOD_NAME_MAX - 1u; i++) {
        uint8_t ch = 0;
        if (!read_from_blocks(mem, blocks, n_blocks, name_abs_off + i, &ch, 1u)) {
            return false;
        }
        out_name[len++] = (char)(ch & 0x7Fu);
        if (ch & 0x80u) {
            out_name[len] = '\0';
            *out_len = len;
            return true;
        }
    }
    out_name[len] = '\0';
    *out_len = len;
    return len > 0;
}

static int alloc_moddir_slot(const os9_moddir_t *md) {
    for (int i = 0; i < (int)OS9_MAX_MODS; i++) {
        if (!md->entries[i].used) {
            return i;
        }
    }
    return OS9_MOD_INVALID;
}

static bool type_lang_matches(uint8_t want, uint8_t have) {
    if (want == 0u) {
        return true;
    }
    uint8_t wt = (uint8_t)(want & OS9_TYPE_MASK);
    uint8_t wl = (uint8_t)(want & OS9_LANG_MASK);
    if (wt != 0u && (have & OS9_TYPE_MASK) != wt) {
        return false;
    }
    if (wl != 0u && (have & OS9_LANG_MASK) != wl) {
        return false;
    }
    return true;
}

int os9_mod_find(const os9_moddir_t *md, const uint8_t *name, uint8_t name_len,
                 uint8_t type_lang) {
    if (name == NULL || name_len == 0) {
        return OS9_MOD_INVALID;
    }
    /* Search from highest index downward (matches Level 2 F$FModul). */
    for (int i = (int)OS9_MAX_MODS - 1; i >= 0; i--) {
        const os9_mod_entry_t *e = &md->entries[i];
        if (!e->used) {
            continue;
        }
        if (!type_lang_matches(type_lang, e->type_lang)) {
            continue;
        }
        if (os9_cmp_name_ascii(name, name_len, e->name)) {
            return i;
        }
    }
    return OS9_MOD_INVALID;
}

uint8_t os9_mod_vmodul(os9_moddir_t *md, os9_mem_t *mem,
                       const uint16_t *blocks, uint8_t n_blocks,
                       uint16_t offset, bool resident, int *out_idx) {
    if (blocks == NULL || n_blocks == 0 || n_blocks > OS9_DAT_SLOTS) {
        return OS9_E_BMID;
    }
    /* Normalize offset >= OS9_BLOCK_SIZE into starting block index. */
    uint8_t start_slot = (uint8_t)(offset >> 13);
    uint16_t boff      = (uint16_t)(offset & 0x1FFFu);
    if (start_slot >= n_blocks) {
        return OS9_E_BMID;
    }
    blocks   += start_slot;
    n_blocks  = (uint8_t)(n_blocks - start_slot);

    uint8_t hdr_raw[13];
    if (!read_from_blocks(mem, blocks, n_blocks, boff, hdr_raw, OS9_M_IDSIZE)) {
        return OS9_E_BMID;
    }
    if (hdr_raw[0] != OS9_M_ID1 || hdr_raw[1] != OS9_M_ID2) {
        return OS9_E_BMID;
    }
    if (os9_mod_header_parity(hdr_raw) != 0xFFu) {
        return OS9_E_BMHP;
    }
    uint16_t msize    = os9_be16(&hdr_raw[OS9_M_SIZE]);
    uint16_t name_off = os9_be16(&hdr_raw[OS9_M_NAME]);
    uint32_t total_span = (uint32_t)boff + (uint32_t)msize;
    if (msize < 12u || name_off < OS9_M_IDSIZE || name_off >= msize ||
        total_span > (uint32_t)n_blocks * OS9_BLOCK_SIZE) {
        return OS9_E_BMID;
    }
    if (md->crc_enabled && !crc_check_blocks(mem, blocks, n_blocks, boff, msize)) {
        return OS9_E_BMCRC;
    }

    uint16_t exec_off = 0, mem_req = 0;
    if (msize >= 11u && read_from_blocks(mem, blocks, n_blocks, boff + OS9_M_EXEC,
                                         &hdr_raw[OS9_M_EXEC], 2u)) {
        exec_off = os9_be16(&hdr_raw[OS9_M_EXEC]);
    }
    if (msize >= 13u && read_from_blocks(mem, blocks, n_blocks, boff + OS9_M_MEM,
                                         &hdr_raw[OS9_M_MEM], 2u)) {
        mem_req = os9_be16(&hdr_raw[OS9_M_MEM]);
    }

    char name[OS9_MOD_NAME_MAX];
    uint8_t name_len = 0;
    if (!extract_name_from_blocks(mem, blocks, n_blocks,
                                  (uint32_t)boff + (uint32_t)name_off,
                                  name, &name_len)) {
        return OS9_E_BNAM;
    }

    uint8_t type_lang = hdr_raw[OS9_M_TYPE];
    uint8_t attr_rev  = hdr_raw[OS9_M_REVS];

    /* Check for existing module with same name and type (fvmodul.asm). */
    int existing = os9_mod_find(md, (const uint8_t *)name, name_len,
                                (uint8_t)(type_lang & OS9_TYPE_MASK));
    if (existing != OS9_MOD_INVALID) {
        uint8_t old_rev = (uint8_t)(md->entries[existing].attr_rev & OS9_REVS_MASK);
        uint8_t new_rev = (uint8_t)(attr_rev & OS9_REVS_MASK);
        if (new_rev <= old_rev) {
            if (out_idx != NULL) {
                *out_idx = existing;
            }
            return OS9_E_KWNMOD;
        }
    }

    int slot = alloc_moddir_slot(md);
    if (slot == OS9_MOD_INVALID) {
        return OS9_E_DIRFUL;
    }

    uint8_t mod_blks = (uint8_t)((total_span + OS9_BLOCK_SIZE - 1u) / OS9_BLOCK_SIZE);
    os9_mod_entry_t *e = &md->entries[slot];
    memset(e, 0, sizeof(*e));
    e->used       = true;
    e->resident   = resident;
    e->n_blocks   = mod_blks;
    for (uint8_t i = 0; i < mod_blks; i++) {
        e->blocks[i] = blocks[i];
        os9_mem_retain(mem, blocks[i]);
    }
    e->offset     = boff;
    e->size       = msize;
    e->block_size = (uint16_t)(mod_blks * OS9_BLOCK_SIZE);
    e->name_off   = name_off;
    e->exec_off   = exec_off;
    e->mem_req    = mem_req;
    e->type_lang  = type_lang;
    e->attr_rev   = attr_rev;
    e->link_cnt   = 0;
    e->name_len   = name_len;
    memcpy(e->name, name, (size_t)name_len + 1u);

    if (out_idx != NULL) {
        *out_idx = slot;
    }
    return OS9_E_OK;
}

uint8_t os9_mod_load_buffer(os9_moddir_t *md, os9_mem_t *mem,
                            const uint8_t *buf, size_t len,
                            bool resident, int *primary_idx) {
    if (buf == NULL || len < 12u || len > OS9_DAT_SLOTS * OS9_BLOCK_SIZE) {
        return OS9_E_BMID;
    }
    /* Pre-validate the first module before allocating blocks. */
    os9_mod_hdr_t first_hdr;
    uint8_t err = os9_mod_validate(buf, len, md->crc_enabled, &first_hdr);
    if (err != OS9_E_OK) {
        return err;
    }

    uint8_t n_blocks = (uint8_t)((len + OS9_BLOCK_SIZE - 1u) / OS9_BLOCK_SIZE);
    uint16_t blocks[OS9_DAT_SLOTS];
    if (!os9_mem_alloc_list(mem, n_blocks, blocks,
                            OS9_BLK_MOD_BLOCK | OS9_BLK_RAM_IN_USE, true)) {
        return OS9_E_NORAM;
    }

    /* Copy full stream into allocated 8 KB blocks. */
    size_t copied = 0;
    for (uint8_t i = 0; i < n_blocks; i++) {
        size_t chunk = len - copied;
        if (chunk > OS9_BLOCK_SIZE) {
            chunk = OS9_BLOCK_SIZE;
        }
        memcpy(os9_mem_ptr(mem, blocks[i]), buf + copied, chunk);
        copied += chunk;
    }

    /* Register every concatenated module in the buffer. */
    size_t pos = 0;
    int first_idx = OS9_MOD_INVALID;
    uint8_t first_err = OS9_E_OK;

    while (pos + OS9_M_IDSIZE <= len) {
        if (buf[pos] != OS9_M_ID1 || buf[pos + 1u] != OS9_M_ID2) {
            break;
        }
        uint16_t msize = os9_be16(&buf[pos + OS9_M_SIZE]);
        if (msize < 12u || pos + msize > len) {
            if (first_idx == OS9_MOD_INVALID) {
                first_err = OS9_E_BMID;
            }
            break;
        }
        int idx = OS9_MOD_INVALID;
        uint8_t verr = os9_mod_vmodul(md, mem, blocks, n_blocks,
                                      (uint16_t)pos, resident, &idx);
        if (first_idx == OS9_MOD_INVALID) {
            first_idx = idx;
            first_err = verr;
        }
        pos += msize;
    }

    /* Drop our temporary initial allocation reference; each registered module
     * holds its own retain count, so if all failed or were duplicates the
     * newly allocated blocks are reclaimed automatically. */
    for (uint8_t i = 0; i < n_blocks; i++) {
        os9_mem_release(mem, blocks[i]);
    }

    if (primary_idx != NULL) {
        *primary_idx = first_idx;
    }
    return first_err;
}

uint8_t os9_mod_link_inc(os9_moddir_t *md, int idx) {
    if (idx < 0 || idx >= (int)OS9_MAX_MODS || !md->entries[idx].used) {
        return OS9_E_MNF;
    }
    os9_mod_entry_t *e = &md->entries[idx];
    if (e->link_cnt > 0u && !(e->attr_rev & OS9_MA_REENT)) {
        return OS9_E_MODBSY;
    }
    if (e->link_cnt != 0xFFFFu) {
        e->link_cnt++;
    }
    return OS9_E_OK;
}

void os9_mod_link_dec(os9_moddir_t *md, os9_mem_t *mem, int idx) {
    if (idx < 0 || idx >= (int)OS9_MAX_MODS || !md->entries[idx].used) {
        return;
    }
    os9_mod_entry_t *e = &md->entries[idx];
    if (e->link_cnt > 0u && e->link_cnt != 0xFFFFu) {
        e->link_cnt--;
    }
    if (e->link_cnt == 0u && !e->resident) {
        for (uint8_t i = 0; i < e->n_blocks; i++) {
            os9_mem_release(mem, e->blocks[i]);
        }
        memset(e, 0, sizeof(*e));
    }
}

bool os9_mod_read_bytes(const os9_moddir_t *md, const os9_mem_t *mem,
                        int idx, uint16_t mod_off, uint8_t *dst, size_t len) {
    if (idx < 0 || idx >= (int)OS9_MAX_MODS || !md->entries[idx].used) {
        return false;
    }
    const os9_mod_entry_t *e = &md->entries[idx];
    return read_from_blocks(mem, e->blocks, e->n_blocks,
                            (uint32_t)e->offset + (uint32_t)mod_off, dst, len);
}

uint16_t os9_mod_build_gmoddr(const os9_moddir_t *md,
                              uint8_t out_buf[OS9_GMODDR_SIZE],
                              uint16_t *out_sys_base) {
    memset(out_buf, 0, OS9_GMODDR_SIZE);
    if (out_sys_base != NULL) {
        *out_sys_base = OS9_GMODDR_SYS_BASE;
    }

    /* Level 2 D.ModDir layout (design.md §8 #6):
     *   - Front (0 .. entry_pos): 8-byte MD$* entries.
     *   - Tail (growing downward from OS9_GMODDR_SIZE - 16): per-module
     *     big-endian 16-bit physical block lists terminated with OS9_DAT_FREE.
     *     The 16-byte tail reserve ensures F$CpyMem's 8-word DAT read never
     *     reads past the end of the 2 KB buffer. */
    uint16_t entry_pos = 0;
    uint16_t dat_pos   = (uint16_t)(OS9_GMODDR_SIZE - 16u);

    for (unsigned i = 0; i < OS9_MAX_MODS; i++) {
        const os9_mod_entry_t *e = &md->entries[i];
        if (!e->used) {
            continue;
        }
        /* Need (n_blocks + 1) * 2 bytes for DAT list + 8 bytes for MD entry. */
        uint16_t dat_bytes = (uint16_t)((e->n_blocks + 1u) * 2u);
        if ((uint32_t)entry_pos + OS9_MD_ESIZE + (uint32_t)dat_bytes > (uint32_t)dat_pos) {
            break;
        }
        dat_pos = (uint16_t)(dat_pos - dat_bytes);
        for (uint8_t b = 0; b < e->n_blocks; b++) {
            os9_put_be16(&out_buf[dat_pos + (uint16_t)b * 2u], e->blocks[b]);
        }
        os9_put_be16(&out_buf[dat_pos + (uint16_t)e->n_blocks * 2u], OS9_DAT_FREE);

        uint8_t *ent = &out_buf[entry_pos];
        os9_put_be16(&ent[OS9_MD_MPDAT], (uint16_t)(OS9_GMODDR_SYS_BASE + dat_pos));
        os9_put_be16(&ent[OS9_MD_MBSIZ], e->block_size);
        os9_put_be16(&ent[OS9_MD_MPTR],  e->offset);
        os9_put_be16(&ent[OS9_MD_LINK],  e->link_cnt);

        entry_pos = (uint16_t)(entry_pos + OS9_MD_ESIZE);
    }

    return entry_pos;
}
