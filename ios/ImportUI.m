/* First-launch screen for apps built with --external-data. It offers any zip already in the app's Documents folder (Finder,
 * Files or devicectl can put one there), or opens the system picker for a zip or folder. ios/game_import.m does the work. */
#ifdef DAISY_MODS
#import "ModsUI.h"
#endif
#import "ImportUI.h"
#import "game_import.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <stdatomic.h>

static NSURL *manifestURL(void) { return [NSBundle.mainBundle URLForResource:@"GameFiles" withExtension:@"plist"]; }

BOOL daisy_external_data(void) {
    return manifestURL() && ![NSBundle.mainBundle URLForResource:@"data" withExtension:nil];
}

static NSString *sizeText(unsigned long long n) {
    return [NSByteCountFormatter stringFromByteCount:(long long)n countStyle:NSByteCountFormatterCountStyleFile];
}

@interface DaisyImportController : UIViewController <UIDocumentPickerDelegate>
@property(nonatomic, strong) DaisyGameFiles *files;
@property(nonatomic, copy) dispatch_block_t start;
@end

@implementation DaisyImportController {
    UILabel *_heading, *_detail;
    UIProgressView *_bar;
    UIButton *_found, *_zip, *_folder, *_cancel;
    NSURL *_foundURL;
    BOOL _busy;
    atomic_bool _stop;
}

- (UIButton *)button:(NSString *)title filled:(BOOL)filled action:(SEL)action {
    UIButtonConfiguration *c = filled ? UIButtonConfiguration.filledButtonConfiguration : UIButtonConfiguration.grayButtonConfiguration;
    c.title = title;
    c.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    c.titleLineBreakMode = NSLineBreakByTruncatingMiddle;
    UIButton *b = [UIButton buttonWithConfiguration:c primaryAction:nil];
    [b addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return b;
}

- (UILabel *)label:(UIFontTextStyle)style {
    UILabel *l = [UILabel new];
    l.font = [UIFont preferredFontForTextStyle:style];
    l.adjustsFontForContentSizeCategory = YES;
    l.textColor = UIColor.whiteColor;
    l.textAlignment = NSTextAlignmentCenter;
    l.numberOfLines = 0;
    return l;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;
    self.view.backgroundColor = UIColor.blackColor;
    self.view.accessibilityViewIsModal = YES;   /* the host's status label is underneath */
    _heading = [self label:UIFontTextStyleTitle2];
    _detail = [self label:UIFontTextStyleBody];
    _detail.textColor = UIColor.secondaryLabelColor;
    _bar = [[UIProgressView alloc] initWithProgressViewStyle:UIProgressViewStyleDefault];
    _found = [self button:@"" filled:YES action:@selector(importFound)];
    _zip = [self button:@"Choose zip…" filled:NO action:@selector(pickZip)];
    _folder = [self button:@"Choose folder…" filled:NO action:@selector(pickFolder)];
    _cancel = [self button:@"Cancel" filled:NO action:@selector(cancel)];

    UIStackView *stack = [[UIStackView alloc] initWithArrangedSubviews:@[_heading, _detail, _bar, _found, _zip, _folder, _cancel]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 12;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    UIScrollView *scroll = [UIScrollView new];   /* landscape phones and large text */
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    [scroll addSubview:stack];
    [self.view addSubview:scroll];
    UILayoutGuide *safe = self.view.safeAreaLayoutGuide, *content = scroll.contentLayoutGuide;
    NSLayoutConstraint *width = [stack.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor constant:-48];
    width.priority = UILayoutPriorityDefaultHigh;
    NSLayoutConstraint *middle = [stack.centerYAnchor constraintEqualToAnchor:content.centerYAnchor];
    [NSLayoutConstraint activateConstraints:@[
        [scroll.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor],
        [scroll.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor],
        [content.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor],
        [content.heightAnchor constraintGreaterThanOrEqualToAnchor:scroll.frameLayoutGuide.heightAnchor],
        [stack.topAnchor constraintGreaterThanOrEqualToAnchor:content.topAnchor constant:16],
        [stack.bottomAnchor constraintLessThanOrEqualToAnchor:content.bottomAnchor constant:-16],
        [stack.centerXAnchor constraintEqualToAnchor:content.centerXAnchor],
        [stack.widthAnchor constraintLessThanOrEqualToConstant:460], width, middle,
    ]];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(lookAgain)
                                               name:UIApplicationDidBecomeActiveNotification object:nil];
    [self check];
}

- (BOOL)prefersStatusBarHidden { return YES; }

- (void)setBusy:(BOOL)busy {
    _busy = busy;
    atomic_store(&_stop, false);
    UIApplication.sharedApplication.idleTimerDisabled = busy;
    _bar.hidden = _cancel.hidden = !busy;
    _bar.progress = 0;
    _zip.hidden = _folder.hidden = busy;
    [self lookAgain];
}

/* A zip put in Documents while this screen is up appears when the app is next active. */
- (void)lookAgain {
    _foundURL = nil;
    NSURL *docs = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSArray *all = [NSFileManager.defaultManager contentsOfDirectoryAtURL:docs includingPropertiesForKeys:@[NSURLContentModificationDateKey]
                                                                  options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    NSDate *newest = nil;
    for (NSURL *u in all) {
        if ([u.pathExtension caseInsensitiveCompare:@"zip"] != NSOrderedSame) continue;
        NSDate *when = nil;
        [u getResourceValue:&when forKey:NSURLContentModificationDateKey error:nil];
        if (!newest || [when compare:newest] == NSOrderedDescending) { newest = when ?: NSDate.distantPast; _foundURL = u; }
    }
    UIButtonConfiguration *c = _found.configuration;
    c.title = [NSString stringWithFormat:@"Import %@", _foundURL.lastPathComponent ?: @""];
    _found.configuration = c;
    _found.hidden = _busy || !_foundURL;
}

- (DaisyProgress)progress {
    __block CFAbsoluteTime last = 0;
    return ^BOOL(NSString *step, unsigned long long done, unsigned long long total) {
        CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
        if (now - last > 0.1) {
            last = now;
            dispatch_async(dispatch_get_main_queue(), ^{
                if (!self->_busy) return;
                self->_bar.progress = total ? (float)((double)done / (double)total) : 0;
                self->_detail.text = [NSString stringWithFormat:@"%@\n%@ of %@", step, sizeText(done), sizeText(total)];
            });
        }
        return !atomic_load(&self->_stop);
    };
}

- (void)check {
    _heading.text = @"Checking game files…";
    _detail.text = nil;
    [self setBusy:YES];
    DaisyProgress progress = [self progress];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError *error = nil;
        NSArray *missing = [self.files missing:progress error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (missing && !missing.count) { [self finish]; return; }
            [self setBusy:NO];
            [self askWith:missing error:error];
        });
    });
}

- (void)askWith:(NSArray *)missing error:(NSError *)error {
    NSString *name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleDisplayName"] ?: @"This game";
    _heading.text = [NSString stringWithFormat:@"%@ needs its game files", name];
    if (error) _detail.text = error.localizedDescription;
    else if (missing.count < self.files.fileCount)
        _detail.text = [NSString stringWithFormat:@"%lu of %lu files are missing or changed in this version. Choose a zip or folder that has them.",
                        (unsigned long)missing.count, (unsigned long)self.files.fileCount];
    else
        _detail.text = [NSString stringWithFormat:@"Choose the game zip made for this app, or its unzipped folder. This is needed once and uses %@. App updates keep it.",
                        sizeText(self.files.totalBytes)];
}

- (void)pick:(UTType *)type {
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[type] asCopy:NO];
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}
- (void)pickZip { [self pick:UTTypeZIP]; }
- (void)pickFolder { [self pick:UTTypeFolder]; }
- (void)importFound { if (_foundURL) [self importFrom:_foundURL]; }
- (void)cancel { atomic_store(&_stop, true); }
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)picker;
    if (urls.firstObject) [self importFrom:urls.firstObject];
}

- (void)importFrom:(NSURL *)url {
    if (_busy) return;
    _heading.text = @"Importing game files";
    _detail.text = [NSString stringWithFormat:@"Opening %@…", url.lastPathComponent];
    [self setBusy:YES];
    DaisyProgress progress = [self progress];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        BOOL scoped = [url startAccessingSecurityScopedResource];
        __block BOOL ok = NO;
        __block NSError *failure = nil;
        NSError *coordination = nil;
        /* Coordination also downloads a file that is still in iCloud. */
        [[NSFileCoordinator new] coordinateReadingItemAtURL:url options:NSFileCoordinatorReadingWithoutChanges
                                                      error:&coordination byAccessor:^(NSURL *readable) {
            NSError *e = nil;
            ok = [self.files importFrom:readable progress:progress error:&e];
            failure = e;
        }];
        if (scoped) [url stopAccessingSecurityScopedResource];
        NSError *error = failure ?: coordination;
        NSLog(@"[DAISY iOS] game import: %@", ok ? @"complete" : error.localizedDescription);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setBusy:NO];
            if (!ok) { [self askWith:nil error:error]; return; }
            if ([url isEqual:self->_foundURL]) [self offerToDelete:url];
            else [self finish];
        });
    });
}

- (void)offerToDelete:(NSURL *)url {
    NSNumber *size = nil;
    [url getResourceValue:&size forKey:NSURLFileSizeKey error:nil];
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Import complete"
        message:[NSString stringWithFormat:@"Delete %@ from this device to free %@? The installed game does not need it.",
                 url.lastPathComponent, sizeText(size.unsignedLongLongValue)]
        preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"Keep" style:UIAlertActionStyleCancel handler:^(UIAlertAction *x) { (void)x; [self finish]; }]];
    [a addAction:[UIAlertAction actionWithTitle:@"Delete zip" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *x) {
        (void)x;
        NSError *e = nil;
        if (![NSFileManager.defaultManager removeItemAtURL:url error:&e]) NSLog(@"[DAISY iOS] could not delete the zip: %@", e);
        [self finish];
    }]];
    [self presentViewController:a animated:YES completion:nil];
}

- (void)finish {
    UIApplication.sharedApplication.idleTimerDisabled = NO;
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self willMoveToParentViewController:nil];
    [self.view removeFromSuperview];
    [self removeFromParentViewController];
    dispatch_block_t start = self.start;
    self.start = nil;
    if (start) start();
}
@end

void daisy_with_game_files(UIViewController *host, NSURL *root, dispatch_block_t start) {
#ifdef DAISY_MODS
    dispatch_block_t launch = start;
    start = ^{ daisy_mod_launch(host,root,launch); };
#endif
    if (!daisy_external_data()) { start(); return; }
    DaisyImportController *c = [DaisyImportController new];
    c.files = [[DaisyGameFiles alloc] initWithManifest:manifestURL() root:root];
    c.start = start;
    [host addChildViewController:c];
    c.view.frame = host.view.bounds;
    c.view.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [host.view addSubview:c.view];
    [c didMoveToParentViewController:host];
}
