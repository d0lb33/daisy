/* Mac window coordinates must agree with the backing pixels sent to DXGI. */
#import <Cocoa/Cocoa.h>
#include "w64.h"
#include "mouse_bounds.h"
#include <assert.h>
#include <stdio.h>

static double notch;
double w64_notch(void) { return notch; }

int main(void) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        const char *v = getenv("W64_RETINA");
        const char *own = getenv("W64_SCALE");
        CGFloat scale = own ? MIN(atof(own), NSScreen.screens.firstObject.backingScaleFactor) : (v && atoi(v)) ? NSScreen.screens.firstObject.backingScaleFactor : 1;
        assert(scale > 0 && w64_backing_scale() == scale);
        CGSize host = CGDisplayBounds(CGMainDisplayID()).size;
        CGSize screen = w64_screen();
        assert(screen.width == host.width * scale && screen.height == host.height * scale);
        /* below a notch the program's screen is shorter, and its first line is the first one that can be seen */
        notch = 39;
        assert(w64_screen().height == (host.height - 39) * scale);
        assert(CGRectGetMaxY(w64_host_rect(0, 0, 1280, 720)) == host.height - 39);
        assert(CGPointEqualToPoint(w64_cg_point(0, 0), CGPointMake(0, 39)));
        notch = 0;
        if (own && scale == 1.5) {   /* sizes that are no whole number of points: 1080p fits, on 1280 x 720 of them */
            CGRect hd = w64_host_rect(0, 0, 1920, 1080);
            assert(hd.size.width == 1280 && hd.size.height == 720);
            printf("PASS: %.0fx%.0f guest display, %.1fx scale\n", screen.width, screen.height, scale);
            return 0;
        }
        CGRect r = w64_host_rect(101, 105, 2560, 1440);
        assert(r.size.width * scale == 2560 && r.size.height * scale == 1440);
        assert(CGRectEqualToRect(r, CGRectIntegral(r)));
        assert(fabs(CGRectGetMinX(r) * scale - 101) <= 1);
        assert(fabs(screen.height - CGRectGetMaxY(r) * scale - 105) <= 1);
        /* Build a hidden titled window with an odd pixel origin and check
           both the initial client size and a move through AppKit. */
        NSWindow *win = [[NSWindow alloc] initWithContentRect:r styleMask:NSWindowStyleMaskTitled
                                                      backing:NSBackingStoreBuffered defer:NO];
        assert(CGSizeEqualToSize(win.contentView.bounds.size, r.size));
        CGRect moved = w64_host_rect(105, 115, 2560, 1440);
        [win setFrame:[win frameRectForContentRect:moved] display:NO];
        assert(CGSizeEqualToSize(win.contentView.bounds.size, r.size));
        if (scale > 1) {
            CGRect backing = [win.contentView convertRectToBacking:win.contentView.bounds];
            assert(backing.size.width == 2560 && backing.size.height == 1440);
        }
        CGPoint cursor = CGPointMake(CGRectGetMidX(moved), CGRectGetMidY(moved));
        assert(!w64_mouse_bound(moved, &cursor));
        cursor = CGPointMake(CGRectGetMinX(moved) - 20, CGRectGetMaxY(moved) + 10);
        assert(w64_mouse_bound(moved, &cursor));
        assert(cursor.x == CGRectGetMinX(moved) + 1 && cursor.y == CGRectGetMaxY(moved) - 1);
        assert(!w64_mouse_bound(moved, &cursor));
        cursor = CGPointMake(CGRectGetMaxX(moved), CGRectGetMinY(moved));
        assert(w64_mouse_bound(moved, &cursor));
        assert(cursor.x == CGRectGetMaxX(moved) - 1 && cursor.y == CGRectGetMinY(moved) + 1);
        assert(!w64_mouse_bound(CGRectZero, &cursor));
        CGPoint p = w64_host_point(2559, 1439);
        assert(CGPointEqualToPoint(w64_guest_point(p), CGPointMake(2559, 1439)));
        assert(CGPointEqualToPoint(w64_guest_point(CGPointMake(640, 360)), CGPointMake(640 * scale, 360 * scale)));
        printf("PASS: %.0fx%.0f guest display, %.0fx backing scale\n", screen.width, screen.height, scale);
    }
}
