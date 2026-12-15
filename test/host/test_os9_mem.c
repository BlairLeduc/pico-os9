/* test_os9_mem.c — host tests for 8 KB physical RAM block allocator. */
#include <stdint.h>
#include <string.h>

#include "os9_mem.h"
#include "test_util.h"

static uint8_t s_ram[32u * OS9_BLOCK_SIZE];

int main(void) {
    os9_mem_t mem;
    os9_mem_init(&mem, s_ram, 32u);

    CHECK(mem.num_blocks == 32u, "expected 32 blocks, got %u", mem.num_blocks);
    CHECK(mem.free_blocks == 32u, "expected 32 free, got %u", mem.free_blocks);

    /* Mark block 0 as NotRAM. */
    os9_mem_mark_not_ram(&mem, 0u);
    CHECK(mem.free_blocks == 31u, "expected 31 free after NotRAM");
    CHECK(mem.flags[0] == OS9_BLK_NOT_RAM, "block 0 should be NotRAM");

    /* Single allocation + zero-fill check. */
    memset(s_ram + OS9_BLOCK_SIZE, 0xAA, OS9_BLOCK_SIZE);
    uint16_t b1 = os9_mem_alloc(&mem, OS9_BLK_RAM_IN_USE, true);
    CHECK(b1 == 1u, "expected block 1, got %u", b1);
    CHECK(mem.free_blocks == 30u, "expected 30 free");
    uint8_t *p1 = os9_mem_ptr(&mem, b1);
    CHECK(p1 != NULL && p1[0] == 0u && p1[OS9_BLOCK_SIZE - 1u] == 0u,
          "zero_fill failed");

    /* Refcounting: retain + release keeps block allocated until refcnt == 0. */
    os9_mem_retain(&mem, b1);
    CHECK(mem.refcnt[b1] == 2u, "expected refcnt 2, got %u", mem.refcnt[b1]);
    os9_mem_release(&mem, b1);
    CHECK(mem.flags[b1] == OS9_BLK_RAM_IN_USE && mem.refcnt[b1] == 1u,
          "block freed prematurely");
    os9_mem_release(&mem, b1);
    CHECK(mem.flags[b1] == OS9_BLK_FREE && mem.free_blocks == 31u,
          "block not freed when refcnt hit 0");

    /* Contiguous run allocation + fragmentation test. */
    uint16_t c0 = os9_mem_alloc_contig(&mem, 4u, OS9_BLK_VID_RAM, false);
    CHECK(c0 == 1u, "expected contiguous run at 1, got %u", c0);
    CHECK(mem.free_blocks == 27u, "expected 27 free");
    for (uint16_t i = 0; i < 4u; i++) {
        CHECK(mem.flags[c0 + i] == OS9_BLK_VID_RAM, "wrong flags at %u", c0 + i);
    }

    /* Fragment: free blocks 2 and 4, leaving holes of size 1. */
    os9_mem_free(&mem, 2u);
    os9_mem_free(&mem, 4u);
    CHECK(mem.free_blocks == 29u, "expected 29 free");

    /* Non-contiguous list allocation spans holes cleanly. */
    uint16_t list[5];
    CHECK(os9_mem_alloc_list(&mem, 5u, list, OS9_BLK_MOD_BLOCK, true),
          "alloc_list failed");
    CHECK(list[0] == 2u && list[1] == 4u && list[2] == 5u &&
          list[3] == 6u && list[4] == 7u,
          "unexpected list blocks: %u %u %u %u %u",
          list[0], list[1], list[2], list[3], list[4]);
    CHECK(mem.free_blocks == 24u, "expected 24 free");

    /* Exhaustion is atomic (alloc_list doesn't leak on failure). */
    uint16_t too_many[30];
    CHECK(!os9_mem_alloc_list(&mem, 25u, too_many, OS9_BLK_RAM_IN_USE, false),
          "should fail when requesting more than free");
    CHECK(mem.free_blocks == 24u, "failed alloc_list leaked blocks");

    /* F$GBlkMp copy verification. */
    uint8_t map[32];
    uint16_t n = os9_mem_copy_blkmap(&mem, map, sizeof(map));
    CHECK(n == 32u, "expected map len 32, got %u", n);
    CHECK(map[0] == OS9_BLK_NOT_RAM, "map[0] mismatch");
    CHECK(mem.flags[1] == OS9_BLK_VID_RAM && map[1] == OS9_BLK_RAM_IN_USE,
          "video RAM should show as RAM in use, as F$AlHRAM leaves it: $%02X", map[1]);
    CHECK(map[2] == OS9_BLK_MOD_BLOCK, "map[2] mismatch");
    CHECK(map[8] == OS9_BLK_FREE, "map[8] should be free");

    /* Full 1024-block capacity clamp check (8 MB QSPI PSRAM scale). */
    os9_mem_t big;
    os9_mem_init(&big, s_ram, 2000u);
    CHECK(big.num_blocks == OS9_MAX_BLOCKS,
          "expected clamp to %u, got %u", OS9_MAX_BLOCKS, big.num_blocks);

    TEST_DONE();
}
