/* All UIKit and GameController callbacks here are on the main queue. */
#import <GameController/GameController.h>
#import <objc/message.h>
#ifdef DAISY_TOUCH_CONTROLLER
extern int daisy_covered(void);
#endif
static BOOL mouseActive, mouseLock, mouseHidden, mouseHeld, mouseMoves, justWarped, gcLeft, gcRight;
static uint32_t focusWindow;
static CFTimeInterval lastGameMotion;
static unsigned mouseGeneration;
extern UIView *pe2_hwnd_view(uint32_t h);
static bool pointerLocked(void);
/* On a Mac UIKit can call the app active while another app is in front. */
static BOOL appInFront(void) {
#if TARGET_OS_MACCATALYST
    id app=[NSClassFromString(@"NSApplication") valueForKey:@"sharedApplication"];
    if (app) return [[app valueForKey:@"isActive"] boolValue];
#endif
    return UIApplication.sharedApplication.applicationState==UIApplicationStateActive;
}
static BOOL mouseIsLocked(void) {
    return g_root_view.window.windowScene.pointerLockState.isLocked;
}
/* A real mouse only. A finger keeps to pointerLocked: it still points at things while DirectInput has the mouse. */
static bool relativeMouse(void) {
    return pe2_mouse_captured || pointerLocked();
}
BOOL pe2_ios_wants_mouse_lock(void) { return mouseLock; }
/* macOS does not lock the pointer for an app in a window. There the app holds it itself: in the middle of its window, so
   that clicks still reach the game, and apart from the mouse, whose movement watchMac reads. Until there is some the pointer
   stays free. macOS frees it when the app ends. */
static void holdMouse(void) {
#if TARGET_OS_MACCATALYST
    BOOL want=mouseLock && mouseMoves && appInFront() && !mouseIsLocked();
    if (want==mouseHeld) return;
    if (want) {
        NSArray *windows=CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly|kCGWindowListExcludeDesktopElements,kCGNullWindowID));
        CGRect mine=CGRectZero;
        for (NSDictionary *w in windows) {
            CGRect r;
            if ([w[(id)kCGWindowOwnerPID] intValue]!=getpid() || [w[(id)kCGWindowLayer] intValue]!=0 ||
                !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)w[(id)kCGWindowBounds],&r)) continue;
            if (r.size.width*r.size.height>mine.size.width*mine.size.height) mine=r;
        }
        if (CGRectIsEmpty(mine)) return;
        justWarped=YES;
        CGWarpMouseCursorPosition(CGPointMake(CGRectGetMidX(mine),CGRectGetMidY(mine)));
    }
    mouseHeld=want;
    CGAssociateMouseAndMouseCursorPosition(!want);
    /* No pointer interaction is asked for its style while the pointer stands still. AppKit counts these, so one for one. */
    ((void (*)(id,SEL))objc_msgSend)(NSClassFromString(@"NSCursor"),NSSelectorFromString(want?@"hide":@"unhide"));
    if(getenv("PE2_TRACE_MOUSE")) fprintf(stderr,"mouse: held=%d\n",mouseHeld);
#endif
}
static void lockedButton(BOOL right,BOOL down) {
    BOOL *state=right?&gcRight:&gcLeft;
    if (*state==down || (down && (!mouseLock || !mouseIsLocked()))) return;
    *state=down;
    updatePointer(pointerWindow,CGPointMake(g_cursor_x,g_cursor_y),
                  right?(down?WM_RBUTTONDOWN:WM_RBUTTONUP):(down?WM_LBUTTONDOWN:WM_LBUTTONUP));
}
static void applyMouseMode(void) {
    BOOL next=mouseActive && pointerWindow && relativeMouse() && GCMouse.mice.count>0;
#ifdef DAISY_TOUCH_CONTROLLER
    if (daisy_covered()) next=NO;
#endif
    pthread_mutex_lock(&g_qlock);
    BOOL hidden=cursorHidden(g_cursor_show_count);
    pthread_mutex_unlock(&g_qlock);
    BOOL restyle=next!=mouseLock || hidden!=mouseHidden;
    BOOL same=next==mouseLock;
    mouseLock=next; mouseHidden=hidden;
    if (restyle) for (id<UIInteraction> i in pe2_hwnd_view(pointerWindow).interactions)
        if ([i isKindOfClass:UIPointerInteraction.class]) [(UIPointerInteraction *)i invalidate];
    if (same) { holdMouse(); return; }
    mouseGeneration++;
    lastGameMotion=0;
    if (!next) { lockedButton(NO,NO);lockedButton(YES,NO); }
    [g_root_view.window.rootViewController setNeedsUpdateOfPrefersPointerLocked];
    holdMouse();
    if(getenv("PE2_TRACE_MOUSE")) fprintf(stderr,"mouse: requested lock=%d, system lock=%d\n",mouseLock,mouseIsLocked());
}
static void requestMouseMode(void) {
    dispatch_async(dispatch_get_main_queue(), ^{applyMouseMode();});
}
static void gameMoved(double x,double y) {
    if (!x && !y) return;
    if (!mouseMoves) { mouseMoves=YES; holdMouse(); }
    if (!mouseLock) return;
    lastGameMotion=CACurrentMediaTime();
    turnPointer(pointerWindow,x,y);
}
#if TARGET_OS_MACCATALYST
/* GameController reported no movement at all while the Mac was used over a remote desktop. AppKit's events have it however it
   was made, also while the pointer is held. The first one after a warp has the warp's distance in it as well. */
static void watchMac(void) {
    id (^seen)(id)=^id(id e) {
        if (justWarped) justWarped=NO;
        else gameMoved([[e valueForKey:@"deltaX"] doubleValue],[[e valueForKey:@"deltaY"] doubleValue]);
        return e;
    };
    unsigned long long moves=1ull<<5|1ull<<6|1ull<<7|1ull<<27;       /* moved, or dragged with the left, right or another button */
    ((id (*)(id,SEL,unsigned long long,id))objc_msgSend)(NSClassFromString(@"NSEvent"),
        NSSelectorFromString(@"addLocalMonitorForEventsMatchingMask:handler:"),moves,seen);
}
#endif
static void gameMouseFound(GCMouse *m) {
    m.handlerQueue=dispatch_get_main_queue();
    GCMouseInput *in=m.mouseInput;
#if !TARGET_OS_MACCATALYST
    in.mouseMovedHandler=^(GCMouseInput *sender,float x,float y){gameMoved(x,-y);};
#endif
    in.leftButton.pressedChangedHandler=^(GCControllerButtonInput *button,float value,BOOL down){lockedButton(NO,down);};
    in.rightButton.pressedChangedHandler=^(GCControllerButtonInput *button,float value,BOOL down){lockedButton(YES,down);};
}
static void mouseFocus(BOOL active) {
    mouseActive=active;
    uint32_t next=active?pointerWindow:0;
    if (focusWindow!=next) {
        if(focusWindow){
            postMessage((GuestMessage){.window=focusWindow,.message=8});
            postMessage((GuestMessage){.window=focusWindow,.message=WM_ACTIVATE});
            postMessage((GuestMessage){.window=focusWindow,.message=WM_ACTIVATEAPP});
        }
        focusWindow=next;
        if(next) {
            postMessage((GuestMessage){.window=next,.message=WM_ACTIVATEAPP,.wparam=1});
            postMessage((GuestMessage){.window=next,.message=WM_ACTIVATE,.wparam=1});
            postMessage((GuestMessage){.window=next,.message=WM_SETFOCUS});
        }
        if(getenv("PE2_TRACE_MOUSE")) fprintf(stderr,"mouse: focus=%#x mice=%lu\n",next,(unsigned long)GCMouse.mice.count);
    }
    applyMouseMode();
}
static void setupGameMouse(void) {
    static dispatch_once_t once;
    dispatch_once(&once,^{
        for(GCMouse *m in GCMouse.mice) gameMouseFound(m);
#if TARGET_OS_MACCATALYST
        watchMac();
#endif
        NSNotificationCenter *nc=NSNotificationCenter.defaultCenter;
        for(NSString *name in @[GCMouseDidConnectNotification,GCMouseDidDisconnectNotification,@"DaisyCovered",UIWindowDidBecomeKeyNotification,UIWindowDidResignKeyNotification,UIApplicationDidBecomeActiveNotification,UIApplicationWillResignActiveNotification,UIPointerLockStateDidChangeNotification,@"NSApplicationDidBecomeActiveNotification",@"NSApplicationDidResignActiveNotification"]){
            [nc addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
                if(pe2_over) return;     // a launcher that has ended: the game has the mouse
                if([n.name isEqual:GCMouseDidConnectNotification]) gameMouseFound(n.object);
                if([n.name isEqual:GCMouseDidDisconnectNotification] || ([n.name isEqual:UIPointerLockStateDidChangeNotification] && !mouseIsLocked())) {lockedButton(NO,NO);lockedButton(YES,NO);}
                if([n.name isEqual:UIApplicationWillResignActiveNotification] || [n.name isEqual:@"NSApplicationDidResignActiveNotification"] ||
                   ([n.name isEqual:UIWindowDidResignKeyNotification] && n.object==g_root_view.window)) mouseFocus(NO);
                else mouseFocus(g_root_view.window.isKeyWindow && appInFront());
            }];
        }
    });
    mouseFocus(g_root_view.window.isKeyWindow && appInFront());
}
