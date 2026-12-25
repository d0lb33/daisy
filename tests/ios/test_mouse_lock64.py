"""A program that clips the pointer to a spot and hides it holds the Mac's pointer in its window (w64/user32.m, w64/menu.h)."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parents[2]


class MouseLock(unittest.TestCase):
    def test_sdl_relative_mouse(self):
        user, menu = (HERE / "w64/user32.m").read_text(), (HERE / "w64/menu.h").read_text()
        a = user.index("static void mouse_apply(void) {   /* main thread */")
        apply = user[a:user.index("\n}\n", a) + 3]
        a = user.index("U(ShowCursor,")
        calls = user[a:user.index("U(GetDesktopWindow", a)]
        cursor = re.findall(r"^U\(SetCursor,.*$", menu, re.M)[1]
        with tempfile.TemporaryDirectory() as t:
            Path(t, "m.m").write_text("""#import <AppKit/AppKit.h>
#include <pthread.h>
#include "%s/w64/pointer_state.h"
#define U(n, r, ...) static r n(__VA_ARGS__)
static int g_hide, g_nocurs, g_clip, g_letgo, g_cursor_hidden, g_point_clip, g_detached, g_clicked; static volatile int g_owned = 1;
static int32_t g_clip_rect[4]; static pthread_mutex_t g_clip_lock = PTHREAD_MUTEX_INITIALIZER; static void *g_curs = (void *)32512;
static int hidden, connected = 1, warps; static CGPoint at;
static int free_mouse(void) { return 0; } static int confine_mouse(void) { return 0; } static void mouse_edges(int on) {}
static void on_main(void (^b)(void)) { b(); }
static CGPoint w64_host_point(CGFloat x, CGFloat y) { return CGPointMake(x, y); }
static CGError associate(int on) { connected = on; return 0; } static CGError warp(CGPoint p) { at = p; warps++; return 0; }
#define CGAssociateMouseAndMouseCursorPosition associate
#define CGWarpMouseCursorPosition warp
@interface App : NSObject @property BOOL isActive; @property (nonatomic) id keyWindow; @end @implementation App @end
@interface Cur : NSObject @end @implementation Cur
+ (void)hide { hidden++; } + (void)unhide { hidden--; } + (id)arrowCursor { return nil; } + (id)IBeamCursor { return nil; } + (id)crosshairCursor { return nil; } + (id)pointingHandCursor { return nil; }
+ (id)resizeLeftRightCursor { return nil; } + (id)resizeUpDownCursor { return nil; } + (id)operationNotAllowedCursor { return nil; } + (id)openHandCursor { return nil; } @end
static App *app; static int of(id w) { return w != nil; }
#define NSApp app
#define NSCursor Cur
""" % HERE + apply + calls + cursor.replace("NSCursor *q", "id q") + """
#define CHECK(c) if (!(c)) { printf("failed: %s (connected %d hidden %d at %.0f,%.0f)\\n", #c, connected, hidden, at.x, at.y); return 1; }
int main(void) {
    app = [App new]; app.isActive = YES; app.keyWindow = @1;
    int32_t spot[] = {959, 599, 961, 601}, window[] = {0, 0, 1920, 1200};
    ClipCursor(window); SetCursor(0); CHECK(connected && hidden == 1 && !warps);       /* a boundary is no lock */
    ClipCursor(spot); CHECK(!connected && hidden == 1 && at.x == 960 && at.y == 600);
    g_letgo = 1; mouse_apply(); CHECK(connected && !hidden);                            /* Command, or another app */
    g_letgo = 0; mouse_apply(); CHECK(!connected && hidden == 1 && warps == 2);
    SetCursor((void *)32512); ClipCursor(0); CHECK(connected && !hidden);               /* a menu */
    ShowCursor(0); ClipCursor(spot); CHECK(!connected && hidden == 1);
    ShowCursor(1); CHECK(connected && !hidden);
    puts("passed"); return 0;
}
""")
            subprocess.run(["clang", "-w", "-framework", "AppKit", f"{t}/m.m", "-o", f"{t}/m"], check=True)
            r = subprocess.run([f"{t}/m"], capture_output=True, text=True, timeout=30)
            self.assertIn("passed", r.stdout, r.stderr)


if __name__ == "__main__":
    unittest.main()
