// Run with tests/ios/touch_ui.sh <booted simulator UDID>, or touch_ui.sh mac to use Mac Catalyst instead.
// Call UIKit's public tracking methods with local sample points to exercise
// the real control-to-XInput path without a guest binary or a paired gamepad.
#import "../../ios/TouchController.m"
#include <assert.h>

extern char typed_keys[512];
extern int passed_taps;
static void settle(double seconds) { [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]]; }
static void expectKeys(const char *keys, double seconds) {
    settle(seconds);
    if (strcmp(typed_keys, keys)) { fprintf(stderr, "sent %s\nwant %s\n", typed_keys, keys); abort(); }
    typed_keys[0] = 0;
}

@interface SamplePoint : NSObject
@property CGPoint point;
@property NSTimeInterval timestamp;
@end
@implementation SamplePoint
- (CGPoint)locationInView:(UIView *)view { return self.point; }
@end

// simctl spawn has no UIApplication to dispatch UIControl actions.
static void dispatchInput(DaisyTouchPad *hud, UIControl *key, UIControlEvents event) {
    NSArray *actions = [key actionsForTarget:hud forControlEvent:event];
    assert(actions.count == 1);
    if (event == UIControlEventTouchCancel) {
        assert([actions.firstObject isEqual:@"cancel:"]);
        [hud cancel:(DaisyKey *)key];
    } else {
        assert([actions.firstObject isEqual:@"input:"]);
        [hud input:(DaisyKey *)key];
    }
}

static xpad readPad(void) {
    xpad pad;
    uint32_t packet;
    assert(!daisy_touch_poll((xpad){0}, &packet, &pad));
    assert(packet);
    return pad;
}

int main(void) {
    @autoreleasepool {
        for (NSString *key in NSUserDefaults.standardUserDefaults.dictionaryRepresentation)      // what an earlier run left
            if ([key hasPrefix:@"DaisyPad"] || [key hasPrefix:@"DaisyRest"] || [key hasPrefix:@"DaisyPerf"] || [key hasPrefix:@"DaisyMetal"] || [key hasPrefix:@"DaisyFrame"])
                [NSUserDefaults.standardUserDefaults removeObjectForKey:key];
#if TARGET_OS_MACCATALYST
        DaisyTouchPad *first = [[DaisyTouchPad alloc] initWithFrame:CGRectMake(0,0,951,669)];
        assert(![[first valueForKey:@"_show"] isOn]);                // hidden on a Mac until the player wants them
        [NSUserDefaults.standardUserDefaults setBool:YES forKey:@"DaisyPadShow"];
#endif
        DaisyTouchPad *hud = [[DaisyTouchPad alloc] initWithFrame:CGRectMake(0,0,951,669)];
        [hud appear];                        // a game that reads no controller: the settings button alone
        [hud layoutIfNeeded];
        assert(!hud.hidden && [hud settings].groups.count == 4);
        UIView *gear = [hud valueForKey:@"_gear"];
        UIView *type = [hud valueForKey:@"_type"];
        for (UIView *key in hud.subviews.firstObject.subviews) if (!CGRectContainsPoint(type.frame, key.center)) assert(![hud hitTest:key.center withEvent:nil]);
        assert([hud hitTest:gear.center withEvent:nil] == gear && [hud hitTest:type.center withEvent:nil] == type);
        [hud activate];
        [hud layoutIfNeeded];
        CGPoint gap = CGPointMake(470,330);
        assert(![hud hitTest:gap withEvent:nil]);
        UIView *group = hud.subviews.firstObject;
        assert(group.subviews.count == Count);
        SamplePoint *touch = [SamplePoint new];
        touch.timestamp = 10;
        for (DaisyKey *key in group.subviews) {
            assert([hud hitTest:key.center withEvent:nil] == key);
            CGFloat x = CGRectGetMidX(key.bounds), y = CGRectGetMidY(key.bounds);
            touch.point = CGPointMake(x, y);
            if (key.part <= Cross) touch.point = CGPointMake(x, 10);
            UIControl *control = key;
            assert([control beginTrackingWithTouch:(id)touch withEvent:nil]);
            dispatchInput(hud, control, UIControlEventValueChanged);
            xpad p = readPad();
            if (key.part <= Right) {                     // the thumb follows, and nothing around it cuts it off
                assert(key.thumb.image && key.thumb.center.y < y);
                assert(!key.clipsToBounds && !group.clipsToBounds && !hud.clipsToBounds);
                CGRect thumb = [hud convertRect:key.thumb.frame fromView:key];
                assert(CGRectContainsRect(hud.bounds, thumb));
            }
            switch (key.part) {
                case Left: assert(p.ly == 32767); break;
                case Right: assert(p.ry == 32767); break;
                case Cross: assert(p.b == 1); break;
                case LT: assert(p.lt == 255); break;
                case RT: assert(p.rt == 255); break;
                default: assert(p.b && p.b == masks[key.part]); break;
            }
            [control endTrackingWithTouch:(id)touch withEvent:nil];
            dispatchInput(hud, control, UIControlEventValueChanged);
            xpad neutral = readPad(), zero = {0};
            assert(!memcmp(&neutral,&zero,sizeof zero));
        }
        UIControl *a = group.subviews[AKey], *rt = group.subviews[RT];
        [a beginTrackingWithTouch:(id)touch withEvent:nil];
        dispatchInput(hud, a, UIControlEventValueChanged);
        [rt beginTrackingWithTouch:(id)touch withEvent:nil];
        dispatchInput(hud, rt, UIControlEventValueChanged);
        xpad both = readPad();
        assert(both.b == 0x1000 && both.rt == 255);
        [a cancelTrackingWithEvent:nil];
        dispatchInput(hud, a, UIControlEventTouchCancel);
        assert(readPad().b == 0 && readPad().rt == 255);
        [hud menu];                          // nothing to present it from here: the pad stays usable
        [hud reset];
        assert(!touch_bits(readPad()) && hud.userInteractionEnabled);
        for (NSValue *size in @[[NSValue valueWithCGSize:CGSizeMake(678,466)],
                                [NSValue valueWithCGSize:CGSizeMake(390,844)]]) {
            hud.frame = (CGRect){CGPointZero,size.CGSizeValue};
            [hud layoutIfNeeded];
            for (DaisyKey *key in group.subviews) {
                assert(CGRectContainsRect(hud.bounds, key.frame));
                assert([hud hitTest:key.center withEvent:nil] == key);
                assert(!CGRectIntersectsRect(key.frame, type.frame) && !CGRectIntersectsRect(key.frame, gear.frame));
            }
            assert(CGRectContainsRect(hud.bounds, type.frame) && [hud hitTest:type.center withEvent:nil] == type);
            assert(!CGRectIntersectsRect(type.frame, [[hud valueForKey:@"_fps"] frame]));
        }
        // The on-screen keyboard: keys, their text, and modifiers that hold for one key or until they are released
        DaisyKeyboard *keyboard = [hud valueForKey:@"_keyboard"];
        assert(keyboard.canBecomeFirstResponder && keyboard.autocorrectionType == UITextAutocorrectionTypeNo);
        [keyboard insertText:@"aB"];
        expectKeys("+41 '61 -41 +10 +42 '42 -42 -10 ", .6);
        [keyboard insertText:@"\n"]; [keyboard deleteBackward];
        expectKeys("+d -d +8 -8 ", .6);
        [keyboard insertText:@"é😀"];                       // text only: no US key has them, and an emoji is two units
        expectKeys("'e9 'd83d 'de00 ", .8);
        UIView *bar = keyboard.inputAccessoryView;
        bar.frame = CGRectMake(0,0,678,50);
        [bar layoutIfNeeded];
        UIScrollView *scroll = nil;
        UIStackView *row = nil;
        for (UIView *view in bar.subviews) if ([view isKindOfClass:UIScrollView.class]) scroll = (UIScrollView *)view;
        for (UIView *view in scroll.subviews) if ([view isKindOfClass:UIStackView.class]) row = (UIStackView *)view;
        [scroll layoutIfNeeded];
        NSMutableDictionary<NSString *,UIButton *> *keys = [NSMutableDictionary dictionary];
        for (UIButton *key in row.arrangedSubviews) if (key.accessibilityLabel) keys[key.accessibilityLabel] = key;
        assert(keys.count == 21 && scroll.contentSize.width > scroll.bounds.size.width && scroll.contentSize.height <= 50);
        for (NSString *name in keys) assert(keys[name].bounds.size.width >= 44 && keys[name].bounds.size.height >= 36);
        [keyboard barKey:keys[@"Escape"]]; [keyboard barKey:keys[@"Up Arrow"]]; [keyboard barKey:keys[@"F12"]];
        expectKeys("+1b -1b +26 -26 +7b -7b ", .8);
        [keyboard modifier:keys[@"Control"]];
        [keyboard insertText:@"cc"];
        expectKeys("+11 +43 -43 -11 +43 '63 -43 ", .6);
        [keyboard modifier:keys[@"Shift"]]; [keyboard modifier:keys[@"Shift"]];
        assert([keys[@"Shift"].accessibilityValue isEqual:@"Locked"]);
        [keyboard insertText:@"a1"];
        expectKeys("+10 +41 '41 -41 +31 '21 -31 ", .6);
        [keyboard insertText:@"x"];
        [keyboard letGo];                                   // closed in the middle of a key
        expectKeys("+58 '58 -58 -10 ", .4);
        assert(!keys[@"Shift"].selected);
        assert(daisy_slide(100,300,669) == 0 && daisy_slide(400,300,669) == 250 && daisy_slide(660,300,669) == 369 && daisy_slide(660,669,669) == 0);
        // An opt-in PC pause key consumes Menu and emits one timed Escape per press.
        [hud setValue:@YES forKey:@"_menuEscape"];
        UIControl *menu = group.subviews[Start];
        assert([menu beginTrackingWithTouch:(id)touch withEvent:nil]);
        dispatchInput(hud, menu, UIControlEventValueChanged);
        dispatchInput(hud, menu, UIControlEventValueChanged);
        assert(!(readPad().b & 16));
        [menu endTrackingWithTouch:(id)touch withEvent:nil];
        dispatchInput(hud, menu, UIControlEventValueChanged);
        expectKeys("+1b -1b ", .3);
        [hud setValue:@NO forKey:@"_menuEscape"];
        // A short, still tap on a stick reaches the game; a second one is L3, and a push is a push
        DaisyKey *stick = [DaisyKey new];
        stick.part = Left; stick.frame = CGRectMake(0,0,120,120);
        touch.timestamp = 100; touch.point = CGPointMake(60,60);
        [stick beginTrackingWithTouch:(id)touch withEvent:nil]; touch.timestamp = 100.1; [stick endTrackingWithTouch:(id)touch withEvent:nil];
        settle(.4); assert(passed_taps == 1);
        for (int i=0; i<2; i++) {
            touch.timestamp = 110+i*.2; [stick beginTrackingWithTouch:(id)touch withEvent:nil];
            touch.timestamp += .05; [stick endTrackingWithTouch:(id)touch withEvent:nil];
        }
        settle(.4); assert(passed_taps == 1);
        touch.timestamp = 120; [stick beginTrackingWithTouch:(id)touch withEvent:nil];
        touch.point = CGPointMake(90,60); [stick continueTrackingWithTouch:(id)touch withEvent:nil];
        touch.timestamp = 120.1; [stick endTrackingWithTouch:(id)touch withEvent:nil];
        settle(.4); assert(passed_taps == 1);
        UILabel *fps = [hud valueForKey:@"_fps"];
        assert(fps.hidden);
        [[hud valueForKey:@"_counter"] setOn:YES]; [hud changed];
        assert(!fps.hidden && [fps.text isEqual:@"– fps"]);
        for (int i=0; i<60; i++) daisy_frame_shown();
        usleep(500000);
        [hud updateFPS];
        assert(fps.text.intValue > 20 && fps.text.intValue <= 120);
        [[hud valueForKey:@"_counter"] setOn:NO]; [hud changed];
        assert(fps.hidden);
        // The monitor measures what the program shows: frames at least 20 ms apart, one of them late. A busy Mac adds to that
        UIView *details = [hud valueForKey:@"_details"];
        assert(details.hidden && CGRectContainsRect(hud.bounds, details.frame));
        [[hud valueForKey:@"_stats"] setOn:YES]; [hud changed];
        for (int i=0; i<130; i++) {
            usleep(i == 100 ? 90000 : 20000);
            double now = CACurrentMediaTime();
            daisy_gpu_ran(now-.012, now-.002);
            daisy_gpu_ran(now-.008, now-.002);           // overlaps the first: counted once
            daisy_frame_shown();
        }
        daisy_perf_stats stats;
        daisy_perf_read(&stats);
        assert(stats.fps > 10 && stats.fps < 50 && fabs(stats.fps*stats.frame-1000) < 1 && stats.gpu > 7 && stats.gpu < 13);
        assert(stats.low > 0 && stats.low < stats.fps && stats.count == DAISY_GRAPH && stats.memory && strlen(stats.limit));
        [hud updateFPS];
        assert(!details.hidden && ![hud hitTest:details.center withEvent:nil]);
        UILabel *text = details.subviews.firstObject;
        NSString *limit = [NSString stringWithFormat:@"limit: %s", stats.limit];
        assert([text.text containsString:limit] && [text sizeThatFits:CGSizeMake(400,100)].width <= text.bounds.size.width);
        extern int spin_state;
        extern int rest_state;
        UISwitch *rest = [hud valueForKey:@"_rest"];
        assert(rest);
        for (int on=0; on<2; on++) { [rest setOn:on]; [hud changed]; assert(rest_state == on); }
        UISwitch *spin = [hud valueForKey:@"_spin"];
        for (int on=0; on<2; on++) { [spin setOn:on]; [hud changed]; assert(spin_state == on); }
        UISegmentedControl *rate = [hud valueForKey:@"_rate"];
        const int rates[] = {0,30,40,60};
        for (int i=3; i>=0; i--) {
            rate.selectedSegmentIndex = i;
            [hud changed];
            assert([NSUserDefaults.standardUserDefaults integerForKey:@"DaisyFrameRate"] == rates[i]);
        }
        DaisySettings *list = [hud settings];
        list.view.frame = CGRectMake(0,0,480,1100);     // no UIApplication here, so no window
        [list.view layoutIfNeeded];
        assert(list.groups.count == 5 && list.navigationItem.rightBarButtonItem.action == @selector(closeSettings));
        for (NSString *key in @[@"_show",@"_autoHide",@"_haptics",@"_counter",@"_stats",@"_metal",@"_rest",@"_spin",@"_debug",@"_opacity",@"_rate"]) {
            UIView *control = [hud valueForKey:key];
            assert([control isDescendantOfView:list.tableView] && control.accessibilityLabel.length);
            CGRect at = [control convertRect:control.bounds toView:list.tableView];
            assert(at.size.width > 40 && CGRectGetMinX(at) > 0 && CGRectGetMaxX(at) < list.tableView.bounds.size.width);
        }
        [hud sleepPad];
        assert(![hud hitTest:gap withEvent:nil]);
        assert(![hud hitTest:group.subviews[AKey].center withEvent:nil]);
        [hud wake];
        assert([hud hitTest:a.center withEvent:nil] == a);
        // Keyboard mode shares a key between the stick and the trigger. Only the
        // last release should lift it. Losing focus must also release mouse buttons.
        [hud setValue:@YES forKey:@"touchKeys"];
        typed_keys[0] = 0;
        [hud sendKeys:(xpad){.ly=22000}];
        [hud sendKeys:(xpad){.ly=30000, .rt=255}];
        [hud sendKeys:(xpad){.rt=255, .b=0x4000}];
        [hud reset];
        expectKeys("+57 +1 -1 -57 ", .01);
        [hud sendKeys:(xpad){.b=0x10}];
        [hud sendKeys:(xpad){.b=0x2000}];
        [hud reset];
        expectKeys("+d -d +1b -1b ", .01);
        puts("Passed UIKit routing, button, stick, combination and cancellation checks");
    }
}
