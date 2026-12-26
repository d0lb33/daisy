#import "Library.h"
#import "GameSign.h"
#import "LaunchOptions.h"
#import "daisy_ios.h"
#import "game_import.h"
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#undef mainBundle

// ---------------------------------------------------------------- what the runtime knows of the game

static const pe2_modreg noModules[1];
static const pe2_apiarg noArgs[1];
static const uint32_t zero;
static const char *transplant = "Transplant", *nothing = "";
const pe2_modreg (*daisy_modules_at)[] = (const void *)&noModules;
const pe2_apiarg (*daisy_api_args_at)[] = (const void *)&noArgs;
const uint32_t *daisy_napi_args_at = &zero, *daisy_steam_appid_at = &zero;
const char **daisy_program_exe_at = &nothing, **daisy_app_name_at = &transplant, **daisy_movies_dir_at = &nothing,
           **daisy_bundle_id_at = &nothing, **daisy_args_at = &nothing;
extern void *daisy_ways_at;

extern void a64_leave(void), a64_safepoint(void), a64_spin(void), a64_unimpl(void), a64_trap(void), a64_cpuid(void), a64_rdtsc(void);

static NSBundle *chosenGame;
static NSUserDefaults *chosenSettings;
@implementation NSBundle (DaisyLibrary)
+ (NSBundle *)daisyGameBundle { return chosenGame ?: NSBundle.mainBundle; }
@end
NSUserDefaults *daisy_game_defaults(void) { return chosenSettings ?: NSUserDefaults.standardUserDefaults; }

static NSError *fail(NSString *format, ...) NS_FORMAT_FUNCTION(1, 2);
static NSError *fail(NSString *format, ...) {
    va_list ap;
    va_start(ap, format);
    NSString *s = [[NSString alloc] initWithFormat:format arguments:ap];
    va_end(ap);
    return [NSError errorWithDomain:@"TransplantLibrary" code:1 userInfo:@{NSLocalizedDescriptionKey: s}];
}

// ---------------------------------------------------------------- the games that are here

static NSFileManager *fm(void) { return NSFileManager.defaultManager; }
static NSURL *under(NSString *folder) {
    NSURL *u = [[fm() URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:folder isDirectory:YES];
    [fm() createDirectoryAtURL:u withIntermediateDirectories:YES attributes:nil error:nil];
    return u;
}
static NSURL *packages(void) {
    const char *test = getenv("PE2_PACKAGES");      // a test has games that are unpacked and signed already
    return test ? [NSURL fileURLWithPath:@(test) isDirectory:YES] : under(@"Library");
}
NSURL *daisy_library_root(void) { return [under(@"Games") URLByAppendingPathComponent:chosenGame.bundleIdentifier ?: @"none" isDirectory:YES]; }
static NSURL *libraryOf(NSURL *game) { return [game URLByAppendingPathComponent:@"game.dylib"]; }

static NSDictionary *infoOf(NSURL *game) { return [NSDictionary dictionaryWithContentsOfURL:[game URLByAppendingPathComponent:@"Info.plist"]]; }
static NSString *text(NSDictionary *info, NSString *key) { return [info[key] isKindOfClass:NSString.class] ? info[key] : nil; }
/* nil, or why this version of Transplant can not run the game. */
static NSString *mismatch(NSDictionary *info) {
#if TARGET_OS_SIMULATOR
    NSString *sdk = @"iphonesimulator";
#elif TARGET_OS_MACCATALYST
    NSString *sdk = @"maccatalyst";
#else
    NSString *sdk = @"iphoneos";
#endif
    if (![text(info, @"TransplantSDK") isEqual:sdk]) return @"It was made for another kind of device.";
    NSString *mine = [NSString stringWithFormat:@"%016llx", (unsigned long long)DAISY_ABI];
    return [text(info, @"TransplantABI") isEqual:mine] ? nil : @"It was made for another version of Transplant. Build its package again with the tools of this version.";
}

@interface DaisyGame : NSObject
@property(nonatomic, strong) NSURL *folder;
@property(nonatomic, strong) NSString *name, *ident;
@property(nonatomic, strong) UIImage *art;
@property(nonatomic, strong) NSString *problem;
@property(nonatomic) BOOL ready;                    // signed with the certificate that is kept now
@end
@implementation DaisyGame
@end

static NSArray<DaisyGame *> *games(void) {
    NSMutableArray *all = [NSMutableArray array];
    for (NSURL *u in [fm() contentsOfDirectoryAtURL:packages() includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil]) {
        NSDictionary *info = infoOf(u);
        if (!text(info, @"CFBundleIdentifier")) continue;
        DaisyGame *g = [DaisyGame new];
        g.folder = u;
        g.ident = info[@"CFBundleIdentifier"];
        g.name = text(info, @"CFBundleDisplayName") ?: g.ident;
        g.problem = mismatch(info);
        g.ready = daisy_signed(libraryOf(u));
        for (NSString *kind in @[@"jpg", @"png", @"heic"]) g.art = g.art ?: [UIImage imageWithContentsOfFile:[u.path stringByAppendingPathComponent:[@"LauncherArt." stringByAppendingString:kind]]];
        [all addObject:g];
    }
    return [all sortedArrayUsingComparator:^NSComparisonResult(DaisyGame *a, DaisyGame *b) { return [a.name localizedStandardCompare:b.name]; }];
}

/* Unpacks a package beside the others and puts it in place once it is whole. An earlier version of the game goes; its files
 * and saves are elsewhere (daisy_library_root) and stay. */
static BOOL add(NSURL *package, NSString **name, NSError **error) {
    int fd = open(package.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { *error = fail(@"%@ could not be opened: %s", package.lastPathComponent, strerror(errno)); return NO; }
    NSURL *fresh = [packages() URLByAppendingPathComponent:[@".new-" stringByAppendingString:NSUUID.UUID.UUIDString] isDirectory:YES];
    BOOL ok = [fm() createDirectoryAtURL:fresh withIntermediateDirectories:YES attributes:nil error:error] && daisy_unpack_game(fd, fresh, error);
    close(fd);
    if (ok) {
        NSDictionary *info = infoOf(fresh);
        NSString *ident = text(info, @"CFBundleIdentifier"), *why = mismatch(info);
        *name = text(info, @"CFBundleDisplayName") ?: ident;
        if (!ident || !info[@"TransplantABI"] || [ident rangeOfString:@"^[A-Za-z0-9][A-Za-z0-9.-]{0,99}$" options:NSRegularExpressionSearch].location == NSNotFound ||
            ![fm() fileExistsAtPath:libraryOf(fresh).path]) *error = fail(@"%@ is not a Transplant game package.", package.lastPathComponent);
        else if (why) *error = fail(@"%@ can not be added. %@", *name, why);
        else {
            if (!daisy_sign_team() || daisy_sign_name()) ok = daisy_sign(libraryOf(fresh), ident, error);
            NSURL *place = [packages() URLByAppendingPathComponent:[ident stringByAppendingString:@".game"] isDirectory:YES];
            NSURL *old = [packages() URLByAppendingPathComponent:[@".old-" stringByAppendingString:NSUUID.UUID.UUIDString] isDirectory:YES];
            if (ok) {
                BOOL had = [fm() moveItemAtURL:place toURL:old error:nil];
                ok = [fm() moveItemAtURL:fresh toURL:place error:error];
                if (!ok && had) [fm() moveItemAtURL:old toURL:place error:nil];
                [fm() removeItemAtURL:old error:nil];
                [place setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
            }
            if (ok) { fprintf(stderr, "Transplant library: added %s (%s)\n", ident.UTF8String, (*name).UTF8String); return YES; }
        }
    }
    [fm() removeItemAtURL:fresh error:nil];
    fprintf(stderr, "Transplant library: %s was not added: %s\n", package.lastPathComponent.UTF8String, (*error).localizedDescription.UTF8String);
    return NO;
}

/* Signs the game if it has to be, loads its code and points the runtime at it. Not on the main queue: signing takes time. */
static BOOL load(DaisyGame *game, NSError **error) {
    if (game.problem) { *error = fail(@"%@", game.problem); return NO; }
    NSURL *lib = libraryOf(game.folder);
    if (!daisy_signed(lib) && !daisy_sign(lib, game.ident, error)) return NO;
    double start = NSProcessInfo.processInfo.systemUptime;
    void *image = dlopen(lib.fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
    if (!image) {
        NSString *why = @(dlerror() ?: "no reason given");
        fprintf(stderr, "Transplant library: %s did not load: %s\n", game.ident.UTF8String, why.UTF8String);
        /* dlopen names every path it tried. The log has them all, the message only what was wrong with the file. */
        NSString *path = lib.path.stringByResolvingSymlinksInPath, *brief = why;
        for (NSString *part in [why componentsSeparatedByString:@"), '"]) {
            NSRange at = [part rangeOfString:@"' ("];
            if (at.location != NSNotFound && ![part containsString:@"(no such file"]) { brief = [part substringFromIndex:NSMaxRange(at)]; break; }
        }
        for (NSString *long_ in @[path, lib.path]) brief = [brief stringByReplacingOccurrencesOfString:long_ withString:@"game.dylib"];
        *error = fail(@"iOS did not load %@.\n\n%@", game.name, brief);
        return NO;
    }
    daisy_engine engine = {a64_leave, a64_safepoint, a64_spin, a64_unimpl, a64_trap, a64_cpuid, a64_rdtsc};
    daisy_game_entry_fn entry = (daisy_game_entry_fn)dlsym(image, DAISY_GAME_ENTRY);
    const daisy_game *g = entry ? entry(&engine, sizeof engine) : NULL;
    if (!g || g->magic != DAISY_GAME_MAGIC || g->size != sizeof *g || g->abi != DAISY_ABI) { *error = fail(@"%@ was made for another version of Transplant.", game.name); return NO; }
    daisy_modules_at = g->modules;
    daisy_api_args_at = g->api_args;
    daisy_napi_args_at = g->napi_args;
    daisy_steam_appid_at = g->steam_appid;
    daisy_program_exe_at = g->program_exe;
    daisy_app_name_at = g->app_name;
    daisy_movies_dir_at = g->movies_dir;
    daisy_bundle_id_at = g->bundle_id;
    daisy_args_at = g->args;
    daisy_ways_at = g->ways;
    chosenGame = [NSBundle bundleWithURL:game.folder];
    chosenSettings = [[NSUserDefaults alloc] initWithSuiteName:[@"game." stringByAppendingString:game.ident]];
    fprintf(stderr, "Transplant library: %s loaded in %.2f s\n", game.ident.UTF8String, NSProcessInfo.processInfo.systemUptime - start);
    return YES;
}

// ---------------------------------------------------------------- the list

static NSString *const packageEnding = @"transplant";
enum { Games, Found, Signing };

@interface DaisyLibraryList : UITableViewController <UIDocumentPickerDelegate>
@property(nonatomic, copy) dispatch_block_t chosen;
@end

@implementation DaisyLibraryList {
    NSArray<DaisyGame *> *_games;
    NSArray<NSURL *> *_found;                       // packages and certificates in the app's Documents folder
    NSString *_who;
    NSDate *_until;
    BOOL _busy;
}
- (instancetype)init { return [super initWithStyle:UITableViewStyleInsetGrouped]; }
- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Transplant";
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeAlways;
    UIBarButtonItem *plus = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemAdd target:self action:@selector(pickGame)];
    plus.accessibilityLabel = @"Add a game";
    self.navigationItem.rightBarButtonItem = plus;
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(look) name:UIApplicationDidBecomeActiveNotification object:nil];
    [self look];
}
- (void)look {
    if (_busy) return;
    _games = games();
    _who = daisy_sign_name();
    _until = daisy_sign_until();
    NSMutableArray *found = [NSMutableArray array];
    NSURL *docs = [fm() URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    for (NSURL *u in [fm() contentsOfDirectoryAtURL:docs includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil])
        if ([@[packageEnding, @"p12", @"pfx"] containsObject:u.pathExtension.lowercaseString]) [found addObject:u];
    _found = [found sortedArrayUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b) { return [a.lastPathComponent localizedStandardCompare:b.lastPathComponent]; }];
    [self.tableView reloadData];
}

/* Runs work away from the main queue with a note of what it is, then says what went wrong, or goes on. */
- (void)during:(NSString *)what do:(NSError *(^)(void))work then:(dispatch_block_t)then {
    if (_busy) return;
    _busy = YES;
    UIAlertController *note = [UIAlertController alertControllerWithTitle:what message:nil preferredStyle:UIAlertControllerStyleAlert];
    [self presentViewController:note animated:YES completion:^{
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSError *e = work();
            dispatch_async(dispatch_get_main_queue(), ^{
                [note dismissViewControllerAnimated:YES completion:^{
                    self->_busy = NO;
                    [self look];
                    if (e) [self tell:@"That did not work" message:e.localizedDescription];
                    else if (then) then();
                }];
            });
        });
    }];
}
- (void)tell:(NSString *)title message:(NSString *)message {
    UIAlertController *a = [UIAlertController alertControllerWithTitle:title message:message preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:a animated:YES completion:nil];
}
/* What was added is no longer needed in Documents. The person decides. */
- (void)offerToDelete:(NSURL *)file title:(NSString *)title message:(NSString *)message {
    NSURL *docs = [fm() URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    if (![file.URLByDeletingLastPathComponent.URLByResolvingSymlinksInPath.path isEqual:docs.URLByResolvingSymlinksInPath.path]) { [self tell:title message:message]; return; }
    UIAlertController *a = [UIAlertController alertControllerWithTitle:title message:[NSString stringWithFormat:@"%@\n\nTransplant no longer needs %@.", message, file.lastPathComponent]
                                                        preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"Keep File" style:UIAlertActionStyleCancel handler:nil]];
    [a addAction:[UIAlertAction actionWithTitle:@"Delete File" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *x) { (void)x; [fm() removeItemAtURL:file error:nil]; [self look]; }]];
    [self presentViewController:a animated:YES completion:nil];
}

/* With the file in reach, and downloaded if it is still in iCloud. */
static NSError *reading(NSURL *file, NSError *(^work)(NSURL *)) {
    __block NSError *e = nil;
    NSError *coordination = nil;
    BOOL scoped = [file startAccessingSecurityScopedResource];
    [[NSFileCoordinator new] coordinateReadingItemAtURL:file options:NSFileCoordinatorReadingWithoutChanges error:&coordination byAccessor:^(NSURL *u) { e = work(u); }];
    if (scoped) [file stopAccessingSecurityScopedResource];
    return coordination ?: e;
}
- (void)addGame:(NSURL *)file {
    __block NSString *name = nil;
    [self during:@"Adding the game" do:^NSError *{
        return reading(file, ^NSError *(NSURL *u) { NSError *e = nil; NSString *n = nil; BOOL ok = add(u, &n, &e); name = n; return ok ? nil : e; });
    } then:^{
        BOOL needs = daisy_sign_team() && !daisy_sign_name();
        [self offerToDelete:file title:[name stringByAppendingString:@" was added"]
                    message:needs ? @"Add your signing certificate next. iOS needs the game to be signed." : @"It is signed. Tap it to play."];
    }];
}
- (void)addCertificate:(NSURL *)file {
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Certificate password" message:file.lastPathComponent preferredStyle:UIAlertControllerStyleAlert];
    [a addTextFieldWithConfigurationHandler:^(UITextField *f) { f.secureTextEntry = YES; f.placeholder = @"Password"; }];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    __weak UIAlertController *weak = a;
    [a addAction:[UIAlertAction actionWithTitle:@"Add" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) {
        (void)x;
        NSString *password = weak.textFields.firstObject.text;
        [self during:@"Adding the certificate" do:^NSError *{
            return reading(file, ^NSError *(NSURL *u) {
                NSError *e = nil;
                NSData *d = [NSData dataWithContentsOfURL:u options:0 error:&e];
                return d && daisy_sign_keep(d, password, &e) ? nil : e;
            });
        } then:^{ [self offerToDelete:file title:@"Certificate added" message:@"Transplant signs your games with it. Its key stays in this device's keychain."]; }];
    }]];
    [self presentViewController:a animated:YES completion:nil];
}
- (void)take:(NSURL *)file {
    if ([file.pathExtension caseInsensitiveCompare:packageEnding] == NSOrderedSame) [self addGame:file];
    else [self addCertificate:file];
}
- (void)pick:(NSArray<UTType *> *)types {
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types asCopy:NO];
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}
- (void)pickGame { [self pick:@[[UTType typeWithFilenameExtension:packageEnding] ?: UTTypeData, UTTypeZIP]]; }
- (void)pickCertificate { [self pick:@[[UTType typeWithFilenameExtension:@"p12"] ?: UTTypeData, UTTypePKCS12]]; }
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)picker;
    NSURL *u = urls.firstObject;
    if (u) dispatch_async(dispatch_get_main_queue(), ^{ [self take:u]; });
}

- (void)play:(DaisyGame *)game {
    if (!game.ready && !game.problem && daisy_sign_team() && !_who) {
        UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Add your certificate first"
            message:@"iOS runs a game only when it is signed. Use the certificate you signed Transplant with, as a .p12 file." preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
        [a addAction:[UIAlertAction actionWithTitle:@"Choose File" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { (void)x; [self pickCertificate]; }]];
        [self presentViewController:a animated:YES completion:nil];
        return;
    }
    [self during:[@"Opening " stringByAppendingString:game.name] do:^NSError *{ NSError *e = nil; return load(game, &e) ? nil : e; } then:^{ if (self.chosen) self.chosen(); }];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView *)t { (void)t; return 3; }
- (NSInteger)tableView:(UITableView *)t numberOfRowsInSection:(NSInteger)s {
    (void)t;
    return s == Games ? MAX((NSInteger)_games.count, 1) : s == Found ? (NSInteger)_found.count : daisy_sign_team() ? 1 : 0;
}
- (NSString *)tableView:(UITableView *)t titleForHeaderInSection:(NSInteger)s {
    (void)t;
    return s == Found && _found.count ? @"In Transplant's folder" : s == Signing && daisy_sign_team() ? @"Signing certificate" : nil;
}
- (NSString *)tableView:(UITableView *)t titleForFooterInSection:(NSInteger)s {
    (void)t;
    if (s != Signing || !daisy_sign_team()) return nil;
    return [NSString stringWithFormat:@"Transplant signs games on this device with your certificate. It has to be for team %@, the one Transplant was signed for.", daisy_sign_team()];
}
- (UITableViewCell *)tableView:(UITableView *)t cellForRowAtIndexPath:(NSIndexPath *)at {
    (void)t;
    UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
    UIListContentConfiguration *c = UIListContentConfiguration.subtitleCellConfiguration;
    c.secondaryTextProperties.color = UIColor.secondaryLabelColor;
    c.textToSecondaryTextVerticalPadding = 3;
    if (at.section == Games && !_games.count) {
        c.text = @"No games yet";
        c.secondaryText = @"Tap + and choose a game package, or put one in Transplant's folder in Files.";
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
    } else if (at.section == Games) {
        DaisyGame *g = _games[(NSUInteger)at.row];
        c.text = g.name;
        c.textProperties.font = [UIFont systemFontOfSize:20 weight:UIFontWeightSemibold];
        c.secondaryText = g.problem ? @"Not for this version of Transplant" : g.ready ? @"Ready to play" :
            daisy_sign_team() && !_who ? @"Needs your signing certificate" : @"Will be signed when you open it";
        c.image = g.art ?: [UIImage systemImageNamed:@"gamecontroller.fill"];
        c.imageProperties.maximumSize = c.imageProperties.reservedLayoutSize = CGSizeMake(64, 64);
        c.imageProperties.cornerRadius = 12;
        c.directionalLayoutMargins = NSDirectionalEdgeInsetsMake(12, 16, 12, 12);
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    } else if (at.section == Found) {
        NSURL *u = _found[(NSUInteger)at.row];
        BOOL game = [u.pathExtension caseInsensitiveCompare:packageEnding] == NSOrderedSame;
        c.text = [@"Add " stringByAppendingString:u.lastPathComponent];
        c.secondaryText = game ? @"Game package" : @"Certificate";
        c.image = [UIImage systemImageNamed:game ? @"plus.circle.fill" : @"key.fill"];
    } else {
        NSDateFormatter *f = [NSDateFormatter new];
        f.dateStyle = NSDateFormatterMediumStyle;
        c.text = _who ?: @"Add a certificate";
        c.secondaryText = _who ? _until ? [@"Good until " stringByAppendingString:[f stringFromDate:_until]] : nil : @"A .p12 file and its password";
        c.image = [UIImage systemImageNamed:_who ? @"checkmark.seal.fill" : @"key.fill"];
    }
    cell.contentConfiguration = c;
    return cell;
}
- (void)tableView:(UITableView *)t didSelectRowAtIndexPath:(NSIndexPath *)at {
    [t deselectRowAtIndexPath:at animated:YES];
    if (at.section == Games) { if (_games.count) [self play:_games[(NSUInteger)at.row]]; }
    else if (at.section == Found) [self take:_found[(NSUInteger)at.row]];
    else if (!_who) [self pickCertificate];
    else {
        UIAlertController *a = [UIAlertController alertControllerWithTitle:_who message:nil preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"Use Another" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) { (void)x; [self pickCertificate]; }]];
        [a addAction:[UIAlertAction actionWithTitle:@"Remove" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *x) { (void)x; daisy_sign_forget(); [self look]; }]];
        [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
        [self presentViewController:a animated:YES completion:nil];
    }
}
- (UISwipeActionsConfiguration *)tableView:(UITableView *)t trailingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath *)at {
    (void)t;
    if (at.section != Games || !_games.count) return nil;
    DaisyGame *g = _games[(NSUInteger)at.row];
    return [UISwipeActionsConfiguration configurationWithActions:@[[UIContextualAction contextualActionWithStyle:UIContextualActionStyleDestructive title:@"Remove"
        handler:^(UIContextualAction *x, UIView *v, void (^done)(BOOL)) {
        (void)x; (void)v;
        UIAlertController *a = [UIAlertController alertControllerWithTitle:[NSString stringWithFormat:@"Remove %@?", g.name]
            message:@"Its files and saves stay on this device and are there again when you add it back." preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:^(UIAlertAction *y) { (void)y; done(NO); }]];
        [a addAction:[UIAlertAction actionWithTitle:@"Remove" style:UIAlertActionStyleDestructive handler:^(UIAlertAction *y) { (void)y; [fm() removeItemAtURL:g.folder error:nil]; done(YES); [self look]; }]];
        [self presentViewController:a animated:YES completion:nil];
    }]]];
}
@end

void daisy_library(UIWindow *over, dispatch_block_t chosen) {
    chosenGame = nil;
    chosenSettings = nil;
    for (NSURL *u in [fm() contentsOfDirectoryAtURL:packages() includingPropertiesForKeys:nil options:0 error:nil])     // of an import that was cut off
        if ([u.lastPathComponent hasPrefix:@".new-"] || [u.lastPathComponent hasPrefix:@".old-"]) [fm() removeItemAtURL:u error:nil];
    __block UIWindow *window = [[UIWindow alloc] initWithWindowScene:over.windowScene];
    dispatch_block_t go = ^{ window.hidden = YES; window = nil; [over makeKeyWindow]; chosen(); };
    const char *test = getenv("PE2_GAME");          // a test adds what is in Documents and chooses the game itself
    static BOOL tested;
    if (test && !tested && getenv("PE2_ADD")) {
        NSURL *docs = [fm() URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
        for (NSURL *u in [fm() contentsOfDirectoryAtURL:docs includingPropertiesForKeys:nil options:0 error:nil])
            if ([u.pathExtension isEqual:packageEnding]) { NSString *name = nil; NSError *e = nil; add(u, &name, &e); }
    }
    for (DaisyGame *g in test && !tested ? games() : @[]) if ([g.ident isEqual:@(test)]) {
        tested = YES;
        NSError *e = nil;
        if (load(g, &e)) { go(); return; }
    }
    DaisyLibraryList *list = [DaisyLibraryList new];
    list.chosen = go;
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:list];
    nav.navigationBar.prefersLargeTitles = YES;
    window.tintColor = [UIColor colorWithRed:.10 green:.55 blue:.44 alpha:1];
    window.windowLevel = UIWindowLevelNormal + 1;
    window.rootViewController = nav;
    [window makeKeyAndVisible];
}
