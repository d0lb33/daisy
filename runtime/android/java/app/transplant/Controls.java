package app.transplant;

import android.content.*;
import android.graphics.*;
import android.view.*;
import android.widget.PopupMenu;
import java.util.*;

/** The controller on the screen, and a real one. A stick appears where a finger rests on its side of the screen; the
 *  buttons stay in place and are drawn faintly until they are pressed. A touch on none of them belongs to the game:
 *  it moves the mouse and clicks, a second finger clicks right, and a drag turns the view while the game holds the pointer. */
final class Controls extends View {
    static final int UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8, START = 16, BACK = 32, L3 = 64, R3 = 128, LB = 256, RB = 512, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000, LT = 1 << 16, RT = 1 << 17, MENU = 1 << 18;
    private static final class Button { final int bit; final String name; final int color; float x, y, r; Button(int b, String n, int c) { bit = b; name = n; color = c; } }
    private static final class Finger { int id, bit, stick = -1; float x0, y0, x, y; boolean mouse, down, moved; long at; }
    private final Game game; private final Paint ink = new Paint(Paint.ANTI_ALIAS_FLAG); private final float dp;
    private final List<Button> buttons = new ArrayList<>(); private final List<Finger> fingers = new ArrayList<>();
    private boolean shown = true; private int padBits, padLt, padRt; private final float[] padAxes = new float[4]; private final Set<Integer> keysHeld = new HashSet<>(); private boolean startHeld;
    private final boolean keys, startIsEscape;

    Controls(Game g) {
        super(g); game = g; dp = getResources().getDisplayMetrics().density; keys = g.about("touch").equals("keyboard"); startIsEscape = g.about("escape").equals("1");
        int white = 0xffffffff;
        buttons.add(new Button(A, "A", 0xff72f5a6)); buttons.add(new Button(B, "B", 0xffff807d)); buttons.add(new Button(X, "X", 0xff73bdff)); buttons.add(new Button(Y, "Y", 0xffffd463));
        buttons.add(new Button(UP, "▲", white)); buttons.add(new Button(DOWN, "▼", white)); buttons.add(new Button(LEFT, "◀", white)); buttons.add(new Button(RIGHT, "▶", white));
        buttons.add(new Button(LT, "LT", white)); buttons.add(new Button(LB, "LB", white)); buttons.add(new Button(RT, "RT", white)); buttons.add(new Button(RB, "RB", white));
        buttons.add(new Button(BACK, "Back", white)); buttons.add(new Button(START, "Start", white)); buttons.add(new Button(L3, "L3", white)); buttons.add(new Button(R3, "R3", white)); buttons.add(new Button(MENU, "•••", white));
        shown = g.getPreferences(0).getBoolean("controls", true); setFocusable(false); setContentDescription("Game controls");
    }
    private void put(int bit, float x, float y, float r) { for (Button b : buttons) if (b.bit == bit) { b.x = x; b.y = y; b.r = r; } }
    @Override protected void onSizeChanged(int W, int H, int ow, int oh) {
        float u = Math.min(H / 390f, W / 700f), r = 25 * u, e = 34 * u, cx = W - e - 74 * u, cy = H - 92 * u, k = 44 * u;      /* 390: a phone on its side */
        put(A, cx, cy + k, r); put(B, cx + k, cy, r); put(X, cx - k, cy, r); put(Y, cx, cy - k, r);
        cx = e + 64 * u; cy = H - 78 * u; k = 38 * u; r = 21 * u;
        put(UP, cx, cy - k, r); put(DOWN, cx, cy + k, r); put(LEFT, cx - k, cy, r); put(RIGHT, cx + k, cy, r);
        put(LT, e + 28 * u, 36 * u, 24 * u); put(LB, e + 86 * u, 36 * u, 21 * u); put(RT, W - e - 28 * u, 36 * u, 24 * u); put(RB, W - e - 86 * u, 36 * u, 21 * u);
        put(L3, e + 28 * u, 92 * u, 16 * u); put(R3, W - e - 28 * u, 92 * u, 16 * u);
        put(BACK, W / 2f - 84 * u, 24 * u, 18 * u); put(MENU, W / 2f, 20 * u, 15 * u); put(START, W / 2f + 84 * u, 24 * u, 18 * u);
    }
    private float reach() { return 58 * Math.min(getHeight() / 390f, getWidth() / 700f); }

    /* ---- drawing */
    @Override protected void onDraw(Canvas c) {
        for (Button b : buttons) {
            if (!shown && b.bit != MENU) continue;
            boolean on = false; for (Finger f : fingers) on |= f.bit == b.bit;
            ink.setStyle(Paint.Style.FILL); ink.setColor(on ? 0x9913866f : 0x30101822); c.drawCircle(b.x, b.y, b.r, ink);
            ink.setStyle(Paint.Style.STROKE); ink.setStrokeWidth(1.4f * dp); ink.setColor(on ? 0xff69efcc : 0x4dffffff); c.drawCircle(b.x, b.y, b.r, ink);
            ink.setStyle(Paint.Style.FILL); ink.setColor(on ? 0xffffffff : b.color & 0xffffff | 0x99000000); ink.setTextAlign(Paint.Align.CENTER); ink.setTypeface(Typeface.DEFAULT_BOLD); ink.setTextSize(b.r * (b.name.length() > 2 ? .55f : .8f));
            c.drawText(b.name, b.x, b.y - (ink.ascent() + ink.descent()) / 2, ink);
        }
        for (Finger f : fingers) if (f.stick >= 0) {
            float r = reach(), dx = f.x - f.x0, dy = f.y - f.y0, d = (float) Math.hypot(dx, dy), s = d > r ? r / d : 1;
            ink.setStyle(Paint.Style.STROKE); ink.setStrokeWidth(1.4f * dp); ink.setColor(0x66ffffff); c.drawCircle(f.x0, f.y0, r, ink);
            ink.setStyle(Paint.Style.FILL); ink.setColor(0x7069efcc); c.drawCircle(f.x0 + dx * s, f.y0 + dy * s, r * .46f, ink);
        }
    }

    /* ---- fingers */
    private Button button(float x, float y) {
        Button best = null; float near = 0;
        for (Button b : buttons) { if (!shown && b.bit != MENU) continue; float d = (float) Math.hypot(x - b.x, y - b.y) - b.r; if (d < 9 * dp && (best == null || d < near)) { best = b; near = d; } }
        return best;
    }
    private boolean taken(int stick) { for (Finger f : fingers) if (f.stick == stick) return true; return false; }
    @Override public boolean onHoverEvent(MotionEvent e) { return e.isFromSource(InputDevice.SOURCE_MOUSE) && game.screen.mouse(e); }
    @Override public boolean onGenericMotionEvent(MotionEvent e) { return e.isFromSource(InputDevice.SOURCE_MOUSE) && game.screen.mouse(e); }
    @Override public boolean onTouchEvent(MotionEvent e) {
        if (e.getToolType(e.getActionIndex()) == MotionEvent.TOOL_TYPE_MOUSE) return game.screen.mouse(e);
        int i = e.getActionIndex();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: begin(e.getPointerId(i), e.getX(i), e.getY(i)); break;
            case MotionEvent.ACTION_MOVE: for (Finger f : fingers) { int k = e.findPointerIndex(f.id); if (k >= 0) move(f, e.getX(k), e.getY(k)); } break;
            case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: end(e.getPointerId(i)); break;
            case MotionEvent.ACTION_CANCEL: letGo(); break;
        }
        send(); invalidate(); return true;
    }
    private void begin(int id, float x, float y) {
        Finger f = new Finger(); f.id = id; f.x0 = f.x = x; f.y0 = f.y = y; f.at = System.currentTimeMillis(); Button b = button(x, y); float W = getWidth(), H = getHeight();
        if (b != null) { if (b.bit == MENU) { menu(); return; } f.bit = b.bit; performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP); }
        else if (shown && y > H * .3f && x < W * .36f && !taken(0)) f.stick = 0;
        else if (shown && y > H * .3f && x > W * .62f && !taken(1)) f.stick = 1;
        else {
            f.mouse = true; Finger other = null; for (Finger o : fingers) if (o.mouse) other = o;
            if (other != null) { if (!other.moved) { if (other.down) { mouse(2, other); other.down = false; } other.moved = true; mouse(3, other); final Finger at = other; postDelayed(() -> mouse(4, at), 60); } f.moved = true; }   /* two fingers: the right button */
            else if (!Game.held()) { mouse(0, f); final Finger g = f; postDelayed(() -> { if (fingers.contains(g) && !g.moved && !g.down) { g.down = true; mouse(1, g); } }, 80); }
        }
        fingers.add(f);
    }
    private void move(Finger f, float x, float y) {
        if (f.stick >= 0) {                                              /* a stick follows a finger that goes past its rim */
            f.x = x; f.y = y; float r = reach() * 1.35f, dx = x - f.x0, dy = y - f.y0, d = (float) Math.hypot(dx, dy); if (d > r) { f.x0 += dx * (1 - r / d); f.y0 += dy * (1 - r / d); }
        } else if (f.mouse) {
            float dx = x - f.x, dy = y - f.y; f.x = x; f.y = y;
            if (Game.held()) { if (Math.hypot(x - f.x0, y - f.y0) > 8 * dp) f.moved = true; Game.turn(dx, dy); }
            else if (f.down) mouse(0, f);
            else if (!f.moved && Math.hypot(x - f.x0, y - f.y0) > 8 * dp) { f.down = true; mouse(1, f); }
        } else if ((f.bit & 15) != 0) { Button b = button(x, y); if (b != null && (b.bit & 15) != 0) f.bit = b.bit; }       /* the D-pad: slide to another arrow */
    }
    private void end(int id) {
        for (Iterator<Finger> all = fingers.iterator(); all.hasNext(); ) { Finger f = all.next(); if (f.id != id) continue; all.remove();
            if (f.mouse && f.down) mouse(2, f); else if (f.mouse && !f.moved) { mouse(1, f); postDelayed(() -> mouse(2, f), 60); } }
    }
    private void mouse(int what, Finger f) { if (Game.held()) { if (what != 0) Game.mouse(what, -1, -1); return; } float[] p = game.screen.at(f.x, f.y); Game.mouse(what, p[0], p[1]); }
    void letGo() { for (Finger f : fingers) if (f.mouse && f.down) mouse(2, f); fingers.clear(); padBits = padLt = padRt = 0; Arrays.fill(padAxes, 0); send(); invalidate(); }
    private void menu() {
        View at = new View(getContext()); game.all.addView(at, 1, 1); at.setX(getWidth() / 2f); at.setY(30 * dp); PopupMenu m = new PopupMenu(getContext(), at);
        m.getMenu().add(0, 1, 0, shown ? "Hide controls" : "Show controls"); m.getMenu().add(0, 2, 1, "Keyboard"); m.getMenu().add(0, 3, 2, "Escape key"); m.getMenu().add(0, 4, 3, "Quit game");
        m.setOnMenuItemClickListener(k -> {
            if (k.getItemId() == 1) { shown = !shown; game.getPreferences(0).edit().putBoolean("controls", shown).apply(); invalidate(); }
            else if (k.getItemId() == 2) game.keyboard(); else if (k.getItemId() == 3) Keys.tap(27); else game.finishAndRemoveTask();
            return true;
        });
        m.setOnDismissListener(k -> game.all.removeView(at)); m.show();
    }

    /* ---- a real controller */
    boolean padKey(int k, boolean down) {
        int b = k == KeyEvent.KEYCODE_BUTTON_A ? A : k == KeyEvent.KEYCODE_BUTTON_B ? B : k == KeyEvent.KEYCODE_BUTTON_X ? X : k == KeyEvent.KEYCODE_BUTTON_Y ? Y : k == KeyEvent.KEYCODE_BUTTON_L1 ? LB : k == KeyEvent.KEYCODE_BUTTON_R1 ? RB
            : k == KeyEvent.KEYCODE_BUTTON_L2 ? LT : k == KeyEvent.KEYCODE_BUTTON_R2 ? RT : k == KeyEvent.KEYCODE_BUTTON_THUMBL ? L3 : k == KeyEvent.KEYCODE_BUTTON_THUMBR ? R3 : k == KeyEvent.KEYCODE_BUTTON_START ? START : k == KeyEvent.KEYCODE_BUTTON_SELECT ? BACK : 0;
        if (b == 0) return false; if (down) padBits |= b; else padBits &= ~b; send(); return true;
    }
    void padMove(MotionEvent e) {
        int[] axes = {MotionEvent.AXIS_X, MotionEvent.AXIS_Y, MotionEvent.AXIS_Z, MotionEvent.AXIS_RZ}; for (int i = 0; i < 4; i++) padAxes[i] = e.getAxisValue(axes[i]);
        padLt = (int) (255 * Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER), e.getAxisValue(MotionEvent.AXIS_BRAKE))); padRt = (int) (255 * Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER), e.getAxisValue(MotionEvent.AXIS_GAS)));
        float hx = e.getAxisValue(MotionEvent.AXIS_HAT_X), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y); padBits = padBits & ~15 | (hy < -.5f ? UP : 0) | (hy > .5f ? DOWN : 0) | (hx < -.5f ? LEFT : 0) | (hx > .5f ? RIGHT : 0); send();
    }

    /* ---- what the game is told */
    private void send() {
        int b = padBits; float[] s = padAxes.clone();
        for (Finger f : fingers) { b |= f.bit; if (f.stick >= 0) { s[2 * f.stick] = (f.x - f.x0) / reach(); s[2 * f.stick + 1] = (f.y - f.y0) / reach(); } }
        int lt = (b & LT) != 0 ? 255 : padLt, rt = (b & RT) != 0 ? 255 : padRt;
        if (!keys) Game.pad(b & 0xffff, lt, rt, s[0], s[1], s[2], s[3]); else sendKeys(b, lt, rt, s);
        boolean start = startIsEscape && !keys && (b & START) != 0; if (start != startHeld) { startHeld = start; Keys.press(27, start); }
    }
    /** For a game that knows no controller: the same keys as on an iPhone (ios/TouchController.m, sendKeys:). */
    private void sendKeys(int b, int lt, int rt, float[] s) {
        Set<Integer> now = new HashSet<>(); int[] vk = {0x26, 0x28, 0x25, 0x27, 13, 9, 0x65, 0x60, 16, 32, 0, 0, 32, 27, 1, 2}; float far = .3f;
        for (int i = 0; i < 16; i++) if (vk[i] != 0 && (b & 1 << i) != 0) now.add(vk[i]);
        if (s[1] < -far || rt > 60) now.add((int) 'W'); if (s[1] > far || lt > 60) now.add((int) 'S'); if (s[0] < -far) now.add((int) 'A'); if (s[0] > far) now.add((int) 'D');
        if (s[3] < -far) now.add(0x68); if (s[3] > far) now.add(0x62); if (s[2] < -far) now.add(0x64); if (s[2] > far) now.add(0x66);
        for (int k : keysHeld) if (!now.contains(k)) edge(k, false); for (int k : now) if (!keysHeld.contains(k)) edge(k, true);
        keysHeld.clear(); keysHeld.addAll(now);
    }
    private void edge(int k, boolean down) { if (k < 3) Game.mouse(2 * k - 1 + (down ? 0 : 1), -1, -1); else Keys.press(k, down); }
}
