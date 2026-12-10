/* hd6309.c — Hitachi HD6309E interpreter for pico-os9.
 *
 * Includes mc6809.c with OS9_HD6309=1 to compile hd6309_run, hd6309_step,
 * and hd6309_reset over the shared mc6809_t state (CoCo3 pattern).
 */
#define OS9_HD6309 1
#include "mc6809.c"
