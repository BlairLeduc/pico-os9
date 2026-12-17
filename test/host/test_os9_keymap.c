/* test_os9_keymap.c — unit tests for PicoCalc -> OS-9 VTIO keymap & SS.KySns. */

#include "os9_keymap.h"
#include "test_util.h"

int main(void) {
    os9_keymap_t km;
    os9_keymap_init(&km);

    /* Plain printable ASCII & Enter -> CR. */
    os9_key_result_t r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'a', false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 'a', "plain 'a' failed");
    r = os9_keymap_feed(&km, OS9_KBD_RELEASE, 'a', false);
    CHECK(r.kind == OS9_KEY_NONE, "release must emit NONE");

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_ENTER, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Du, "Enter must map to OS-9 CR (0x0D)");

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_BS, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x08u, "Backspace must map to 0x08");

    /* Ctrl+C -> $03, Ctrl+E -> $05, Ctrl+L -> $0C (letters arrive lowercase under Ctrl). */
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_CTRL, false);
    CHECK(r.kind == OS9_KEY_NONE && (km.kysns & OS9_KYSNS_CTRL), "Ctrl down must set KySns bit");

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'c', false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x03u, "Ctrl+C must map to 0x03, got 0x%02X", r.ch);

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'e', false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x05u, "Ctrl+E must map to 0x05, got 0x%02X", r.ch);

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'l', false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Cu, "Ctrl+L must map to 0x0C, got 0x%02X", r.ch);

    /* Ctrl+Arrows (vtio.asm KL01DC). */
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_UP, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x13u, "Ctrl+Up must map to 0x13");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_UP, false);

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_DOWN, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x12u, "Ctrl+Down must map to 0x12");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_DOWN, false);

    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_CTRL, false);
    CHECK((km.kysns & OS9_KYSNS_CTRL) == 0u, "Ctrl release must clear KySns bit");

    /* Normal arrows (vtio.asm: Up=$0C, Down=$0A, Left=$08, Right=$09) + HOLD repeat. */
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_UP, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Cu && (km.kysns & OS9_KYSNS_UP), "Up arrow failed");
    r = os9_keymap_feed(&km, OS9_KBD_HOLD, OS9_PCKEY_UP, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Cu, "Up HOLD repeat failed");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_UP, false);
    CHECK((km.kysns & OS9_KYSNS_UP) == 0u, "Up release must clear KySns bit");

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_DOWN, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Au && (km.kysns & OS9_KYSNS_DOWN), "Down arrow failed");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_DOWN, false);

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_LEFT, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x08u && (km.kysns & OS9_KYSNS_LEFT), "Left arrow failed");

    /* HW §6.3 quirk: pressing Shift while Left is held must clear held Left bit. */
    (void)os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_SHL, false);
    CHECK((km.kysns & OS9_KYSNS_LEFT) == 0u && (km.kysns & OS9_KYSNS_SHIFT),
          "Shift press must clear held Left/Right bits");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_SHL, false);

    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_RIGHT, false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x09u && (km.kysns & OS9_KYSNS_RIGHT), "Right arrow failed");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_RIGHT, false);

    /* Shifted arrows via PgUp/PgDn/Home/End + Break + F1/F2. */
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_PGUP, false).ch == 0x1Cu, "PgUp->Shift-Up failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_PGDN, false).ch == 0x1Au, "PgDn->Shift-Down failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_HOME, false).ch == 0x18u, "Home->Shift-Left failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_END,  false).ch == 0x19u, "End->Shift-Right failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_BREAK, false).ch == 0x05u, "Break failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F1, false).ch == 0xB1u, "F1 failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F2, false).ch == 0xB2u, "F2 failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F6, false).ch == 0xB3u, "Shift+F1 (F6) failed");
    CHECK(os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F7, false).ch == 0xB4u, "Shift+F2 (F7) failed");

    /* SS.KySns mode suppresses arrows & Space while still setting bits. */
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, ' ', true);
    CHECK(r.kind == OS9_KEY_NONE && (km.kysns & OS9_KYSNS_SPACE),
          "KySns mode must suppress Space char and set bit 7");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, ' ', true);
    CHECK((km.kysns & OS9_KYSNS_SPACE) == 0u, "Space release must clear bit 7");

    /* System hotkeys: Alt+1..8 (windows), Alt+Tab (cycle),
     * Alt+F5 (status bar), Alt+Up/Down (bkl), Ctrl+Alt+Del (reboot). */
    (void)os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_ALT, false);
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, '1', false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_WIN_0, "Alt+1 window hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, '8', false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_WIN_7, "Alt+8 window hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_TAB, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_WIN_NEXT, "Alt+Tab hotkey failed");
    /* A window's type is its program's, and Alt+F1..F4 change nothing: not the font,
     * and not what the program reads. */
    {
        static const uint8_t k_fkeys[4] = { OS9_PCKEY_F1, OS9_PCKEY_F2,
                                            OS9_PCKEY_F3, OS9_PCKEY_F4 };
        for (unsigned i = 0; i < 4u; i++) {
            r = os9_keymap_feed(&km, OS9_KBD_PRESS, k_fkeys[i], false);
            CHECK(r.kind == OS9_KEY_NONE, "Alt+F%u is a key (%d)", i + 1u, (int)r.kind);
            (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, k_fkeys[i], false);
        }
    }
    /* Alt+S is the program's, as on a CoCo 3 ('s'|$80), with Alt in SS.KySns:
     * Thexder's sound off. */
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'S', false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0xF3u && (km.kysns & OS9_KYSNS_ALT) != 0u,
          "Alt+S is not the program's $F3 (kind %d, $%02X)", (int)r.kind, (unsigned)r.ch);
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, 'S', false);
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'v', false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_VIEW, "Alt+V view hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F5, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_STATUS_BAR, "Alt+F5 status bar hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_UP, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_BKL_UP, "Alt+Up hotkey failed");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_UP, false);

    /* Non-hotkey Alt+letter (MCU delivers uppercase 'F' under Alt -> VTIO $E6). */
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'F', false);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == ('f' | 0x80u),
          "Alt+F must map to VTIO 0xE6, got 0x%02X", r.ch);

    (void)os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_CTRL, false);
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_DEL, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_REBOOT, "Ctrl+Alt+Del failed");
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_CTRL, false);
    (void)os9_keymap_feed(&km, OS9_KBD_RELEASE, OS9_PCKEY_ALT, false);

    /* OS-9's keyboard mouse (vtio.asm L017E). Ctrl+Tab turns it on and off, once
     * however long it is held, and even if the Tab comes up unseen. */
    os9_keymap_init(&km);
    #define KEY(state, code) (r = os9_keymap_feed_ex(&km, (state), (code), false, mouse, false))
    #define IS_HK(hk, step)  (r.kind == OS9_KEY_HOTKEY && r.hotkey == (hk) && r.ch == (step))
    bool mouse = false;
    KEY(OS9_KBD_PRESS, OS9_PCKEY_CTRL);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_TAB);
    CHECK(IS_HK(OS9_HOTKEY_MOUSE_TOGGLE, 0u), "Ctrl+Tab");
    KEY(OS9_KBD_PRESS, OS9_PCKEY_TAB);
    CHECK(r.kind == OS9_KEY_NONE, "repeated as a press");
    KEY(OS9_KBD_HOLD, OS9_PCKEY_TAB);
    CHECK(r.kind == OS9_KEY_NONE, "repeated as a hold");
    KEY(OS9_KBD_RELEASE, OS9_PCKEY_TAB);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_TAB);
    CHECK(IS_HK(OS9_HOTKEY_MOUSE_TOGGLE, 0u), "again");
    KEY(OS9_KBD_RELEASE, OS9_PCKEY_CTRL);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_CTRL);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_TAB);
    CHECK(IS_HK(OS9_HOTKEY_MOUSE_TOGGLE, 0u), "after Ctrl came up first");
    KEY(OS9_KBD_RELEASE, OS9_PCKEY_TAB);
    KEY(OS9_KBD_RELEASE, OS9_PCKEY_CTRL);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_TAB);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x09u, "Tab alone is a character");
    KEY(OS9_KBD_RELEASE, OS9_PCKEY_TAB);

    /* While it is on the arrows move the pointer, and are no characters. */
    static const struct { uint8_t code; os9_hotkey_t hk; uint8_t fine; } k_moves[] = {
        { OS9_PCKEY_UP,    OS9_HOTKEY_MOUSE_UP,    OS9_PCKEY_PGUP },
        { OS9_PCKEY_DOWN,  OS9_HOTKEY_MOUSE_DOWN,  OS9_PCKEY_PGDN },
        { OS9_PCKEY_LEFT,  OS9_HOTKEY_MOUSE_LEFT,  OS9_PCKEY_HOME },
        { OS9_PCKEY_RIGHT, OS9_HOTKEY_MOUSE_RIGHT, OS9_PCKEY_END  },
    };
    mouse = true;
    for (unsigned i = 0; i < 4u; i++) {
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        CHECK(IS_HK(k_moves[i].hk, OS9_MOUSE_STEP), "arrow %u", i);
        KEY(OS9_KBD_HOLD, k_moves[i].code);
        CHECK(IS_HK(k_moves[i].hk, OS9_MOUSE_STEP), "arrow %u held", i);
        KEY(OS9_KBD_RELEASE, k_moves[i].code);
        CHECK(r.kind == OS9_KEY_NONE, "arrow %u let go", i);
        KEY(OS9_KBD_PRESS, OS9_PCKEY_CTRL);
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        CHECK(IS_HK(k_moves[i].hk, OS9_MOUSE_EDGE), "Ctrl and arrow %u", i);
        KEY(OS9_KBD_RELEASE, k_moves[i].code);
        KEY(OS9_KBD_RELEASE, OS9_PCKEY_CTRL);
        KEY(OS9_KBD_PRESS, k_moves[i].fine);
        CHECK(IS_HK(k_moves[i].hk, OS9_MOUSE_FINE), "Shift and arrow %u", i);
        KEY(OS9_KBD_RELEASE, k_moves[i].fine);
    }
    KEY(OS9_KBD_PRESS, OS9_PCKEY_ENTER);
    CHECK(r.kind == OS9_KEY_CHAR && r.ch == 0x0Du, "other keys are as ever");

    /* F1 and F2 are the buttons, each down once and up once: also when Shift makes
     * it another key half way, or the mode has gone. */
    static const uint8_t k_btn[4][2] = {
        { OS9_PCKEY_F1, OS9_PCKEY_F1 }, { OS9_PCKEY_F6, OS9_PCKEY_F1 },
        { OS9_PCKEY_F2, OS9_PCKEY_F2 }, { OS9_PCKEY_F7, OS9_PCKEY_F2 },
    };
    for (unsigned i = 0; i < 4u; i++) {
        os9_hotkey_t dn = (i < 2u) ? OS9_HOTKEY_MOUSE_BTN_A_DN : OS9_HOTKEY_MOUSE_BTN_B_DN;
        os9_hotkey_t up = (i < 2u) ? OS9_HOTKEY_MOUSE_BTN_A_UP : OS9_HOTKEY_MOUSE_BTN_B_UP;
        mouse = true;
        KEY(OS9_KBD_PRESS, k_btn[i][0]);
        CHECK(IS_HK(dn, 0u), "button %u", i);
        KEY(OS9_KBD_PRESS, k_btn[i][0]);
        CHECK(r.kind == OS9_KEY_NONE, "button %u is down already", i);
        KEY(OS9_KBD_HOLD, k_btn[i][0]);
        CHECK(r.kind == OS9_KEY_NONE, "button %u held", i);
        mouse = false;
        KEY(OS9_KBD_RELEASE, k_btn[i][1]);
        CHECK(IS_HK(up, 0u), "button %u up", i);
        KEY(OS9_KBD_RELEASE, k_btn[i][1]);
        CHECK(r.kind == OS9_KEY_NONE, "button %u up once", i);
    }

    /* The PKB2 keyboard firmware sends Shift+Left and Shift+Right as the arrow, and
     * its release too. Shift wins over Ctrl, as in vtio.asm KL00B5 and L01A2. */
    for (unsigned i = 2; i < 4u; i++) {
        uint8_t  bit = (i == 2u) ? OS9_KYSNS_LEFT : OS9_KYSNS_RIGHT;
        uint8_t  ch  = (i == 2u) ? 0x18u : 0x19u;
        KEY(OS9_KBD_PRESS, (i == 2u) ? OS9_PCKEY_SHL : OS9_PCKEY_SHR);
        mouse = true;
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        CHECK(IS_HK(k_moves[i].hk, OS9_MOUSE_FINE), "Shift and arrow %u itself", i);
        mouse = false;
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        CHECK(r.kind == OS9_KEY_CHAR && r.ch == ch, "its character, %02X", r.ch);
        CHECK((km.kysns & bit) != 0u, "it is down");
        KEY(OS9_KBD_PRESS, OS9_PCKEY_CTRL);
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        CHECK(r.ch == ch, "and with Ctrl, %02X", r.ch);
        mouse = true;
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        CHECK(IS_HK(k_moves[i].hk, OS9_MOUSE_FINE), "Shift, Ctrl and arrow %u", i);
        KEY(OS9_KBD_RELEASE, OS9_PCKEY_CTRL);
        KEY(OS9_KBD_RELEASE, k_moves[i].code);
        CHECK((km.kysns & bit) == 0u, "it is up");
        KEY(OS9_KBD_RELEASE, (i == 2u) ? OS9_PCKEY_SHL : OS9_PCKEY_SHR);
    }

    /* Shift+Up and Shift+Down are those arrows to SS.KySns, whichever of the two
     * codes the release has: the stock firmware looks at Shift again. */
    for (unsigned i = 0; i < 2u; i++) {
        uint8_t bit = (i == 0u) ? OS9_KYSNS_UP : OS9_KYSNS_DOWN;
        r = os9_keymap_feed(&km, OS9_KBD_PRESS, k_moves[i].fine, true);
        CHECK((km.kysns & bit) != 0u && r.kind == OS9_KEY_NONE, "Shift and arrow %u sensed", i);
        KEY(OS9_KBD_RELEASE, k_moves[i].code);
        CHECK((km.kysns & bit) == 0u, "let go after Shift");
        KEY(OS9_KBD_PRESS, k_moves[i].code);
        KEY(OS9_KBD_RELEASE, k_moves[i].fine);
        CHECK((km.kysns & bit) == 0u, "let go before Shift");
    }

    /* Alt's keys are not the mouse's. */
    mouse = true;
    KEY(OS9_KBD_PRESS, OS9_PCKEY_ALT);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_UP);
    CHECK(IS_HK(OS9_HOTKEY_BKL_UP, 0u), "Alt+Up is the backlight");
    KEY(OS9_KBD_PRESS, OS9_PCKEY_LEFT);
    CHECK(r.kind != OS9_KEY_HOTKEY, "Alt+Left is nothing of ours");
    KEY(OS9_KBD_PRESS, OS9_PCKEY_F2);
    CHECK(r.kind == OS9_KEY_NONE, "Alt+F2 is not the mouse's button");
    KEY(OS9_KBD_RELEASE, OS9_PCKEY_F2);
    KEY(OS9_KBD_PRESS, OS9_PCKEY_TAB);
    CHECK(IS_HK(OS9_HOTKEY_WIN_NEXT, 0u), "Alt+Tab is the next window");

    TEST_DONE();
}
