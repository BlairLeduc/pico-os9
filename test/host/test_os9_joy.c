/* test_os9_joy.c — the keyboard joystick (design.md §6.2, §7 M10, §8 row 30).
 *
 *   1. An analog run's distance, pico-coco3's.
 *   2. SS.Joy's answer from the stick: vtio.asm GSJoy over JoyDrv, for each mode
 *      and each selector, a tap between two ticks, and the analog stick's runs.
 *   3. The keys: the arrows and `]` `[` are the stick's while it is on, and then
 *      neither characters nor SS.KySns bits; the keyboard mouse wins.
 *   4. os9.ini's `joystick`.
 *   5. The window manager: only the window displayed reads the stick, the clock
 *      moves it, and the status bar shows it.
 *   6. A 6809 program, mod_joy, reading SS.Joy through the VM's SWI2 trap.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lock_check.h"
#include "os9_ini.h"
#include "os9_io.h"
#include "os9_joy.h"
#include "os9_kernel.h"
#include "os9_keymap.h"
#include "os9_win.h"
#include "test_util.h"

#ifndef PICO_OS9_TEST_BIN_DIR
#define PICO_OS9_TEST_BIN_DIR "asm_bins"
#endif

#define CHK(cond) CHECK((cond), "%s", #cond)

/* SS.Joy as a program sees it, for selector `sel`. */
typedef struct { uint8_t a; uint16_t x, y; } joy_t;

static joy_t rd(const os9_joy_t *j, uint8_t sel) {
    joy_t r;
    os9_joy_read(j, sel, &r.a, &r.x, &r.y);
    return r;
}

static bool is(joy_t r, uint8_t a, uint16_t x, uint16_t y) {
    return r.a == a && r.x == x && r.y == y;
}

/* Hold `keys`, and let two ticks of the clock go: until then a key that went
 * down since the one before still counts, so that a tap is seen. */
static void hold(os9_joy_t *j, uint8_t keys) {
    os9_joy_keys(j, keys);
    os9_joy_tick(j);
    os9_joy_tick(j);
}

/* ---- 1. Runs ------------------------------------------------------------ */

static int test_runs(void) {
    /* One place as it starts; V0 = 8 a second rising to V1 = 48 over 600 ms
     * (36 ticks): 8 * 0.6 + 40 * 0.6 / 2 = 16.8 places by then, and 48 a second
     * after. */
    CHK(os9_joy_run_places(0u) == 1u);
    CHK(os9_joy_run_places(36u) == 17u);
    CHK(os9_joy_run_places(37u) == 18u);
    CHK(os9_joy_run_places(96u) == 1u + 16u + 48u);
    CHK(os9_joy_run_places(1000u) == os9_joy_run_places(240u));
    for (unsigned t = 1; t < 240u; t++) {
        CHK(os9_joy_run_places(t) >= os9_joy_run_places(t - 1u));
    }
    return 0;
}

/* ---- 2. SS.Joy from the stick ------------------------------------------- */

static int test_read(void) {
    os9_joy_t j;
    os9_joy_init(&j);

    /* Off: both ports empty, at rest whatever is held. JoyDrv reads XRoar's
     * 32767 as 32, and GSJoy gives 63 less Y. */
    CHK(!os9_joy_on(&j));
    os9_joy_keys(&j, OS9_JOYK_RIGHT | OS9_JOYK_UP | OS9_JOYK_BTN1 | OS9_JOYK_BTN2);
    for (unsigned s = 0; s < 256u; s++) CHK(is(rd(&j, (uint8_t)s), 0u, 32u, 31u));
    os9_joy_keys(&j, 0u);

    /* The right port, digital. GSJoy takes the buttons of the left for any
     * selector but 0, and J$JyXY its position for 1 and 2 (selector + 1, bit 1). */
    os9_joy_set_mode(&j, OS9_JOY_R_DIGITAL);
    CHK(os9_joy_on(&j));
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    hold(&j, OS9_JOYK_RIGHT | OS9_JOYK_UP | OS9_JOYK_BTN1);
    CHK(is(rd(&j, 0u), 1u, 63u, 63u));
    CHK(is(rd(&j, 1u), 0u, 32u, 31u));
    CHK(is(rd(&j, 2u), 0u, 32u, 31u));
    CHK(is(rd(&j, 3u), 0u, 63u, 63u));
    CHK(is(rd(&j, 0xFFu), 0u, 63u, 63u));
    /* Keys held over two ticks come up at once. */
    os9_joy_keys(&j, OS9_JOYK_LEFT | OS9_JOYK_DOWN | OS9_JOYK_BTN2);
    CHK(is(rd(&j, 0u), 2u, 0u, 0u));
    /* But one that went down since the last counts until the next but one: right
     * tapped and left held is at rest, both arrows, until then. */
    hold(&j, 0u);
    os9_joy_keys(&j, OS9_JOYK_RIGHT);
    os9_joy_keys(&j, OS9_JOYK_LEFT);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 0u, 31u));
    hold(&j, OS9_JOYK_BTN1 | OS9_JOYK_BTN2);
    CHK(is(rd(&j, 0u), 3u, 32u, 31u));
    /* Opposite arrows together: at rest. */
    hold(&j, OS9_JOYK_LEFT | OS9_JOYK_RIGHT | OS9_JOYK_UP | OS9_JOYK_DOWN);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    hold(&j, 0u);

    /* A tap between two ticks is seen until the one after the next: that tick may
     * wake the program that reads it, which runs after it. */
    os9_joy_keys(&j, OS9_JOYK_UP | OS9_JOYK_BTN1);
    os9_joy_keys(&j, 0u);
    CHK(is(rd(&j, 0u), 1u, 32u, 63u));
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 1u, 32u, 63u));
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));

    /* The left port, digital. */
    os9_joy_set_mode(&j, OS9_JOY_L_DIGITAL);
    os9_joy_keys(&j, OS9_JOYK_LEFT | OS9_JOYK_DOWN | OS9_JOYK_BTN2);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    CHK(is(rd(&j, 1u), 2u, 0u, 0u));
    CHK(is(rd(&j, 2u), 2u, 0u, 0u));
    CHK(is(rd(&j, 3u), 2u, 32u, 31u));
    CHK(is(rd(&j, 0xFFu), 2u, 32u, 31u));
    hold(&j, OS9_JOYK_BTN1);
    CHK(is(rd(&j, 1u), 1u, 32u, 31u));
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    hold(&j, 0u);

    /* The right port, analog: a run moves one place a tick at first, and stops
     * where it is; the other way starts a run from there. Digital, no tick moves
     * it, and choosing a mode brings it back to the centre. */
    os9_joy_set_mode(&j, OS9_JOY_R_ANALOG);
    os9_joy_keys(&j, OS9_JOYK_RIGHT);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 33u, 31u));
    os9_joy_tick(&j);
    CHK(rd(&j, 0u).x == 32u + os9_joy_run_places(1u));
    os9_joy_keys(&j, 0u);
    for (unsigned t = 0; t < 30u; t++) os9_joy_tick(&j);
    uint16_t held_at = rd(&j, 0u).x;
    CHK(held_at == 32u + os9_joy_run_places(1u));
    os9_joy_keys(&j, OS9_JOYK_LEFT | OS9_JOYK_UP);
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, (uint16_t)(held_at - 1u), 32u));
    CHK(is(rd(&j, 1u), 0u, 32u, 31u));
    for (unsigned t = 0; t < 240u; t++) os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 0u, 63u));
    os9_joy_keys(&j, OS9_JOYK_RIGHT | OS9_JOYK_DOWN);
    for (unsigned t = 0; t < 240u; t++) os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 63u, 0u));
    /* Opposite arrows hold it where it is. */
    os9_joy_keys(&j, OS9_JOYK_LEFT | OS9_JOYK_RIGHT);
    for (unsigned t = 0; t < 10u; t++) os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 63u, 0u));
    os9_joy_keys(&j, 0u);
    os9_joy_set_mode(&j, OS9_JOY_L_ANALOG);
    CHK(is(rd(&j, 1u), 0u, 32u, 31u));
    /* A tap between two ticks moves it a place. */
    os9_joy_keys(&j, OS9_JOYK_DOWN);
    os9_joy_keys(&j, 0u);
    os9_joy_tick(&j);
    os9_joy_tick(&j);
    CHK(is(rd(&j, 1u), 0u, 32u, 30u));
    os9_joy_set_mode(&j, OS9_JOY_R_DIGITAL);
    os9_joy_keys(&j, OS9_JOYK_RIGHT);
    for (unsigned t = 0; t < 10u; t++) os9_joy_tick(&j);
    os9_joy_keys(&j, 0u);
    os9_joy_tick(&j);
    CHK(is(rd(&j, 0u), 0u, 32u, 31u));

    /* The menu's order goes round; names for the menu and for os9.ini. */
    static const os9_joy_mode_t order[] = {
        OS9_JOY_L_ANALOG, OS9_JOY_L_DIGITAL, OS9_JOY_OFF, OS9_JOY_R_DIGITAL, OS9_JOY_R_ANALOG,
    };
    for (unsigned i = 0; i < 5u; i++) {
        CHK(os9_joy_mode_step(order[i], +1) == order[(i + 1u) % 5u]);
        CHK(os9_joy_mode_step(order[i], -1) == order[(i + 4u) % 5u]);
    }
    CHK(strcmp(os9_joy_mode_label(OS9_JOY_L_ANALOG), "L Analog") == 0);
    CHK(strcmp(os9_joy_mode_key(OS9_JOY_R_DIGITAL), "right-digital") == 0);
    return 0;
}

/* ---- 3. The keys -------------------------------------------------------- */

static os9_key_result_t feed(os9_keymap_t *km, uint8_t state, uint8_t code,
                             bool mouse, bool joy) {
    return os9_keymap_feed_ex(km, state, code, false, mouse, joy);
}

static int test_keys(void) {
    os9_keymap_t km;
    os9_keymap_init(&km);
    os9_key_result_t r;

    /* Off: the arrows and the brackets type, and the stick holds nothing. */
    r = feed(&km, OS9_KBD_PRESS, OS9_PCKEY_UP, false, false);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Cu && km.joy == 0u);
    CHK((km.kysns & OS9_KYSNS_UP) != 0u);
    (void)feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_UP, false, false);
    r = feed(&km, OS9_KBD_PRESS, ']', false, false);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == ']' && km.joy == 0u);
    (void)feed(&km, OS9_KBD_RELEASE, ']', false, false);

    /* On: they are the stick's, and nothing else. */
    static const struct { uint8_t code; uint8_t bit; } keys[] = {
        { OS9_PCKEY_UP, OS9_JOYK_UP },       { OS9_PCKEY_DOWN, OS9_JOYK_DOWN },
        { OS9_PCKEY_LEFT, OS9_JOYK_LEFT },   { OS9_PCKEY_RIGHT, OS9_JOYK_RIGHT },
        { OS9_PCKEY_PGUP, OS9_JOYK_UP },     { OS9_PCKEY_PGDN, OS9_JOYK_DOWN },
        { ']', OS9_JOYK_BTN1 },              { '}', OS9_JOYK_BTN1 },
        { '[', OS9_JOYK_BTN2 },              { '{', OS9_JOYK_BTN2 },
    };
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        r = feed(&km, OS9_KBD_PRESS, keys[i].code, false, true);
        CHECK(r.kind == OS9_KEY_NONE && km.joy == keys[i].bit && (km.kysns & 0xF8u) == 0u,
              "key $%02X: kind %u joy $%02X kysns $%02X", keys[i].code, r.kind, km.joy,
              km.kysns);
        r = feed(&km, OS9_KBD_HOLD, keys[i].code, false, true);
        CHK(r.kind == OS9_KEY_NONE && km.joy == keys[i].bit);
        (void)feed(&km, OS9_KBD_RELEASE, keys[i].code, false, true);
        CHK(km.joy == 0u);
    }
    /* Held together; Ctrl does not change them, and is no button. */
    (void)feed(&km, OS9_KBD_PRESS, OS9_PCKEY_CTRL, false, true);
    (void)feed(&km, OS9_KBD_PRESS, OS9_PCKEY_RIGHT, false, true);
    (void)feed(&km, OS9_KBD_PRESS, ']', false, true);
    CHK(km.joy == (OS9_JOYK_RIGHT | OS9_JOYK_BTN1));
    r = feed(&km, OS9_KBD_PRESS, 'q', false, true);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == 0x11u);   /* Ctrl+Q still quits Thexder */
    (void)feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_CTRL, false, true);
    /* The MCU swallows Shift+Left and Shift+Right's releases (HW §6.3). */
    (void)feed(&km, OS9_KBD_PRESS, OS9_PCKEY_SHL, false, true);
    CHK(km.joy == OS9_JOYK_BTN1);
    (void)feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_SHL, false, true);
    /* A key comes up off the stick whatever the mode is by then. */
    (void)feed(&km, OS9_KBD_RELEASE, ']', false, false);
    CHK(km.joy == 0u);
    /* Space, the other letters and Shift+Tab stay keys. */
    r = feed(&km, OS9_KBD_PRESS, ' ', false, true);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == ' ' && (km.kysns & OS9_KYSNS_SPACE) != 0u);
    (void)feed(&km, OS9_KBD_RELEASE, ' ', false, true);
    r = feed(&km, OS9_KBD_PRESS, OS9_PCKEY_HOME, false, true);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == 0x18u && km.joy == 0u);
    /* Under Alt they are the program's keys, as a CoCo 3 sends them. */
    (void)feed(&km, OS9_KBD_PRESS, OS9_PCKEY_ALT, false, true);
    r = feed(&km, OS9_KBD_PRESS, OS9_PCKEY_UP, false, true);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == 0x8Cu && km.joy == 0u);
    r = feed(&km, OS9_KBD_PRESS, ']', false, true);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == 0xDDu && km.joy == 0u);
    (void)feed(&km, OS9_KBD_RELEASE, ']', false, true);
    (void)feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_UP, false, true);
    (void)feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_ALT, false, true);
    /* The keyboard mouse wins where it is on, and the brackets type there. */
    r = feed(&km, OS9_KBD_PRESS, OS9_PCKEY_RIGHT, true, true);
    CHK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_MOUSE_RIGHT && km.joy == 0u);
    (void)feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_RIGHT, true, true);
    r = feed(&km, OS9_KBD_PRESS, '[', true, true);
    CHK(r.kind == OS9_KEY_CHAR && r.ch == '[' && km.joy == 0u);
    (void)feed(&km, OS9_KBD_RELEASE, '[', true, true);
    /* The menu opening lets go of the stick. */
    (void)feed(&km, OS9_KBD_PRESS, OS9_PCKEY_DOWN, false, true);
    os9_keymap_clear_transient(&km);
    CHK(km.joy == 0u);
    return 0;
}

/* ---- 4. os9.ini --------------------------------------------------------- */

static int test_ini(void) {
    os9_ini_t cfg;
    os9_ini_defaults(&cfg);
    CHK(cfg.joystick == OS9_JOY_OFF);
    static const char ini[] = "joystick = Right-Analog\n";
    CHK(os9_ini_parse(&cfg, ini, sizeof(ini) - 1u) == 1u);
    CHK(cfg.joystick == OS9_JOY_R_ANALOG);
    static const char bad[] = "joystick = sideways\n";
    (void)os9_ini_parse(&cfg, bad, sizeof(bad) - 1u);
    CHK(cfg.joystick == OS9_JOY_R_ANALOG);
    char out[OS9_INI_MAX_BYTES];
    cfg.joystick = OS9_JOY_L_DIGITAL;
    CHK(os9_ini_format(&cfg, out, sizeof(out)) > 0u);
    CHK(strstr(out, "joystick = left-digital\n") != NULL);
    os9_ini_t back;
    os9_ini_defaults(&back);
    (void)os9_ini_parse(&back, out, strlen(out));
    CHK(back.joystick == OS9_JOY_L_DIGITAL);
    return 0;
}

/* ---- 5. The window manager ---------------------------------------------- */

static uint8_t s_ram[128u * OS9_BLOCK_SIZE];

/* The status bar's 10 lines. */
static void bar(os9_win_mgr_t *wm, uint16_t px[OS9_STATUS_BAR_H][OS9_PANEL_W]) {
    for (unsigned y = 0; y < OS9_STATUS_BAR_H; y++) {
        os9_win_render_panel_scanline(wm, NULL, (uint16_t)(OS9_PANEL_H - OS9_STATUS_BAR_H + y),
                                      px[y]);
    }
}

static int test_window(void) {
    static os9_kernel_t  k;
    static os9_win_mgr_t wm;
    static os9_proc_t    proc;
    os9_kernel_init(&k, s_ram, 64u, OS9_VM_CPU_6809);
    os9_win_mgr_init(&wm, &k.mem, &k, OS9_STY_PC_53X32);
    lock_check_start(&wm);
    memset(&proc, 0, sizeof(proc));
    CHK(wm.joy.mode == OS9_JOY_OFF && wm.active_win == 0u);
    os9_win_t *w0 = os9_win_get(&wm, 0u), *w1 = os9_win_get(&wm, 1u);
    os9_win_set_status_bar(&wm, true);

    static uint16_t off[OS9_STATUS_BAR_H][OS9_PANEL_W], on[OS9_STATUS_BAR_H][OS9_PANEL_W];
    bar(&wm, off);
    /* Off, cells 39 to 41 are empty. */
    bool blank = true;
    for (unsigned y = 0; y < OS9_STATUS_BAR_H; y++) {
        for (unsigned x = 39u * 5u; x < 42u * 5u; x++) blank = blank && off[y][x] == off[0][39u * 5u];
    }
    CHK(blank);
    wm.status_dirty = false;
    os9_win_set_joystick(&wm, OS9_JOY_R_ANALOG);
    CHK(wm.status_dirty);
    bar(&wm, on);
    /* "JRA" in the 5-pixel cells 39 to 41, and nothing else changed. */
    bool differs = false, elsewhere = false;
    for (unsigned y = 0; y < OS9_STATUS_BAR_H; y++) {
        for (unsigned x = 0; x < OS9_PANEL_W; x++) {
            if (on[y][x] == off[y][x]) continue;
            if (x >= 39u * 5u && x < 42u * 5u) differs = true;
            else elsewhere = true;
        }
    }
    CHK(differs && !elsewhere);

    /* Each mode its own three letters, bright; dim where the keyboard mouse is on. */
    static const os9_joy_mode_t modes[4] = {
        OS9_JOY_L_ANALOG, OS9_JOY_L_DIGITAL, OS9_JOY_R_DIGITAL, OS9_JOY_R_ANALOG,
    };
    static uint16_t cells[4][OS9_STATUS_BAR_H][15];
    for (unsigned m = 0; m < 4u; m++) {
        os9_win_set_joystick(&wm, modes[m]);
        bar(&wm, on);
        bool bright = false;
        for (unsigned y = 0; y < OS9_STATUS_BAR_H; y++) {
            memcpy(cells[m][y], &on[y][39u * 5u], sizeof(cells[m][y]));
            for (unsigned x = 0; x < 15u; x++) bright = bright || cells[m][y][x] == 0x07E0u;
        }
        CHECK(bright, "mode %u is drawn bright", m);
        for (unsigned n = 0; n < m; n++) {
            CHECK(memcmp(cells[m], cells[n], sizeof(cells[m])) != 0, "modes %u and %u look alike", n, m);
        }
    }
    os9_win_mouse_set_enabled(&wm, true);
    bar(&wm, on);
    bool bright = false, dim = false;
    for (unsigned y = 0; y < OS9_STATUS_BAR_H; y++) {
        for (unsigned x = 39u * 5u; x < 42u * 5u; x++) {
            bright = bright || on[y][x] == 0x07E0u;
            dim    = dim || on[y][x] != on[0][39u * 5u];
        }
    }
    CHK(dim && !bright);

    /* The keyboard mouse has the arrows: the stick has no key, even one held from
     * before it came on, which the clock lets go. */
    os9_win_set_joystick(&wm, OS9_JOY_R_DIGITAL);
    proc.vm.cpu.x = 0u;
    os9_win_joy_keys(&wm, OS9_JOYK_RIGHT | OS9_JOYK_BTN1);
    proc.vm.cpu.x = 0u;
    CHK(os9_win_getstt(w0, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHK(proc.vm.cpu.a == 0u && proc.vm.cpu.x == 32u && proc.vm.cpu.y == 31u);
    os9_win_mouse_set_enabled(&wm, false);
    os9_win_joy_keys(&wm, OS9_JOYK_RIGHT | OS9_JOYK_BTN1);
    os9_win_mouse_tick(&wm);
    os9_win_mouse_tick(&wm);
    proc.vm.cpu.x = 0u;
    CHK(os9_win_getstt(w0, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHECK(proc.vm.cpu.a == 1u && proc.vm.cpu.x == 63u, "A=%u X=%u Y=%u mouse=%d", proc.vm.cpu.a, proc.vm.cpu.x, proc.vm.cpu.y, os9_win_mouse_is_enabled(&wm));
    os9_win_mouse_set_enabled(&wm, true);
    os9_win_mouse_tick(&wm);
    proc.vm.cpu.x = 0u;
    CHK(os9_win_getstt(w0, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHK(proc.vm.cpu.a == 0u && proc.vm.cpu.x == 32u && proc.vm.cpu.y == 31u);
    os9_win_mouse_set_enabled(&wm, false);
    os9_win_set_joystick(&wm, OS9_JOY_R_ANALOG);

    /* The window displayed reads the stick; the clock moves it. Only R$X's low
     * byte chooses the stick: $100 is the right one. */
    os9_joy_keys(&wm.joy, OS9_JOYK_RIGHT | OS9_JOYK_BTN2);
    os9_win_mouse_tick(&wm);
    proc.vm.cpu.x = 0u;
    CHK(os9_win_getstt(w0, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHK(proc.vm.cpu.a == 2u && proc.vm.cpu.x == 33u && proc.vm.cpu.y == 31u);
    proc.vm.cpu.x = 0x100u;
    CHK(os9_win_getstt(w0, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHK(proc.vm.cpu.a == 2u && proc.vm.cpu.x == 33u && proc.vm.cpu.y == 31u);
    /* Another has 0, 0, 0 (vtio.asm GSJoy), as before. */
    proc.vm.cpu.x = 0u;
    CHK(os9_win_getstt(w1, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHK(proc.vm.cpu.a == 0u && proc.vm.cpu.x == 0u && proc.vm.cpu.y == 0u);
    os9_joy_keys(&wm.joy, 0u);
    os9_win_set_joystick(&wm, OS9_JOY_OFF);
    proc.vm.cpu.x = 1u;
    CHK(os9_win_getstt(w0, &proc, OS9_SS_JOY) == OS9_E_OK);
    CHK(proc.vm.cpu.a == 0u && proc.vm.cpu.x == 32u && proc.vm.cpu.y == 31u);
    bar(&wm, on);
    CHK(memcmp(on, off, sizeof(on)) == 0);
    CHK(lock_check_end() == 0u);
    return 0;
}

/* ---- 6. A 6809 program reads SS.Joy ------------------------------------- */

typedef struct {
    char     buf[4096];
    unsigned len;
} sink_t;

static void sink_raw_tx(void *ctx, uint8_t ch) {
    sink_t *s = (sink_t *)ctx;
    if (s->len + 1u < sizeof(s->buf)) {
        s->buf[s->len++] = (char)ch;
        s->buf[s->len]   = '\0';
    }
}

static uint8_t *load(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    static uint8_t buf[4096];
    *len = fread(buf, 1u, sizeof(buf), f);
    fclose(f);
    return *len > 0u ? buf : NULL;
}

typedef struct {
    os9_kernel_t  k;
    os9_io_t      io;
    os9_win_mgr_t wm;
    os9_keymap_t  km;
    sink_t        out;
} rig_t;

/* Run until the program has printed `n` lines after READY, or stopped. */
static void run_until(rig_t *g, unsigned n) {
    for (unsigned step = 0; step < 4000u && os9_kernel_active_procs(&g->k) > 0u; step++) {
        unsigned lines = 0u;
        const char *p = strstr(g->out.buf, "READY");
        for (p = p ? strchr(p, '\r') : NULL; p != NULL; p = strchr(p + 1, '\r')) lines++;
        if (lines >= n + 1u) return;
        (void)os9_kernel_step(&g->k, 2048u);
    }
}

/* A key on the PicoCalc, as main.c's pump_keyboard gives it. */
static void key(rig_t *g, uint8_t state, uint8_t code) {
    os9_key_result_t r = os9_keymap_feed_ex(&g->km, state, code, false,
                                            os9_win_mouse_is_enabled(&g->wm),
                                            os9_joy_on(&g->wm.joy));
    os9_joy_keys(&g->wm.joy, g->km.joy);
    if (r.kind == OS9_KEY_CHAR) os9_io_scf_feed(&g->io, &g->k, &g->wm.wins[0].scf, r.ch);
}

/* The `n`th line the program printed after READY, once it has. */
static const char *line(rig_t *g, unsigned n) {
    run_until(g, n);
    const char *p = strstr(g->out.buf, "READY\r") + 6;
    for (unsigned i = 1; i < n && p != NULL; i++) {
        p = strchr(p, '\r');
        if (p != NULL) p++;
    }
    return p != NULL ? p : "";
}

/* Type a key the program reads, and take the line it prints. */
static const char *ask(rig_t *g, unsigned n) {
    key(g, OS9_KBD_PRESS, 'n');
    key(g, OS9_KBD_RELEASE, 'n');
    return line(g, n);
}

/* SCF echoes the key the program reads, before what it prints. */
static bool line_is(const char *got, const char *want) {
    if (*got != '\0' && strchr("0123456789ABCDEF", *got) == NULL) got++;
    return strncmp(got, want, strlen(want)) == 0 && got[strlen(want)] == '\r';
}

#define LINE(n, want)                                                          \
    do {                                                                       \
        const char *got_ = ask(g, (n));                                        \
        CHECK(line_is(got_, (want)), "line %u: got \"%.34s\", want \"%s\"",    \
              (unsigned)(n), got_, (want));                                    \
    } while (0)

static int test_program(void) {
    char path[512];
    snprintf(path, sizeof(path), "%s/mod_joy.os9", PICO_OS9_TEST_BIN_DIR);
    size_t   len = 0u;
    uint8_t *mod = load(path, &len);
    if (mod == NULL) {
        printf("SKIP: mod_joy.os9 absent (lwasm not available)\n");
        return 77;
    }
    rig_t *g = calloc(1, sizeof(*g));
    CHK(g != NULL);
    if (g == NULL) return 1;
    os9_kernel_init(&g->k, s_ram, 64u, OS9_VM_CPU_6809);
    os9_win_mgr_init(&g->wm, &g->k.mem, &g->k, OS9_STY_PC_53X32);
    g->wm.wins[0].raw_tx     = sink_raw_tx;
    g->wm.wins[0].raw_tx_ctx = &g->out;
    os9_io_init(&g->io);
    os9_io_attach_kernel(&g->io, &g->k);
    CHK(os9_io_register_win_mgr(&g->io, &g->wm));
    os9_keymap_init(&g->km);
    int midx = OS9_MOD_INVALID;
    CHK(os9_mod_load_buffer(&g->k.moddir, &g->k.mem, mod, len, false, &midx) == OS9_E_OK);
    uint8_t err = OS9_E_OK;
    uint8_t pid = os9_kernel_spawn(&g->k, "mod_joy", 0u, 0u, "\r", 1u, &err);
    CHK(pid != 0u);
    CHK(os9_io_init_proc(&g->io, &g->k, pid, "/term", NULL, NULL) == OS9_E_OK);
    run_until(g, 0u);
    CHK(strstr(g->out.buf, "READY\r") != NULL);

    /* Off: an arrow types, and is the key the program reads; the ports are empty. */
    key(g, OS9_KBD_PRESS, OS9_PCKEY_RIGHT);
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_RIGHT);
    {
        const char *got = line(g, 1u);
        CHECK(line_is(got, "00201F 00201F 00201F 00201F 00201F"), "line 1: \"%.34s\"", got);
    }
    LINE(2u, "00201F 00201F 00201F 00201F 00201F");

    /* The right port, digital: right, up and button 1. */
    os9_win_set_joystick(&g->wm, OS9_JOY_R_DIGITAL);
    key(g, OS9_KBD_PRESS, OS9_PCKEY_RIGHT);
    key(g, OS9_KBD_PRESS, OS9_PCKEY_UP);
    key(g, OS9_KBD_PRESS, ']');
    LINE(3u, "013F3F 00201F 00201F 003F3F 003F3F");
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_RIGHT);
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_UP);
    key(g, OS9_KBD_RELEASE, ']');

    /* The left port, digital: left, down and button 2. */
    os9_win_set_joystick(&g->wm, OS9_JOY_L_DIGITAL);
    key(g, OS9_KBD_PRESS, OS9_PCKEY_LEFT);
    key(g, OS9_KBD_PRESS, OS9_PCKEY_DOWN);
    key(g, OS9_KBD_PRESS, '[');
    LINE(4u, "00201F 020000 020000 02201F 02201F");
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_LEFT);
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_DOWN);
    key(g, OS9_KBD_RELEASE, '[');

    /* The right port, analog: a run goes one place as it starts, and the next only
     * an eighth of a second on, so three ticks of right are one place. Let go, it
     * stays. */
    os9_win_set_joystick(&g->wm, OS9_JOY_R_ANALOG);
    key(g, OS9_KBD_PRESS, OS9_PCKEY_RIGHT);
    for (unsigned t = 0; t < 3u; t++) os9_win_mouse_tick(&g->wm);
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_RIGHT);
    for (unsigned t = 0; t < 30u; t++) os9_win_mouse_tick(&g->wm);
    LINE(5u, "00211F 00201F 00201F 00211F 00211F");

    /* The keyboard mouse on: the arrows are its, and the stick stays put. */
    os9_win_mouse_set_enabled(&g->wm, true);
    key(g, OS9_KBD_PRESS, OS9_PCKEY_LEFT);
    for (unsigned t = 0; t < 30u; t++) os9_win_mouse_tick(&g->wm);
    key(g, OS9_KBD_RELEASE, OS9_PCKEY_LEFT);
    LINE(6u, "00211F 00201F 00201F 00211F 00211F");
    os9_win_mouse_set_enabled(&g->wm, false);

    key(g, OS9_KBD_PRESS, 'q');
    for (unsigned step = 0; step < 200u && os9_kernel_active_procs(&g->k) > 0u; step++) {
        (void)os9_kernel_step(&g->k, 2048u);
    }
    CHK(os9_kernel_active_procs(&g->k) == 0u);
    CHK(g->k.last_root_exit_status == 0u);
    free(g);
    return 0;
}

int main(void) {
    if (test_runs() != 0) return 1;
    if (test_read() != 0) return 1;
    if (test_keys() != 0) return 1;
    if (test_ini() != 0) return 1;
    if (test_window() != 0) return 1;
    int rc = test_program();
    if (rc != 0) return rc;
    TEST_DONE();
}
