/* os9_mem.h — 8 KB physical RAM block allocator (design.md §3.3, §4.1, §8 #5).
 *
 * Manages up to OS9_MAX_BLOCKS (1,024 = 8 MB) 8 KB blocks over a caller-owned
 * backing buffer (QSPI PSRAM on PicoCalc; static buffer on host). Zero malloc.
 */
#ifndef PICO_OS9_MEM_H
#define PICO_OS9_MEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "os9_defs.h"
#include "os9_vm.h"

typedef struct {
    uint8_t *base;
    uint16_t num_blocks;
    uint16_t free_blocks;
    uint8_t  flags[OS9_MAX_BLOCKS];   /* OS9_BLK_* status byte (F$GBlkMp) */
    /* Reference counts (shared modules, mapped screens). Core 0 changes them,
     * with atomic stores, and Core 1 reads them to find a screen a program
     * writes to itself (os9_win_consume_dirty). */
    uint16_t refcnt[OS9_MAX_BLOCKS];
    /* Counts each time a hold on video RAM is taken or let go (F$MapBlk,
     * F$ClrBlk, F$Exit), released after the program's writes, so that Core 1
     * draws a screen whole once more even if it never saw it held. */
    uint32_t vid_epoch;
} os9_mem_t;

/* Initialize block allocator over `base` (`num_blocks * OS9_BLOCK_SIZE` bytes).
 * Caps `num_blocks` at OS9_MAX_BLOCKS. */
void os9_mem_init(os9_mem_t *mem, uint8_t *base, uint16_t num_blocks);

/* Mark a block permanently unusable (OS9_BLK_NOT_RAM). */
void os9_mem_mark_not_ram(os9_mem_t *mem, uint16_t blk);

/* Allocate a single 8 KB block with `flags` (e.g. OS9_BLK_RAM_IN_USE).
 * Initial refcnt is 1. Returns block ID or OS9_DAT_FREE on exhaustion. */
uint16_t os9_mem_alloc(os9_mem_t *mem, uint8_t flags, bool zero_fill);

/* Allocate `count` contiguous 8 KB blocks. Returns first block ID or
 * OS9_DAT_FREE if no contiguous run of length `count` exists. */
uint16_t os9_mem_alloc_contig(os9_mem_t *mem, uint16_t count,
                              uint8_t flags, bool zero_fill);

/* Allocate `count` (possibly non-contiguous) 8 KB blocks into `out_blocks`.
 * Atomic: if fewer than `count` blocks are free, none are allocated. */
bool os9_mem_alloc_list(os9_mem_t *mem, uint16_t count, uint16_t *out_blocks,
                        uint8_t flags, bool zero_fill);

/* Increment / decrement refcount. Release frees the block when refcnt hits 0. */
void os9_mem_retain(os9_mem_t *mem, uint16_t blk);
void os9_mem_release(os9_mem_t *mem, uint16_t blk);

/* Hold block `blk` for a mapping that is not its owner's (F$MapBlk): retain it
 * if in use, or claim it (refcnt 1) if free, so that it is not given to anyone
 * else while mapped. Release it with os9_mem_release. False, and nothing held,
 * if `blk` is not a block of RAM in the pool. */
bool os9_mem_hold(os9_mem_t *mem, uint16_t blk);

/* Unconditionally free a single block (safe on OS9_DAT_FREE or already free). */
void os9_mem_free(os9_mem_t *mem, uint16_t blk);

/* Return pointer to block's 8 KB storage, or NULL if `blk >= num_blocks`. */
uint8_t *os9_mem_ptr(const os9_mem_t *mem, uint16_t blk);

/* What F$GBlkMp shows for block `blk`: its flags, with video RAM shown as RAM
 * in use, as NitrOS-9's GrfDrv allocates a screen with F$AlHRAM (design.md §8
 * #5). Out of range is NotRAM. */
uint8_t os9_mem_blkmap_flag(const os9_mem_t *mem, uint16_t blk);

/* Copy up to `max_len` bytes of the system block map (for F$GBlkMp).
 * Returns total block count (`mem->num_blocks`). */
uint16_t os9_mem_copy_blkmap(const os9_mem_t *mem, uint8_t *dst, size_t max_len);

#endif /* PICO_OS9_MEM_H */
