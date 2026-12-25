/* Generic UIKit host for DAISY iOS / iPadOS applications.
 *
 * Lifecycle:
 *  1. Initializes the 4 GB ARM64 guest window (pe2_arm64_init_window) on startup.
 *  2. Brings Application Support/<AppName>/data up to date with the bundled `data/` (ios/seed_data.m), or, for an app
 *     built with --external-data, has it from the game zip or folder the player chose. ios/Launcher.m comes first.
 *  3. Starts optional Steam verification / Keychain offline profile (pe2_ios_steam_begin).
 *  4. Runs the lifted 32-bit Windows executable on a dedicated guest thread while UIKit owns the main thread.
 *  5. Catches ExitProcess / TerminateProcess gracefully via pe2_host_exit so the app displays status & Relaunch.
 */
#import "Mods.h"
#import <UIKit/UIKit.h>
#ifdef DAISY_IOS_DIAGNOSTICS
#import "Diagnostics.h"
#endif
#ifdef DAISY_TOUCH_CONTROLLER
#import "TouchController.h"
#endif
#include "../runtime/Background.h"
#import "daisy_ios.h"
#import "seed_data.h"
#import "Launcher.h"
#include <pthread.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

extern void pe2_set_cwd_win(const char *path);
extern void pe2_set_cmdline(const char *exe_win, int argc, char **argv);
__attribute__((weak)) const char *pe2_ios_args = NULL;     /* ios_manifest.c has the build's own */
extern const char *pe2_module_rel(const char *name);

NSString *const DaisyIOSStatusNotification = @"DaisyIOSStatusNotification";

static _Thread_local jmp_buf g_exit_jmp;
static _Thread_local int g_exit_armed;
static _Thread_local uint32_t g_exit_code;
static _Thread_local uint32_t g_exit_caller;

void pe2_host_exit(uint32_t code, uint32_t caller) {
    if (g_exit_armed) {
        g_exit_code = code;
        g_exit_caller = caller;
        longjmp(g_exit_jmp, 1);
    }
    pthread_exit(NULL);
}

void pe2_ios_report_status(NSString *message) {
    if (!message) return;
    NSLog(@"[DAISY iOS] %@", message);
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:DaisyIOSStatusNotification object:message];
    });
}

uint32_t pe2_ios_image_bytes(uint32_t address) {
    extern const pe2_modreg pe2_modules[];
    for (const pe2_modreg *r = pe2_modules; r->name; r++) {
        uint32_t off = address - r->desc->base;
        if (off < r->size) return r->size - off;
    }
    return 0;
}

static NSString *appDisplayName(void) {
    if (pe2_ios_app_name && pe2_ios_app_name[0]) return [NSString stringWithUTF8String:pe2_ios_app_name];
    NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"]
                  ?: [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"];
    return name.length ? name : @"DAISYGame";
}

/* Writable game folder: Application Support/<AppName>, with data/ kept up to date by ios/seed_data.m. */
static NSURL *gameRoot(void) {
    NSURL *support = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                          inDomains:NSUserDomainMask].firstObject;
    return [support URLByAppendingPathComponent:appDisplayName() isDirectory:YES];
}

static NSURL *prepareWritableGameRoot(NSError **error) {
    NSURL *root = gameRoot();
    NSURL *data = daisy_seed_writable_data(root, !daisy_external_data(), ^(NSString *m) { pe2_ios_report_status(m); }, error);
    return data ? root : nil;
}

@interface DaisyRootViewController : UIViewController
@property(nonatomic, strong) UILabel *statusLabel;
@property(nonatomic, strong) UIButton *relaunchButton;
@property(nonatomic, copy) dispatch_block_t onRelaunch;
@end

extern BOOL pe2_ios_wants_mouse_lock(void);

@implementation DaisyRootViewController
- (BOOL)prefersPointerLocked { return pe2_ios_wants_mouse_lock(); }
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;

    UILabel *label = [UILabel new];
    label.translatesAutoresizingMaskIntoConstraints = NO;
    label.textColor = [UIColor colorWithWhite:0.92 alpha:1.0];
    label.font = [UIFont monospacedSystemFontOfSize:15 weight:UIFontWeightRegular];
    label.numberOfLines = 0;
    label.textAlignment = NSTextAlignmentCenter;
    label.text = [NSString stringWithFormat:@"Starting %@…", appDisplayName()];
    [self.view addSubview:label];
    self.statusLabel = label;

    UIButtonConfiguration *cfg = [UIButtonConfiguration filledButtonConfiguration];
    cfg.title = @"Relaunch";
    cfg.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    UIButton *btn = [UIButton buttonWithConfiguration:cfg primaryAction:[UIAction actionWithHandler:^(UIAction *action) {
        if (self.onRelaunch) self.onRelaunch();
    }]];
    btn.translatesAutoresizingMaskIntoConstraints = NO;
    btn.hidden = YES;
    [self.view addSubview:btn];
    self.relaunchButton = btn;

    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [label.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:24],
        [label.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-24],
        [label.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor],
        [btn.topAnchor constraintEqualToAnchor:label.bottomAnchor constant:20],
        [btn.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
    ]];
}

- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
/* A thumb on a stick near an edge plays the game: iOS takes a second swipe there for its own gestures. */
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }

/* Key presses go to the first responder. The launcher is it until the game starts (daisy_launch). */
- (BOOL)canBecomeFirstResponder { return YES; }
- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    presses = pe2_ios_handle_presses(presses, YES);
    if (presses.count) [super pressesBegan:presses withEvent:event];
}
- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    presses = pe2_ios_handle_presses(presses, NO);
    if (presses.count) [super pressesEnded:presses withEvent:event];
}
- (void)pressesCancelled:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    presses = pe2_ios_handle_presses(presses, NO);
    if (presses.count) [super pressesCancelled:presses withEvent:event];
}
@end

typedef struct {
    void (^completion)(NSString *summary);
} GuestLaunchCtx;

static void *guestThreadMain(void *arg) {
    pthread_setname_np("game main");
    @autoreleasepool {
        GuestLaunchCtx *ctx = (GuestLaunchCtx *)arg;
        void (^completion)(NSString *) = ctx->completion;
        free(ctx);

        char winErr[160] = {0};
        if (pe2_arm64_init_window(winErr, sizeof winErr) != 0) {
            NSString *msg = [NSString stringWithFormat:@"Memory layout failed: %s", winErr[0] ? winErr : "unknown"];
            if (completion) completion(msg);
            return NULL;
        }

        NSError *error = nil;
        NSURL *root = prepareWritableGameRoot(&error);
        if (!root) {
            NSString *msg = [NSString stringWithFormat:@"Could not prepare writable game data.\n%@",
                             error.localizedDescription ?: @"Unknown error"];
            if (completion) completion(msg);
            return NULL;
        }

#ifdef DAISY_MODS
        daisy_mod_start(root);
#endif
        setenv("PE2_ROOT", root.fileSystemRepresentation, 1);
        static BOOL runtimeInitialized = NO;
        if (!runtimeInitialized) {
            char *argv[] = {(char *)pe2_program_exe, NULL};
            pe2_init(1, argv);
            runtimeInitialized = YES;
        }
        pe2_set_cwd_win(pe2_gamedir_win);

        char exeWin[512];
        snprintf(exeWin, sizeof exeWin, "%s\\%s", pe2_gamedir_win, pe2_module_rel(pe2_program_exe));
        const char *options = getenv("PE2_ARGS") ?: pe2_ios_args;
        char *copy = options ? strdup(options) : NULL, *rest = copy, *av[64];
        int ac = 0;
        for (char *t; ac < 64 && (t = strsep(&rest, ",")); ) if (*t) av[ac++] = t;
        pe2_set_cmdline(exeWin, ac, av);
        free(copy);

#ifndef DAISY_GUEST_STEAM_API
        if (pe2_ios_steam_appid) pe2_ios_steam_begin();
#endif

        NSString *summary = nil;
        g_exit_armed = 1;
        if (setjmp(g_exit_jmp) == 0) {
            pe2_run(pe2_program_exe);
            summary = [NSString stringWithFormat:@"%@ exited normally.", appDisplayName()];
        } else {
            summary = [NSString stringWithFormat:@"%@ exited (code %u at %#x).",
                       appDisplayName(), g_exit_code, g_exit_caller];
        }
        g_exit_armed = 0;

#ifndef DAISY_GUEST_STEAM_API
        NSString *steamProblem = pe2_ios_steam_appid ? pe2_ios_steam_problem() : nil;
        if (steamProblem) summary = [summary stringByAppendingFormat:@"\n\n%@", steamProblem];
        if (pe2_ios_steam_appid) pe2_ios_steam_finish();
#endif
        if (completion) completion(summary);
    }
    return NULL;
}

@interface DaisySceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@property(nonatomic, strong) DaisyRootViewController *rootVC;
@property(nonatomic) BOOL running;
@end

@implementation DaisySceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)connectionOptions {
    (void)session; (void)connectionOptions;
    if (![scene isKindOfClass:[UIWindowScene class]]) return;
    UIWindowScene *ws = (UIWindowScene *)scene;

    self.window = [[UIWindow alloc] initWithWindowScene:ws];
    self.rootVC = [DaisyRootViewController new];
    __weak typeof(self) weakSelf = self;
    self.rootVC.onRelaunch = ^{ [weakSelf startGame]; };
    self.window.rootViewController = self.rootVC;
    [self.window makeKeyAndVisible];
#ifdef DAISY_TOUCH_CONTROLLER
    daisy_touch_install(self.window);
#endif

    [NSNotificationCenter.defaultCenter addObserverForName:DaisyIOSStatusNotification
                                                    object:nil
                                                     queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification *note) {
        if ([note.object isKindOfClass:NSString.class]) {
            weakSelf.rootVC.statusLabel.text = note.object;
        }
    }];

    [self startGame];
}

- (void)startGame {
    if (self.running) return;
    self.running = YES;
    self.rootVC.relaunchButton.hidden = YES;
    __weak typeof(self) weakSelf = self;
    daisy_launch(self.rootVC, gameRoot(), ^{ [weakSelf launchGuest]; });
}

- (void)launchGuest {
    self.rootVC.statusLabel.text = [NSString stringWithFormat:@"Starting %@…", appDisplayName()];
    pe2_ios_attach_windows(self.rootVC.view);

    __weak typeof(self) weakSelf = self;
    GuestLaunchCtx *ctx = calloc(1, sizeof(*ctx));
    ctx->completion = ^(NSString *summary) {
        NSLog(@"[DAISY iOS] %@", summary ?: @"Stopped.");
        dispatch_async(dispatch_get_main_queue(), ^{
            pe2_ios_remove_windows();
            weakSelf.running = NO;
            weakSelf.rootVC.statusLabel.text = summary ?: @"Stopped.";
            weakSelf.rootVC.relaunchButton.hidden = NO;
        });
    };

    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 8u << 20);
    pthread_attr_set_qos_class_np(&attr, QOS_CLASS_USER_INTERACTIVE, 0);   // its frames are what the player sees
    if (pthread_create(&th, &attr, guestThreadMain, ctx) == 0) {
        pthread_detach(th);
    } else {
        free(ctx);
        self.running = NO;
        self.rootVC.statusLabel.text = @"Could not create guest thread.";
        self.rootVC.relaunchButton.hidden = NO;
    }
    pthread_attr_destroy(&attr);
}
@end

@interface DaisyAppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation DaisyAppDelegate
- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
    (void)application; (void)launchOptions;
    daisy_background_start();
    return YES;
}

- (UISceneConfiguration *)application:(UIApplication *)application
configurationForConnectingSceneSession:(UISceneSession *)connectingSceneSession
                              options:(UISceneConnectionOptions *)options {
    (void)application; (void)options;
    UISceneConfiguration *cfg = [[UISceneConfiguration alloc] initWithName:@"Default Configuration"
                                                              sessionRole:connectingSceneSession.role];
    cfg.delegateClass = DaisySceneDelegate.class;
    return cfg;
}
@end

int main(int argc, char **argv) {
    @autoreleasepool {
#ifdef DAISY_IOS_DIAGNOSTICS
        daisy_logs_start();
#endif
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(DaisyAppDelegate.class));
    }
}
