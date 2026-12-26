/* In front of every source of GuestLauncher.dylib (tools/build_ios.py launcher_library): the bundle its files are in is the
 * one the app names (ios/GuestHost.h), which is not the app's own when the app holds many games. */
#pragma once
#ifdef __OBJC__
#import <Foundation/Foundation.h>
@interface NSBundle (DaisyLauncher)
@property(class, readonly) NSBundle *daisyLauncherBundle;
@end
#define mainBundle daisyLauncherBundle
#endif
