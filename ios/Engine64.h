/* The runtime of 64-bit games (w64/) in the app that holds many games. It is one closed object with this as its only name
 * (tools/build_library.py engine64), because it and the runtime of 32-bit games have many names in common. What it needs of the
 * app, such as the touch controls and the game zip, it calls there as in any app. ios/AppHost64.m has the other side. */
#pragma once
#import <UIKit/UIKit.h>
#include "../runtime/game_library.h"

typedef struct {
    daisy_engine calls;                                     /* for the game's library */
    void (*use)(const daisy_game64 *game);
    void (*letGo)(void);                                    /* a 32-bit game runs: the addresses held for a 64-bit one are free */
    void (*room)(uint64_t bytes);                           /* addresses to load or sign a library of a game in; 0: it is done */
    void (*logFree)(void);
    void (*host)(UIView *view, UIViewController *root);     /* where its windows go; main thread, before run */
    /* From its entry point to its end, on a thread of its own with 8 MB of stack. It runs once in a process. ended comes once. */
    void (*run)(NSURL *root, void (^ended)(NSString *summary));
    void (*sized)(UIView *view);
    BOOL (*presses)(NSSet<UIPress *> *presses, BOOL down);  /* YES: they are the game's, and nobody else gets them */
    int (*wantsLock)(void);
    /* the names ios/TouchController.m and ios/PerfMonitor.m know them by */
    void (*key)(int vk, int down, int ch);
    int (*tap)(UIWindow *from, CGPoint point, int right);
    int (*second)(int on);
    int (*scroll)(UIWindow *from, CGPoint point, double by);
    int (*spin_rest)(int on);
    int (*resting)(int which);
    void (*spin_times)(double t[3]);
} DaisyEngine64;
extern const DaisyEngine64 daisy_engine64;
extern BOOL daisy_wide;                                     /* the chosen game is a 64-bit one (ios/Library.m) */
