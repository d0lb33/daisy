// Run with tests/ios/touch_ui.sh <booted simulator UDID>, or touch_ui.sh mac to use Mac Catalyst instead.
// Call UIKit's public tracking methods with local sample points to exercise
// the real control-to-XInput path without a guest binary or a paired gamepad.
#import "../../ios/TouchController.m"
#include <assert.h>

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
            if ([key hasPrefix:@"DaisyPad"] || [key hasPrefix:@"DaisyRest"] || [key hasPrefix:@"DaisyPerf"] || [key hasPrefix:@"DaisyMetal"])
                [NSUserDefaults.standardUserDefaults removeObjectForKey:key];
        DaisyTouchPad *hud = [[DaisyTouchPad alloc] initWithFrame:CGRectMake(0,0,951,669)];
        [hud appear];                        // a game that reads no controller: the settings button alone
        [hud layoutIfNeeded];
        assert(!hud.hidden && [hud settings].groups.count == 3);
        for (UIView *key in hud.subviews.firstObject.subviews) assert(![hud hitTest:key.center withEvent:nil]);
        UIView *gear = [hud valueForKey:@"_gear"];
        assert([hud hitTest:gear.center withEvent:nil] == gear);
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
            }
        }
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
        DaisySettings *list = [hud settings];
        list.view.frame = CGRectMake(0,0,480,1100);     // no UIApplication here, so no window
        [list.view layoutIfNeeded];
        assert(list.groups.count == 4 && list.navigationItem.rightBarButtonItem.action == @selector(closeSettings));
        for (NSString *key in @[@"_show",@"_autoHide",@"_haptics",@"_counter",@"_stats",@"_metal",@"_rest",@"_spin",@"_debug",@"_opacity"]) {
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
        puts("Passed UIKit routing, button, stick, combination and cancellation checks");
    }
}
