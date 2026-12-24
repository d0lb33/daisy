// UIKit owns the controls. Only the small value snapshot crosses to guest threads.
#import <UIKit/UIKit.h>
#import <os/lock.h>
#include <stdatomic.h>
#import "TouchController.h"
#import "TouchState.h"
#import "PerfMonitor.h"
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
__attribute__((weak)) int daisy_tap(UIWindow *from, CGPoint point) { (void)from; (void)point; return 0; }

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
@property(nonatomic) UIImageView *thumb;   // sticks: moved, not redrawn, while a finger drags
@end

// How far the thumb moves, and its size, as parts of the ring's radius. It may cross the rim, so it is a view of its
// own: drawn inside the ring's view it was cut off at the edge.
static const CGFloat travel = .56, thumbSize = .5;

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
// Round targets, a little larger than they look for the controls a thumb rests on. The corners stay with the game.
- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent *)event {
    CGFloat x = point.x-CGRectGetMidX(self.bounds), y = point.y-CGRectGetMidY(self.bounds);
    if (_part <= Cross) return hypot(x,y) <= self.bounds.size.width/2 + 12;
    if (_part <= YKey) return hypot(x,y) <= self.bounds.size.width*.57;
    return [super pointInside:point withEvent:event];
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
        UIImage *icon = symbol(_part == Start ? @"line.3.horizontal" : @"rectangle.on.rectangle", 15);
        [[icon imageWithTintColor:lit ? fill : light] drawAtPoint:CGPointMake(x-icon.size.width/2,y-icon.size.height/2)];
    } else {
        UIFont *font = [UIFont systemFontOfSize:face ? r*.91 : 15 weight:UIFontWeightHeavy];
        NSDictionary *attrs = @{NSFontAttributeName:font, NSForegroundColorAttributeName:lit ? fill : light};
        CGSize size = [names[_part] sizeWithAttributes:attrs];
        [names[_part] drawAtPoint:CGPointMake(x-size.width/2,y-size.height/2) withAttributes:attrs];
    }
}

- (void)track:(UITouch *)touch {
    CGPoint pt = [touch locationInView:self];
    CGFloat r = self.bounds.size.width/2 - 5;
    double x = (pt.x-CGRectGetMidX(self.bounds))/r, y = (pt.y-CGRectGetMidY(self.bounds))/r;
    double length = hypot(x,y);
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
    _down = YES;
    _bits = _part <= Right && touch.timestamp-_lastTap > .3 ? 0 : masks[_part];
    _lastTap = touch.timestamp;
    _start = [touch locationInView:self];
    _moved = NO;
    if (_part > Cross) {
        _flash = YES;
        double time = _lastTap;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100*NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (self.lastTap == time) { self.flash = NO; [self setNeedsDisplay]; }
        });
    }
    if (_part > Cross || _bits) tap(.7);       // a button, or a stick's L3 or R3
    [self setNeedsDisplay];
    [self drawThumb];
    [self track:touch];
    [self press:YES];
    return YES;
}
- (BOOL)continueTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
    CGPoint at = [touch locationInView:self];
    if (hypot(at.x-_start.x,at.y-_start.y) > FINGER_SLOP) _moved = YES;
    if (_down && _part <= Cross) [self track:touch];
    return _down;
}
- (void)press:(BOOL)in {
    if (_part <= Cross) return;
    [UIView animateWithDuration:in ? .05 : .16 delay:0
                        options:UIViewAnimationOptionAllowUserInteraction | UIViewAnimationOptionBeginFromCurrentState
                     animations:^{ self.transform = in ? CGAffineTransformMakeScale(.92,.92) : CGAffineTransformIdentity; } completion:nil];
}
- (void)releaseKey {
    BOOL was = _down;
    _down = NO; _bits = 0; _offset = CGPointZero;
    [self setNeedsDisplay];
    if (!was) return;
    [self press:NO];
    [self drawThumb];
}
// A stick does nothing with a short, still tap, and often covers a menu. The game gets it, once it can't become L3 or R3.
- (void)passTap:(UITouch *)touch {
    CGPoint at = [touch locationInView:self];
    if (_part > Right || _bits || _moved || touch.timestamp-_lastTap > .25) return;
    UIWindow *window = self.window;
    CGPoint point = [self convertPoint:at toView:window];
    double time = _lastTap;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 300*NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        if (self.lastTap == time) daisy_tap(window, point);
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
    *const statsKey = @"DaisyPerfDetails", *const metalKey = @"DaisyMetalHUD";
static NSString *const linesKey = @"DaisyResolution";
static const int lineChoices[] = {0, 540, 720, 900, 1080};
static NSString *const rateKey = @"DaisyFrameRate";
static const int rateChoices[] = {0, 30, 40, 60};

// The runtime's own replace these where a game waiting on the clock (k32_core.c), or a thread waiting for another in a
// loop (arm64/spin.h), can be given rests.
__attribute__((weak)) int pe2_clock_rest(int on) { (void)on; return 0; }
__attribute__((weak)) int pe2_spin_rest(int on) { (void)on; return 0; }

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
    if (closed) { [self letGo]; if (_changed) _changed(); }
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
@interface DaisySettings : UITableViewController
@property NSArray<NSArray *> *groups;
@property UITableViewCell *share, *mods;
@end
@implementation DaisySettings
- (NSInteger)numberOfSectionsInTableView:(UITableView *)table { return self.groups.count; }
- (NSInteger)tableView:(UITableView *)table numberOfRowsInSection:(NSInteger)section { return [self.groups[section][1] count]; }
- (UITableViewCell *)tableView:(UITableView *)table cellForRowAtIndexPath:(NSIndexPath *)path { return self.groups[path.section][1][path.row]; }
- (NSString *)tableView:(UITableView *)table titleForHeaderInSection:(NSInteger)section { return self.groups[section][0]; }
- (NSString *)tableView:(UITableView *)table titleForFooterInSection:(NSInteger)section { return [self.groups[section][2] length] ? self.groups[section][2] : nil; }
- (void)tableView:(UITableView *)table didSelectRowAtIndexPath:(NSIndexPath *)path {
    [table deselectRowAtIndexPath:path animated:YES];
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

@interface DaisyTouchPad : UIView <UIAdaptivePresentationControllerDelegate>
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
    DaisyStats *_details;
    UISwitch *_show, *_autoHide, *_debug, *_counter, *_haptics, *_rest, *_spin, *_stats, *_metal;
    UISlider *_opacity;
    UISegmentedControl *_lines, *_rate;
    BOOL _asleep, _open, _pad, _touchKeys, _menuEscape, _menuDown;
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
    _show = [self toggle:showKey];
    _autoHide = [self toggle:autoKey];
    _haptics = [self toggle:hapticKey];
    _counter = [self toggle:fpsKey];
    _stats = [self toggle:statsKey];
    _metal = [self toggle:metalKey];
    _debug = [self toggle:traceKey];
    if (pe2_clock_rest([prefs boolForKey:restKey])) _rest = [self toggle:restKey];
    if (pe2_spin_rest([prefs boolForKey:spinKey])) _spin = [self toggle:spinKey];
    _lines = [[UISegmentedControl alloc] initWithItems:@[@"Auto", @"540", @"720", @"900", @"1080"]];
    _lines.selectedSegmentIndex = 0;
    for (int i = 1; i < 5; i++) if (lineChoices[i] == [prefs integerForKey:linesKey]) _lines.selectedSegmentIndex = i;
    [_lines addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    _rate = [[UISegmentedControl alloc] initWithItems:@[@"Auto", @"30", @"40", @"60"]];
    _rate.selectedSegmentIndex = 0;
    for (int i = 1; i < 4; i++) if (rateChoices[i] == [prefs integerForKey:rateKey]) _rate.selectedSegmentIndex = i;
    [_rate addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    _percent = [UILabel new];
    _percent.font = [UIFont monospacedDigitSystemFontOfSize:[UIFont preferredFontForTextStyle:UIFontTextStyleBody].pointSize weight:UIFontWeightRegular];
    _percent.textColor = UIColor.secondaryLabelColor;
    _percent.textAlignment = NSTextAlignmentRight;
    _opacity = [UISlider new];
    _opacity.accessibilityLabel = @"Controller opacity";
    _opacity.minimumValue = .25;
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

- (DaisySettings *)settings {
    DaisySettings *list = [[DaisySettings alloc] initWithStyle:UITableViewStyleInsetGrouped];
    list.title = @"Settings";
    NSMutableArray *groups = [NSMutableArray array];
    if (_pad) [groups addObject:@[@"Controller", @[[self row:@"Show Controls" with:_show], [self opacityRow],
        [self row:@"Auto-Hide" with:_autoHide], [self row:@"Haptics" with:_haptics]],
        _touchKeys ? @"Left stick moves with WASD. D-pad sends arrows. Menu confirms (Enter), B goes back (Esc). A sends Space, X and Y click left and right. LB holds Shift, RB holds Space. Triggers hold S and W. Right stick uses the number pad." :
        @"Auto-Hide fades the controls 10 seconds after your last touch. Double-tap a stick for L3 or R3."]];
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
        [even stringByAppendingString:@" Resolution Auto lowers the resolution when the graphics chip can't keep up and raises it when there is room. The game may pause briefly when it changes."]]];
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
    [NSUserDefaults.standardUserDefaults registerDefaults:@{showKey:@(!TARGET_OS_MACCATALYST),autoKey:@YES,opacityKey:@.84,hapticKey:@YES,restKey:@YES,spinKey:@YES}];
    _touchKeys = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"DaisyTouchInput"] isEqual:@"keyboard"];
    _menuEscape = [[NSBundle.mainBundle objectForInfoDictionaryKey:@"DaisyMenuEscape"] boolValue];
    _pad = _touchKeys;
    _controls = [UIView new];
    [self addSubview:_controls];
    for (int i=0; i<Count; i++) {
        DaisyKey *key = [DaisyKey new];
        key.part = i;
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
    BOOL narrow = w < 580;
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
    _gear.frame = box(center,top,44,44);
    _type.frame = box(center+(_pad ? 108 : 52),top,44,44);
    _status.frame = box(center,row+52,MIN(340,w),41);
    _fps.frame = box(center-116,top,62,22);
    [self placeDetails];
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
    [prefs setBool:_show.on forKey:showKey];
    [prefs setBool:_autoHide.on forKey:autoKey];
    [prefs setBool:_debug.on forKey:traceKey];
    [prefs setBool:_counter.on forKey:fpsKey];
    [prefs setBool:_haptics.on forKey:hapticKey];
    haptics = _haptics.on;
    if (_rest) { [prefs setBool:_rest.on forKey:restKey]; pe2_clock_rest(_rest.on); }
    if (_spin) { [prefs setBool:_spin.on forKey:spinKey]; pe2_spin_rest(_spin.on); }
    int lines = lineChoices[MAX(0, _lines.selectedSegmentIndex)];
    [prefs setInteger:lines forKey:linesKey];
    CGSize points = self.bounds.size;
    CGFloat most = MIN(points.width, points.height) * UIScreen.mainScreen.scale;
    if (most > 0) daisy_set_lines(lines, (int)most);
    int rate = rateChoices[MAX(0, _rate.selectedSegmentIndex)];
    [prefs setInteger:rate forKey:rateKey];
    daisy_set_rate(rate);
    [prefs setBool:_stats.on forKey:statsKey];
    [prefs setBool:_metal.on forKey:metalKey];
    daisy_metal_hud(_metal.on);
    [prefs setFloat:_opacity.value forKey:opacityKey];
    _autoHide.enabled = _opacity.enabled = _show.on;
    _percent.text = [NSString stringWithFormat:@"%.0f%%",_opacity.value*100];
    _controls.alpha = _show.on ? _opacity.value : 0;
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
- (void)closeSettings {
    [_over dismissViewControllerAnimated:YES completion:^{ [self settingsClosed]; }];
}
- (void)presentationControllerDidDismiss:(UIPresentationController *)controller { [self settingsClosed]; }
- (void)settingsClosed {
    _open = NO;
    [self cover:NO];
    self.userInteractionEnabled = YES;
    [self wake];
}
- (void)sleepPad {
    if (_open) return;
    for (int i=0; i<Count; i++) if (_keys[i].down) return;
    _asleep = YES;
    [self reset];
    [UIView animateWithDuration:.32 animations:^{
        self->_controls.alpha = 0;
        self->_gear.alpha = self->_type.alpha = .48;
    }];
}
- (void)wake {
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    _asleep = NO;
    _gear.alpha = _type.alpha = 1;
    _controls.alpha = _show.on ? _opacity.value : 0;
    if (!_pad || (_show.on && _autoHide.on))
        [self performSelector:@selector(sleepPad) withObject:nil afterDelay:10];
}
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
    UIView *target = [super hitTest:point withEvent:event];
    if (target != self && target != _controls) return target;
    if (event.type == UIEventTypeTouches) {
        _touched = CGPointMake(point.x,point.y+self.window.rootViewController.view.bounds.origin.y);
        _touchedTime = CACurrentMediaTime();
    }
    // The gaps belong to the guest canvas, even on the first tap after a fade.
    // Defer revealing buttons until UIKit has assigned this touch to the canvas.
    if (_asleep && event.type == UIEventTypeTouches) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (self->_asleep && !self->_open) [self wake];
        });
    }
    return nil;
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
    if (!held) [self wake];
}
@end

static __weak DaisyTouchPad *installed;
void daisy_touch_install(UIWindow *window) {
    DaisyTouchPad *pad = [[DaisyTouchPad alloc] initWithFrame:window.bounds];
    [window addSubview:pad];
    installed = pad;
}
void daisy_touch_settings(UIViewController *over) { [installed settingsOver:over]; }
