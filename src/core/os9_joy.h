/* os9_joy.h — the keyboard joystick that SS.Joy reads (design.md §6.2, §7 M10).
 *
 * The arrows are a stick and `]` and `[` its two buttons, plugged into the left
 * port or the right, digital or analog, as pico-coco3 has it; or there is none.
 * SS.Joy's answer is vtio.asm's GSJoy over JoyDrv's J$JyBtn and low-resolution
 * J$JyXY (design.md §8 row 30).
 *
 * Portable core: no Pico SDK headers, no malloc/free (AGENTS.md).
 */
#ifndef PICO_OS9_JOY_H
#define PICO_OS9_JOY_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"

/* Off is 0, so that a joystick zeroed is none. os9_joy_mode_step goes through them
 * in the menu's order, the left port to the right. */
typedef enum {
    OS9_JOY_OFF = 0,
    OS9_JOY_L_ANALOG,
    OS9_JOY_L_DIGITAL,
    OS9_JOY_R_DIGITAL,
    OS9_JOY_R_ANALOG,
    OS9_JOY_MODES
} os9_joy_mode_t;

/* The keys held, as os9_keymap_t keeps them. */
#define OS9_JOYK_LEFT   0x01u
#define OS9_JOYK_RIGHT  0x02u
#define OS9_JOYK_UP     0x04u
#define OS9_JOYK_DOWN   0x08u
#define OS9_JOYK_BTN1   0x10u   /* `]` */
#define OS9_JOYK_BTN2   0x20u   /* `[` */

/* The two ports, as JoyDrv numbers them. */
#define OS9_JOY_RIGHT   0u
#define OS9_JOY_LEFT    1u

typedef struct {
    int8_t   dir;               /* -1, 0 or +1                               */
    uint8_t  from;              /* the place the run started from            */
    uint16_t ticks;             /* how long it has run                       */
} os9_joy_run_t;

typedef struct {
    uint8_t       mode;         /* os9_joy_mode_t                            */
    uint8_t       held;         /* OS9_JOYK_* held now                       */
    uint8_t       pressed;      /* went down since the last tick: a tap counts */
    uint8_t       seen;         /* went down before it: a program the tick woke
                                 * reads a tap through the tick after it too   */
    uint8_t       place[2];     /* the analog stick: X, and Y with 0 at the top */
    os9_joy_run_t run[2];
} os9_joy_t;

void os9_joy_init(os9_joy_t *j);

/* Choose the mode. The stick comes back to the centre. */
void os9_joy_set_mode(os9_joy_t *j, os9_joy_mode_t mode);

/* True if the arrows and `]` `[` are the stick's, not keys. */
bool os9_joy_on(const os9_joy_t *j);

/* The keys held now, from the keymap. */
void os9_joy_keys(os9_joy_t *j, uint8_t held);

/* One tick of the 60 Hz clock: an analog stick moves. */
void os9_joy_tick(os9_joy_t *j);

/* SS.Joy for the window displayed: `sel` is R$X's low byte. The buttons are the
 * right stick's for 0 and the left's for any other; the position is the left's
 * for 1 and 2 and the right's for 0, 3 and $FF (design.md §8 row 30). A = buttons (bit 0 button 1, bit 1 button 2),
 * X = 0 (left) to 63, Y = 0 (down) to 63. */
void os9_joy_read(const os9_joy_t *j, uint8_t sel, uint8_t *a, uint16_t *x, uint16_t *y);

/* How many places an analog run has gone after `ticks` ticks (at least 1). */
unsigned os9_joy_run_places(unsigned ticks);

/* "L Analog" and so on; and os9.ini's names, "left-analog" ... "off". */
const char *os9_joy_mode_label(os9_joy_mode_t mode);
const char *os9_joy_mode_key(os9_joy_mode_t mode);

/* The next mode in the menu's order, L Analog .. R Analog, going round. */
os9_joy_mode_t os9_joy_mode_step(os9_joy_mode_t mode, int dir);

#endif /* PICO_OS9_JOY_H */
