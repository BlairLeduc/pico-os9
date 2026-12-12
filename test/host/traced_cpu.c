/* traced_cpu.c — the core's own interpreter with its memory traced, for
 * the oracle (test_mc6809_oracle.c).
 *
 * The VM reads and writes through the DAT's pointers (os9_vm.h), which
 * leave no trace, and a write fault does not carry its value. This
 * compiles src/core/mc6809.c, unchanged, a second time, with those two
 * accessors and its public names replaced: traced_step is mc6809_step, or
 * hd6309_step with ORACLE_HD6309, with every access going to the test.
 * The traps are the real os9_vm.c's.
 */

#include "os9_vm.h"
#include "traced_cpu.h"

#define os9_vm_read(vm, a)     ((void)(vm), traced_read(a))
#define os9_vm_write(vm, a, v) ((void)(vm), traced_write((a), (v)))

#if ORACLE_HD6309
#define hd6309_run   traced_run
#define hd6309_step  traced_step
#define hd6309_reset traced_reset
#define OS9_HD6309 1
#else
#define mc6809_run   traced_run
#define mc6809_step  traced_step
#define mc6809_reset traced_reset
#define mc6809_init  traced_init
#define mc6809_attn  traced_attn
#endif

#include "../../src/core/mc6809.c"
