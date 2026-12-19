/* program_info.c — what the UF2 says of itself: the Pico SDK's binary info,
 * shown by picocalc-shell's `uf2info` and by `picotool info`. The SDK adds the
 * name, the board and the rest.
 *
 * The date is ours and not the SDK's, which is the day its own file was last
 * compiled: in a build directory that is kept, the day that was made. */
#include "pico/binary_info.h"

#include "pico_os9_build_date.h"
#include "pico_os9_version.h"

/* `uf2info` does not show the board, and a UF2 for one does not suit the other. */
#if defined(PIMORONI_PICO_PLUS2_W_RP2350)
#define BOARD_NAME "Plus 2 W"
#elif defined(PIMORONI_PICO_PLUS2_RP2350)
#define BOARD_NAME "Plus 2"
#else
#define BOARD_NAME PICO_BOARD
#endif

bi_decl(bi_program_version_string(PICO_OS9_VERSION))
bi_decl(bi_program_description("NitrOS-9 Level 2 for the PicoCalc (" BOARD_NAME ")"))
bi_decl(bi_program_url("https://github.com/BlairLeduc/pico-os9"))
bi_decl(bi_program_build_date_string(PICO_OS9_BUILD_DATE))
