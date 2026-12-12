/* test_embedded_mods.c — the 6809 code embedded in the core as byte arrays
 * is what its source in src/core/mods assembles to: `mount` and `pcalc`
 * (os9_pcalc.c) and the benchmark's two loops (os9_bench.c). A source
 * edited without its array, or the array without its source, fails here.
 *
 * The arrays are private, so each is read where the core puts it: the
 * modules in a fresh kernel's memory, the loops at the bottom of the
 * benchmark's RAM, which neither writes to.
 */

#include <stdio.h>
#include <string.h>

#include "os9_bench.h"
#include "os9_kernel.h"
#include "os9_pcalc.h"
#include "test_util.h"

static uint8_t      s_ram[8u * OS9_BLOCK_SIZE];
static os9_kernel_t s_kernel;
static os9_vm_t     s_vm;

static size_t load(const char *name, uint8_t *buf, size_t cap) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", PICO_OS9_TEST_BIN_DIR, name);
    FILE *f = fopen(path, "rb");
    if (f == NULL) return 0u;
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

/* Whether `want` is anywhere in the kernel's RAM. */
static bool in_ram(const uint8_t *want, size_t len) {
    for (size_t i = 0; i + len <= sizeof(s_ram); i++) {
        if (memcmp(&s_ram[i], want, len) == 0) return true;
    }
    return false;
}

int main(void) {
    uint8_t bin[1024];

    os9_kernel_init(&s_kernel, s_ram, 8u, OS9_VM_CPU_6809);
    CHECK(os9_pcalc_install_modules(&s_kernel), "the modules did not install");
    static const char *const mods[] = { "mount.os9", "pcalc.os9" };
    for (size_t i = 0; i < sizeof(mods) / sizeof(mods[0]); i++) {
        size_t n = load(mods[i], bin, sizeof(bin));
        if (n == 0u) {
            fprintf(stderr, "SKIP: %s not built (lwasm missing?)\n", mods[i]);
            return TEST_SKIP_CODE;
        }
        CHECK(in_ram(bin, n), "%s: s_pcalc_bundle is not what src/core/mods assembles to", mods[i]);
        bin[n / 2u] ^= 1u;      /* the control: a byte out is not found */
        CHECK(!in_ram(bin, n), "%s: the comparison finds anything", mods[i]);
    }

    static const struct { const char *name; os9_bench_kind_t kind; } loops[] = {
        { "bench_tight.bin", OS9_BENCH_TIGHT }, { "bench_sweep.bin", OS9_BENCH_SWEEP },
    };
    for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++) {
        os9_bench_result_t r;
        CHECK(os9_bench_run_vm(&s_vm, OS9_VM_CPU_6809, loops[i].kind, s_ram, &r),
              "%s did not finish", loops[i].name);
        size_t n = load(loops[i].name, bin, sizeof(bin));
        CHECK(n != 0u, "%s not built", loops[i].name);
        CHECK(memcmp(s_ram, bin, n) == 0,
              "%s: os9_bench.c's array is not what src/core/mods assembles to", loops[i].name);
    }
    TEST_DONE();
}
