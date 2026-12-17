/* os9_keymap.c — PicoCalc southbridge key event -> OS-9 Level 2 VTIO mapper. */

#include "os9_keymap.h"

#include <string.h>

void os9_keymap_init(os9_keymap_t *km) {
    memset(km, 0, sizeof(*km));
}

void os9_keymap_clear_transient(os9_keymap_t *km) {
    if (km == NULL) return;
    km->ms_btn_a_held = false;
    km->ms_btn_b_held = false;
    km->ms_toggle_held = false;
    km->joy = 0u;
    km->kysns &= (uint8_t)(OS9_KYSNS_SHIFT | OS9_KYSNS_CTRL | OS9_KYSNS_ALT);
}

static void sync_mod_bits(os9_keymap_t *km) {
    uint8_t mods = 0u;
    if (km->shift_l || km->shift_r) mods |= OS9_KYSNS_SHIFT;
    if (km->ctrl)                   mods |= OS9_KYSNS_CTRL;
    if (km->alt)                    mods |= OS9_KYSNS_ALT;
    km->kysns = (uint8_t)((km->kysns & 0xF8u) | mods);
}

static os9_key_result_t res_none(void) {
    os9_key_result_t r = { OS9_KEY_NONE, 0u, OS9_HOTKEY_NONE };
    return r;
}

static os9_key_result_t res_char(uint8_t ch) {
    os9_key_result_t r = { OS9_KEY_CHAR, ch, OS9_HOTKEY_NONE };
    return r;
}

static os9_key_result_t res_hotkey(os9_hotkey_t hk) {
    os9_key_result_t r = { OS9_KEY_HOTKEY, 0u, hk };
    return r;
}

static os9_key_result_t res_move(os9_hotkey_t hk, uint8_t step) {
    os9_key_result_t r = { OS9_KEY_HOTKEY, step, hk };
    return r;
}

static uint8_t apply_vtio_alt(uint8_t ch) {
    /* vtio.asm lines 1933-1940: lowercase A..Z, then OR $80. */
    if (ch >= 'A' && ch <= 'Z') {
        ch = (uint8_t)(ch | 0x20u);
    }
    return (uint8_t)(ch | 0x80u);
}

os9_key_result_t os9_keymap_feed_ex(os9_keymap_t *km, uint8_t state,
                                    uint8_t code, bool kysns_mode,
                                    bool mouse_mode, bool joy_mode) {
    if (km == NULL || state == 0u) {
        return res_none();
    }

    bool down    = (state == OS9_KBD_PRESS);
    bool hold    = (state == OS9_KBD_HOLD);
    bool release = (state == OS9_KBD_RELEASE);

    /* 1. Modifier state tracking. */
    switch (code) {
    case OS9_PCKEY_SHL:
        if (down) {
            km->shift_l = true;
            /* HW §6.3: MCU swallows Shift+Left/Right releases; clear held bits. */
            km->kysns &= (uint8_t)~(OS9_KYSNS_LEFT | OS9_KYSNS_RIGHT);
            km->joy &= (uint8_t)~(OS9_JOYK_LEFT | OS9_JOYK_RIGHT);
        } else if (release) {
            km->shift_l = false;
        }
        sync_mod_bits(km);
        return res_none();

    case OS9_PCKEY_SHR:
        if (down) {
            km->shift_r = true;
            km->kysns &= (uint8_t)~(OS9_KYSNS_LEFT | OS9_KYSNS_RIGHT);
            km->joy &= (uint8_t)~(OS9_JOYK_LEFT | OS9_JOYK_RIGHT);
        } else if (release) {
            km->shift_r = false;
        }
        sync_mod_bits(km);
        return res_none();

    case OS9_PCKEY_CTRL:
        if (down)         km->ctrl = true;
        else if (release) km->ctrl = km->ms_toggle_held = false;
        sync_mod_bits(km);
        return res_none();

    case OS9_PCKEY_ALT:
        if (down) {
            km->alt = true;
            sync_mod_bits(km);
            return res_none();
        } else if (release) {
            km->alt = false;
            sync_mod_bits(km);
        }
        return res_none();

    case OS9_PCKEY_SYM:
    case OS9_PCKEY_CAPS:
    case OS9_PCKEY_POWER:
        /* Caps Lock is resolved by the southbridge MCU (HW §6.2). */
        return res_none();

    default:
        break;
    }

    /* 2. Track SS.KySns held bits for arrows and Space: Shift+Up and Shift+Down,
     * which come as PgUp and PgDn, are still those arrows. */
    bool shift = km->shift_l || km->shift_r;
    uint8_t sense_bit = 0u;
    switch (code) {
    case OS9_PCKEY_PGUP:
    case OS9_PCKEY_UP:    sense_bit = OS9_KYSNS_UP;    break;
    case OS9_PCKEY_PGDN:
    case OS9_PCKEY_DOWN:  sense_bit = OS9_KYSNS_DOWN;  break;
    case OS9_PCKEY_LEFT:  sense_bit = OS9_KYSNS_LEFT;  break;
    case OS9_PCKEY_RIGHT: sense_bit = OS9_KYSNS_RIGHT; break;
    case ' ':             sense_bit = OS9_KYSNS_SPACE; break;
    default: break;
    }

    /* The keyboard joystick's keys: the arrows, and `]` and `[` as its buttons, with
     * Shift too. Shift+Tab and Shift+Del, which the stock firmware sends for
     * Shift+Left and Shift+Right, stay keys. Alt+Up and Alt+Down stay the
     * backlight's. A key comes up off the stick whatever has changed since. */
    uint8_t joy_bit = 0u;
    switch (code) {
    case OS9_PCKEY_PGUP:
    case OS9_PCKEY_UP:    joy_bit = OS9_JOYK_UP;    break;
    case OS9_PCKEY_PGDN:
    case OS9_PCKEY_DOWN:  joy_bit = OS9_JOYK_DOWN;  break;
    case OS9_PCKEY_LEFT:  joy_bit = OS9_JOYK_LEFT;  break;
    case OS9_PCKEY_RIGHT: joy_bit = OS9_JOYK_RIGHT; break;
    case ']': case '}':   joy_bit = OS9_JOYK_BTN1;  break;
    case '[': case '{':   joy_bit = OS9_JOYK_BTN2;  break;
    default: break;
    }
    if (release) km->joy &= (uint8_t)~joy_bit;
    if (joy_mode && !mouse_mode && joy_bit != 0u && !km->alt && (down || hold)) {
        if (down) km->joy |= joy_bit;
        return res_none();
    }

    if (sense_bit != 0u) {
        if (down)         km->kysns |= sense_bit;
        else if (release) km->kysns &= (uint8_t)~sense_bit;
    }

    /* A button comes up whatever has changed since it went down: the window, the
     * mode, or Shift, with which the MCU sends F1 as F6 and F2 as F7. */
    bool is_f1 = (code == OS9_PCKEY_F1 || code == OS9_PCKEY_F6);
    bool is_f2 = (code == OS9_PCKEY_F2 || code == OS9_PCKEY_F7);
    if (release) {
        if (code == OS9_PCKEY_TAB || code == OS9_PCKEY_HOME) km->ms_toggle_held = false;
        if (is_f1 && km->ms_btn_a_held) {
            km->ms_btn_a_held = false;
            return res_hotkey(OS9_HOTKEY_MOUSE_BTN_A_UP);
        }
        if (is_f2 && km->ms_btn_b_held) {
            km->ms_btn_b_held = false;
            return res_hotkey(OS9_HOTKEY_MOUSE_BTN_B_UP);
        }
        return res_none();
    }
    if (!down && !hold) {
        return res_none();
    }

    /* 3. System hotkeys (avoiding MCU-consumed Alt+, / . / Space / B, HW §6.3). */
    if (km->ctrl && km->alt && code == OS9_PCKEY_DEL) {
        return down ? res_hotkey(OS9_HOTKEY_REBOOT) : res_none();
    }
    if (km->alt && !km->ctrl) {
        switch (code) {
        case '1': return down ? res_hotkey(OS9_HOTKEY_WIN_0) : res_none();
        case '2': return down ? res_hotkey(OS9_HOTKEY_WIN_1) : res_none();
        case '3': return down ? res_hotkey(OS9_HOTKEY_WIN_2) : res_none();
        case '4': return down ? res_hotkey(OS9_HOTKEY_WIN_3) : res_none();
        case '5': return down ? res_hotkey(OS9_HOTKEY_WIN_4) : res_none();
        case '6': return down ? res_hotkey(OS9_HOTKEY_WIN_5) : res_none();
        case '7': return down ? res_hotkey(OS9_HOTKEY_WIN_6) : res_none();
        case '8': return down ? res_hotkey(OS9_HOTKEY_WIN_7) : res_none();
        case OS9_PCKEY_TAB:
            return down ? res_hotkey(OS9_HOTKEY_WIN_NEXT) : res_none();
        /* Alt+F1..F4 once changed the font of the window displayed, under the program
         * using it. A window's type is the program's: DWEnd and DWSet (display,
         * wcreate), or deiniz and iniz. */
        case OS9_PCKEY_F1: case OS9_PCKEY_F2:
        case OS9_PCKEY_F3: case OS9_PCKEY_F4:
            return res_none();
        /* Not Alt+S: it is a program's key, Thexder's sound off among them. */
        case OS9_PCKEY_F5:
            return down ? res_hotkey(OS9_HOTKEY_STATUS_BAR) : res_none();
        case 'v': case 'V':
            return down ? res_hotkey(OS9_HOTKEY_VIEW) : res_none();
        case 'm': case 'M':
            return down ? res_hotkey(OS9_HOTKEY_MENU) : res_none();
        case OS9_PCKEY_UP:
            return res_hotkey(OS9_HOTKEY_BKL_UP);
        case OS9_PCKEY_DOWN:
            return res_hotkey(OS9_HOTKEY_BKL_DOWN);
        default:
            break;
        }
    }

    if (km->ctrl && !km->alt && code == OS9_PCKEY_TAB) {
        if (hold || km->ms_toggle_held) return res_none();
        km->ms_toggle_held = true;
        return res_hotkey(OS9_HOTKEY_MOUSE_TOGGLE);
    }

    /* OS-9's keyboard mouse; Shift wins over Ctrl. Shift+Up and Shift+Down come as
     * keys of their own. Shift+Left and Shift+Right come as the arrow from the PKB2
     * keyboard firmware, and not at all from the stock one: Shift+Tab and Shift+Del
     * are those two as well, here and below. */
    if (mouse_mode && !km->alt) {
        uint8_t step = shift ? OS9_MOUSE_FINE : km->ctrl ? OS9_MOUSE_EDGE : OS9_MOUSE_STEP;
        switch (code) {
        case OS9_PCKEY_UP:    return res_move(OS9_HOTKEY_MOUSE_UP, step);
        case OS9_PCKEY_DOWN:  return res_move(OS9_HOTKEY_MOUSE_DOWN, step);
        case OS9_PCKEY_LEFT:  return res_move(OS9_HOTKEY_MOUSE_LEFT, step);
        case OS9_PCKEY_RIGHT: return res_move(OS9_HOTKEY_MOUSE_RIGHT, step);
        case OS9_PCKEY_PGUP:  return res_move(OS9_HOTKEY_MOUSE_UP, OS9_MOUSE_FINE);
        case OS9_PCKEY_PGDN:  return res_move(OS9_HOTKEY_MOUSE_DOWN, OS9_MOUSE_FINE);
        case OS9_PCKEY_HOME:  return res_move(OS9_HOTKEY_MOUSE_LEFT, OS9_MOUSE_FINE);
        case OS9_PCKEY_END:   return res_move(OS9_HOTKEY_MOUSE_RIGHT, OS9_MOUSE_FINE);
        default: break;
        }
        if (is_f1) {
            if (km->ms_btn_a_held) return res_none();
            km->ms_btn_a_held = true;
            return res_hotkey(OS9_HOTKEY_MOUSE_BTN_A_DN);
        }
        if (is_f2) {
            if (km->ms_btn_b_held) return res_none();
            km->ms_btn_b_held = true;
            return res_hotkey(OS9_HOTKEY_MOUSE_BTN_B_DN);
        }
    }

    /* 4. Suppress arrows and Space from SCF stream when SS.KySns mode is active
     *    (vtio.asm line 1921). */
    if (kysns_mode && sense_bit != 0u) {
        return res_none();
    }

    /* 5. Special & navigation keys (vtio.asm KL01DC, design.md §8 #8). */
    switch (code) {
    case OS9_PCKEY_ENTER:
        return res_char(0x0Du); /* OS-9 CR */
    case OS9_PCKEY_BS:
        return res_char(0x08u); /* OS-9 BS */
    case OS9_PCKEY_TAB:
        return res_char(0x09u); /* HT / cursor right */
    case OS9_PCKEY_ESC:
        return res_char(0x1Bu); /* ESC */
    case OS9_PCKEY_BREAK:       /* Shift+Esc on PicoCalc -> OS-9 BREAK */
        return res_char(km->ctrl ? 0x1Bu : 0x05u);
    case OS9_PCKEY_DEL:
        return res_char(0x7Fu);

    /* Arrows: Normal / Shift / Ctrl (Shift+Up/Down arrive as PgUp/PgDn). */
    case OS9_PCKEY_UP:
        return res_char(km->ctrl ? 0x13u : 0x0Cu);
    case OS9_PCKEY_DOWN:
        return res_char(km->ctrl ? 0x12u : 0x0Au);
    case OS9_PCKEY_LEFT:
        return res_char(shift ? 0x18u : km->ctrl ? 0x10u : 0x08u);
    case OS9_PCKEY_RIGHT:
        return res_char(shift ? 0x19u : km->ctrl ? 0x11u : 0x09u);

    /* Shifted navigation chords (vtio.asm Shift+Arrow codes). */
    case OS9_PCKEY_PGUP:        /* Shift+Up    -> Shift-Up    ($1C FS)  */
        return res_char(0x1Cu);
    case OS9_PCKEY_PGDN:        /* Shift+Down  -> Shift-Down  ($1A SUB) */
        return res_char(0x1Au);
    case OS9_PCKEY_HOME:        /* Shift+Tab   -> Shift-Left  ($18 CAN) */
        return res_char(0x18u);
    case OS9_PCKEY_END:         /* Shift+Del   -> Shift-Right ($19 EM)  */
        return res_char(0x19u);

    /* Function keys F1/F2 (vtio.asm: $B1/$B2 normal, $B3/$B4 shift, $B5/$B6 ctrl). */
    case OS9_PCKEY_F1:
        return res_char(km->ctrl ? 0xB5u : 0xB1u);
    case OS9_PCKEY_F2:
        return res_char(km->ctrl ? 0xB6u : 0xB2u);
    case OS9_PCKEY_F6:          /* Shift+F1 */
        return res_char(0xB3u);
    case OS9_PCKEY_F7:          /* Shift+F2 */
        return res_char(0xB4u);

    default:
        break;
    }

    /* 6. Printable ASCII (0x20..0x7E). */
    if (code >= 0x20u && code <= 0x7Eu) {
        if (km->ctrl) {
            if (code >= 'a' && code <= 'z') {
                return res_char((uint8_t)(code - 'a' + 1u));
            }
            if (code >= 'A' && code <= 'Z') {
                return res_char((uint8_t)(code - 'A' + 1u));
            }
            switch (code) {
            case '@': case '2': return res_char(0x00u);
            case '[':           return res_char(0x1Bu);
            case '\\':          return res_char(0x1Cu);
            case ']':           return res_char(0x1Du);
            case '^': case '6': return res_char(0x1Eu);
            case '_': case '-': return res_char(0x1Fu);
            default:            return res_char(code);
            }
        }
        if (km->alt) {
            /* HW §6.2: MCU sends uppercase letters under Alt; VTIO lowercases + sets bit 7. */
            return res_char(apply_vtio_alt(code));
        }
        return res_char(code);
    }

    return res_none();
}

os9_key_result_t os9_keymap_feed(os9_keymap_t *km, uint8_t state, uint8_t code,
                                 bool kysns_mode) {
    return os9_keymap_feed_ex(km, state, code, kysns_mode, false, false);
}
