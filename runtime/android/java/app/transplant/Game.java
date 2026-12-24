package app.transplant;

import android.app.*;
import android.content.Intent;
import android.net.Uri;
import android.os.*;
import android.view.*;
import android.view.inputmethod.*;
import android.widget.*;
import java.io.*;
import java.util.*;
import java.util.concurrent.CountDownLatch;

/** The app around a game: its files, the screen, and everything that is pressed. The game itself is libgame.so
 *  (android_host.c), which calls the static methods from its own thread. */
public final class Game extends Activity implements SurfaceHolder.Callback {
    static { System.loadLibrary("boot"); }
    static native String load(String path);
    static native void start(String root, String switches);
    static native void window(Surface s);
    static native void front(boolean on);
    static native void key(int vk, int scan, boolean down, int ch);
    static native void mouse(int what, float x, float y);
    static native void turn(float dx, float dy);
    static native void wheel(int d);
    static native void pad(int buttons, int lt, int rt, float lx, float ly, float rx, float ry);
    static native boolean held();

    static Game me;
    final Properties about = new Properties();
    File root; FrameLayout all; Picture screen; Controls controls; Launcher launcher; boolean running;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b); me = this;
        try (InputStream in = getAssets().open("game.txt")) { about.load(new InputStreamReader(in, "UTF-8")); } catch (IOException e) { throw new RuntimeException(e); }
        root = new File(getExternalFilesDir(null), "game"); root.mkdirs();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        all = new FrameLayout(this); all.setBackgroundColor(0xff000000); setContentView(all);
        launcher = new Launcher(this); all.addView(launcher);
        if (getIntent().getBooleanExtra("play", false) && ready()) play();
    }
    String about(String k) { return about.getProperty(k, ""); }

    /* ---- the game's files */
    boolean ready() {
        for (String f : about("files").split("\\|")) if (!new File(root, "data/" + f).isFile()) return false;
        return true;
    }
    void choose() { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), 1); }
    @Override protected void onActivityResult(int request, int result, Intent d) {
        if (request == 1 && result == RESULT_OK && d != null && d.getData() != null) launcher.bring(d.getData());
    }

    /* ---- playing */
    void play() {
        if (running) return;
        String bad = load(getApplicationInfo().nativeLibraryDir + "/libgame.so");
        if (bad != null) { launcher.say(bad); return; }
        running = true; all.removeAllViews();
        screen = new Picture(this); all.addView(screen, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER)); screen.getHolder().addCallback(this);
        controls = new Controls(this); all.addView(controls, new FrameLayout.LayoutParams(-1, -1)); screen.requestFocus();
        String extra = getIntent().getStringExtra("switches");             /* adb shell am start --es switches "PE2_...=1" */
        start(root.getPath(), "PE2_TOUCH_INPUT=" + about("touch") + " W64_SHADERS=" + getPackageCodePath() + (extra == null ? "" : " " + extra));
    }
    @Override public void surfaceCreated(SurfaceHolder h) { window(h.getSurface()); }
    @Override public void surfaceChanged(SurfaceHolder h, int f, int w, int hh) { }
    @Override public void surfaceDestroyed(SurfaceHolder h) { window(null); }
    @Override protected void onResume() { super.onResume(); if (running) front(true); }
    @Override protected void onPause() { super.onPause(); if (running) { controls.letGo(); front(false); } }
    @Override protected void onDestroy() { super.onDestroy(); if (running) System.exit(0); }   /* a program cannot be started twice in one process */
    @Override public void onWindowFocusChanged(boolean on) {
        super.onWindowFocusChanged(on); if (!on) return;
        View v = getWindow().getDecorView();
        if (Build.VERSION.SDK_INT >= 30) { getWindow().setDecorFitsSystemWindows(false); WindowInsetsController c = v.getWindowInsetsController(); c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE); c.hide(WindowInsets.Type.systemBars()); }
        else v.setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    /* ---- called by the game, on its thread */
    static void onStatus(String s) { }
    static void onSize(int w, int h) { me.runOnUiThread(() -> me.screen.size(w, h)); }
    static void onEnd(String s) { me.runOnUiThread(() -> me.finishAndRemoveTask()); }
    static int ask(String title, String message, boolean choice) {
        CountDownLatch done = new CountDownLatch(1); int[] r = {0};
        me.runOnUiThread(() -> {
            AlertDialog.Builder b = new AlertDialog.Builder(me, android.R.style.Theme_DeviceDefault_Dialog_Alert).setTitle(title).setMessage(message).setCancelable(false)
                .setPositiveButton("OK", (d, w) -> { r[0] = 1; done.countDown(); });
            if (choice) b.setNegativeButton("Cancel", (d, w) -> done.countDown());
            b.show();
        });
        try { done.await(); } catch (InterruptedException e) { }
        return r[0];
    }

    /* ---- keys and controllers */
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        if (!running) return super.dispatchKeyEvent(e);
        int k = e.getKeyCode(); boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        if (e.getAction() == KeyEvent.ACTION_MULTIPLE) return false;
        if (controls.padKey(k, down)) return true;
        if (k == KeyEvent.KEYCODE_BACK) { if (down && e.getRepeatCount() == 0) Keys.tap(27); return true; }
        if (Keys.send(e, down)) return true;
        return super.dispatchKeyEvent(e);
    }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (running && e.isFromSource(InputDevice.SOURCE_JOYSTICK) && e.getAction() == MotionEvent.ACTION_MOVE) { controls.padMove(e); return true; }
        return super.dispatchGenericMotionEvent(e);
    }
    void keyboard() { screen.requestFocus(); getSystemService(InputMethodManager.class).showSoftInput(screen, 0); }

    /** The game's picture, as large as fits, and the mouse over it. */
    static final class Picture extends SurfaceView {
        int w = 4, h = 3; final boolean fills;       /* a 64-bit program's screen takes the shape of this view, a 32-bit one's gives it */
        Picture(Game g) { super(g); fills = g.about("fills").equals("1"); setFocusable(true); setFocusableInTouchMode(true); setPointerIcon(PointerIcon.getSystemIcon(g, PointerIcon.TYPE_NULL)); }
        void size(int nw, int nh) { w = nw; h = nh; requestLayout(); }
        @Override protected void onMeasure(int ws, int hs) {
            if (fills) { setMeasuredDimension(MeasureSpec.getSize(ws), MeasureSpec.getSize(hs)); return; }
            int W = MeasureSpec.getSize(ws), H = MeasureSpec.getSize(hs); boolean wide = (long) W * h > (long) H * w;
            setMeasuredDimension(wide ? (int) ((long) H * w / h) : W, wide ? H : (int) ((long) W * h / w));
        }
        /** a place on the screen as one in the game's picture */
        float[] at(float x, float y) { return new float[] {clamp((x - getLeft()) * w / Math.max(1, getWidth()), w), clamp((y - getTop()) * h / Math.max(1, getHeight()), h)}; }
        static float clamp(float v, int n) { return Math.max(0, Math.min(v, n - 1)); }
        /** a mouse; fingers go to the controls first */
        boolean mouse(MotionEvent e) {
            boolean free = !hasPointerCapture(); if (free && held()) requestPointerCapture(); if (!free && !held()) releasePointerCapture();
            float[] p = free ? at(e.getX(), e.getY()) : new float[] {-1, -1};
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_HOVER_MOVE: case MotionEvent.ACTION_MOVE: if (free) Game.mouse(0, p[0], p[1]); else turn(e.getX(), e.getY()); break;
                case MotionEvent.ACTION_BUTTON_PRESS: case MotionEvent.ACTION_BUTTON_RELEASE: {
                    int b = e.getActionButton() == MotionEvent.BUTTON_PRIMARY ? 1 : e.getActionButton() == MotionEvent.BUTTON_SECONDARY ? 3 : 0;
                    if (b != 0) Game.mouse(b + (e.getActionMasked() == MotionEvent.ACTION_BUTTON_PRESS ? 0 : 1), p[0], p[1]); break; }
                case MotionEvent.ACTION_SCROLL: wheel(e.getAxisValue(MotionEvent.AXIS_VSCROLL) > 0 ? 120 : -120); break;
            }
            return true;
        }
        @Override public boolean onCapturedPointerEvent(MotionEvent e) { return mouse(e); }
        @Override public boolean onCheckIsTextEditor() { return true; }
        @Override public InputConnection onCreateInputConnection(EditorInfo i) {
            i.inputType = EditorInfo.TYPE_CLASS_TEXT | EditorInfo.TYPE_TEXT_FLAG_NO_SUGGESTIONS | EditorInfo.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD; i.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
            return new BaseInputConnection(this, false) {
                @Override public boolean commitText(CharSequence t, int at) { for (int k = 0; k < t.length(); k++) Keys.type(t.charAt(k)); return true; }
                @Override public boolean deleteSurroundingText(int before, int after) { for (int k = 0; k < before; k++) Keys.tap(8); return true; }
                @Override public boolean performEditorAction(int a) { Keys.type('\n'); return true; }
            };
        }
    }
}
