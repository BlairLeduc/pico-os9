/* test_skeleton.c — verifies core config invariants and host harness. */

#include "config.h"
#include "hot.h"
#include "test_util.h"

int main(void) {
    CHECK(OS9_BLOCK_SIZE == 8192u, "Level 2 block size must be 8 KB");
    CHECK(OS9_DAT_SLOTS == 8u, "64 KB space must have 8 DAT slots");
    CHECK(OS9_SECTOR_SIZE == 256u, "OS-9 RBF sector size must be 256 B");
    CHECK(OS9_MAX_BLOCKS * OS9_BLOCK_SIZE == 8u * 1024u * 1024u,
          "block pool must match 8 MB QSPI PSRAM");
    CHECK(OS9_CARRIER_PSRAM_SECTORS == 32768u,
          "8 MB carrier PSRAM must yield 32768 OS-9 sectors");
    CHECK((OS9_KEY_RING & (OS9_KEY_RING - 1u)) == 0u, "OS9_KEY_RING power of 2");
    CHECK((OS9_LOG_RING & (OS9_LOG_RING - 1u)) == 0u, "OS9_LOG_RING power of 2");
    TEST_DONE();
}
