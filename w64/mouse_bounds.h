#pragma once
#include <CoreGraphics/CoreGraphics.h>

/* Coordinates here are Cocoa screen points, including on Retina displays.
   Keep a full point clear of the window frame to avoid another edge event. */
static inline int w64_mouse_bound(CGRect r, CGPoint *p) {
    if (r.size.width < 4 || r.size.height < 4) return 0;
    CGFloat x = CGRectGetMinX(r), y = CGRectGetMinY(r);
    CGFloat right = CGRectGetMaxX(r), top = CGRectGetMaxY(r);
    int outside = 0;
    if (p->x < x) { p->x = x + 1; outside = 1; }
    else if (p->x >= right) { p->x = right - 1; outside = 1; }
    if (p->y <= y) { p->y = y + 1; outside = 1; }
    else if (p->y > top) { p->y = top - 1; outside = 1; }
    return outside;
}
