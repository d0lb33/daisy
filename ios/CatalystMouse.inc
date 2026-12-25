/* All UIKit and GameController callbacks here are on the main queue. */
#import <GameController/GameController.h>
#ifdef DAISY_TOUCH_CONTROLLER
extern int daisy_covered(void);
#endif
static BOOL mouseActive, mouseLock, gcLeft, gcRight;
static uint32_t focusWindow;
static CFTimeInterval lastGameMotion;
static unsigned mouseGeneration;
extern UIView *pe2_hwnd_view(uint32_t h);
static BOOL mouseIsLocked(void) {
    return g_root_view.window.windowScene.pointerLockState.isLocked;
}
static bool relativeMouse(void) {
    pthread_mutex_lock(&g_qlock);
    bool relative=((raw_enabled && !cursorShape) || g_cursor_show_count<0) && (pointer_point(&g_seen)||g_seen.count>=4);
    pthread_mutex_unlock(&g_qlock);
    return relative;
}
BOOL pe2_ios_wants_mouse_lock(void) { return mouseLock; }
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
    if (next==mouseLock) return;
    mouseLock=next;
    mouseGeneration++;
    lastGameMotion=0;
    for (id<UIInteraction> i in pe2_hwnd_view(pointerWindow).interactions)
        if ([i isKindOfClass:UIPointerInteraction.class]) [(UIPointerInteraction *)i invalidate];
    if (!next) { lockedButton(NO,NO);lockedButton(YES,NO); }
    [g_root_view.window.rootViewController setNeedsUpdateOfPrefersPointerLocked];
    if(getenv("PE2_TRACE_MOUSE")) fprintf(stderr,"mouse: requested lock=%d\n",mouseLock);
}
static void requestMouseMode(void) {
    dispatch_async(dispatch_get_main_queue(), ^{applyMouseMode();});
}
static void gameMouseFound(GCMouse *m) {
    m.handlerQueue=dispatch_get_main_queue();
    GCMouseInput *in=m.mouseInput;
    in.mouseMovedHandler=^(GCMouseInput *sender,float x,float y){
        if (mouseLock && (x || y)) {
            lastGameMotion=CACurrentMediaTime();
            turnPointer(pointerWindow,x,-y);
        }
    };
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
        NSNotificationCenter *nc=NSNotificationCenter.defaultCenter;
        for(NSString *name in @[GCMouseDidConnectNotification,GCMouseDidDisconnectNotification,@"DaisyCovered",UIWindowDidBecomeKeyNotification,UIWindowDidResignKeyNotification,UIApplicationDidBecomeActiveNotification,UIApplicationWillResignActiveNotification,UIPointerLockStateDidChangeNotification]){
            [nc addObserverForName:name object:nil queue:NSOperationQueue.mainQueue usingBlock:^(NSNotification *n) {
                if([n.name isEqual:GCMouseDidConnectNotification]) gameMouseFound(n.object);
                if([n.name isEqual:GCMouseDidDisconnectNotification] || ([n.name isEqual:UIPointerLockStateDidChangeNotification] && !mouseIsLocked())) {lockedButton(NO,NO);lockedButton(YES,NO);}
                if([n.name isEqual:UIApplicationWillResignActiveNotification] ||
                   ([n.name isEqual:UIWindowDidResignKeyNotification] && n.object==g_root_view.window)) mouseFocus(NO);
                else mouseFocus(g_root_view.window.isKeyWindow && UIApplication.sharedApplication.applicationState==UIApplicationStateActive);
            }];
        }
    });
    mouseFocus(g_root_view.window.isKeyWindow && UIApplication.sharedApplication.applicationState==UIApplicationStateActive);
}
