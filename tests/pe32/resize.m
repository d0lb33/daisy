/* ARM64 AppKit test. The window is never ordered front, and synthetic clicks
   are posted only to the test application's queue. */
#include <assert.h>
#include "../../runtime/pe2.h"
#undef PE2_REG
#define PE2_REG(dll, nm, bytes, ord, fl) static uint64_t n_##dll##_##nm(uint32_t *a)
#include "../../runtime/user32.m"

static void click(wnd *w, NSPoint p, int inside) {
    pe2_mouse_press[0] = 0;
    for (int i = 0; i < 2; ++i) {
        NSEvent *event = [NSEvent mouseEventWithType:i ? NSEventTypeLeftMouseUp : NSEventTypeLeftMouseDown
            location:p modifierFlags:0 timestamp:0 windowNumber:w->win.windowNumber
            context:nil eventNumber:i clickCount:1 pressure:1];
        [NSApp postEvent:event atStart:NO];
    }
    pe2_pump_events();
    assert(!!pe2_mouse_press[0] == inside && !pe2_mouse_btn[0]);
}
int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
        g_app = 1;
        wnd *w = &g_w[g_nw++];
        w->hwnd = HWND_BASE; w->w = 800; w->h = 600;
        NSRect frame = NSMakeRect(0, 0, 800, 600);
        w->win = [[PE2Window alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled
                                              backing:NSBackingStoreBuffered defer:NO];
        w->view = [[PE2View alloc] initWithFrame:frame];
        w->view.wantsLayer = YES;
        w->win.contentView = w->view;
        w->layer = (CAMetalLayer *)w->view.layer;
        w->layer.drawableSize = frame.size;
        PE2Delegate *delegate = [PE2Delegate new];
        delegate.hwnd = w->hwnd; w->win.delegate = delegate;
        assert(!(w->win.styleMask & NSWindowStyleMaskResizable));
        assert(pe2_window_layer(w->hwnd) == w->layer);
        assert(w->win.styleMask & NSWindowStyleMaskResizable);
        [w->win setContentSize:NSMakeSize(1200, 600)];
        assert(NSEqualRects(game_rect(w), NSMakeRect(200, 0, 800, 600)));
        click(w, NSMakePoint(100, 300), 0);
        click(w, NSMakePoint(950, 570), 1);
        assert(g_cx == 750 && g_cy == 30);
        [w->win setContentSize:NSMakeSize(600, 600)];
        assert(NSEqualRects(game_rect(w), NSMakeRect(0, 75, 600, 450)));
        click(w, NSMakePoint(300, 30), 0);
        click(w, NSMakePoint(450, 300), 1);
        assert(g_cx == 600 && g_cy == 300);
        assert(CGSizeEqualToSize(w->layer.drawableSize, frame.size));
        [delegate windowDidEndLiveResize:[NSNotification notificationWithName:NSWindowDidEndLiveResizeNotification object:w->win]];
        pe2_set_mode(w->hwnd, 1600, 1200);
        assert(NSEqualSizes(w->view.bounds.size, NSMakeSize(600, 600)));
        click(w, NSMakePoint(450, 300), 1);
        assert(g_cx == 1200 && g_cy == 600);
        NSPoint origin = client_origin(w);
        CGPoint p = client_to_desktop(w, 1200, 600);
        assert(p.x == origin.x + 450 && p.y == origin.y + 300);
        puts("PASS: resize, letterboxing, mouse mapping and mode change");
    }
}
