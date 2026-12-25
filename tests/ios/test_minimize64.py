"""On the Mac a 64-bit program can minimize a window with no frame, and is told when it is minimized and when it is back."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parents[2]


class Minimize(unittest.TestCase):
    def test_a_window_without_a_frame(self):
        text = (HERE / "w64/user32.m").read_text()
        told = text[text.index("- (void)windowDidMiniaturize:"):text.index("- (void)windowDidMove:")]
        ask = re.search(r"^static void minimize\(.*$", (HERE / "w64/win.h").read_text(), re.M).group(0)
        with tempfile.TemporaryDirectory() as t:
            Path(t, "m.m").write_text("""#import <AppKit/AppKit.h>
typedef struct { NSWindow *win; } w64win;
static int n; static uint64_t wp[8]; static int64_t lp[8];
static void post(w64win *w, uint32_t m, uint64_t a, int64_t b) { if (m == 5 && n < 8) { wp[n] = a; lp[n++] = b; } }
static CGFloat w64_backing_scale(void) { return 1; }
""" + ask + """
@interface D : NSObject <NSWindowDelegate> { @public w64win *w; } @end
@implementation D
""" + told + """@end
static void until(int k) { for (int i = 0; i < 100 && n < k; i++) @autoreleasepool {
    NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:.05] inMode:NSDefaultRunLoopMode dequeue:YES]; if (e) [NSApp sendEvent:e]; } }
int main(void) { @autoreleasepool {
    [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular]; [NSApp finishLaunching];
    static w64win w; D *d = [D new]; d->w = &w;
    w.win = [[NSWindow alloc] initWithContentRect:NSMakeRect(80, 80, 200, 120) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
    w.win.delegate = d; [w.win orderFront:nil];
    minimize(w.win); until(1);
    if (n != 1 || wp[0] != 1 || !w.win.miniaturized) { printf("not minimized: %d messages\\n", n); return 1; }
    [w.win deminiaturize:nil]; until(2);
    if (n != 2 || wp[1] != 0 || lp[1] != (120 << 16 | 200)) { printf("not told it is back: %d\\n", n); return 1; }
    puts("passed"); } return 0; }
""")
            subprocess.run(["clang", "-w", "-framework", "AppKit", f"{t}/m.m", "-o", f"{t}/m"], check=True)
            r = subprocess.run([f"{t}/m"], capture_output=True, text=True, timeout=30)
            self.assertIn("passed", r.stdout, r.stderr)


if __name__ == "__main__":
    unittest.main()
