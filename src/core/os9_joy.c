/* os9_joy.c — the keyboard joystick that SS.Joy reads (design.md §7 M10). */

#include "os9_joy.h"

#include <string.h>

static const struct {
    const char *label;          /* the menu's and the status bar's           */
    const char *key;            /* os9.ini's                                 */
} k_modes[OS9_JOY_MODES] = {
    [OS9_JOY_OFF]       = { "Off",       "off" },
    [OS9_JOY_L_ANALOG]  = { "L Analog",  "left-analog" },
    [OS9_JOY_L_DIGITAL] = { "L Digital", "left-digital" },
    [OS9_JOY_R_DIGITAL] = { "R Digital", "right-digital" },
    [OS9_JOY_R_ANALOG]  = { "R Analog",  "right-analog" },
};

/* The menu's order: the left port's analog stick to the right port's. */
static const uint8_t k_order[OS9_JOY_MODES] = {
    OS9_JOY_L_ANALOG, OS9_JOY_L_DIGITAL, OS9_JOY_OFF, OS9_JOY_R_DIGITAL, OS9_JOY_R_ANALOG,
};

static bool is_analog(uint8_t mode) {
    return mode == OS9_JOY_L_ANALOG || mode == OS9_JOY_R_ANALOG;
}

static void centre(os9_joy_t *j) {
    j->place[0] = j->place[1] = OS9_JOY_CENTRE;
    memset(j->run, 0, sizeof j->run);
}

void os9_joy_init(os9_joy_t *j) {
    memset(j, 0, sizeof(*j));
    j->mode = OS9_JOY_OFF;
    centre(j);
}

void os9_joy_set_mode(os9_joy_t *j, os9_joy_mode_t mode) {
    if (j == NULL || (unsigned)mode >= OS9_JOY_MODES) return;
    j->mode    = (uint8_t)mode;
    j->pressed = 0u;
    j->seen    = 0u;
    centre(j);
}

bool os9_joy_on(const os9_joy_t *j) {
    return j != NULL && j->mode != OS9_JOY_OFF && j->mode < OS9_JOY_MODES;
}

void os9_joy_keys(os9_joy_t *j, uint8_t held) {
    if (j == NULL) return;
    j->pressed |= (uint8_t)(held & ~j->held);
    j->held = held;
}

/* The distance is the speed's integral, in places: V0 a second rising linearly
 * over the ramp to V1 (pico-coco3's keymatrix_run_places). Past four seconds a
 * run has long crossed. */
unsigned os9_joy_run_places(unsigned ticks) {
    const uint64_t hz   = OS9_JOY_TICK_HZ;
    const uint64_t ramp = (uint64_t)OS9_JOY_RAMP_MS * hz / 1000u;   /* in ticks */
    const uint64_t rise = OS9_JOY_V1 - OS9_JOY_V0;
    if (ticks > 240u) ticks = 240u;
    uint64_t t = ticks, d;                                         /* places x ticks */
    if (t <= ramp) d = OS9_JOY_V0 * t + rise * t * t / (2u * ramp);
    else           d = OS9_JOY_V0 * ramp + rise * ramp / 2u + OS9_JOY_V1 * (t - ramp);
    return 1u + (unsigned)(d / hz);
}

/* Which way the keys push an axis: -1 left or up, +1 right or down. */
static int axis_dir(uint8_t keys, unsigned axis) {
    uint8_t lo = axis == 0u ? OS9_JOYK_LEFT : OS9_JOYK_UP;
    uint8_t hi = axis == 0u ? OS9_JOYK_RIGHT : OS9_JOYK_DOWN;
    return ((keys & hi) != 0u) - ((keys & lo) != 0u);
}

/* A run starts, from where the stick is, when its direction changes, and stops
 * where it is: opposite arrows together hold it there. */
void os9_joy_tick(os9_joy_t *j) {
    if (j == NULL) return;
    uint8_t keys = (uint8_t)(j->held | j->pressed);
    j->seen    = j->pressed;
    j->pressed = 0u;
    if (!is_analog(j->mode)) return;
    for (unsigned axis = 0; axis < 2u; axis++) {
        os9_joy_run_t *r = &j->run[axis];
        int dir = axis_dir(keys, axis);
        if (dir != r->dir) {
            r->dir   = (int8_t)dir;
            r->from  = j->place[axis];
            r->ticks = 0u;
        }
        if (dir == 0) continue;
        int p = (int)r->from + dir * (int)os9_joy_run_places(r->ticks);
        if (p < 0) p = 0;
        if (p > (int)OS9_JOY_PLACES - 1) p = (int)OS9_JOY_PLACES - 1;
        j->place[axis] = (uint8_t)p;
        if (r->ticks < UINT16_MAX) r->ticks++;
    }
}

/* What JoyDrv reads of one axis of port `port`: an empty port, or the other one,
 * is at rest. */
static uint8_t axis_place(const os9_joy_t *j, unsigned port, unsigned axis, uint8_t keys) {
    bool left = j->mode == OS9_JOY_L_ANALOG || j->mode == OS9_JOY_L_DIGITAL;
    if (!os9_joy_on(j) || port != (left ? OS9_JOY_LEFT : OS9_JOY_RIGHT)) return OS9_JOY_CENTRE;
    if (is_analog(j->mode)) return j->place[axis];
    int dir = axis_dir(keys, axis);
    return dir < 0 ? 0u : dir > 0 ? (uint8_t)(OS9_JOY_PLACES - 1u) : OS9_JOY_CENTRE;
}

void os9_joy_read(const os9_joy_t *j, uint8_t sel, uint8_t *a, uint16_t *x, uint16_t *y) {
    /* A tap is read until the tick after the one it came before: the tick may have
     * woken the program that reads it. An analog run has taken it already. */
    uint8_t keys = (uint8_t)(j->held | j->pressed | j->seen);

    /* J$JyBtn: PIA0 PA0-PA3 turned over, the right stick's button 1, the left's,
     * the right's button 2, the left's. */
    uint8_t pia = 0u;
    if (os9_joy_on(j)) {
        bool left = j->mode == OS9_JOY_L_ANALOG || j->mode == OS9_JOY_L_DIGITAL;
        if ((keys & OS9_JOYK_BTN1) != 0u) pia |= left ? 0x02u : 0x01u;
        if ((keys & OS9_JOYK_BTN2) != 0u) pia |= left ? 0x08u : 0x04u;
    }
    /* GSJoy: any R$X low byte but 0 is the left stick's buttons... */
    uint8_t b = sel != 0u ? (uint8_t)(pia >> 1) : pia;
    b &= 0x05u;
    *a = (uint8_t)(((b >> 1) & 0x02u) | (b & 0x01u));

    /* ...but J$JyXY is given it plus 1, and takes bit 1 for the left: 1 and 2 are
     * the left, and 3 and $FF the right. */
    unsigned port = (((unsigned)sel + 1u) & 0x02u) != 0u ? OS9_JOY_LEFT : OS9_JOY_RIGHT;
    *x = axis_place(j, port, 0u, keys);
    *y = (uint16_t)(63u - axis_place(j, port, 1u, keys));
}

const char *os9_joy_mode_label(os9_joy_mode_t mode) {
    return (unsigned)mode < OS9_JOY_MODES ? k_modes[mode].label : "?";
}

const char *os9_joy_mode_key(os9_joy_mode_t mode) {
    return (unsigned)mode < OS9_JOY_MODES ? k_modes[mode].key : "off";
}

os9_joy_mode_t os9_joy_mode_step(os9_joy_mode_t mode, int dir) {
    unsigned i = 0;
    while (i < OS9_JOY_MODES && k_order[i] != (uint8_t)mode) i++;
    if (i == OS9_JOY_MODES) return OS9_JOY_OFF;
    if (dir < 0)      i = (i + OS9_JOY_MODES - 1u) % OS9_JOY_MODES;
    else if (dir > 0) i = (i + 1u) % OS9_JOY_MODES;
    return (os9_joy_mode_t)k_order[i];
}
