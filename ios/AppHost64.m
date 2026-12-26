/* Generic UIKit host for DAISY 64-bit (PE32+ / w64) iOS / iPadOS applications.
 *
 * Lifecycle:
 *  1. Starts UIKit on the main thread (UIApplicationMain) with a full-screen container view.
 *  2. Brings Application Support/<AppName>/data up to date with the bundled `data/` (ios/seed_data.m), or, for an app
 *     built with --external-data, has it from the game zip or folder the player chose. ios/Launcher.m comes first.
 *  3. Sets W64_ROOT (and optional W64_SUB / W64_ARGS) and launches the 64-bit guest thread (8 MiB stack).
 *  4. Calls w64_init(), w64_prepare(), w64_load() for every bundled DLL, and w64_run() for the main EXE.
 *  5. Forwards hardware keyboard presses and provides the root view/VC for w64/user32.m UIKit windows & alerts.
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
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "w64/w64.h"
#import "seed_data.h"
#import "LaunchOptions.h"
#import "Launcher.h"

extern const w64_mod *const app_mods[];
extern void w64_prepare(const w64_mod *, int, char **);
extern int w64_map_images(char *err, size_t errcap);
extern void w64_ios_host_sized(UIView *host);
extern BOOL w64_ios_handle_presses(NSSet<UIPress *> *presses, BOOL down);
extern int w64_ios_wants_lock(void);

__attribute__((weak)) const char *daisy64_ios_app_name = NULL;
__attribute__((weak)) const char *daisy64_ios_sub = NULL;
__attribute__((weak)) const char *daisy64_ios_args = NULL;
__attribute__((weak)) const uint32_t pe2_ios_steam_appid = 0;     // a project made before 64-bit games had Steam
const char *daisy_built_options(void) { return daisy64_ios_args ?: ""; }
__attribute__((weak)) int w64_offline = 0;

static UIView *g_host_view = nil;
static UIViewController *g_root_vc = nil;
static NSString *const Daisy64StatusNotification = @"Daisy64StatusNotification";

UIView *w64_ios_host_view(void) { return g_host_view; }
UIViewController *w64_ios_root_vc(void) { return g_root_vc; }

static NSString *appDisplayName(void) {
    if (daisy64_ios_app_name && daisy64_ios_app_name[0]) {
        return [NSString stringWithUTF8String:daisy64_ios_app_name];
    }
    NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"]
                  ?: [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"];
    return name.length ? name : @"DAISY64App";
}

static void reportStatus(NSString *msg) {
    if (!msg) return;
    NSLog(@"[DAISY64 iOS] %@", msg);
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSNotificationCenter.defaultCenter postNotificationName:Daisy64StatusNotification object:msg];
    });
}

/* Writable program folder: Application Support/<AppName>/data, kept up to date by ios/seed_data.m. */
static NSURL *gameRoot(void) {
    NSURL *support = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                          inDomains:NSUserDomainMask].firstObject;
    return [support URLByAppendingPathComponent:appDisplayName() isDirectory:YES];
}

static NSURL *prepareWritableDataDir(NSError **error) {
    return daisy_seed_writable_data(gameRoot(), NO, ^(NSString *m) { reportStatus(m); }, error);
}

@interface Daisy64RootViewController : UIViewController
@property(nonatomic, strong) UILabel *statusLabel;
@property(nonatomic, strong) UIView *canvasHost;
@end

@implementation Daisy64RootViewController
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;

    UILabel *label = [UILabel new];
    label.translatesAutoresizingMaskIntoConstraints = NO;
    label.textColor = [UIColor colorWithWhite:0.92 alpha:1.0];
    label.font = [UIFont monospacedSystemFontOfSize:15 weight:UIFontWeightRegular];
    label.numberOfLines = 0;
    label.textAlignment = NSTextAlignmentCenter;
    label.text = [NSString stringWithFormat:@"Starting %@ (64-bit)…", appDisplayName()];
    [self.view addSubview:label];
    self.statusLabel = label;

    UIView *host = [[UIView alloc] initWithFrame:self.view.bounds];
    host.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    host.backgroundColor = UIColor.clearColor;
    [self.view addSubview:host];
    self.canvasHost = host;
    g_host_view = host;

    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [label.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:24],
        [label.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-24],
        [label.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor],
    ]];
}

- (void)viewDidLayoutSubviews { [super viewDidLayoutSubviews]; w64_ios_host_sized(self.canvasHost); }
/* PC games are made for a wide screen: a phone held upright when the game starts turns the picture, not the game. */
- (UIInterfaceOrientationMask)supportedInterfaceOrientations { return UIInterfaceOrientationMaskLandscape; }
/* A program that holds the pointer gets an iPad's mouse as movement (w64/user32.m). iPadOS may refuse. */
- (BOOL)prefersPointerLocked { return w64_ios_wants_lock(); }
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
/* A thumb on a stick near an edge plays the game: iOS takes a second swipe there for its own gestures. */
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }

/* Key presses go to the first responder. The launcher is it until the game starts (daisy_launch). */
- (BOOL)canBecomeFirstResponder { return YES; }
- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    if (!w64_ios_handle_presses(presses, YES)) [super pressesBegan:presses withEvent:event];
}
- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    if (!w64_ios_handle_presses(presses, NO)) [super pressesEnded:presses withEvent:event];
}
- (void)pressesCancelled:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)event {
    if (!w64_ios_handle_presses(presses, NO)) [super pressesCancelled:presses withEvent:event];
}
@end

static void *guest64ThreadMain(void *arg) {
    pthread_setname_np("game main");
    (void)arg;
    @autoreleasepool {
        NSError *err = nil;
        NSURL *dataDir = prepareWritableDataDir(&err);
        if (!dataDir) {
            reportStatus([NSString stringWithFormat:@"Failed to prepare data folder:\n%@",
                          err.localizedDescription ?: @"unknown error"]);
            return NULL;
        }
#ifdef DAISY_MODS
        daisy_mod_start(gameRoot());
#endif
        setenv("W64_ROOT", dataDir.fileSystemRepresentation, 1);
        if (daisy64_ios_sub && daisy64_ios_sub[0]) setenv("W64_SUB", daisy64_ios_sub, 0);

        char *av[64];
        int ac = 0;
        av[ac++] = (char *)"app.exe";
        const char *extra = getenv("W64_ARGS");
        char *copy = (extra && *extra) ? strdup(extra) : NULL;
        if (copy) {
            for (char *t = strtok(copy, ","); t && ac < 63; t = strtok(NULL, ",")) av[ac++] = t;
        } else ac += daisy_start_options(av + ac, 63 - ac);
        av[ac] = NULL;

        int last = 0;
        while (app_mods[last] && app_mods[last + 1]) last++;
        if (!app_mods[last]) {
            reportStatus(@"No 64-bit Windows modules linked.");
            free(copy);
            return NULL;
        }

        char mapErr[2048] = {0};
        if (w64_map_images(mapErr, sizeof mapErr) != 0) {
            const w64_mod *mainMod = app_mods[last];
            size_t mlen = mainMod ? strlen(mainMod->name) : 0;
            BOOL isMainExe = mlen > 0 && strncmp(mapErr, mainMod->name, mlen) == 0 && mapErr[mlen] == ':'
                             && mainMod->base >= 0x100000000ULL;
            NSString *hint = isMainExe
                ? @"This is the main executable's own address, which --base64 does not move."
                : @"Rebuild with --base64 set to the start of a free range. The log has the details.";
            reportStatus([NSString stringWithFormat:@"Memory mapping failed:\n%s\n\n%@",
                          mapErr[0] ? mapErr : "unable to map 64-bit Windows image", hint]);
            free(copy);
            return NULL;
        }

        w64_init();
        w64_prepare(app_mods[last], ac, av);
        for (int i = 0; i < last; i++) {
            if (w64_load(app_mods[i])) {
                reportStatus([NSString stringWithFormat:@"Failed to load DLL %s", app_mods[i]->name]);
                free(copy);
                return NULL;
            }
        }
        int r = w64_run(app_mods[last], ac, av);
        fflush(NULL);
        free(copy);
        reportStatus([NSString stringWithFormat:@"%@ exited (code %d).", appDisplayName(), r]);
    }
    return NULL;
}

@interface DaisySceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@property(nonatomic, strong) Daisy64RootViewController *rootVC;
@end

@implementation DaisySceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)connectionOptions {
    (void)session; (void)connectionOptions;
    if (![scene isKindOfClass:[UIWindowScene class]]) return;
    UIWindowScene *ws = (UIWindowScene *)scene;

    self.window = [[UIWindow alloc] initWithWindowScene:ws];
    self.rootVC = [Daisy64RootViewController new];
    g_root_vc = self.rootVC;
    self.window.rootViewController = self.rootVC;
    [self.window makeKeyAndVisible];
#ifdef DAISY_TOUCH_CONTROLLER
    daisy_touch_install(self.window);
#endif

    __weak typeof(self) weakSelf = self;
    [NSNotificationCenter.defaultCenter addObserverForName:Daisy64StatusNotification
                                                    object:nil
                                                     queue:NSOperationQueue.mainQueue
                                                usingBlock:^(NSNotification *note) {
        if ([note.object isKindOfClass:NSString.class]) {
            weakSelf.rootVC.statusLabel.text = note.object;
        }
    }];

    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ daisy_launch(self.rootVC, gameRoot(), ^{
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 8 << 20);
        pthread_attr_set_qos_class_np(&at, QOS_CLASS_USER_INTERACTIVE, 0);   // its frames are what the player sees
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_create(&t, &at, guest64ThreadMain, NULL);
        pthread_attr_destroy(&at);
    }); });
}
@end

@interface Daisy64AppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation Daisy64AppDelegate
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
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(Daisy64AppDelegate.class));
    }
}
