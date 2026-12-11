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

    /* System hotkeys: Alt+1..8 (windows), Alt+Tab (cycle), Alt+F1..F4 (modes),
     * Alt+S / Alt+F5 (status bar), Alt+Up/Down (bkl), Ctrl+Alt+Del (reboot). */
    (void)os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_ALT, false);
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, '1', false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_WIN_0, "Alt+1 window hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, '8', false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_WIN_7, "Alt+8 window hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_TAB, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_WIN_NEXT, "Alt+Tab hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F1, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_MODE_53, "Alt+F1 mode hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, OS9_PCKEY_F4, false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_MODE_80, "Alt+F4 mode hotkey failed");
    r = os9_keymap_feed(&km, OS9_KBD_PRESS, 'S', false);
    CHECK(r.kind == OS9_KEY_HOTKEY && r.hotkey == OS9_HOTKEY_STATUS_BAR, "Alt+S status bar hotkey failed");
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

    TEST_DONE();
}
