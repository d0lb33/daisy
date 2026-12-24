package app.transplant;

import android.graphics.*;
import android.graphics.drawable.*;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.util.zip.*;

/** The first screen: bring the game's files, then play. */
final class Launcher extends LinearLayout {
    private final Game game; private final TextView text; private final Button go, other; private final ProgressBar bar; private volatile boolean busy;
    Launcher(Game g) {
        super(g); game = g; float dp = getResources().getDisplayMetrics().density; int m = (int) (40 * dp);
        setOrientation(VERTICAL); setGravity(Gravity.CENTER_VERTICAL); setPadding(2 * m, m / 2, 2 * m, m / 2); setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[] {0xff123a45, 0xff071018}));
        LinearLayout head = new LinearLayout(g); head.setGravity(Gravity.CENTER_VERTICAL); ImageView icon = new ImageView(g); icon.setImageDrawable(g.getApplicationInfo().loadIcon(g.getPackageManager())); head.addView(icon, (int) (64 * dp), (int) (64 * dp));
        TextView name = new TextView(g); name.setText(g.about("name")); name.setTextColor(0xffffffff); name.setTextSize(34); name.setTypeface(Typeface.DEFAULT_BOLD); name.setPadding((int) (18 * dp), 0, 0, 0); head.addView(name); addView(head);
        text = new TextView(g); text.setTextColor(0xffb9cdd3); text.setTextSize(16); text.setPadding(0, (int) (18 * dp), 0, (int) (18 * dp)); addView(text, new LayoutParams((int) (520 * dp), -2));
        bar = new ProgressBar(g, null, android.R.attr.progressBarStyleHorizontal); bar.setMax(1000); bar.setProgressTintList(android.content.res.ColorStateList.valueOf(0xff69efcc)); addView(bar, new LayoutParams((int) (520 * dp), (int) (22 * dp)));
        LinearLayout row = new LinearLayout(g); go = button("Play", 0xff69efcc, 0xff071018, dp); other = button("Choose game zip", 0x33ffffff, 0xffffffff, dp); row.addView(go); row.addView(other); addView(row);
        go.setOnClickListener(v -> game.play()); other.setOnClickListener(v -> game.choose()); show();
    }
    private Button button(String s, int fill, int ink, float dp) {
        Button b = new Button(game); b.setText(s); b.setAllCaps(false); b.setTextSize(17); b.setTextColor(ink); GradientDrawable d = new GradientDrawable(); d.setColor(fill); d.setCornerRadius(26 * dp); b.setBackground(new RippleDrawable(android.content.res.ColorStateList.valueOf(0x40ffffff), d, null));
        b.setPadding((int) (28 * dp), 0, (int) (28 * dp), 0); LayoutParams p = new LayoutParams(-2, (int) (52 * dp)); p.rightMargin = (int) (14 * dp); b.setLayoutParams(p); return b;
    }
    private void show() {
        boolean ready = game.ready(); bar.setVisibility(GONE); go.setVisibility(ready ? VISIBLE : GONE); other.setVisibility(ready ? GONE : VISIBLE); other.setText("Choose game zip");
        text.setText(ready ? "Ready to play." : "Choose a zip of the game's folder from your PC. It is unpacked once, into this app's own storage.");
    }
    void say(String s) { post(() -> text.setText(s)); }

    void bring(Uri from) {
        if (busy) return; busy = true; bar.setProgress(0); bar.setVisibility(VISIBLE); other.setVisibility(GONE); text.setText("Unpacking the game…");
        new Thread(() -> { String bad = null; try { unpack(from); } catch (Exception e) { bad = e.getMessage() == null ? e.toString() : e.getMessage(); }
            final String why = bad; post(() -> { busy = false; show(); if (why != null) text.setText(why); }); }, "import").start();
    }
    private void unpack(Uri from) throws IOException {
        File to = new File(game.root, "data.new"), data = new File(game.root, "data"); wipe(to); if (!to.mkdirs()) throw new IOException("There is no room for the game's files.");
        String exe = game.about("exe"), home = null, top = to.getCanonicalPath() + File.separator; byte[] buf = new byte[1 << 20]; long shown = 0;
        try (ParcelFileDescriptor fd = game.getContentResolver().openFileDescriptor(from, "r")) {
            long size = Math.max(1, fd.getStatSize()); FileInputStream raw = new FileInputStream(fd.getFileDescriptor());
            try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(raw, 1 << 20))) {
                for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                    String n = e.getName().replace('\\', '/'); File f = new File(to, n); if (!f.getCanonicalPath().startsWith(top)) throw new IOException("This zip has a file outside its own folder: " + n);
                    if (n.endsWith(".daisyz")) throw new IOException("This zip is compressed for iPhone and iPad. Choose the game's ordinary zip.");
                    if (e.isDirectory()) { f.mkdirs(); continue; }
                    f.getParentFile().mkdirs(); String b = f.getName(); if (b.equalsIgnoreCase(exe)) { String p = n.substring(0, n.length() - b.length()); if (home == null || p.length() < home.length()) home = p; }
                    try (OutputStream out = new FileOutputStream(f)) { for (int k; (k = zip.read(buf)) > 0; ) { out.write(buf, 0, k); long now = System.currentTimeMillis(); if (now - shown > 100) { shown = now; int at = (int) (1000 * raw.getChannel().position() / size); post(() -> bar.setProgress(at)); } } }
                }
            }
            if (home == null) throw new IOException("This zip does not have " + exe + " in it.");
            if (data.exists()) wipe(data); if (!new File(to, home).renameTo(data)) throw new IOException("The game's files could not be put in place.");
            if (!game.ready()) throw new IOException("This zip is another version of the game, or not all of it is there.");
        } finally { wipe(to); }
    }
    private static void wipe(File f) { File[] all = f.listFiles(); if (all != null) for (File k : all) wipe(k); f.delete(); }
}
