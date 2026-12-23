// UIKit owns the controls. Only the small value snapshot crosses to guest threads.
#import <UIKit/UIKit.h>
#import <os/lock.h>
#include <stdatomic.h>
#import "TouchController.h"
#import "TouchState.h"
#ifdef DAISY_IOS_DIAGNOSTICS
#import "Diagnostics.h"
#endif

static os_unfair_lock padLock = OS_UNFAIR_LOCK_INIT;
static TouchState state;
static NSString *const ready = @"DaisyTouchReady";
static BOOL logging;
static xpad recent;
static double recentTime;

static _Atomic uint64_t framesShown;
void daisy_frame_shown(void) { atomic_fetch_add_explicit(&framesShown, 1, memory_order_relaxed); }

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
    if (trace) fprintf(stderr, "DAISY XInput P1 #%u buttons=%04x LT=%u RT=%u L=%d,%d R=%d,%d\n",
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
- (void)endTrackingWithTouch:(UITouch *)touch withEvent:(UIEvent *)event {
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
    *const fpsKey = @"DaisyPadFPS", *const hapticKey = @"DaisyPadHaptics";

@interface DaisyTouchPad : UIView
@end

@implementation DaisyTouchPad {
    DaisyKey *_keys[Count];
    UIView *_controls, *_card;
    UIButton *_gear, *_shade;
    UILabel *_status, *_percent, *_fps;
    UISwitch *_show, *_autoHide, *_debug, *_counter, *_haptics;
    UISlider *_opacity;
    BOOL _asleep;
    CGRect _safe;
    NSTimer *_timer, *_fpsTimer;
    uint64_t _framesBefore;
    double _framesTime;
}

- (UILabel *)label:(NSString *)text y:(CGFloat)y size:(CGFloat)size {
    UILabel *label = [[UILabel alloc] initWithFrame:CGRectMake(20,y,212,32)];
    label.text = text;
    label.font = [UIFont systemFontOfSize:size weight:UIFontWeightMedium];
    label.textColor = UIColor.whiteColor;
    [_card addSubview:label];
    return label;
}

- (UISwitch *)toggle:(NSString *)name key:(NSString *)key y:(CGFloat)y {
    [self label:name y:y size:16];
    UISwitch *toggle = [UISwitch new];
    toggle.center = CGPointMake(262,y+16);
    toggle.accessibilityLabel = name;
    toggle.onTintColor = ink(0x119879,1);
    toggle.on = [NSUserDefaults.standardUserDefaults boolForKey:key];
    [toggle addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    [_card addSubview:toggle];
    return toggle;
}

- (UIButton *)button:(NSString *)icon label:(NSString *)label {
    UIButton *button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.accessibilityLabel = label;
    button.tintColor = UIColor.whiteColor;
    [button setImage:symbol(icon,18) forState:UIControlStateNormal];
    [button addTarget:self action:@selector(menu) forControlEvents:UIControlEventTouchUpInside];
    return button;
}

- (void)buildMenu {
    _shade = [UIButton buttonWithType:UIButtonTypeCustom];
    _shade.backgroundColor = ink(0,.32);
    _shade.accessibilityLabel = @"Dismiss controller settings";
    [_shade addTarget:self action:@selector(menu) forControlEvents:UIControlEventTouchUpInside];
    _shade.hidden = YES;
    [self addSubview:_shade];
    _card = [[UIView alloc] initWithFrame:CGRectMake(0,0,308,344)];
    _card.hidden = YES;
    _card.accessibilityViewIsModal = YES;
    _card.backgroundColor = ink(0x101722,.97);
    _card.layer.cornerRadius = 25;
    _card.layer.cornerCurve = kCACornerCurveContinuous;
    _card.layer.borderWidth = 1;
    _card.layer.borderColor = ink(0xffffff,.22).CGColor;
    [self addSubview:_card];
    UIButton *close = [self button:@"xmark.circle.fill" label:@"Close controller settings"];
    close.frame = CGRectMake(254,6,46,46);
    close.tintColor = ink(0xdce6ef,.75);
    [_card addSubview:close];
#ifdef DAISY_IOS_DIAGNOSTICS
    UIButton *share = [UIButton buttonWithType:UIButtonTypeSystem];
    [share setImage:symbol(@"square.and.arrow.up",17) forState:UIControlStateNormal];
    share.accessibilityLabel = @"Share diagnostics logs";
    share.tintColor = accent();
    share.frame = CGRectMake(209,6,44,46);
    [share addTarget:self action:@selector(shareLogs:) forControlEvents:UIControlEventTouchUpInside];
    [_card addSubview:share];
#endif
    [self label:@"Touch controller" y:14 size:20].font = [UIFont boldSystemFontOfSize:20];
    _show = [self toggle:@"Show controls" key:showKey y:54];
    _autoHide = [self toggle:@"Auto-hide after 10s" key:autoKey y:94];
    _haptics = [self toggle:@"Haptics" key:hapticKey y:134];
    _counter = [self toggle:@"FPS counter" key:fpsKey y:174];
    _debug = [self toggle:@"Input log" key:traceKey y:214];
    [self label:@"Opacity" y:252 size:16];
    _percent = [self label:@"" y:252 size:15];
    _percent.frame = CGRectMake(222,252,66,32);
    _percent.textAlignment = NSTextAlignmentRight;
    _percent.textColor = accent();
    _opacity = [[UISlider alloc] initWithFrame:CGRectMake(18,280,272,30)];
    _opacity.accessibilityLabel = @"Controller opacity";
    _opacity.minimumValue = .25;
    _opacity.minimumTrackTintColor = accent();
    _opacity.value = [NSUserDefaults.standardUserDefaults floatForKey:opacityKey];
    [_opacity addTarget:self action:@selector(changed) forControlEvents:UIControlEventValueChanged];
    [_card addSubview:_opacity];
    UILabel *hint = [self label:@"Double-tap a stick for L3 or R3" y:310 size:13];
    hint.frame = CGRectMake(20,310,270,26);
    hint.textColor = ink(0xc6d1e0,1);
}

- (instancetype)initWithFrame:(CGRect)frame {
    if (!(self = [super initWithFrame:frame])) return nil;
    self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [NSUserDefaults.standardUserDefaults registerDefaults:@{showKey:@YES,autoKey:@YES,opacityKey:@.84,hapticKey:@YES}];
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
    _gear = [self button:@"gearshape.fill" label:@"Controller settings"];
    _gear.backgroundColor = ink(0x101722,.73);
    _gear.layer.cornerRadius = 22;
    _gear.layer.borderWidth = 1;
    _gear.layer.borderColor = ink(0xffffff,.42).CGColor;
    [self addSubview:_gear];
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
    [self buildMenu];
    self.hidden = YES;
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:self selector:@selector(activate) name:ready object:nil];
    [nc addObserver:self selector:@selector(reset) name:UIApplicationWillResignActiveNotification object:nil];
    [nc addObserver:self selector:@selector(reset) name:UISceneWillDeactivateNotification object:nil];
    return self;
}

#ifdef DAISY_IOS_DIAGNOSTICS
- (void)shareLogs:(UIButton *)sender {
    daisy_logs_share(sender,self);
}
#endif

- (void)activate {
    self.hidden = NO;
    [self changed];
    [self wake];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    CGRect area = UIEdgeInsetsInsetRect(self.bounds, self.safeAreaInsets);
    if (CGRectEqualToRect(_safe, area)) return;
    _safe = area;
    [self reset];
    _shade.frame = _controls.frame = self.bounds;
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
    _status.frame = box(center,row+52,MIN(340,w),41);
    _fps.frame = box(center-116,top,62,22);
    CGFloat fit = MIN(1,MIN(h/(_card.bounds.size.height+8),w/(_card.bounds.size.width+8)));
    _card.transform = CGAffineTransformMakeScale(fit,fit);
    _card.center = CGPointMake(center,CGRectGetMidY(area));
}

- (void)reset {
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
    uint64_t frames = atomic_load_explicit(&framesShown, memory_order_relaxed);
    double now = CACurrentMediaTime(), rate = _framesTime ? (frames-_framesBefore)/(now-_framesTime) : 0;
    _framesBefore = frames; _framesTime = now;
    _fps.text = frames ? [NSString stringWithFormat:@"%.0f fps",rate] : @"– fps";   // not every renderer counts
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
    if (_counter.on && !_fpsTimer) {
        _framesTime = 0;
        [self updateFPS];
        __weak typeof(self) weak = self;
        _fpsTimer = [NSTimer scheduledTimerWithTimeInterval:.5 repeats:YES block:^(NSTimer *t) { [weak updateFPS]; }];
    } else if (!_counter.on) {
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

- (void)menu {
    [self reset];
    _shade.hidden = _card.hidden = !_card.hidden;
    if (!_card.hidden) [self changed];
    if (_card.hidden) [self wake];
    else [NSObject cancelPreviousPerformRequestsWithTarget:self];
}
- (void)sleepPad {
    if (!_card.hidden) return;
    for (int i=0; i<Count; i++) if (_keys[i].down) return;
    _asleep = YES;
    [self reset];
    [UIView animateWithDuration:.32 animations:^{
        self->_controls.alpha = 0;
        self->_gear.alpha = .48;
    }];
}
- (void)wake {
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    _asleep = NO;
    _gear.alpha = 1;
    _controls.alpha = _show.on ? _opacity.value : 0;
    if (_show.on && _autoHide.on)
        [self performSelector:@selector(sleepPad) withObject:nil afterDelay:10];
}
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event {
    UIView *target = [super hitTest:point withEvent:event];
    if (target != self && target != _controls) return target;
    // The gaps belong to the guest canvas, even on the first tap after a fade.
    // Defer revealing buttons until UIKit has assigned this touch to the canvas.
    if (_asleep && event.type == UIEventTypeTouches) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (self->_asleep && self->_card.hidden) [self wake];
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
    os_unfair_lock_lock(&padLock);
    touch_publish(&state,p,CACurrentMediaTime());
    os_unfair_lock_unlock(&padLock);
    if (!held) [self wake];
}
@end

void daisy_touch_install(UIWindow *window) {
    [window addSubview:[[DaisyTouchPad alloc] initWithFrame:window.bounds]];
}
