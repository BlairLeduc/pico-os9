/* os9_mem.c — 8 KB physical RAM block allocator. */
#include "os9_mem.h"

#include <string.h>

void os9_mem_init(os9_mem_t *mem, uint8_t *base, uint16_t num_blocks) {
    memset(mem, 0, sizeof(*mem));
    if (num_blocks > OS9_MAX_BLOCKS) {
        num_blocks = OS9_MAX_BLOCKS;
    }
    mem->base        = base;
    mem->num_blocks  = num_blocks;
    mem->free_blocks = num_blocks;
}

/* Core 1 reads refcnt (os9_mem.h): each change is one atomic store. */
static inline void set_refcnt(os9_mem_t *mem, uint16_t blk, uint16_t v) {
    __atomic_store_n(&mem->refcnt[blk], v, __ATOMIC_RELAXED);
}

/* A hold on a screen was taken or let go: after the program's writes to it. */
static inline void vid_changed(os9_mem_t *mem, uint16_t blk) {
    if ((mem->flags[blk] & OS9_BLK_VID_RAM) != 0u) {
        __atomic_store_n(&mem->vid_epoch, mem->vid_epoch + 1u, __ATOMIC_RELEASE);
    }
}

void os9_mem_mark_not_ram(os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks) {
        return;
    }
    if (mem->flags[blk] == OS9_BLK_FREE) {
        mem->free_blocks--;
    }
    mem->flags[blk]  = OS9_BLK_NOT_RAM;
    set_refcnt(mem, blk, 0);
}

uint16_t os9_mem_alloc(os9_mem_t *mem, uint8_t flags, bool zero_fill) {
    if (mem->free_blocks == 0 || mem->base == NULL) {
        return OS9_DAT_FREE;
    }
    if (flags == OS9_BLK_FREE) {
        flags = OS9_BLK_RAM_IN_USE;
    }
    for (uint16_t i = 0; i < mem->num_blocks; i++) {
        if (mem->flags[i] == OS9_BLK_FREE) {
            mem->flags[i]  = flags;
            set_refcnt(mem, i, 1);
            mem->free_blocks--;
            if (zero_fill) {
                memset(mem->base + (size_t)i * OS9_BLOCK_SIZE, 0, OS9_BLOCK_SIZE);
            }
            return i;
        }
    }
    return OS9_DAT_FREE;
}

uint16_t os9_mem_alloc_contig(os9_mem_t *mem, uint16_t count,
                              uint8_t flags, bool zero_fill) {
    if (count == 0 || count > mem->free_blocks || mem->base == NULL) {
        return OS9_DAT_FREE;
    }
    if (flags == OS9_BLK_FREE) {
        flags = OS9_BLK_RAM_IN_USE;
    }
    uint16_t run = 0;
    for (uint16_t i = 0; i < mem->num_blocks; i++) {
        if (mem->flags[i] == OS9_BLK_FREE) {
            run++;
            if (run == count) {
                uint16_t first = (uint16_t)(i + 1u - count);
                for (uint16_t j = 0; j < count; j++) {
                    uint16_t b = (uint16_t)(first + j);
                    mem->flags[b]  = flags;
                    set_refcnt(mem, b, 1);
                    mem->free_blocks--;
                }
                if (zero_fill) {
                    memset(mem->base + (size_t)first * OS9_BLOCK_SIZE, 0,
                           (size_t)count * OS9_BLOCK_SIZE);
                }
                return first;
            }
        } else {
            run = 0;
        }
    }
    return OS9_DAT_FREE;
}

bool os9_mem_alloc_list(os9_mem_t *mem, uint16_t count, uint16_t *out_blocks,
                        uint8_t flags, bool zero_fill) {
    if (count == 0) {
        return true;
    }
    if (count > mem->free_blocks || mem->base == NULL) {
        return false;
    }
    if (flags == OS9_BLK_FREE) {
        flags = OS9_BLK_RAM_IN_USE;
    }
    uint16_t got = 0;
    for (uint16_t i = 0; i < mem->num_blocks && got < count; i++) {
        if (mem->flags[i] == OS9_BLK_FREE) {
            out_blocks[got++] = i;
        }
    }
    if (got < count) {
        return false;
    }
    for (uint16_t j = 0; j < count; j++) {
        uint16_t b = out_blocks[j];
        mem->flags[b]  = flags;
        set_refcnt(mem, b, 1);
        mem->free_blocks--;
        if (zero_fill) {
            memset(mem->base + (size_t)b * OS9_BLOCK_SIZE, 0, OS9_BLOCK_SIZE);
        }
    }
    return true;
}

void os9_mem_retain(os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks) {
        return;
    }
    if (mem->flags[blk] == OS9_BLK_FREE || (mem->flags[blk] & OS9_BLK_NOT_RAM)) {
        return;
    }
    if (mem->refcnt[blk] != 0xFFFFu) {
        set_refcnt(mem, blk, (uint16_t)(mem->refcnt[blk] + 1u));
    }
    vid_changed(mem, blk);
}

void os9_mem_release(os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks) {
        return;
    }
    if (mem->flags[blk] == OS9_BLK_FREE || (mem->flags[blk] & OS9_BLK_NOT_RAM)) {
        return;
    }
    vid_changed(mem, blk);
    if (mem->refcnt[blk] > 1u) {
        set_refcnt(mem, blk, (uint16_t)(mem->refcnt[blk] - 1u));
        return;
    }
    set_refcnt(mem, blk, 0);
    mem->flags[blk]  = OS9_BLK_FREE;
    mem->free_blocks++;
}

bool os9_mem_hold(os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks || (mem->flags[blk] & OS9_BLK_NOT_RAM)) {
        return false;
    }
    if (mem->flags[blk] == OS9_BLK_FREE) {
        mem->flags[blk]  = OS9_BLK_RAM_IN_USE;
        set_refcnt(mem, blk, 1u);
        mem->free_blocks--;
        return true;
    }
    if (mem->refcnt[blk] != 0xFFFFu) {
        set_refcnt(mem, blk, (uint16_t)(mem->refcnt[blk] + 1u));
    }
    vid_changed(mem, blk);
    return true;
}

void os9_mem_free(os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks) {
        return;
    }
    if (mem->flags[blk] == OS9_BLK_FREE || (mem->flags[blk] & OS9_BLK_NOT_RAM)) {
        return;
    }
    set_refcnt(mem, blk, 0);
    mem->flags[blk]  = OS9_BLK_FREE;
    mem->free_blocks++;
}

uint8_t *os9_mem_ptr(const os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks || mem->base == NULL) {
        return NULL;
    }
    return mem->base + (size_t)blk * OS9_BLOCK_SIZE;
}

uint8_t os9_mem_blkmap_flag(const os9_mem_t *mem, uint16_t blk) {
    if (blk >= mem->num_blocks) {
        return OS9_BLK_NOT_RAM;
    }
    uint8_t f = mem->flags[blk];
    if ((f & OS9_BLK_VID_RAM) != 0u) {
        f = (uint8_t)((f & (uint8_t)~OS9_BLK_VID_RAM) | OS9_BLK_RAM_IN_USE);
    }
    return f;
}

uint16_t os9_mem_copy_blkmap(const os9_mem_t *mem, uint8_t *dst, size_t max_len) {
    size_t n = mem->num_blocks;
    if (n > max_len) {
        n = max_len;
    }
    for (size_t i = 0; dst != NULL && i < n; i++) {
        dst[i] = os9_mem_blkmap_flag(mem, (uint16_t)i);
    }
    return mem->num_blocks;
}
