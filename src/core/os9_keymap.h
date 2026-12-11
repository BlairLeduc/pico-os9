/* os9_keymap.h — PicoCalc southbridge key event -> OS-9 Level 2 VTIO mapper.
 *
 * Portable core (zero Pico SDK headers, zero malloc/free; AGENTS.md).
 * Settled from nitros9 level2/coco3/modules/vtio.asm (design.md §8 #8) and
 * PicoCalc STM32 southbridge measurements (HW §6.2, §6.3).
 */
#ifndef PICO_OS9_KEYMAP_H
#define PICO_OS9_KEYMAP_H

#include <stdbool.h>
#include <stdint.h>

/* Southbridge event states (HW §6.2). */
#define OS9_KBD_PRESS   1u
#define OS9_KBD_HOLD    2u
#define OS9_KBD_RELEASE 3u

/* Southbridge special key codes (ClockworkPi picocalc_keyboard/keyboard.h). */
#define OS9_PCKEY_BS      0x08u
#define OS9_PCKEY_TAB     0x09u
#define OS9_PCKEY_ENTER   0x0Au
#define OS9_PCKEY_F1      0x81u
#define OS9_PCKEY_F2      0x82u
#define OS9_PCKEY_F3      0x83u
#define OS9_PCKEY_F4      0x84u
#define OS9_PCKEY_F5      0x85u
#define OS9_PCKEY_F6      0x86u /* Shift+F1 */
#define OS9_PCKEY_F7      0x87u /* Shift+F2 */
#define OS9_PCKEY_F8      0x88u /* Shift+F3 */
#define OS9_PCKEY_F9      0x89u /* Shift+F4 */
#define OS9_PCKEY_F10     0x90u /* Shift+F5 */
#define OS9_PCKEY_POWER   0x91u
#define OS9_PCKEY_ALT     0xA1u
#define OS9_PCKEY_SHL     0xA2u
#define OS9_PCKEY_SHR     0xA3u
#define OS9_PCKEY_SYM     0xA4u
#define OS9_PCKEY_CTRL    0xA5u
#define OS9_PCKEY_ESC     0xB1u
#define OS9_PCKEY_LEFT    0xB4u
#define OS9_PCKEY_UP      0xB5u
#define OS9_PCKEY_DOWN    0xB6u
#define OS9_PCKEY_RIGHT   0xB7u
#define OS9_PCKEY_CAPS    0xC1u
#define OS9_PCKEY_BREAK   0xD0u /* Shift+Esc */
#define OS9_PCKEY_INSERT  0xD1u /* Shift+Enter / Alt+I */
#define OS9_PCKEY_HOME    0xD2u /* Shift+Tab */
#define OS9_PCKEY_DEL     0xD4u
#define OS9_PCKEY_END     0xD5u /* Shift+Del */
#define OS9_PCKEY_PGUP    0xD6u /* Shift+Up */
#define OS9_PCKEY_PGDN    0xD7u /* Shift+Down */

/* OS-9 Level 2 SS.KySns ($27) bit layout (vtio.asm KL00FC..KL013F, §8 #8). */
#define OS9_KYSNS_SHIFT   0x01u
#define OS9_KYSNS_CTRL    0x02u
#define OS9_KYSNS_ALT     0x04u
#define OS9_KYSNS_UP      0x08u
#define OS9_KYSNS_DOWN    0x10u
#define OS9_KYSNS_LEFT    0x20u
#define OS9_KYSNS_RIGHT   0x40u
#define OS9_KYSNS_SPACE   0x80u

typedef enum {
    OS9_KEY_NONE = 0,          /* modifier update or ignored key              */
    OS9_KEY_CHAR = 1,          /* emit `ch` into OS-9 SCF input               */
    OS9_KEY_HOTKEY = 2,        /* platform hotkey action in `hotkey`          */
} os9_key_kind_t;

typedef enum {
    OS9_HOTKEY_NONE = 0,
    OS9_HOTKEY_WIN_0,          /* Alt+1: switch to /term (window 0)           */
    OS9_HOTKEY_WIN_1,          /* Alt+2: switch to /w1                        */
    OS9_HOTKEY_WIN_2,          /* Alt+3: switch to /w2                        */
    OS9_HOTKEY_WIN_3,          /* Alt+4: switch to /w3                        */
    OS9_HOTKEY_WIN_4,          /* Alt+5: switch to /w4                        */
    OS9_HOTKEY_WIN_5,          /* Alt+6: switch to /w5                        */
    OS9_HOTKEY_WIN_6,          /* Alt+7: switch to /w6                        */
    OS9_HOTKEY_WIN_7,          /* Alt+8: switch to /w7                        */
    OS9_HOTKEY_WIN_NEXT,       /* Alt+Tab: cycle to next active window        */
    OS9_HOTKEY_MODE_53,        /* Alt+F1: 53x32 (6x10)                        */
    OS9_HOTKEY_MODE_40,        /* Alt+F2: 40x32 (8x10)                        */
    OS9_HOTKEY_MODE_64,        /* Alt+F3: 64x32 (5x10 default)                */
    OS9_HOTKEY_MODE_80,        /* Alt+F4: 80x32 (4x10)                        */
    OS9_HOTKEY_STATUS_BAR,     /* Alt+S / Alt+F5: toggle 10 px status bar     */
    OS9_HOTKEY_BKL_UP,         /* Alt+Up: increase LCD backlight              */
    OS9_HOTKEY_BKL_DOWN,       /* Alt+Down: decrease LCD backlight            */
    OS9_HOTKEY_REBOOT,         /* Ctrl+Alt+Del: clean soft reboot             */
    OS9_HOTKEY_MENU,           /* Alt+M: toggle PicoCalc system overlay menu  */
    OS9_HOTKEY_MOUSE_UP,       /* Alt+Up (mouse mode): move pointer up        */
    OS9_HOTKEY_MOUSE_DOWN,     /* Alt+Down (mouse mode): move pointer down    */
    OS9_HOTKEY_MOUSE_LEFT,     /* Alt+Left (mouse mode): move pointer left    */
    OS9_HOTKEY_MOUSE_RIGHT,    /* Alt+Right (mouse mode): move pointer right  */
    OS9_HOTKEY_MOUSE_BTN_A_DN, /* Alt+Enter press (mouse mode): button A down */
    OS9_HOTKEY_MOUSE_BTN_A_UP, /* Alt+Enter rel (mouse mode): button A up     */
    OS9_HOTKEY_MOUSE_BTN_B_DN, /* Alt+BS press (mouse mode): button B down    */
    OS9_HOTKEY_MOUSE_BTN_B_UP, /* Alt+BS rel (mouse mode): button B up        */
} os9_hotkey_t;

typedef struct {
    os9_key_kind_t kind;
    uint8_t        ch;
    os9_hotkey_t   hotkey;
} os9_key_result_t;

typedef struct {
    bool    shift_l;
    bool    shift_r;
    bool    ctrl;
    bool    alt;
    bool    ms_btn_a_held;     /* M4: prevents latched button on Alt release  */
    bool    ms_btn_b_held;
    uint8_t kysns;             /* live SS.KySns bitmask                       */
} os9_keymap_t;

void os9_keymap_init(os9_keymap_t *km);
/* Clear transient held non-modifier bits (e.g. when Alt+M overlay opens). */
void os9_keymap_clear_transient(os9_keymap_t *km);

/* Process one southbridge `[state, code]` event.
 * If `kysns_mode` is true (SS.KySns SetStat X!=0), arrows and Space update
 * `km->kysns` without emitting an OS-9 SCF character.
 * If `mouse_mode` is true, Alt+Arrows move the emulated OS-9 mouse pointer and
 * Alt+Enter / Alt+Space act as mouse buttons A / B (design.md §6.2). */
os9_key_result_t os9_keymap_feed_ex(os9_keymap_t *km, uint8_t state,
                                    uint8_t code, bool kysns_mode,
                                    bool mouse_mode);

os9_key_result_t os9_keymap_feed(os9_keymap_t *km, uint8_t state, uint8_t code,
                                 bool kysns_mode);

#endif /* PICO_OS9_KEYMAP_H */
