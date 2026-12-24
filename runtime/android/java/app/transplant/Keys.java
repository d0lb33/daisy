package app.transplant;

import android.view.*;

/** Android's keys as Windows numbers them: a virtual key, and the place on the keyboard as DirectInput has it. */
final class Keys {
    private static final int[][] MAP = new int[KeyEvent.getMaxKeyCode() + 1][];
    private static final int[] SCAN = new int[256];
    private static void put(int code, int scan, int vk) { MAP[code] = new int[] {vk, scan}; if (SCAN[vk] == 0) SCAN[vk] = scan; }
    static {
        String rows = "QWERTYUIOP", rows2 = "ASDFGHJKL", rows3 = "ZXCVBNM";
        for (int i = 0; i < rows.length(); i++) put(KeyEvent.KEYCODE_A + rows.charAt(i) - 'A', 16 + i, rows.charAt(i));
        for (int i = 0; i < rows2.length(); i++) put(KeyEvent.KEYCODE_A + rows2.charAt(i) - 'A', 30 + i, rows2.charAt(i));
        for (int i = 0; i < rows3.length(); i++) put(KeyEvent.KEYCODE_A + rows3.charAt(i) - 'A', 44 + i, rows3.charAt(i));
        for (int i = 0; i < 10; i++) put(KeyEvent.KEYCODE_0 + i, i == 0 ? 11 : 1 + i, '0' + i);
        for (int i = 0; i < 10; i++) put(KeyEvent.KEYCODE_F1 + i, 59 + i, 112 + i);
        int[] pad = {82, 79, 80, 81, 75, 76, 77, 71, 72, 73}; for (int i = 0; i < 10; i++) put(KeyEvent.KEYCODE_NUMPAD_0 + i, pad[i], 96 + i);
        int[][] rest = {{KeyEvent.KEYCODE_ESCAPE, 1, 27}, {KeyEvent.KEYCODE_MINUS, 12, 189}, {KeyEvent.KEYCODE_EQUALS, 13, 187}, {KeyEvent.KEYCODE_DEL, 14, 8}, {KeyEvent.KEYCODE_TAB, 15, 9}, {KeyEvent.KEYCODE_LEFT_BRACKET, 26, 219},
            {KeyEvent.KEYCODE_RIGHT_BRACKET, 27, 221}, {KeyEvent.KEYCODE_ENTER, 28, 13}, {KeyEvent.KEYCODE_CTRL_LEFT, 29, 17}, {KeyEvent.KEYCODE_SEMICOLON, 39, 186}, {KeyEvent.KEYCODE_APOSTROPHE, 40, 222}, {KeyEvent.KEYCODE_GRAVE, 41, 192},
            {KeyEvent.KEYCODE_SHIFT_LEFT, 42, 16}, {KeyEvent.KEYCODE_BACKSLASH, 43, 220}, {KeyEvent.KEYCODE_COMMA, 51, 188}, {KeyEvent.KEYCODE_PERIOD, 52, 190}, {KeyEvent.KEYCODE_SLASH, 53, 191}, {KeyEvent.KEYCODE_SHIFT_RIGHT, 54, 16},
            {KeyEvent.KEYCODE_NUMPAD_MULTIPLY, 55, 106}, {KeyEvent.KEYCODE_ALT_LEFT, 56, 18}, {KeyEvent.KEYCODE_SPACE, 57, 32}, {KeyEvent.KEYCODE_CAPS_LOCK, 58, 20}, {KeyEvent.KEYCODE_NUM_LOCK, 69, 144}, {KeyEvent.KEYCODE_SCROLL_LOCK, 70, 145},
            {KeyEvent.KEYCODE_NUMPAD_SUBTRACT, 74, 109}, {KeyEvent.KEYCODE_NUMPAD_ADD, 78, 107}, {KeyEvent.KEYCODE_NUMPAD_DOT, 83, 110}, {KeyEvent.KEYCODE_F11, 87, 122}, {KeyEvent.KEYCODE_F12, 88, 123}, {KeyEvent.KEYCODE_NUMPAD_ENTER, 156, 13},
            {KeyEvent.KEYCODE_CTRL_RIGHT, 157, 17}, {KeyEvent.KEYCODE_NUMPAD_DIVIDE, 181, 111}, {KeyEvent.KEYCODE_ALT_RIGHT, 184, 18}, {KeyEvent.KEYCODE_MOVE_HOME, 199, 36}, {KeyEvent.KEYCODE_DPAD_UP, 200, 38}, {KeyEvent.KEYCODE_PAGE_UP, 201, 33},
            {KeyEvent.KEYCODE_DPAD_LEFT, 203, 37}, {KeyEvent.KEYCODE_DPAD_RIGHT, 205, 39}, {KeyEvent.KEYCODE_MOVE_END, 207, 35}, {KeyEvent.KEYCODE_DPAD_DOWN, 208, 40}, {KeyEvent.KEYCODE_PAGE_DOWN, 209, 34}, {KeyEvent.KEYCODE_INSERT, 210, 45}, {KeyEvent.KEYCODE_FORWARD_DEL, 211, 46}};
        for (int[] r : rest) put(r[0], r[1], r[2]);
    }
    static boolean send(KeyEvent e, boolean down) {
        int[] k = e.getKeyCode() < MAP.length ? MAP[e.getKeyCode()] : null; if (k == null) return false;
        int ch = !down ? 0 : k[0] == 13 || k[0] == 8 || k[0] == 9 || k[0] == 27 ? k[0] : e.isCtrlPressed() || e.isAltPressed() ? 0 : e.getUnicodeChar();
        Game.key(k[0], k[1], down, ch); return true;
    }
    static void press(int vk, boolean down) { Game.key(vk, SCAN[vk], down, down && (vk == 13 || vk == 8 || vk == 9 || vk == 27 || vk == 32) ? vk : 0); }
    /** down now and up a little later: a program that looks once a frame must see it */
    static void tap(int vk) { press(vk, true); Game.me.all.postDelayed(() -> press(vk, false), 60); }
    static void type(char c) {
        KeyEvent[] all = c == '\n' ? null : KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD).getEvents(new char[] {c});
        if (all == null) { if (c == '\n') tap(13); return; }
        int wait = 0; for (KeyEvent e : all) { boolean down = e.getAction() == KeyEvent.ACTION_DOWN; if (!down && wait == 0) wait = 60; if (wait == 0) send(e, down); else Game.me.all.postDelayed(() -> send(e, down), wait); }
    }
}
