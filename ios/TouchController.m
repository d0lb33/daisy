// UIKit owns the controls. Only the small value snapshot crosses to guest threads.
#import <UIKit/UIKit.h>
#import <os/lock.h>
#include <stdatomic.h>
#import "LaunchOptions.h"
#import "TouchController.h"
#import "TouchState.h"
#import "PerfMonitor.h"
#import "PadMenu.h"
#import "Launcher.h"
#include "../runtime/Background.h"
#include "../w64/pointer_state.h"
#ifdef DAISY_IOS_DIAGNOSTICS
#import "Diagnostics.h"
#endif

static os_unfair_lock padLock = OS_UNFAIR_LOCK_INIT;
static TouchState state;
static NSString *const ready = @"DaisyTouchReady";
static BOOL logging;
static xpad recent;
static double recentTime;

uint32_t daisy_touch_poll(xpad physical, uint32_t *packet, xpad *out) {
    if (!out) return 0; // capability and vibration queries must not consume taps
    os_unfair_lock_lock(&padLock);
    // A menu has the controller. What was pressed to leave it stays unseen until every button is up. View and Menu together
    // open the settings (ios/PadMenu.m), so the game gets neither.
    static BOOL menus;
    if (daisy_pad_menu()) menus = YES;
    else if (menus && !touch_bits(physical)) menus = NO;
    if (menus) physical = (xpad){0};
    else if ((physical.b & 0x30) == 0x30) physical.b &= (uint16_t)~0x30;
    uint32_t before = state.packet;
    xpad p = touch_sample(&state, physical, CACurrentMediaTime());
    uint32_t number = state.packet;
    BOOL trace = logging && before != number;
    if (trace && (touch_bits(p) || p.lx || p.ly || p.rx || p.ry)) {
        recent = p;
        recentTime = CACurrentMediaTime();
    }
    os_unfair_lock_unlock(&padLock);
    *out = p;
    if (packet) *packet = number;
    if (!before) dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:ready object:nil];
    });
    if (trace) fprintf(stderr, "DAISY controller P1 #%u buttons=%04x LT=%u RT=%u L=%d,%d R=%d,%d\n",
                       number, p.b, p.lt, p.rt, p.lx, p.ly, p.rx, p.ry);
    return 0;
}

static UIColor *ink(unsigned rgb, CGFloat opacity) {
    return [UIColor colorWithRed:(rgb >> 16)/255.0 green:((rgb >> 8)&255)/255.0
                            blue:(rgb&255)/255.0 alpha:opacity];
}
static UIColor *accent(void) { return ink(0x69efcc, 1); }
static CGRect box(CGFloat x, CGFloat y, CGFloat w, CGFloat h) {
    return CGRectMake(x-w/2, y-h/2, w, h);
}
static void disc(CGRect r, UIColor *fill, UIColor *edge, CGFloat width) {
    UIBezierPath *path = [UIBezierPath bezierPathWithRoundedRect:r cornerRadius:MIN(r.size.width,r.size.height)/2];
    [fill setFill]; [path fill];
    path.lineWidth = width;
    [edge setStroke]; [path stroke];
}
static BOOL haptics;
static void tap(CGFloat strength) {
    static UIImpactFeedbackGenerator *motor;
    if (!haptics || !UIApplication.sharedApplication) return;
    if (!motor) motor = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleLight];
    [motor impactOccurredWithIntensity:strength];
    [motor prepare];
}
static UIImage *symbol(NSString *name, CGFloat size) {
    return [UIImage systemImageNamed:name withConfiguration:
        [UIImageSymbolConfiguration configurationWithPointSize:size weight:UIImageSymbolWeightSemibold]];
}

// The runtime's own replace these: w64/user32.m and ios/user32_uikit.m.
__attribute__((weak)) void daisy_key(int vk, int down, int ch) { (void)vk; (void)down; (void)ch; }
__attribute__((weak)) int daisy_tap(UIWindow *from, CGPoint point, int right) { (void)from; (void)point; (void)right; return 0; }
__attribute__((weak)) int daisy_second(int on) { (void)on; return 0; }
__attribute__((weak)) int daisy_scroll(UIWindow *from, CGPoint point, double by) { (void)from; (void)point; (void)by; return 0; }
#ifdef DAISY_LIBRARY_HOST       // the app has the runtimes of 32-bit and 64-bit games
#import "Engine64.h"
#define daisy_key(vk, down, ch) (daisy_wide ? daisy_engine64.key(vk, down, ch) : daisy_key(vk, down, ch))
#define daisy_tap(from, point, right) (daisy_wide ? daisy_engine64.tap(from, point, right) : daisy_tap(from, point, right))
#define daisy_second(on) (daisy_wide ? daisy_engine64.second(on) : daisy_second(on))
#define daisy_scroll(from, point, by) (daisy_wide ? daisy_engine64.scroll(from, point, by) : daisy_scroll(from, point, by))
#endif

typedef NS_ENUM(NSInteger, PadPart) {
    Left, Right, Cross, AKey, BKey, XKey, YKey, LT, LB, RB, RT, Back, Start, Count
};
static NSString *const names[] = {
    @"Left stick", @"Right stick", @"D-pad", @"A", @"B", @"X", @"Y",
    @"LT", @"LB", @"RB", @"RT", @"View", @"Menu"
};
static const uint16_t masks[] = {
    64, 128, 0, 4096, 8192, 16384, 32768, 0, 256, 512, 0, 32, 16
};

@interface DaisyKey : UIControl
@property PadPart part;
@property CGPoint offset;
@property uint16_t bits;
@property BOOL down;
@property double lastTap;
@property BOOL flash;
@property CGPoint start;
@property BOOL moved;                      // farther than a tap
@property CGPoint home;                    // where it rests
@property CGSize usual;                    // its size by default
@property BOOL floats;                     // sticks: the center goes to the finger, and follows one that drifts away
@property BOOL held;                       // a finger began here, which may have slid to another button since
@property(weak) DaisyKey *slid;            // that button
// Two fingers that land together are the game's: a tap is a right click, a drag scrolls. A stick may have both of them,
// or one while the other stick or the game has the other.
@property BOOL two;                        // another finger came with this one, whose tap is the right click
@property BOOL second;                     // this is the other finger: its tap is part of that click
@property BOOL joined;                     // the game has the first finger
@property(weak) DaisyKey *pair;            // the other stick
@property(weak) UITouch *finger;           // the one that is tracked
@property CGFloat scrolled;
@property(nonatomic) UIImageView *thumb;   // sticks: moved, not redrawn, while a finger drags
@end

// How far the thumb moves, and its size, as parts of the ring's radius. It may cross the rim, so it is a view of its
// own: drawn inside the ring's view it was cut off at the edge.
static const CGFloat travel = .56, thumbSize = .5;
// Ring radii from the center at which a floating stick starts to follow the finger. Full tilt is at .64, so turning back
// from there is quick.
static const CGFloat leash = 1.3;
static const double together = .15;
static double played;                      // when a control last did something in the game

@implementation DaisyKey
- (CGFloat)ring { return MIN(self.bounds.size.width,self.bounds.size.height)/2 - 5; }
- (void)drawThumb {
    CGFloat r = [self ring]*thumbSize, side = 2*r+16;
    if (_part > Right || r <= 0) return;
    if (!_thumb) { _thumb = [UIImageView new]; [self addSubview:_thumb]; }
    UIColor *edge = _down ? accent() : ink(0xffffff,.9);
    BOOL pressed = _bits != 0;
    UIGraphicsImageRenderer *draw = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(side,side)];
    _thumb.image = [draw imageWithActions:^(UIGraphicsImageRendererContext *c) {
        CGContextRef ctx = c.CGContext;
        CGFloat m = side/2;
        CGContextSaveGState(ctx);
        CGContextSetShadowWithColor(ctx, CGSizeMake(0,2), 5, ink(0,.6).CGColor);
        disc(box(m,m,2*r,2*r), ink(pressed ? 0x13866f : 0x485362,1), UIColor.clearColor, 0);
        CGContextRestoreGState(ctx);
        disc(box(m,m,2*r-1.5,2*r-1.5), UIColor.clearColor, edge, 1.5);
        disc(box(m,m,r*1.56,r*1.56), ink(0x101822,.38), ink(0xffffff,.2), 1);
    }];
    _thumb.bounds = CGRectMake(0,0,side,side);
    [self moveThumb];
}
- (void)moveThumb {
    CGFloat r = [self ring]*travel;
    _thumb.center = CGPointMake(CGRectGetMidX(self.bounds)+_offset.x*r, CGRectGetMidY(self.bounds)+_offset.y*r);
}
- (void)layoutSubviews {
    [super layoutSubviews];
    if (_part <= Right && _thumb.bounds.size.width != 2*[self ring]*thumbSize+16) [self drawThumb];
}
// How far a point of the pad is from the control. The pad gives a touch to the nearest one.
- (CGFloat)gap:(CGPoint)point {
    CGFloat w = self.bounds.size.width/2, h = self.bounds.size.height/2;
    CGFloat x = fabs(point.x-self.center.x), y = fabs(point.y-self.center.y);
    return _part <= YKey ? MAX(0,hypot(x,y)-w) : hypot(MAX(0,x-w),MAX(0,y-h));
}
- (void)drawRect:(CGRect)rect {
    CGFloat x = self.bounds.size.width/2, y = self.bounds.size.height/2;
    BOOL stick = _part <= Right, face = _part >= AKey && _part <= YKey;
    CGFloat r = MIN(x,y) - (face ? 3 : 5);
    UIColor *rim = ink(0xffffff, .57), *light = ink(0xffffff, .96);
    UIColor *fill = ink(0x0a101b, .81);
    if (face) {
        unsigned palette[] = {0x72f5a6, 0xff807d, 0x73bdff, 0xffd463};
        light = ink(palette[_part-AKey], 1);
        rim = [light colorWithAlphaComponent:.8];
    }
    BOOL lit = _down || _flash;
    if (lit && !face) light = accent();
    CGRect shell = box(x,y,2*(x-y+r),2*r);
    if (stick || _part == Cross) shell = box(x,y,2*r,2*r);
    CGContextRef ctx = UIGraphicsGetCurrentContext();
    CGContextSaveGState(ctx);
    CGContextSetShadowWithColor(ctx, CGSizeMake(0,2), 4, ink(0, .75).CGColor);
    disc(shell, lit && !stick && _part != Cross ? light : fill, lit ? light : rim, 1.4);
    CGContextRestoreGState(ctx);
    disc(CGRectInset(shell, 3, 3), ink(0xffffff,.045), ink(0xffffff,.13), .8);
    if (stick) {
        for (int i=0; i<32; i++) {
            CGFloat a = M_PI*i/16, len = i%8 ? 1.8 : 5;
            UIBezierPath *mark = [UIBezierPath bezierPath];
            [mark moveToPoint:CGPointMake(x+(r-7)*cos(a), y+(r-7)*sin(a))];
            [mark addLineToPoint:CGPointMake(x+(r-7-len)*cos(a), y+(r-7-len)*sin(a))];
            mark.lineWidth = i%8 ? 1 : 2;
            [rim setStroke]; [mark stroke];
        }
    } else if (_part == Cross) {
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx,x,y);
        uint16_t directions[] = {1,8,2,4};
        for (int i=0; i<4; ++i) {
            BOOL active = _bits & directions[i];
            UIBezierPath *arm = [UIBezierPath bezierPathWithRoundedRect:box(0,-r*.55,r*.56,r*.67) cornerRadius:5];
            [(active ? accent() : ink(0xffffff,.14)) setFill]; [arm fill];
            UIBezierPath *arrow = [UIBezierPath bezierPath];
            [arrow moveToPoint:CGPointMake(-r*.115,-r*.52)];
            [arrow addLineToPoint:CGPointMake(0,-r*.64)];
            [arrow addLineToPoint:CGPointMake(r*.115,-r*.52)];
            arrow.lineWidth=2.6; arrow.lineJoinStyle=kCGLineJoinRound; arrow.lineCapStyle=kCGLineCapRound;
            [(active ? fill : ink(0xffffff,.96)) setStroke]; [arrow stroke];
            CGContextRotateCTM(ctx,M_PI_2);
        }
        CGContextRestoreGState(ctx);
    } else if (_part >= Back) {
        UIImage *icon = symbol(_part == Start ? @"line.3.horizontal" : @"rectangle.on.rectangle", 15*self.bounds.size.height/46);
        [[icon imageWithTintColor:lit ? fill : light] drawAtPoint:CGPointMake(x-icon.size.width/2,y-icon.size.height/2)];
    } else {
        UIFont *font = [UIFont systemFontOfSize:face ? r*.91 : 15*self.bounds.size.height/49 weight:UIFontWeightHeavy];
        NSDictionary *attrs = @{NSFontAttributeName:font, NSForegroundColorAttributeName:lit ? fill : light};
        CGSize size = [names[_part] sizeWithAttributes:attrs];
        [names[_part] drawAtPoint:CGPointMake(x-size.width/2,y-size.height/2) withAttributes:attrs];
    }
}

- (void)track:(UITouch *)touch {
    CGPoint pt = [touch locationInView:self.superview];
    CGFloat r = self.bounds.size.width/2 - 5;
    double x = (pt.x-self.center.x)/r, y = (pt.y-self.center.y)/r;
    double length = hypot(x,y);
    if (_floats && length > leash) {
        x *= leash/length; y *= leash/length; length = leash;
        self.center = CGPointMake(pt.x-x*r, pt.y-y*r);
    }
    uint16_t before = _bits;
    if (_part == Cross) {
        _bits = 0;
        if (length > .17) {
            if (fabs(x) > .4*length) _bits |= x > 0 ? 8 : 4;
            if (fabs(y) > .4*length) _bits |= y > 0 ? 2 : 1;
        }
    } else if (_part <= Right) {
        _offset = CGPointMake(x/MAX(.64,length),y/MAX(.64,length));
        [self moveThumb];
    }
    if (_part == Cross && _bits != before) {
        [self setNeedsDisplay];
        if (_bits & ~before) tap(.45);
    }
    [self sendActionsForControlEvents:UIControlEventValueChanged];
}
- (BOOL)beginTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
    CGPoint at = [touch locationInView:self.superview];
    BOOL again = touch.timestamp-_lastTap <= .3 && hypot(at.x-_start.x,at.y-_start.y) < 70;     // L3 or R3
    _start = at;
    _moved = _two = _second = _joined = NO;
    _pair = nil;
    _held = YES;
    if (_floats) { [self.layer removeAllAnimations]; self.center = at; }
    [self push:touch.timestamp];
    if (_part <= Right && !again) _bits = 0;
    if (_part > Cross || _bits) tap(.7);       // a button, or a stick's L3 or R3
    [self drawThumb];
    [self track:touch];
    if (_part > Right || _bits) return YES;
    for (DaisyKey *other in self.superview.subviews)
        if (other != self && other.part <= Right && !other.second && [other fresh:touch.timestamp]) {
            other.two = _second = YES;
            other.pair = self; _pair = other;
        }
    [self join:touch.timestamp];
    return YES;
}
// A finger that lands now came together with the stick's.
- (BOOL)fresh:(double)time {
    return _part <= Right && _held && !_moved && !_bits && fabs(time-_lastTap) < together;
}
- (void)join:(double)time {
    if (!_second && !_two && [self fresh:time] && daisy_second(1)) _second = _joined = YES;
}
// A stick takes a second finger and follows the first alone, which UIControl does not promise.
- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_part > Right) { [super touchesBegan:touches withEvent:event]; return; }
    for (UITouch *touch in touches) {
        if (!_finger) { _finger = touch; [self beginTrackingWithTouch:touch withEvent:event]; }
        else if (!_second && [self fresh:touch.timestamp]) _two = YES;
    }
}
- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_part > Right) [super touchesMoved:touches withEvent:event];
    else if (_finger && _held && [touches containsObject:_finger]) [self continueTrackingWithTouch:_finger withEvent:event];
}
- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_part > Right) { [super touchesEnded:touches withEvent:event]; return; }
    if (!_finger || ![touches containsObject:_finger]) return;
    if (_held) [self endTrackingWithTouch:_finger withEvent:event];
    _finger = nil;
}
- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_part > Right) { [super touchesCancelled:touches withEvent:event]; return; }
    if (!_finger || ![touches containsObject:_finger]) return;
    if (_held) [self cancelTrackingWithEvent:event];
    _finger = nil;
}
- (void)push:(double)time {
    _down = YES;
    _bits = masks[_part];
    _lastTap = time;
    if (_part > Cross) {
        _flash = YES;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100*NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (self.lastTap == time) { self.flash = NO; [self setNeedsDisplay]; }
        });
    }
    [self setNeedsDisplay];
    [self press:YES];
}
// A thumb rolls from one of A, B, X and Y to another without leaving the screen.
- (void)slide:(CGPoint)at time:(double)time {
    DaisyKey *from = _slid ?: self, *to = nil;
    if (_part < AKey || _part > YKey || [from gap:at] <= 0) return;
    for (DaisyKey *key in self.superview.subviews)
        if (key.part >= AKey && key.part <= YKey && !key.down && [key gap:at] <= 0) to = key;
    if (!to) return;
    [from releaseKey];
    _held = YES;
    _slid = to == self ? nil : to;
    [to push:time];
    tap(.7);
    [self sendActionsForControlEvents:UIControlEventValueChanged];
}
- (BOOL)continueTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
    CGPoint at = [touch locationInView:self.superview];
    if (!_moved && hypot(at.x-_start.x,at.y-_start.y) > FINGER_SLOP) {
        _moved = YES;
        _scrolled = _start.y;
        if (_joined) { daisy_second(0); _second = _joined = NO; }       // a stick after all: the game's finger is alone
    }
    if (_two && !_pair) {                      // both fingers are here
        if (!_moved) return _held;
        if (_held && daisy_scroll(self.window,[self.superview convertPoint:_start toView:self.window],at.y-_scrolled)) { _scrolled = at.y; return YES; }
        _two = NO;
    }
    if (_down && _part <= Cross) [self track:touch];
    else if (_held) [self slide:at time:touch.timestamp];
    return _held;
}
- (void)press:(BOOL)in {
    if (_part <= Cross) return;
    [UIView animateWithDuration:in ? .05 : .16 delay:0
                        options:UIViewAnimationOptionAllowUserInteraction | UIViewAnimationOptionBeginFromCurrentState
                     animations:^{ self.transform = in ? CGAffineTransformMakeScale(.92,.92) : CGAffineTransformIdentity; } completion:nil];
}
- (void)releaseKey {
    BOOL was = _down;
    _down = _held = NO; _bits = 0; _offset = CGPointZero;
    DaisyKey *slid = _slid;
    _slid = nil;
    [slid releaseKey];
    [self setNeedsDisplay];
    if (!was) return;
    [self press:NO];
    [self drawThumb];
}
// A stick does nothing with a short, still tap, and often covers a menu. The game gets it: at once in a menu, and while
// the controls are in use when it can't become L3 or R3 any more.
- (void)passTap:(UITouch *)touch {
    CGPoint at = [touch locationInView:self.superview];
    BOOL paired = !_pair.moved, right = _two && paired;
    if (_part > Right || _bits || _moved || touch.timestamp-_lastTap > (right ? .4 : .25)) return;
    UIWindow *window = self.window;
    CGPoint point = [self.superview convertPoint:at toView:window];
    if (right || (_second && paired)) {
        if (right) daisy_tap(window, point, 1);
        _lastTap = 0;                          // the next tap is no double tap
        return;
    }
    double time = _lastTap;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, CACurrentMediaTime()-played < 3 ? 300*NSEC_PER_MSEC : 0), dispatch_get_main_queue(), ^{
        if (self.lastTap == time) daisy_tap(window, point, 0);
    });
}
- (void)endTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
    [self passTap:touch];
    [self releaseKey];
    [self sendActionsForControlEvents:UIControlEventValueChanged];
}
- (void)cancelTrackingWithEvent:(UIEvent *)event {
    [self releaseKey];
    [super cancelTrackingWithEvent:event];
    [self sendActionsForControlEvents:UIControlEventTouchCancel];
}
@end

static NSString *const showKey = @"DaisyPadShow", *const autoKey = @"DaisyPadAuto",
    *const opacityKey = @"DaisyPadOpacity", *const traceKey = @"DaisyPadTrace",
    *const fpsKey = @"DaisyPadFPS", *const hapticKey = @"DaisyPadHaptics",
    *const restKey = @"DaisyRestBetweenFrames", *const spinKey = @"DaisyRestWaitingThreads",
    *const statsKey = @"DaisyPerfDetails", *const metalKey = @"DaisyMetalHUD",
    *const modeKey = @"DaisyPadMode", *const floatKey = @"DaisyPadFloat", *const layoutKey = @"DaisyPadLayout";
typedef NS_ENUM(NSInteger, PadMode) { Always, Fades, Touched, Hidden };
static NSString *const linesKey = @"DaisyResolution";
static const int lineChoices[] = {0, 540, 720, 900, 1080};
static NSString *const rateKey = @"DaisyFrameRate";
static const int rateChoices[] = {0, 30, 40, 60};

// The runtime's own replace these where a game waiting on the clock (k32_core.c), or a thread waiting for another in a
// loop (arm64/spin.h), can be given rests.
__attribute__((weak)) int pe2_clock_rest(int on) { (void)on; return 0; }
__attribute__((weak)) int pe2_spin_rest(int on) { (void)on; return 0; }
#ifdef DAISY_LIBRARY_HOST
#define pe2_clock_rest(on) (daisy_wide ? 0 : pe2_clock_rest(on))
#define pe2_spin_rest(on) (daisy_wide ? daisy_engine64.spin_rest(on) : pe2_spin_rest(on))
#endif

// The app has a program, with the options of its build (AppHost.m, AppHost64.m).
__attribute__((weak)) const char *daisy_built_options(void) { return NULL; }

// The numbers behind the frame rate, for any renderer, with the latest frames as a graph. It takes no touches.
@interface DaisyStats : UIView
- (void)show:(const daisy_perf_stats *)stats;
@end
@implementation DaisyStats {
    UILabel *_text;
    CAShapeLayer *_line, *_mark;
}
- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.userInteractionEnabled = NO;
    self.backgroundColor = ink(0x071018,.72);
    self.layer.cornerRadius = 11;
    self.clipsToBounds = YES;
    _text = [UILabel new];
    _text.numberOfLines = 4;
    _text.font = [UIFont monospacedDigitSystemFontOfSize:11 weight:UIFontWeightMedium];
    _text.textColor = ink(0xffffff,.94);
    [self addSubview:_text];
    _mark = [CAShapeLayer layer];
    _line = [CAShapeLayer layer];
    for (CAShapeLayer *shape in @[_mark,_line]) {
        shape.fillColor = nil;
        shape.lineWidth = 1;
        shape.actions = @{@"path":NSNull.null, @"strokeColor":NSNull.null};
        [self.layer addSublayer:shape];
    }
    _mark.strokeColor = ink(0xffffff,.22).CGColor;
    _line.strokeColor = accent().CGColor;
    return self;
}
- (void)show:(const daisy_perf_stats *)s {
    NSArray *heat = @[@"cool",@"warm",@"hot",@"very hot"];
    NSString *room = s->available ? [NSString stringWithFormat:@", %.1f left",s->available/1024.] : @"";
    NSString *size = s->width ? [NSString stringWithFormat:@"%u×%u   ",s->width,s->height] : @"";
    _text.text = [NSString stringWithFormat:@"%.0f fps   limit: %s\n%.1f ms   1%% low %.0f fps   GPU %.1f ms\nCPU %.1f ms   %.1f cores   %.1f GHz\n%@%.1f GB%@   %@",
        s->fps,s->limit,s->frame,s->low,s->gpu,s->thread,s->cores,s->ghz,size,s->memory/1024.,room,heat[MIN(MAX(s->thermal,0),3)]];
    CGRect area = CGRectInset(self.bounds,10,7);
    _text.frame = CGRectMake(area.origin.x,area.origin.y,area.size.width,58);
    // 50 ms fills the graph; the lines mark 16.7 and 33.3
    CGFloat bottom = CGRectGetMaxY(area), height = bottom-CGRectGetMaxY(_text.frame)-3;
    UIBezierPath *marks = [UIBezierPath bezierPath], *line = [UIBezierPath bezierPath];
    for (int i=1; i<3; i++) {
        CGFloat y = bottom-height*i/3;
        [marks moveToPoint:CGPointMake(area.origin.x,y)];
        [marks addLineToPoint:CGPointMake(CGRectGetMaxX(area),y)];
    }
    for (int i=0; i<s->count; i++) {
        CGPoint p = CGPointMake(area.origin.x+area.size.width*i/(DAISY_GRAPH-1.),bottom-height*MIN(s->times[i],50)/50);
        if (i) [line addLineToPoint:p]; else [line moveToPoint:p];
    }
    _mark.path = marks.CGPath;
    _line.path = line.CGPath;
}
@end

// The system keyboard as a Windows one. Each character goes to the game as the key a US keyboard types it with and as text;
// one that no key types goes as text alone. Keys are sent one after another, each down long enough to be read.
@interface DaisyKeyboard : UIView <UIKeyInput>
@property(nonatomic,copy) void (^changed)(void);          // opened or closed
- (void)press:(int)vk;
- (void)letGo;
@end
typedef struct { int vk, shift, ch; } Typed;
enum { Ctrl, Shift, Alt, Modifiers };
enum { Off, Once, Locked };
static const int modifierKeys[] = {0x11, 0x10, 0x12};
@implementation DaisyKeyboard {
    UIInputView *_bar;
    UIButton *_mods[Modifiers];
    int _held[Modifiers];
    double _tapped[Modifiers];
    NSMutableArray<NSValue *> *_queue;
    BOOL _busy, _ownShift;
    unsigned _run;                // counts letGo, so that a wait from before it ends there
    Typed _now;
    NSString *_hard;              // typed on a hardware keyboard, which the game has had already
    double _hardTime;
}
@synthesize autocorrectionType, autocapitalizationType, spellCheckingType, smartQuotesType, smartDashesType, smartInsertDeleteType, inlinePredictionType, keyboardAppearance;
- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    _queue = [NSMutableArray array];
    self.autocorrectionType = UITextAutocorrectionTypeNo;
    self.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.spellCheckingType = UITextSpellCheckingTypeNo;
    self.smartQuotesType = UITextSmartQuotesTypeNo;
    self.smartDashesType = UITextSmartDashesTypeNo;
    self.smartInsertDeleteType = UITextSmartInsertDeleteTypeNo;
    self.inlinePredictionType = UITextInlinePredictionTypeNo;
    return self;
}
- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return YES; }                          // the game knows; Backspace always works
- (BOOL)becomeFirstResponder {
    BOOL open = [super becomeFirstResponder];
    if (_changed) _changed();
    return open;
}
- (BOOL)resignFirstResponder {
    BOOL closed = [super resignFirstResponder];
    if (closed) {
        [self letGo]; if (_changed) _changed();
        UIViewController *game = self.window.rootViewController;     // a keyboard with keys plays the game again
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!self.isFirstResponder && !game.presentedViewController) [game becomeFirstResponder];
        });
    }
    return closed;
}

- (void)send:(Typed)key {
    [_queue addObject:[NSValue valueWithBytes:&key objCType:@encode(Typed)]];
    if (!_busy) [self next];
}
- (void)next {
    if (!_queue.count) { _busy = NO; return; }
    _busy = YES;
    [_queue.firstObject getValue:&_now size:sizeof _now];
    [_queue removeObjectAtIndex:0];
    _ownShift = _now.shift && !_held[Shift];
    if (_ownShift) daisy_key(0x10,1,0);
    BOOL command = _held[Ctrl] || _held[Alt];              // Ctrl+C is a command, not a C
    daisy_key(_now.vk,1,command && _now.vk ? 0 : _now.ch);
    double start = CACurrentMediaTime();
    [self wait:start frames:daisy_frames() then:@selector(lift)];
}
- (void)lift {
    if (_now.vk) daisy_key(_now.vk,0,0);
    if (_ownShift) daisy_key(0x10,0,0);
    _ownShift = NO; _now.vk = 0;
    for (int i=0; i<Modifiers; i++) if (_held[i] == Once) [self hold:i as:Off];
    if (!_queue.count) { _busy = NO; return; }
    [self wait:CACurrentMediaTime() frames:daisy_frames() then:@selector(next)];    // up for as long: "ll" is two presses
}
- (void)wait:(double)start frames:(uint64_t)frames then:(SEL)step {
    __weak typeof(self) weak = self;
    unsigned run = _run;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8*NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        typeof(self) me = weak;
        if (!me || me->_run != run) return;
        double t = CACurrentMediaTime()-start;
        uint64_t now = daisy_frames();
        if (t < .03 || (now && now < frames+2 && t < .1)) { [me wait:start frames:frames then:step]; return; }
        if (step == @selector(lift)) [me lift]; else [me next];
    });
}
- (void)press:(int)vk { [self send:(Typed){vk,0,0}]; }

- (void)insertText:(NSString *)text {
    if (_hard.length && [text isEqualToString:_hard] && CACurrentMediaTime()-_hardTime < .1) { _hard = nil; return; }
    for (NSUInteger i=0; i<text.length; i++) {
        unichar c = [text characterAtIndex:i];
        if (_held[Shift]) c = char_with_shift(c);
        int shift, vk = key_of_char(c,&shift);
        [self send:(Typed){vk, shift, c < 32 ? 0 : c}];    // Return and Tab: the runtime makes the character
    }
}
- (void)deleteBackward {
    if ([_hard isEqualToString:@"\b"] && CACurrentMediaTime()-_hardTime < .1) { _hard = nil; return; }
    [self press:8];
}
// The app's root controller takes hardware keys, and this view isn't below it.
- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    [self.window.rootViewController pressesBegan:presses withEvent:event];
    for (UIPress *press in presses) if (press.key) {
        _hard = press.key.keyCode == UIKeyboardHIDUsageKeyboardDeleteOrBackspace ? @"\b" :
                press.key.keyCode == UIKeyboardHIDUsageKeyboardReturnOrEnter ? @"\n" : press.key.characters;
        _hardTime = CACurrentMediaTime();
    }
}
- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    [self.window.rootViewController pressesEnded:presses withEvent:event];
}
- (void)pressesCancelled:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    [self.window.rootViewController pressesCancelled:presses withEvent:event];
}

- (void)hold:(int)i as:(int)state {
    if (!_held[i] != !state) daisy_key(modifierKeys[i],state != Off,0);
    _held[i] = state;
    UIButtonConfiguration *look = state ? UIButtonConfiguration.filledButtonConfiguration : UIButtonConfiguration.grayButtonConfiguration;
    look.title = _mods[i].configuration.title;
    look.contentInsets = _mods[i].configuration.contentInsets;
    if (state == Locked) {
        look.image = [UIImage systemImageNamed:@"lock.fill" withConfiguration:[UIImageSymbolConfiguration configurationWithScale:UIImageSymbolScaleSmall]];
        look.imagePadding = 4;
    }
    _mods[i].configuration = look;
    _mods[i].selected = state != Off;
    _mods[i].accessibilityValue = state == Locked ? @"Locked" : state ? @"Held for one key" : nil;
}
- (void)modifier:(UIButton *)button {
    int i = (int)button.tag;
    double now = CACurrentMediaTime();
    [self hold:i as:_held[i] == Off ? Once : _held[i] == Once && now-_tapped[i] < .4 ? Locked : Off];
    _tapped[i] = now;
}
- (void)letGo {                                            // nothing stays down once the keyboard is gone
    [_queue removeAllObjects];
    _run++;
    if (_now.vk) daisy_key(_now.vk,0,0);
    if (_ownShift) daisy_key(0x10,0,0);
    _now.vk = 0; _ownShift = NO; _busy = NO;
    for (int i=0; i<Modifiers; i++) if (_held[i]) [self hold:i as:Off];
}
- (void)barKey:(UIButton *)button { [self press:(int)button.tag]; }
- (void)done { [self resignFirstResponder]; }

- (UIButton *)barButton:(NSString *)title icon:(NSString *)icon label:(NSString *)label tag:(int)tag action:(SEL)action {
    UIButtonConfiguration *look = UIButtonConfiguration.grayButtonConfiguration;
    look.title = title;
    if (icon) look.image = [UIImage systemImageNamed:icon withConfiguration:[UIImageSymbolConfiguration configurationWithScale:UIImageSymbolScaleSmall]];
    look.contentInsets = NSDirectionalEdgeInsetsMake(6,12,6,12);
    UIButton *button = [UIButton buttonWithConfiguration:look primaryAction:nil];
    button.tag = tag;
    button.accessibilityLabel = label;
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    [button.widthAnchor constraintGreaterThanOrEqualToConstant:44].active = YES;
    return button;
}
- (UIView *)inputAccessoryView {
    if (_bar) return _bar;
    _bar = [[UIInputView alloc] initWithFrame:CGRectMake(0,0,320,50) inputViewStyle:UIInputViewStyleKeyboard];
    _bar.autoresizingMask = UIViewAutoresizingFlexibleWidth;
    UIStackView *keys = [UIStackView new];
    keys.spacing = 6;
    SEL key = @selector(barKey:), modifier = @selector(modifier:);
    [keys addArrangedSubview:[self barButton:@"Esc" icon:nil label:@"Escape" tag:0x1b action:key]];
    [keys addArrangedSubview:[self barButton:@"Tab" icon:nil label:@"Tab" tag:9 action:key]];
    NSArray *titles = @[@"Ctrl",@"Shift",@"Alt"], *labels = @[@"Control",@"Shift",@"Alt"];
    for (int i=0; i<Modifiers; i++) {
        _mods[i] = [self barButton:titles[i] icon:nil label:labels[i] tag:i action:modifier];
        _mods[i].accessibilityHint = @"Holds for the next key. Double-tap quickly to lock.";
        [keys addArrangedSubview:_mods[i]];
    }
    NSArray *arrows = @[@"left",@"up",@"right",@"down"];     // 0x25 to 0x28
    for (int i=0; i<4; i++) [keys addArrangedSubview:[self barButton:nil icon:[@"arrow." stringByAppendingString:arrows[i]]
        label:[arrows[i] stringByAppendingString:@" arrow"].capitalizedString tag:0x25+i action:key]];
    for (int i=1; i<=12; i++) {
        NSString *name = [NSString stringWithFormat:@"F%d",i];
        [keys addArrangedSubview:[self barButton:name icon:nil label:name tag:0x6f+i action:key]];
    }
    UIScrollView *scroll = [UIScrollView new];
    scroll.showsHorizontalScrollIndicator = NO;
    UIButton *done = [self barButton:@"Done" icon:nil label:@"Close keyboard" tag:0 action:@selector(done)];
    UIButtonConfiguration *look = UIButtonConfiguration.plainButtonConfiguration;
    look.title = @"Done";
    done.configuration = look;
    [done setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    for (UIView *view in @[scroll,done]) { view.translatesAutoresizingMaskIntoConstraints = NO; [_bar addSubview:view]; }
    keys.translatesAutoresizingMaskIntoConstraints = NO;
    [scroll addSubview:keys];
    UILayoutGuide *safe = _bar.safeAreaLayoutGuide, *inside = scroll.contentLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor], [scroll.trailingAnchor constraintEqualToAnchor:done.leadingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:_bar.topAnchor], [scroll.heightAnchor constraintEqualToConstant:50],
        [done.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-8], [done.centerYAnchor constraintEqualToAnchor:scroll.centerYAnchor],
        [keys.leadingAnchor constraintEqualToAnchor:inside.leadingAnchor constant:8], [keys.trailingAnchor constraintEqualToAnchor:inside.trailingAnchor constant:-8],
        [keys.topAnchor constraintEqualToAnchor:inside.topAnchor constant:6], [keys.bottomAnchor constraintEqualToAnchor:inside.bottomAnchor constant:-6],
        [keys.heightAnchor constraintEqualToConstant:38]]];
    return _bar;
}
@end

// A settings list with fixed rows: each group is a title, its cells and a note.
#ifdef DAISY_MODS
#import "Mods.h"
#import "ModsUI.h"
#endif
@interface DaisySettings : DaisyPadTable
@property NSArray<NSArray *> *groups;
@property UITableViewCell *share, *mods, *layout, *reset, *home, *resume;
@property(copy) void (^edit)(void), (^restore)(void), (^leave)(BOOL home);
@end
@implementation DaisySettings
- (NSInteger)numberOfSectionsInTableView:(UITableView *)table { return self.groups.count; }
- (NSInteger)tableView:(UITableView *)table numberOfRowsInSection:(NSInteger)section { return [self.groups[section][1] count]; }
- (UITableViewCell *)tableView:(UITableView *)table cellForRowAtIndexPath:(NSIndexPath *)path { return self.groups[path.section][1][path.row]; }
- (NSString *)tableView:(UITableView *)table titleForHeaderInSection:(NSInteger)section { return self.groups[section][0]; }
- (NSString *)tableView:(UITableView *)table titleForFooterInSection:(NSInteger)section { return [self.groups[section][2] length] ? self.groups[section][2] : nil; }
- (void)tableView:(UITableView *)table didSelectRowAtIndexPath:(NSIndexPath *)path {
    [table deselectRowAtIndexPath:path animated:YES];
    UITableViewCell *cell = [table cellForRowAtIndexPath:path];
    if (cell && (cell == self.home || cell == self.resume)) { self.leave(cell == self.home); return; }
    if (self.layout && [table cellForRowAtIndexPath:path] == self.layout) self.edit();
    if (self.reset && [table cellForRowAtIndexPath:path] == self.reset) self.restore();
#ifdef DAISY_MODS
    if ([table cellForRowAtIndexPath:path] == self.mods && daisy_mod_root())
        [self.navigationController pushViewController:daisy_mod_controller(daisy_mod_root()) animated:YES];
#endif
#ifdef DAISY_IOS_DIAGNOSTICS
    if ([table cellForRowAtIndexPath:path] == self.share) daisy_logs_share(self.share,self);
#endif
}
@end

static BOOL covered;
int daisy_covered(void) { return covered; }
// How far the picture slides so that a point at y stays in sight above edge: to the middle of what is left, never past the keyboard's height.
static CGFloat daisy_slide(CGFloat y, CGFloat edge, CGFloat height) {
    return y <= edge-44 ? 0 : MIN(height-edge, y-edge/2);
}

// What the player can move, resize and hide. A, B, X and Y stay together.
enum { Faces = Cross+1, Shoulders, Pieces = Shoulders+6 };
static NSString *const pieces[Pieces] = {
    @"Left Stick", @"Right Stick", @"D-pad", @"A, B, X and Y", @"LT", @"LB", @"RB", @"RT", @"View", @"Menu"
};
static int piece_of(PadPart part) { return part <= Cross ? part : part <= YKey ? Faces : Shoulders+part-LT; }
// The center is a part of the safe area's width and height. Wide and narrow screens have a layout each.
typedef struct { CGFloat x, y, size; BOOL moved, hidden; } Place;
static const CGFloat smallest = .6, largest = 1.6;

@interface DaisyTouchPad : UIView <UIAdaptivePresentationControllerDelegate, UITextFieldDelegate>
@end

@implementation DaisyTouchPad {
    DaisyKey *_keys[Count];
    UIView *_controls;
    UIButton *_gear, *_type;
    DaisyKeyboard *_keyboard;
    __weak UIViewController *_over;  // what the settings sheet covers
    CGPoint _touched;                // the last touch that went to the game, and when
    double _touchedTime;
    BOOL _offered;                   // the keyboard opened by itself, for a text field
    UILabel *_status, *_percent, *_fps;
    UITextField *_options;           // the launch options, in the sheet over the launcher
    __weak UITableViewCell *_reset;
    DaisyStats *_details;
    UISwitch *_float, *_debug, *_counter, *_haptics, *_rest, *_spin, *_stats, *_metal;
    UISlider *_opacity;
    UISegmentedControl *_mode, *_lines, *_rate;
    BOOL _held;                      // the game waits while the settings are open
    BOOL _asleep, _dim, _open, _pad, _touchKeys, _menuEscape, _menuDown;
    Place _places[2][Pieces];
    BOOL _narrow;
    CGFloat _zoneTop;                // sticks float below this
    CGPoint _usual[Pieces];          // where each belongs by default
    int _preview;                    // counts the times the hidden controls showed themselves
    BOOL _previewing, _editing;
    int _chosen;                     // the piece being edited, or -1
    CGPoint _grab;
    UIView *_shade;
    UIVisualEffectView *_editor;
    UILabel *_editorName;
    UISlider *_editorSize;
    UIButton *_editorHide;
    CAShapeLayer *_outline;
    xpad _sent;                      // previous touch state for keyboard transitions
    CGRect _safe;
    NSTimer *_timer, *_fpsTimer;
    uint64_t _framesBefore;
    double _framesTime;
}

- (UISwitch *)toggle:(NSString *)key {
    UISwitch *toggle = [UISwitch new];
    toggle.on = [NSUserDefaults.standardUserDefaults boolForKey:key];
    [toggle addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    return toggle;
}

- (UIButton *)button:(NSString *)icon label:(NSString *)label action:(SEL)action {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.accessibilityLabel = label;
    button.tintColor = UIColor.whiteColor;
    [button setImage:symbol(icon,18) forState:UIControlStateNormal];
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    button.backgroundColor = ink(0x101722,.73);
    button.layer.cornerRadius = 22;
    button.layer.borderWidth = 1;
    button.layer.borderColor = ink(0xffffff,.42).CGColor;
    [self addSubview:button];
    return button;
}

// The switches hold the settings, so they exist before the sheet that shows them.
- (void)buildSettings {
    NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
    _mode = [[UISegmentedControl alloc] initWithItems:@[@"Always", @"Auto", @"Minimal", @"Off"]];
    _mode.selectedSegmentIndex = [prefs objectForKey:modeKey] ? MIN(MAX([prefs integerForKey:modeKey],Always),Hidden) :
        ![prefs boolForKey:showKey] ? Hidden : [prefs boolForKey:autoKey] ? Fades : Always;       // two switches, before
    [_mode addTarget:self action:@selector(modeChanged) forControlEvents:UIControlEventValueChanged];
    _float = [self toggle:floatKey];
    _haptics = [self toggle:hapticKey];
    _counter = [self toggle:fpsKey];
    _stats = [self toggle:statsKey];
    _metal = [self toggle:metalKey];
    _debug = [self toggle:traceKey];
    if (pe2_clock_rest([prefs boolForKey:restKey])) _rest = [self toggle:restKey];
    if (pe2_spin_rest([prefs boolForKey:spinKey])) _spin = [self toggle:spinKey];
    _lines = [[UISegmentedControl alloc] initWithItems:@[@"Auto", @"540", @"720", @"900", @"1080"]];
    _lines.selectedSegmentIndex = 0;
    for (int i = 1; i < 5; i++) if (lineChoices[i] == [daisy_game_defaults() integerForKey:linesKey]) _lines.selectedSegmentIndex = i;
    [_lines addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    _rate = [[UISegmentedControl alloc] initWithItems:@[@"Auto", @"30", @"40", @"60"]];
    _rate.selectedSegmentIndex = 0;
    for (int i = 1; i < 4; i++) if (rateChoices[i] == [daisy_game_defaults() integerForKey:rateKey]) _rate.selectedSegmentIndex = i;
    [_rate addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    _percent = [UILabel new];
    _percent.font = [UIFont monospacedDigitSystemFontOfSize:[UIFont preferredFontForTextStyle:UIFontTextStyleBody].pointSize weight:UIFontWeightRegular];
    _percent.textColor = UIColor.secondaryLabelColor;
    _percent.textAlignment = NSTextAlignmentRight;
    _opacity = [UISlider new];
    _opacity.accessibilityLabel = @"Controller opacity";
    _opacity.minimumValue = .05;
    _opacity.value = [prefs floatForKey:opacityKey];
    [_opacity addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
}

- (UITableViewCell *)row:(NSString *)name with:(UIView *)control {
    UITableViewCell *cell = [UITableViewCell new];
    UIListContentConfiguration *text = UIListContentConfiguration.cellConfiguration;
    text.text = name;
    cell.contentConfiguration = text;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.accessoryView = control;
    control.accessibilityLabel = name;
    return cell;
}

- (UITableViewCell *)opacityRow {
    UITableViewCell *cell = [UITableViewCell new];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    UILabel *name = [UILabel new];
    name.text = @"Opacity";
    name.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    [name setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    UIStackView *line = [[UIStackView alloc] initWithArrangedSubviews:@[name,_opacity,_percent]];
    line.spacing = 14;
    line.alignment = UIStackViewAlignmentCenter;
    line.translatesAutoresizingMaskIntoConstraints = NO;
    [cell.contentView addSubview:line];
    UILayoutGuide *edge = cell.contentView.layoutMarginsGuide;
    [NSLayoutConstraint activateConstraints:@[
        [line.leadingAnchor constraintEqualToAnchor:edge.leadingAnchor], [line.trailingAnchor constraintEqualToAnchor:edge.trailingAnchor],
        [line.topAnchor constraintEqualToAnchor:edge.topAnchor], [line.bottomAnchor constraintEqualToAnchor:edge.bottomAnchor],
        [_percent.widthAnchor constraintEqualToConstant:52]]];
    return cell;
}

// Only the launcher shows these: a program reads its options once, when it starts.
- (NSArray *)optionsFor:(DaisySettings *)list {
    _options = [UITextField new];
    _options.accessibilityLabel = @"Launch options";
    _options.placeholder = @"None";
    _options.text = daisy_own_options() ?: daisy_options_line(daisy_built_list());
    _options.font = [UIFontMetrics.defaultMetrics scaledFontForFont:[UIFont monospacedSystemFontOfSize:15 weight:UIFontWeightRegular]];
    _options.adjustsFontForContentSizeCategory = YES;
    _options.clearButtonMode = UITextFieldViewModeWhileEditing;
    _options.returnKeyType = UIReturnKeyDone;
    _options.autocapitalizationType = UITextAutocapitalizationTypeNone;       // the game gets what was typed
    _options.autocorrectionType = UITextAutocorrectionTypeNo;
    _options.spellCheckingType = UITextSpellCheckingTypeNo;
    _options.smartQuotesType = UITextSmartQuotesTypeNo;
    _options.smartDashesType = UITextSmartDashesTypeNo;
    _options.smartInsertDeleteType = UITextSmartInsertDeleteTypeNo;
    _options.inlinePredictionType = UITextInlinePredictionTypeNo;
    _options.delegate = self;
    [_options addTarget:self action:@selector(optionsChanged) forControlEvents:UIControlEventEditingChanged];
    _options.translatesAutoresizingMaskIntoConstraints = NO;
    UITableViewCell *line = [UITableViewCell new];
    line.selectionStyle = UITableViewCellSelectionStyleNone;
    [line.contentView addSubview:_options];
    UILayoutGuide *edge = line.contentView.layoutMarginsGuide;
    [NSLayoutConstraint activateConstraints:@[
        [_options.leadingAnchor constraintEqualToAnchor:edge.leadingAnchor], [_options.trailingAnchor constraintEqualToAnchor:edge.trailingAnchor],
        [_options.topAnchor constraintEqualToAnchor:line.contentView.topAnchor], [_options.bottomAnchor constraintEqualToAnchor:line.contentView.bottomAnchor],
        [_options.heightAnchor constraintGreaterThanOrEqualToConstant:44]]];
    list.reset = _reset = [self row:@"Reset" with:nil];
    list.reset.accessibilityTraits = UIAccessibilityTraitButton;
    __weak typeof(self) weak = self;
    list.restore = ^{ [weak resetOptions]; };
    [self showReset];
    NSString *built = daisy_options_line(daisy_built_list());
    return @[@"Launch Options", @[line, list.reset], [NSString stringWithFormat:
        @"Used the next time you press Play. Put quotes around an option with spaces. %@", built.length ?
        [@"Reset goes back to the build’s own: " stringByAppendingString:built] : @"The build has none of its own."]];
}
- (void)showReset {
    UITableViewCell *cell = _reset;
    BOOL own = daisy_own_options() != nil;
    UIListContentConfiguration *text = (UIListContentConfiguration *)cell.contentConfiguration;
    text.textProperties.color = own ? UIColor.tintColor : UIColor.tertiaryLabelColor;
    cell.contentConfiguration = text;
    cell.userInteractionEnabled = own;
    cell.selectionStyle = own ? UITableViewCellSelectionStyleDefault : UITableViewCellSelectionStyleNone;
    cell.accessibilityTraits = UIAccessibilityTraitButton | (own ? 0 : UIAccessibilityTraitNotEnabled);
}
- (void)optionsChanged { daisy_keep_options(_options.text); [self showReset]; }
- (void)resetOptions {
    [_options resignFirstResponder];
    daisy_keep_options(nil);
    _options.text = daisy_options_line(daisy_built_list());
    [self showReset];
}
- (BOOL)textFieldShouldReturn:(UITextField *)field { [field resignFirstResponder]; return NO; }
- (BOOL)textField:(UITextField *)field shouldChangeCharactersInRange:(NSRange)range replacementString:(NSString *)text {
    return !text.length || field.text.length - range.length + text.length <= daisyOptionsLongest;
}

- (DaisySettings *)settings {
    DaisySettings *list = [[DaisySettings alloc] initWithStyle:UITableViewStyleInsetGrouped];
    list.title = @"Settings";
    NSMutableArray *groups = [NSMutableArray array];
    if (daisy_launch_home) {                         // one of many games: the way back to them comes first
        UITableViewCell *(^does)(NSString *, NSString *) = ^(NSString *name, NSString *icon) {
            UITableViewCell *cell = [self row:name with:nil];
            UIListContentConfiguration *item = (UIListContentConfiguration *)cell.contentConfiguration;
            item.image = [UIImage systemImageNamed:icon];
            item.textProperties.color = UIColor.tintColor;
            cell.contentConfiguration = item;
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessibilityTraits = UIAccessibilityTraitButton;
            return cell;
        };
        list.home = does(@"Back to Library", @"square.grid.2x2.fill");
        NSMutableArray *rows = [NSMutableArray arrayWithObject:list.home];
        if (!self.hidden) [rows insertObject:list.resume = does(@"Resume Game", @"play.fill") atIndex:0];
        __weak typeof(self) weak = self;
        list.leave = ^(BOOL home) { [weak closeSettings:home ? daisy_launch_home : nil]; };
        [groups addObject:@[[NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"] ?: @"Game", rows,
            self.hidden ? @"" : @"The game waits where it is while you are in the library. With a controller, hold View and Menu together to open this."]];
    }
    if (self.hidden && daisy_built_options()) [groups addObject:[self optionsFor:list]];
    if (_pad) {
        NSMutableArray *rows = [NSMutableArray arrayWithArray:@[[self row:@"Show" with:_mode], [self row:@"Floating Sticks" with:_float],
            [self opacityRow], [self row:@"Haptics" with:_haptics]]];
        if (!self.hidden) {                          // not in the launcher: the pad comes with the game
            list.layout = [self row:@"Edit Layout…" with:nil];
            UIListContentConfiguration *item = (UIListContentConfiguration *)list.layout.contentConfiguration;
            item.textProperties.color = UIColor.tintColor;
            item.image = [UIImage systemImageNamed:@"hand.draw"];
            list.layout.contentConfiguration = item;
            list.layout.selectionStyle = UITableViewCellSelectionStyleDefault;
            list.layout.accessibilityTraits = UIAccessibilityTraitButton;
            [rows addObject:list.layout];
            __weak typeof(self) weak = self;
            list.edit = ^{ [weak editLayout]; };
        }
        NSString *show = @"Auto fades the controls 10 seconds after your last touch. Minimal keeps the D-pad and A, B, X and Y, and shows the rest as you press it. ";
        [groups addObject:@[@"Controller", rows, [show stringByAppendingString:_touchKeys ?
            @"A floating stick starts where your thumb lands. Left stick moves with WASD. D-pad sends arrows. Menu confirms (Enter), B goes back (Esc). A sends Space, X and Y click left and right. LB holds Shift, RB holds Space. Triggers hold S and W. Right stick uses the number pad." :
            @"Floating sticks start where your thumb lands, on that side of the screen. Double-tap a stick for L3 or R3."]]];
    }
#ifdef DAISY_MODS
    if (daisy_mod_root()) {
        list.mods = [UITableViewCell new];
        UIListContentConfiguration *item = list.mods.defaultContentConfiguration;
        item.image = [UIImage systemImageNamed:@"shippingbox"];
        item.text = @"Manage Mods";
        list.mods.contentConfiguration = item;
        list.mods.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        [groups addObject:@[@"Mods", @[list.mods], @""]];
    }
#endif
    NSString *even = @"Frame rate Auto holds the highest rate that stays even, which looks smoother and keeps the device cooler.";
    if (daisy_lines_used()) [groups addObject:@[@"Picture", @[[self row:@"Frame Rate" with:_rate], [self row:@"Resolution" with:_lines]],
        [even stringByAppendingString:@" Resolution Auto lowers the resolution when the graphics chip can't keep up and raises it when there is room. The game may pause briefly when it changes. Some games keep the resolution they started with and take a new one the next time they start."]]];
    else [groups addObject:@[@"Picture", @[[self row:@"Frame Rate" with:_rate]], even]];
    [groups addObject:@[@"Performance", @[[self row:@"FPS Counter" with:_counter], [self row:@"Performance Details" with:_stats],
        [self row:@"Metal HUD" with:_metal]],
        @"Details show what limits the frame rate. The Metal HUD is Apple's own and covers what the graphics chip does."]];
    NSMutableArray *rests = [NSMutableArray array];
    if (_rest) [rests addObject:[self row:@"Rest Between Frames" with:_rest]];
    if (_spin) [rests addObject:[self row:@"Rest Waiting Threads" with:_spin]];
    if (rests.count) [groups addObject:@[@"Cooling", rests,
        @"Resting lets the processor cool down while the game waits. Turn one off if the game feels less smooth."]];
    NSMutableArray *logs = [NSMutableArray arrayWithObject:[self row:@"Input Log" with:_debug]];
#ifdef DAISY_IOS_DIAGNOSTICS
    UITableViewCell *share = [self row:@"Share Logs…" with:nil];
    UIListContentConfiguration *text = (UIListContentConfiguration *)share.contentConfiguration;
    text.textProperties.color = UIColor.tintColor;
    text.image = [UIImage systemImageNamed:@"square.and.arrow.up"];
    share.contentConfiguration = text;
    share.selectionStyle = UITableViewCellSelectionStyleDefault;
    share.accessibilityTraits = UIAccessibilityTraitButton;
    [logs addObject:share];
    list.share = share;
#endif
    [groups addObject:@[@"Diagnostics", logs, _touchKeys ? @"The input log shows keys and mouse buttons sent by the touch controls." : @"The input log shows what the game reads from the controller."]];
    list.groups = groups;
    list.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
        target:self action:@selector(closeSettings)];
    return list;
}

- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    // A Mac has no touch screen, so the controls start hidden there.
    [NSUserDefaults.standardUserDefaults registerDefaults:@{showKey:@(!TARGET_OS_MACCATALYST),autoKey:@YES,opacityKey:@.84,floatKey:@YES,hapticKey:@YES,restKey:@YES,spinKey:@YES}];
    _touchKeys = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"DaisyTouchInput"] isEqual:@"keyboard"];
    _menuEscape = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"DaisyMenuEscape"] boolValue];
    _pad = _touchKeys;
    _chosen = -1;
    [self loadLayout];
    _controls = [UIView new];
    [self addSubview:_controls];
    for (int i=0; i<Count; i++) {
        DaisyKey *key = [DaisyKey new];
        key.part = i;
        key.multipleTouchEnabled = i <= Right;
        key.opaque = NO;
        key.backgroundColor = UIColor.clearColor;
        key.contentMode = UIViewContentModeRedraw;
        key.accessibilityLabel = names[i];
        key.isAccessibilityElement = YES;
        key.accessibilityTraits = UIAccessibilityTraitButton;
        [key addTarget:self action:@selector(input:) forControlEvents:UIControlEventValueChanged];
        [key addTarget:self action:@selector(cancel:) forControlEvents:UIControlEventTouchCancel];
        [_controls addSubview:key];
        _keys[i] = key;
    }
    _gear = [self button:@"gearshape.fill" label:@"Controller settings" action:@selector(menu)];
    _type = [self button:@"keyboard" label:@"Keyboard" action:@selector(typing)];
    _keyboard = [DaisyKeyboard new];
    [self addSubview:_keyboard];
    __weak typeof(self) weak = self;
    _keyboard.changed = ^{ [weak typingChanged]; };
    _status = [UILabel new];
    _status.font = [UIFont monospacedSystemFontOfSize:11 weight:UIFontWeightMedium];
    _status.layer.cornerRadius = 9;
    _status.clipsToBounds = YES;
    _status.backgroundColor = ink(0x071018,.86);
    _status.textColor = accent();
    _status.textAlignment = NSTextAlignmentCenter;
    _status.numberOfLines = 2;
    [self addSubview:_status];
    _fps = [UILabel new];
    _fps.font = [UIFont monospacedDigitSystemFontOfSize:12 weight:UIFontWeightSemibold];
    _fps.layer.cornerRadius = 11;
    _fps.clipsToBounds = YES;
    _fps.backgroundColor = ink(0x071018,.72);
    _fps.textAlignment = NSTextAlignmentCenter;
    [self addSubview:_fps];
    _details = [DaisyStats new];
    [self addSubview:_details];
    [self buildSettings];
    self.hidden = YES;
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:self selector:@selector(activate) name:ready object:nil];
    [nc addObserver:self selector:@selector(appear) name:@"DaisyFirstFrame" object:nil];
    [nc addObserver:self selector:@selector(reset) name:UIApplicationWillResignActiveNotification object:nil];
    [nc addObserver:self selector:@selector(reset) name:UISceneWillDeactivateNotification object:nil];
    [nc addObserver:_keyboard selector:@selector(letGo) name:UIApplicationWillResignActiveNotification object:nil];
    [nc addObserver:self selector:@selector(field:) name:@"DaisyTextField" object:nil];
    [nc addObserver:self selector:@selector(padConnected) name:@"GCControllerDidConnectNotification" object:nil];
    [nc addObserver:self selector:@selector(settingsKey) name:@"DaisyOpenSettings" object:nil];
    [nc addObserver:self selector:@selector(wake) name:@"DaisyMouseFreed" object:nil];
    [nc addObserver:self selector:@selector(keyboardMoved:) name:UIKeyboardWillChangeFrameNotification object:nil];
    return self;
}

- (void)activate {
    _pad = YES;
    _safe = CGRectNull;              // the keyboard button makes room for Menu
    [self setNeedsLayout];
    [self appear];
}
// A game that never reads a controller still gets the settings and the numbers.
- (void)appear {
    self.hidden = NO;
    _controls.hidden = !_pad;
    [self changed];
    [self wake];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGRect area = UIEdgeInsetsInsetRect(self.bounds, self.safeAreaInsets);
    if (CGRectEqualToRect(_safe, area)) return;
    _safe = area;
    [self reset];
    _controls.frame = self.bounds;
    CGFloat w=area.size.width, h=area.size.height;
    CGFloat left=CGRectGetMinX(area), right=CGRectGetMaxX(area), center=CGRectGetMidX(area);
    CGFloat top=CGRectGetMinY(area)+30, bottom=CGRectGetMaxY(area)-10;
    CGFloat scale=MIN(1.15,MAX(.8,MIN(w/820,h/435)));
    BOOL narrow = _narrow = w < 580;
    CGFloat reach = 92*scale, inner = narrow ? reach : 213*scale;
    CGFloat upper = bottom - (narrow ? 224 : 162)*scale;
    CGFloat lower = bottom - 65*scale;
    CGFloat size = 123*scale, face = MAX(44,53*scale), step = face*.82;
    _keys[Left].frame = box(left+reach,upper,size,size);
    _keys[Cross].frame = box(left+inner,lower,size,size);
    _keys[Right].frame = box(right-inner,lower,size,size);
    CGFloat fx=right-reach;
    _keys[AKey].frame = box(fx,upper+step,face,face);
    _keys[BKey].frame = box(fx+step,upper,face,face);
    _keys[XKey].frame = box(fx-step,upper,face,face);
    _keys[YKey].frame = box(fx,upper-step,face,face);
    CGFloat row = narrow ? top+58 : top;
    CGFloat width = MAX(56,73*scale);
    for (int i=0;i<2;i++) {
        CGFloat dist=10+width/2+i*(width+2);
        _keys[LT+i].frame = box(left+dist,row,width,49);
        _keys[RT-i].frame = box(right-dist,row,width,49);
    }
    _keys[Back].frame = box(center-54,top,54,46);
    _keys[Start].frame = box(center+54,top,54,46);
    _zoneTop = narrow ? CGRectGetMidY(area) : row+30;
    for (int i=0; i<Count; i++) {
        _keys[i].home = _keys[i].center;
        _keys[i].usual = _keys[i].bounds.size;
        if (i <= Cross || i >= LT) _usual[piece_of(i)] = _keys[i].center;
    }
    _usual[Faces] = CGPointMake(fx,upper);
    for (int i=0; i<Pieces; i++) [self place:i];
    [self present];
    _gear.frame = box(center,top,44,44);
    _type.frame = box(center+(_pad ? 108 : 52),top,44,44);
    _status.frame = box(center,row+52,MIN(340,w),41);
    _fps.frame = box(center-116,top,62,22);
    [self placeDetails];
    if (_editing) { [self placeEditor]; [self choose:-1]; }
}

// Puts a piece where the player wants it, inside the screen whatever its size.
- (void)place:(int)piece {
    Place p = _places[_narrow][piece];
    CGFloat size = p.size ?: 1;
    CGPoint usual = _usual[piece];
    CGPoint to = p.moved ? CGPointMake(_safe.origin.x+p.x*_safe.size.width,_safe.origin.y+p.y*_safe.size.height) : usual;
    CGRect all = CGRectNull;
    CGPoint offset[Count];
    for (int i=0; i<Count; i++) if (piece_of(i) == piece) {
        // A key's place in its piece. Only A, B, X and Y have one.
        CGFloat step = _keys[AKey].usual.width*.82;
        offset[i] = piece != Faces ? CGPointZero : CGPointMake(i == BKey ? step : i == XKey ? -step : 0, i == AKey ? step : i == YKey ? -step : 0);
        CGSize s = _keys[i].usual;
        all = CGRectUnion(all,box(offset[i].x*size,offset[i].y*size,s.width*size,s.height*size));
    }
    CGRect room = CGRectInset(_safe,2,2);
    if (p.moved || size != 1) {
        to.x = MIN(MAX(to.x,CGRectGetMinX(room)-CGRectGetMinX(all)),CGRectGetMaxX(room)-CGRectGetMaxX(all));
        to.y = MIN(MAX(to.y,CGRectGetMinY(room)-CGRectGetMinY(all)),CGRectGetMaxY(room)-CGRectGetMaxY(all));
    }
    for (int i=0; i<Count; i++) if (piece_of(i) == piece) {
        DaisyKey *key = _keys[i];
        key.bounds = CGRectMake(0,0,key.usual.width*size,key.usual.height*size);
        key.center = key.home = CGPointMake(to.x+offset[i].x*size,to.y+offset[i].y*size);
        key.hidden = p.hidden && !_editing;
    }
    if (piece == _chosen) [self outline];
}
- (void)loadLayout {
    memset(_places,0,sizeof _places);
    NSDictionary *saved = [NSUserDefaults.standardUserDefaults dictionaryForKey:layoutKey];
    for (int n=0; n<2; n++) {
        NSDictionary *layout = saved[n ? @"narrow" : @"wide"];
        if (![layout isKindOfClass:NSDictionary.class]) continue;
        for (int i=0; i<Pieces; i++) {
            NSDictionary *p = layout[pieces[i]];
            if (![p isKindOfClass:NSDictionary.class]) continue;
            double size = [p[@"size"] doubleValue];
            _places[n][i] = (Place){[p[@"x"] doubleValue],[p[@"y"] doubleValue],size ? MIN(MAX(size,smallest),largest) : 1,p[@"x"] && p[@"y"],[p[@"hidden"] boolValue]};
        }
    }
}
- (void)saveLayout {
    NSMutableDictionary *saved = [NSMutableDictionary dictionary];
    for (int n=0; n<2; n++) {
        NSMutableDictionary *layout = [NSMutableDictionary dictionary];
        for (int i=0; i<Pieces; i++) {
            Place p = _places[n][i];
            NSMutableDictionary *d = [NSMutableDictionary dictionary];
            if (p.moved) { d[@"x"] = @(p.x); d[@"y"] = @(p.y); }
            if (p.size && p.size != 1) d[@"size"] = @(p.size);
            if (p.hidden) d[@"hidden"] = @YES;
            if (d.count) layout[pieces[i]] = d;
        }
        if (layout.count) saved[n ? @"narrow" : @"wide"] = layout;
    }
    if (saved.count) [NSUserDefaults.standardUserDefaults setObject:saved forKey:layoutKey];
    else [NSUserDefaults.standardUserDefaults removeObjectForKey:layoutKey];
}

- (void)placeDetails {           // under the settings button, or under the input log while that shows
    CGFloat top = _debug.on ? CGRectGetMaxY(_status.frame)+4 : CGRectGetMinY(_status.frame)-2;
    _details.frame = CGRectMake(_status.center.x-134,top,268,100);
}
// DirectInput games can poll held keys or consume buffered transitions. Merge sources
// before sending edges, so a trigger and a stick can hold the same key independently.
- (void)sendKeys:(xpad)p {
    static const uint8_t vk[] = {0x26,0x28,0x25,0x27,13,9,0x65,0x60,16,32,0,0,32,27,1,2};
    BOOL held[256] = {0}, previous[256] = {0};
    for (int i=0; i<2; i++) {
        xpad t = i ? p : _sent;
        BOOL *keys = i ? held : previous;
        for (int j=0; j<16; j++) if (vk[j] && (t.b & (1u<<j))) keys[vk[j]] = YES;
        keys['W'] = t.ly > 10000 || t.rt;
        keys['S'] = t.ly < -10000 || t.lt;
        keys['A'] = t.lx < -10000;
        keys['D'] = t.lx > 10000;
        keys[0x68] = t.ry > 10000;
        keys[0x62] = t.ry < -10000;
        keys[0x64] = t.rx < -10000;
        keys[0x66] = t.rx > 10000;
    }
    _sent = p;
    for (int down=0; down<=1; down++) for (int key=1; key<256; key++) {
        if (previous[key] == held[key] || held[key] != down) continue;
        daisy_key(key, down, 0);
        if (_debug.on) fprintf(stderr, "DAISY touch VK %02x %s\n", key, down ? "down" : "up");
    }
}
- (void)reset {
    _menuDown = NO;
    if (_touchKeys) [self sendKeys:(xpad){0}];
    for (int i=0; i<Count; i++) {
        [_keys[i] releaseKey];
        [_keys[i].layer removeAllAnimations];
        _keys[i].center = _keys[i].home;
        _keys[i].lastTap = 0;
        _keys[i].flash = NO;
    }
    os_unfair_lock_lock(&padLock);
    touch_reset(&state);
    os_unfair_lock_unlock(&padLock);
}

- (void)updateStatus {
    os_unfair_lock_lock(&padLock);
    TouchState s = state;
    xpad p = recent;
    double age = CACurrentMediaTime() - recentTime;
    os_unfair_lock_unlock(&padLock);
    if (_touchKeys) {
        _status.text = [NSString stringWithFormat:@"Keyboard + mouse  ·  %04x\nL %6d %6d     R %6d %6d",
                        _sent.b, _sent.lx, _sent.ly, _sent.rx, _sent.ry];
        return;
    }
    NSString *last = @"Ready";
    if (age < 2) {
        NSArray *labels = @[@"↑",@"↓",@"←",@"→",@"Menu",@"View",@"L3",@"R3",@"LB",@"RB",
                            @"Guide",@"",@"A",@"B",@"X",@"Y",@"LT",@"RT"];
        NSMutableArray *pressed = [NSMutableArray array];
        for (int i=0; i<18; i++) if (touch_bits(p) & (1u<<i)) [pressed addObject:labels[i]];
        if (p.lx || p.ly) [pressed addObject:@"LS"];
        if (p.rx || p.ry) [pressed addObject:@"RS"];
        last = [pressed componentsJoinedByString:@" + "];
    }
    _status.text = [NSString stringWithFormat:@"P1  ·  %llu reads   #%u   %@\nL %6d %6d     R %6d %6d",
                    s.reads,s.packet,last,s.last.lx,s.last.ly,s.last.rx,s.last.ry];
}
- (void)updateFPS {
    uint64_t frames = daisy_frames();
    double now = CACurrentMediaTime(), rate = _framesTime ? (frames-_framesBefore)/(now-_framesTime) : 0;
    _framesBefore = frames; _framesTime = now;
    _fps.text = frames ? [NSString stringWithFormat:@"%.0f fps",rate] : @"– fps";   // not every renderer counts
    if (_stats.on) {
        daisy_perf_stats stats;
        daisy_perf_read(&stats);
        [_details show:&stats];
    }
    _fps.textColor = rate >= 27 ? accent() : rate >= 18 ? ink(0xffd463,1) : ink(0xff807d,1);
}
- (void)changed {
    NSUserDefaults *prefs = NSUserDefaults.standardUserDefaults;
    [prefs setInteger:_mode.selectedSegmentIndex forKey:modeKey];
    [prefs setBool:_float.on forKey:floatKey];
    [prefs setBool:_debug.on forKey:traceKey];
    [prefs setBool:_counter.on forKey:fpsKey];
    [prefs setBool:_haptics.on forKey:hapticKey];
    haptics = _haptics.on;
    if (_rest) { [prefs setBool:_rest.on forKey:restKey]; pe2_clock_rest(_rest.on); }
    if (_spin) { [prefs setBool:_spin.on forKey:spinKey]; pe2_spin_rest(_spin.on); }
    int lines = lineChoices[MAX(0, _lines.selectedSegmentIndex)];
    [daisy_game_defaults() setInteger:lines forKey:linesKey];
    CGSize points = self.bounds.size;
    CGFloat most = MIN(points.width, points.height) * UIScreen.mainScreen.scale;
    if (most > 0) daisy_set_lines(lines, (int)most);
    int rate = rateChoices[MAX(0, _rate.selectedSegmentIndex)];
    [daisy_game_defaults() setInteger:rate forKey:rateKey];
    daisy_set_rate(rate);
    [prefs setBool:_stats.on forKey:statsKey];
    [prefs setBool:_metal.on forKey:metalKey];
    daisy_metal_hud(_metal.on);
    [prefs setFloat:_opacity.value forKey:opacityKey];
    _opacity.enabled = _mode.selectedSegmentIndex != Hidden;
    _float.enabled = _mode.selectedSegmentIndex != Hidden;
    // In keyboard mode the right stick is the number pad, and a drag there turns the view as the mouse.
    _keys[Left].floats = _float.on;
    _keys[Right].floats = _float.on && !_touchKeys;
    _percent.text = [NSString stringWithFormat:@"%.0f%%",_opacity.value*100];
    [self present];
    if (!_dim && !_editing) _gear.alpha = _type.alpha = [self buttons];
    os_unfair_lock_lock(&padLock);
    logging = _debug.on;
    if (!logging) recentTime = 0;
    os_unfair_lock_unlock(&padLock);
    _status.hidden = !_debug.on;
    _fps.hidden = !_counter.on;
    _details.hidden = !_stats.on;
    [self placeDetails];
    BOOL numbers = _counter.on || _stats.on;
    if (numbers && !_fpsTimer) {
        _framesTime = 0;
        [self updateFPS];
        __weak typeof(self) weak = self;
        _fpsTimer = [NSTimer scheduledTimerWithTimeInterval:.5 repeats:YES block:^(NSTimer *t) { [weak updateFPS]; }];
    } else if (!numbers) {
        [_fpsTimer invalidate]; _fpsTimer = nil;
    }
    if (_debug.on && !_timer) {
        __weak typeof(self) weak = self;
        _timer = [NSTimer scheduledTimerWithTimeInterval:.15 repeats:YES block:^(NSTimer *t) {
            [weak updateStatus];
        }];
    } else if (!_debug.on) {
        [_timer invalidate]; _timer = nil;
    }
}
- (void)modeChanged {
    [self changed];
    if (_mode.selectedSegmentIndex == Touched) [self preview:4];         // behind the sheet too, to see what it does
}
- (void)present {
    PadMode mode = _mode.selectedSegmentIndex;
    _controls.alpha = !_editing && (mode == Hidden || _asleep) ? 0 : 1;
    for (int i=0; i<Count; i++) {
        BOOL hidden = _places[_narrow][piece_of(i)].hidden;
        _keys[i].hidden = hidden && !_editing;
        _keys[i].alpha = _editing ? (hidden ? .3 : 1) : [self shows:_keys[i]];
    }
}
// How much of a control is seen. Each has its own opacity, so that a pressed button can stand out of a faint pad, and
// a stick that floats onto the D-pad or A, B, X and Y stays under them.
- (CGFloat)shows:(DaisyKey *)key {
    CGFloat opacity = _opacity.value;
    if (key.down && key.part > Right) return MAX(opacity,.5);
    BOOL stays = key.part >= Cross && key.part <= YKey;      // a thumb looking for the stick has to see these
    return _mode.selectedSegmentIndex == Touched && !stays && !key.down && !_previewing ? 0 : opacity;
}
// Shows controls that are only seen when pressed for a moment, so the player knows where they are.
- (void)preview:(double)seconds {
    int turn = ++_preview;
    _previewing = YES;
    [self present];
    __weak typeof(self) weak = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds*NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        typeof(self) me = weak;
        if (!me || me->_preview != turn) return;
        me->_previewing = NO;
        [UIView animateWithDuration:.4 animations:^{ [me present]; }];
    });
}
// After a touch: what is up fades if it should, and a stick that floated goes home.
- (void)settle:(DaisyKey *)key {
    if (_editing) return;
    CGFloat shows = [self shows:key];
    if (key.down) { if (key.alpha != shows) { [key.layer removeAnimationForKey:@"opacity"]; key.alpha = shows; } return; }
    BOOL fades = shows == 0;
    BOOL away = key.part <= Right && !CGPointEqualToPoint(key.center,key.home);
    if (key.alpha != shows)
        [UIView animateWithDuration:.3 delay:.08 options:UIViewAnimationOptionAllowUserInteraction | UIViewAnimationOptionBeginFromCurrentState
                         animations:^{ key.alpha = shows; } completion:^(BOOL done) { if (fades && !key.down) key.center = key.home; }];
    if (away && !fades)
        [UIView animateWithDuration:.18 delay:0 options:UIViewAnimationOptionAllowUserInteraction | UIViewAnimationOptionBeginFromCurrentState
                         animations:^{ key.center = key.home; } completion:nil];
}
- (void)dealloc { [_timer invalidate]; [_fpsTimer invalidate]; }

- (void)typing {
    _offered = NO;
    if (_keyboard.isFirstResponder) [_keyboard resignFirstResponder]; else [_keyboard becomeFirstResponder];
}
- (void)typingChanged {
    BOOL open = _keyboard.isFirstResponder;
    _type.tintColor = open ? accent() : UIColor.whiteColor;
    _type.accessibilityValue = open ? @"Open" : nil;
    if (!open) _offered = NO;
    [self cover:open || _open];
}
- (void)cover:(BOOL)on {
    if (covered == on) return;
    covered = on;
    [NSNotificationCenter.defaultCenter postNotificationName:@"DaisyCovered" object:nil];
}
// A text field of the program's took or lost the focus. After a tap the keyboard comes by itself, as in any app.
- (void)field:(NSNotification *)note {
    BOOL on = [note.object boolValue];
    if (on && !_open && !_keyboard.isFirstResponder) {
        if (CACurrentMediaTime()-_touchedTime < 1) _offered = [_keyboard becomeFirstResponder];
        else { [self wake]; _type.tintColor = accent(); }
    } else if (!on) {
        if (_offered) [_keyboard resignFirstResponder];
        else if (!_keyboard.isFirstResponder) _type.tintColor = UIColor.whiteColor;
    }
}
// The picture slides up when the keyboard would cover what was tapped last. It keeps its size, and so the game's resolution.
- (void)keyboardMoved:(NSNotification *)note {
    UIView *view = self.window.rootViewController.view;
    if (!view) return;
    CGRect to = [self convertRect:[note.userInfo[UIKeyboardFrameEndUserInfoKey] CGRectValue] fromCoordinateSpace:self.window.screen.coordinateSpace];
    CGFloat edge = _keyboard.isFirstResponder && CGRectGetMaxY(to) >= CGRectGetMaxY(self.bounds)-1 ? CGRectGetMinY(to) : CGRectGetMaxY(self.bounds);
    CGFloat up = daisy_slide(_touched.y,edge,self.bounds.size.height);
    CGRect bounds = view.bounds;
    if (bounds.origin.y == up) return;
    bounds.origin.y = up;
    [UIView animateWithDuration:[note.userInfo[UIKeyboardAnimationDurationUserInfoKey] doubleValue] animations:^{ view.bounds = bounds; }];
}

- (void)menu { [self settingsOver:self.window.rootViewController]; }
- (void)settingsKey { if (_open) [self closeSettings]; else if (!_editing) [self menu]; }     // Command and comma
- (void)settingsOver:(UIViewController *)root {
    [_keyboard resignFirstResponder];
    if (!root || root.presentedViewController) return;
    [self reset];
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    [self changed];
    _open = YES;
    [self cover:YES];
    _over = root;
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:[self settings]];
    if (daisy_launch_home && !self.hidden) {             // it is this game's menu in the library: the game waits meanwhile
        nav.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
        nav.viewControllers.firstObject.view.backgroundColor = ink(0x15171c,1);   // a clear sheet over a bright game cannot be read
        _held = YES;
        daisy_hold(1);
    }
    nav.modalPresentationStyle = UIModalPresentationPageSheet;
    nav.preferredContentSize = CGSizeMake(480,560);
    UISheetPresentationController *sheet = nav.sheetPresentationController;
    sheet.detents = @[UISheetPresentationControllerDetent.mediumDetent, UISheetPresentationControllerDetent.largeDetent];
    sheet.prefersGrabberVisible = YES;
    sheet.prefersEdgeAttachedInCompactHeight = YES;           // a phone held sideways: a sheet, not a full screen
    sheet.widthFollowsPreferredContentSizeWhenEdgeAttached = YES;
    nav.presentationController.delegate = self;
    // The pad sits in the window beside the game's view, so it could cover the sheet or take its touches.
    self.userInteractionEnabled = NO;
    void (^raise)(void) = ^{
        UIView *over = nav.presentationController.containerView;
        while (over && over.superview != self.superview) over = over.superview;
        [over.superview bringSubviewToFront:over];
    };
    [root presentViewController:nav animated:YES completion:raise];
    raise();
}
- (void)closeSettings { [self closeSettings:nil]; }
- (void)closeSettings:(dispatch_block_t)then {
    [_over dismissViewControllerAnimated:YES completion:^{
        if (then) self->_held = NO;                       // it stays held in the library
        [self settingsClosed];
        if (then) then();
    }];
}
- (void)presentationControllerDidDismiss:(UIPresentationController *)controller { [self settingsClosed]; }
- (void)settingsClosed {
    _open = NO;
    if (_held) { _held = NO; daisy_hold(0); }
    self.userInteractionEnabled = YES;
    if (_editing) return;
    [self cover:NO];
    [self wake];
    if (_pad && _mode.selectedSegmentIndex == Touched) [self preview:2.5];
}
- (void)sleepPad {
    if (_open || _editing) return;
    for (int i=0; i<Count; i++) if (_keys[i].down) return;
    BOOL quiet = _pad && _mode.selectedSegmentIndex >= Touched;         // nothing on the picture: the two buttons almost too
    _asleep = _mode.selectedSegmentIndex != Touched;
    if (_asleep) [self reset];
    _dim = YES;
    [UIView animateWithDuration:.32 animations:^{
        [self present];
        self->_gear.alpha = self->_type.alpha = MIN(quiet ? .2 : .48,[self buttons]);
    }];
}
// The gear and the keyboard button are as faint as the pad, but never lost.
- (CGFloat)buttons { return _pad && _mode.selectedSegmentIndex != Hidden ? MAX(.2,_opacity.value) : 1; }
- (void)wake {
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    if (_editing) return;
    _asleep = _dim = NO;
    _gear.alpha = _type.alpha = [self buttons];
    [self present];
    if (!_pad || _mode.selectedSegmentIndex != Always)
        [self performSelector:@selector(sleepPad) withObject:nil afterDelay:10];
}
- (void)padConnected {               // a real controller: the drawn one leaves the picture
    if (_pad && _mode.selectedSegmentIndex == Fades) dispatch_async(dispatch_get_main_queue(), ^{ [self sleepPad]; });
}
// The nearest control a finger is on, or close to: a thumb is not precise. A stick in use has its thumb, so a button
// that it floated onto comes first.
- (DaisyKey *)keyAt:(CGPoint)point {
    DaisyKey *best = nil;
    CGFloat least = 0;
    for (int i=0; i<Count; i++) {
        CGFloat gap = [_keys[i] gap:point];
        if (_keys[i].hidden || gap > (i <= YKey ? 12 : 8) || (best && gap >= least && !(best.part <= Right && best.held))) continue;
        best = _keys[i]; least = gap;
    }
    return best;
}
// The stick that floats on this side of the screen. The middle and the top stay with the game.
- (DaisyKey *)stickAt:(CGPoint)point event:(UIEvent *)event {
    if (event.buttonMask) return nil;    // a mouse
    CGFloat middle = CGRectGetMidX(_safe), reach = _safe.size.width*.44;
    BOOL left = point.x < middle;
    if (point.y < _zoneTop || (left ? point.x > CGRectGetMinX(_safe)+reach : point.x < CGRectGetMaxX(_safe)-reach)) return nil;
    DaisyKey *best = nil;
    for (int i=Left; i<=Right; i++) {
        DaisyKey *key = _keys[i];
        if (!key.floats || key.hidden || (key.home.x < middle) != left) continue;
        if (!best || hypot(point.x-key.home.x,point.y-key.home.y) < hypot(point.x-best.home.x,point.y-best.home.y)) best = key;
    }
    return best.held && !(event && [best fresh:event.timestamp]) ? nil : best;     // a later finger there is the game's
}
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
    UIView *target = [super hitTest:point withEvent:event];
    if (_editing) {                  // the panel lies under the controls, which are dragged over it, but its buttons come first
        if (!_shade || _shade.hidden) return nil;
        return [_editor hitTest:[self convertPoint:point toView:_editor] withEvent:event] ?: self;
    }
    if (!self.userInteractionEnabled || self.hidden) return nil;
    BOOL ours = target == self || [target isDescendantOfView:_controls];
    if (target && !ours) return target;
    if (_pad && _mode.selectedSegmentIndex != Hidden && !_keyboard.isFirstResponder) {
        DaisyKey *key = _asleep ? nil : [self keyAt:point];     // faded buttons take nothing; a floating stick shows itself
        key = key ?: [self stickAt:point event:event];
        if (key) {
            if (key.part <= Right) [self touched:point event:event];
            return key;
        }
    }
    [self touched:point event:event];
    if (_pad && event.type == UIEventTypeTouches && !event.buttonMask) {
        double time = event.timestamp;       // once the game and the sticks have their fingers
        dispatch_async(dispatch_get_main_queue(), ^{ for (int i=Left; i<=Right; i++) [self->_keys[i] join:time]; });
    }
    // The gaps belong to the guest canvas, even on the first tap after a fade.
    // Defer revealing buttons until UIKit has assigned this touch to the canvas.
    if ((_asleep || _dim) && event.type == UIEventTypeTouches) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if ((self->_asleep || self->_dim) && !self->_open) [self wake];
        });
    }
    return nil;
}
- (void)touched:(CGPoint)point event:(UIEvent *)event {
    if (event.type != UIEventTypeTouches) return;
    _touched = CGPointMake(point.x,point.y+self.window.rootViewController.view.bounds.origin.y);
    _touchedTime = CACurrentMediaTime();
}

// ---- The layout editor: the game waits behind a shade, and every control can be dragged, resized or hidden.
- (void)editLayout {
    _editing = YES;                  // before the sheet is gone, so that the game stays covered
    [_over dismissViewControllerAnimated:YES completion:^{ [self settingsClosed]; [self startEditing]; }];
}
- (UIButton *)editorButton:(NSString *)title action:(SEL)action strong:(BOOL)strong {
    UIButtonConfiguration *look = strong ? UIButtonConfiguration.filledButtonConfiguration : UIButtonConfiguration.grayButtonConfiguration;
    look.title = title;
    look.buttonSize = UIButtonConfigurationSizeSmall;
    look.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    if (strong) { look.baseBackgroundColor = accent(); look.baseForegroundColor = ink(0x071018,1); }
    else look.baseForegroundColor = UIColor.whiteColor;
    UIButton *button = [UIButton buttonWithConfiguration:look primaryAction:nil];
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return button;
}
- (void)buildEditor {
    _shade = [UIView new];
    _shade.backgroundColor = ink(0x05090f,.62);
    _shade.userInteractionEnabled = NO;
    [self insertSubview:_shade atIndex:0];
    _editor = [[UIVisualEffectView alloc] initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThickMaterialDark]];
    _editor.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    _editor.layer.cornerRadius = 20;
    _editor.clipsToBounds = YES;
    [self insertSubview:_editor aboveSubview:_shade];
    _editorName = [UILabel new];
    _editorName.font = [UIFont systemFontOfSize:14 weight:UIFontWeightSemibold];
    _editorName.textColor = UIColor.whiteColor;
    _editorName.textAlignment = NSTextAlignmentCenter;
    _editorName.adjustsFontSizeToFitWidth = YES;
    _editorSize = [UISlider new];
    _editorSize.minimumValue = smallest; _editorSize.maximumValue = largest;
    _editorSize.minimumTrackTintColor = accent();
    _editorSize.accessibilityLabel = @"Size";
    _editorSize.minimumValueImage = [symbol(@"minus.magnifyingglass",13) imageWithTintColor:UIColor.whiteColor renderingMode:UIImageRenderingModeAlwaysOriginal];
    _editorSize.maximumValueImage = [symbol(@"plus.magnifyingglass",13) imageWithTintColor:UIColor.whiteColor renderingMode:UIImageRenderingModeAlwaysOriginal];
    [_editorSize addTarget:self action:@selector(resized) forControlEvents:UIControlEventValueChanged];
    _editorHide = [self editorButton:@"Hide" action:@selector(hidePiece) strong:NO];
    UIStackView *tools = [[UIStackView alloc] initWithArrangedSubviews:@[_editorSize,_editorHide]];
    tools.spacing = 12;
    [_editorHide.widthAnchor constraintEqualToConstant:68].active = YES;
    UIStackView *ends = [[UIStackView alloc] initWithArrangedSubviews:@[[self editorButton:@"Cancel" action:@selector(cancelEditing) strong:NO],
        [self editorButton:@"Reset" action:@selector(resetLayout) strong:NO], [self editorButton:@"Done" action:@selector(finishEditing) strong:YES]]];
    ends.spacing = 8;
    ends.distribution = UIStackViewDistributionFillEqually;
    UIStackView *rows = [[UIStackView alloc] initWithArrangedSubviews:@[_editorName,tools,ends]];
    rows.axis = UILayoutConstraintAxisVertical;
    rows.spacing = 8;
    rows.frame = CGRectMake(14,10,272,108);
    rows.distribution = UIStackViewDistributionFillEqually;
    [_editor.contentView addSubview:rows];
    _outline = [CAShapeLayer layer];
    _outline.fillColor = nil;
    _outline.strokeColor = accent().CGColor;
    _outline.lineWidth = 2;
    _outline.lineDashPattern = @[@6,@4];
    [_controls.layer addSublayer:_outline];
}
- (void)startEditing {
    [_keyboard resignFirstResponder];
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    _editing = YES;
    _asleep = NO;
    [self reset];
    [self cover:YES];
    if (!_editor) [self buildEditor];
    _shade.hidden = _editor.hidden = NO;
    _gear.alpha = _type.alpha = .4;  // they stay where they are, and on top of a control put there
    [self placeEditor];
    [self choose:-1];
    [self present];
}
- (void)placeEditor {
    _shade.frame = self.bounds;
    // Above or below, wherever it covers less of the controls: what is behind it can't be dragged.
    CGRect best = CGRectZero;
    CGFloat least = CGFLOAT_MAX;
    for (int n=0; n<3; n++) {
        CGFloat y = n == 0 ? CGRectGetMinY(_safe)+(_narrow ? 128 : 62) : n == 1 ? CGRectGetMaxY(_safe)-136 : CGRectGetMidY(_safe)-64;
        CGRect panel = CGRectMake(CGRectGetMidX(_safe)-150,y,300,128);
        CGFloat covered = 0;
        for (int i=0; i<Pieces; i++) {
            CGRect r = CGRectIntersection(panel,[self frameOf:i]);
            if (!CGRectIsNull(r)) covered += r.size.width*r.size.height;
        }
        if (covered < least) { best = panel; least = covered; }
    }
    _editor.frame = best;
}
- (void)choose:(int)piece {
    _chosen = piece;
    BOOL any = piece >= 0;
    Place p = any ? _places[_narrow][piece] : (Place){0};
    _editorName.text = any ? pieces[piece] : @"Drag to move. Tap to resize or hide.";
    _editorSize.enabled = _editorHide.enabled = any;
    _editorSize.value = p.size ?: 1;
    UIButtonConfiguration *look = _editorHide.configuration;
    look.title = p.hidden ? @"Show" : @"Hide";
    _editorHide.configuration = look;
    [self outline];
}
- (CGRect)frameOf:(int)piece {
    CGRect all = CGRectNull;
    for (int i=0; i<Count; i++) if (piece_of(i) == piece) all = CGRectUnion(all,box(_keys[i].center.x,_keys[i].center.y,_keys[i].bounds.size.width,_keys[i].bounds.size.height));
    return all;
}
- (void)outline {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    _outline.hidden = _chosen < 0 || !_editing;
    if (_chosen >= 0) _outline.path = [UIBezierPath bezierPathWithRoundedRect:CGRectInset([self frameOf:_chosen],-5,-5) cornerRadius:16].CGPath;
    [CATransaction commit];
}
- (void)resized {
    if (_chosen < 0) return;
    CGFloat size = _editorSize.value;
    if (fabs(size-1) < .04) size = 1;
    Place *p = &_places[_narrow][_chosen];
    if (size == 1 && p->size && p->size != 1) tap(.4);
    p->size = size;
    [self place:_chosen];
}
- (void)hidePiece {
    if (_chosen < 0) return;
    _places[_narrow][_chosen].hidden ^= YES;
    [self choose:_chosen];
    [self present];
}
- (void)resetLayout {
    memset(_places[_narrow],0,sizeof _places[_narrow]);
    [UIView animateWithDuration:.2 animations:^{ for (int i=0; i<Pieces; i++) [self place:i]; }];
    [self choose:-1];
    [self present];
}
- (void)cancelEditing { [self loadLayout]; [self endEditing]; }
- (void)finishEditing { [self saveLayout]; [self endEditing]; }
- (void)endEditing {
    _editing = NO;
    _chosen = -1;
    for (int i=0; i<Pieces; i++) [self place:i];
    [self outline];
    _shade.hidden = _editor.hidden = YES;
    [self cover:NO];
    [self wake];
    if (_mode.selectedSegmentIndex == Touched) [self preview:2.5];
}
- (void)grab:(CGPoint)at {
    int best = -1;
    CGFloat least = 16;
    for (int i=0; i<Pieces; i++) {
        CGRect r = [self frameOf:i];
        CGFloat gap = hypot(MAX(0,fabs(at.x-CGRectGetMidX(r))-r.size.width/2),MAX(0,fabs(at.y-CGRectGetMidY(r))-r.size.height/2));
        if (gap < least) { best = i; least = gap; }
    }
    [self choose:best];
    if (best < 0) return;
    CGRect r = [self frameOf:best];
    _grab = CGPointMake(CGRectGetMidX(r)-at.x,CGRectGetMidY(r)-at.y);
    tap(.5);
}
- (void)drag:(CGPoint)at {
    if (_chosen < 0 || _safe.size.width <= 0 || _safe.size.height <= 0) return;
    CGPoint to = CGPointMake(at.x+_grab.x,at.y+_grab.y), usual = _usual[_chosen];
    Place *p = &_places[_narrow][_chosen];
    BOOL home = hypot(to.x-usual.x,to.y-usual.y) < 10;           // it snaps back to its own place
    if (home && p->moved) tap(.6);
    p->moved = !home;
    p->x = (to.x-_safe.origin.x)/_safe.size.width;
    p->y = (to.y-_safe.origin.y)/_safe.size.height;
    [self place:_chosen];
}
- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_editing) [self grab:[touches.anyObject locationInView:self]]; else [super touchesBegan:touches withEvent:event];
}
- (void)dropped { [UIView animateWithDuration:.2 animations:^{ [self placeEditor]; }]; }
- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_editing) [self dropped]; else [super touchesEnded:touches withEvent:event];
}
- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_editing) [self dropped]; else [super touchesCancelled:touches withEvent:event];
}
- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    if (_editing) [self drag:[touches.anyObject locationInView:self]]; else [super touchesMoved:touches withEvent:event];
}
- (void)cancel:(DaisyKey *)key {
    os_unfair_lock_lock(&padLock);
    touch_reset(&state);
    os_unfair_lock_unlock(&padLock);
    [self input:key];
}
- (void)input:(DaisyKey *)key {
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    xpad p = {0};
    BOOL held = NO;
    for (int i=0; i<Count; i++) {
        held |= _keys[i].down;
        p.b |= _keys[i].bits;
    }
    p.lt = _keys[LT].down ? 255 : 0;
    p.rt = _keys[RT].down ? 255 : 0;
    int16_t x,y;
    touch_stick(_keys[Left].offset.x,_keys[Left].offset.y,&x,&y);
    p.lx=x; p.ly=y;
    touch_stick(_keys[Right].offset.x,_keys[Right].offset.y,&x,&y);
    p.rx=x; p.ry=y;
    if (_menuEscape) {
        BOOL down = (p.b & 16) != 0;
        if (down && !_menuDown) [_keyboard press:0x1b];
        _menuDown = down;
        p.b &= ~16;
    }
    if (_touchKeys) [self sendKeys:p];
    else {
        os_unfair_lock_lock(&padLock);
        touch_publish(&state,p,CACurrentMediaTime());
        os_unfair_lock_unlock(&padLock);
    }
    if (touch_bits(p) || p.lx || p.ly || p.rx || p.ry) played = CACurrentMediaTime();
    if (!held || _asleep) [self wake];
    for (int i=0; i<Count; i++) [self settle:_keys[i]];
}
@end

static __weak DaisyTouchPad *installed;
void daisy_touch_install(UIWindow *window) {
    [installed removeFromSuperview];                // another game was chosen before (ios/Library.m)
    DaisyTouchPad *pad = [[DaisyTouchPad alloc] initWithFrame:window.bounds];
    [window addSubview:pad];
    installed = pad;
}
void daisy_touch_settings(UIViewController *over) { [installed settingsOver:over]; }
