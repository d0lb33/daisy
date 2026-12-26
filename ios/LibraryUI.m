/* What the player sees of the library (ios/Library.h): the shelf with the chosen game over the whole screen, a page for each
 * game, adding one, and Transplant's own settings. All of it works by touch, controller and keyboard (ios/PadMenu.h). What
 * is not written yet says so where it stands, and changes nothing. */
#import "Library.h"
#import "Launcher.h"
#import "GameSign.h"
#import "Nearby.h"
#import "GameSource.h"
#import "LaunchOptions.h"
#import "PadMenu.h"
#import "Diagnostics.h"
#import "../runtime/Background.h"
#import <PhotosUI/PhotosUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <unistd.h>
#undef mainBundle

static NSString *const packageEnding = @"transplant", *const samplesKey = @"DaisySampleGames", *const chosenKey = @"DaisyChosenGame", *const nextKey = @"DaisyNextGame";
static NSFileManager *fm(void) { return NSFileManager.defaultManager; }
static NSUserDefaults *prefs(void) { return NSUserDefaults.standardUserDefaults; }
static NSURL *documents(void) { return [fm() URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject; }
static NSString *sizeText(unsigned long long n) { return [NSByteCountFormatter stringFromByteCount:(long long)n countStyle:NSByteCountFormatterCountStyleFile]; }
static NSString *device(void) { return TARGET_OS_MACCATALYST ? @"Mac" : UIDevice.currentDevice.model; }
static BOOL canReopen(void);
static BOOL unsignedApp(void) { return daisy_sign_team() && !daisy_sign_name(); }          // it needs a certificate and has none
static UIFont *heavy(CGFloat size) { return [UIFont systemFontOfSize:size weight:UIFontWeightBlack width:UIFontWidthExpanded]; }
static NSArray<NSURL *> *inDocuments(NSArray<NSString *> *endings) {
    NSMutableArray *found = [NSMutableArray array];
    for (NSURL *u in [fm() contentsOfDirectoryAtURL:documents() includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil])
        if ([endings containsObject:u.pathExtension.lowercaseString]) [found addObject:u];
    return [found sortedArrayUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b) { return [a.lastPathComponent localizedStandardCompare:b.lastPathComponent]; }];
}
static NSString *stateText(DaisyGame *g) {
    BOOL here = [g.ident isEqual:daisy_running()] && !daisy_running_ended();
    if (here) return @"Paused where you left it";
    switch (g.state) {
        case GameNeedsUpdate: return @"Needs an update for this version of Transplant";
        case GameNeedsFiles: return @"Add its game files to play";
        case GameDriveAway: return g.place ? [NSString stringWithFormat:@"Connect %@ to play", g.place] : [NSString stringWithFormat:@"%@ is no longer where it was", g.zip ?: @"The game zip"];
        case GameReady: break;
    }
    if (!g.ready && unsignedApp()) return @"Needs your signing certificate";
    if (!g.played) return @"Ready to play";
    NSDateFormatter *f = [NSDateFormatter new];
    f.dateStyle = NSDateFormatterMediumStyle;
    f.timeStyle = NSDateFormatterNoStyle;
    f.doesRelativeDateFormatting = YES;
    NSString *day = [f stringFromDate:g.played];
    return [@"Last played " stringByAppendingString:[NSCalendar.currentCalendar isDateInToday:g.played] || [NSCalendar.currentCalendar isDateInYesterday:g.played] ? day.localizedLowercaseString : day];
}
static NSString *playText(DaisyGame *g) {
    if ([g.ident isEqual:daisy_running()] && !daisy_running_ended()) return @"Resume";
    if (g.state == GameNeedsUpdate) return @"Update";
    if (g.state == GameNeedsFiles) return @"Add Game Files";
    if (g.state == GameDriveAway) return @"Find Files";
    return !g.ready && unsignedApp() ? @"Add Certificate" : @"Play";
}
static NSString *chipText(DaisyGame *g) {
    if ([g.ident isEqual:daisy_running()] && !daisy_running_ended()) return @"Paused";
    return g.state == GameNeedsUpdate ? @"Update" : g.state == GameNeedsFiles ? @"Needs files" : g.state == GameDriveAway ? @"Not connected" : !g.ready && unsignedApp() ? @"Certificate" : nil;
}

// ---------------------------------------------------------------- work that takes a moment

@interface DaisyWorking : UIViewController
@end
@implementation DaisyWorking { NSString *_what; }
+ (DaisyWorking *)on:(NSString *)what {
    DaisyWorking *w = [DaisyWorking new];
    w->_what = what;
    w.modalPresentationStyle = UIModalPresentationOverFullScreen;
    w.modalTransitionStyle = UIModalTransitionStyleCrossDissolve;
    return w;
}
- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = [UIColor colorWithWhite:0 alpha:.35];
    UIVisualEffectView *card = [[UIVisualEffectView alloc] initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThickMaterial]];
    card.layer.cornerRadius = 24;
    card.clipsToBounds = YES;
    UIActivityIndicatorView *spin = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    [spin startAnimating];
    UILabel *l = [UILabel new];
    l.text = _what;
    l.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    l.numberOfLines = 0;
    UIStackView *s = [[UIStackView alloc] initWithArrangedSubviews:@[spin, l]];
    s.spacing = 14;
    [self.view addSubview:card];
    [card.contentView addSubview:s];
    card.translatesAutoresizingMaskIntoConstraints = s.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [card.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor], [card.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
        [card.widthAnchor constraintLessThanOrEqualToAnchor:self.view.widthAnchor constant:-48],
        [s.topAnchor constraintEqualToAnchor:card.topAnchor constant:22], [s.bottomAnchor constraintEqualToAnchor:card.bottomAnchor constant:-22],
        [s.leadingAnchor constraintEqualToAnchor:card.leadingAnchor constant:24], [s.trailingAnchor constraintEqualToAnchor:card.trailingAnchor constant:-28]]];
}
@end
/* Runs work away from the main queue with a note of what it is, then says what went wrong, or goes on. */
static void during(UIViewController *over, NSString *what, NSError *(^work)(void), void (^then)(BOOL ok)) {
    [over presentViewController:[DaisyWorking on:what] animated:YES completion:^{
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
            NSError *e = work();
            dispatch_async(dispatch_get_main_queue(), ^{
                [over dismissViewControllerAnimated:YES completion:^{
                    if (then) then(!e);
                    if (e) daisy_tell(over, @"That did not work", e.localizedDescription);
                }];
            });
        });
    }];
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
/* What was added is no longer needed in Documents. The person decides. */
static void offerToDelete(UIViewController *over, NSURL *file, NSString *title, NSString *message, dispatch_block_t then) {
    if (![file.URLByDeletingLastPathComponent.URLByResolvingSymlinksInPath.path isEqual:documents().URLByResolvingSymlinksInPath.path]) {
        daisy_ask(over, title, message, @[[DaisyAnswer named:@"OK" kind:AnswerPlain does:then]]);
        return;
    }
    daisy_ask(over, title, [NSString stringWithFormat:@"%@\n\nTransplant no longer needs %@.", message, file.lastPathComponent], @[
        [DaisyAnswer named:@"Keep File" kind:AnswerCancel does:then],
        [DaisyAnswer named:@"Delete File" kind:AnswerRemoves does:^{ [fm() removeItemAtURL:file error:nil]; if (then) then(); }]]);
}
static void addCertificate(UIViewController *over, NSURL *file, dispatch_block_t then) {
    UIAlertController *a = [UIAlertController alertControllerWithTitle:@"Certificate password" message:file.lastPathComponent preferredStyle:UIAlertControllerStyleAlert];
    [a addTextFieldWithConfigurationHandler:^(UITextField *f) { f.secureTextEntry = YES; f.placeholder = @"Password"; }];
    [a addAction:[UIAlertAction actionWithTitle:@"Cancel" style:UIAlertActionStyleCancel handler:nil]];
    __weak UIAlertController *weak = a;
    UIAlertAction *add = [UIAlertAction actionWithTitle:@"Add" style:UIAlertActionStyleDefault handler:^(UIAlertAction *x) {
        (void)x;
        NSString *password = weak.textFields.firstObject.text;
        during(over, @"Adding the certificate", ^NSError *{
            return reading(file, ^NSError *(NSURL *u) {
                NSError *e = nil;
                NSData *d = [NSData dataWithContentsOfURL:u options:0 error:&e];
                return d && daisy_sign_keep(d, password, &e) ? nil : e;
            });
        }, ^(BOOL ok) { if (ok) offerToDelete(over, file, @"Certificate added", @"Transplant signs your games with it. Its key stays in this device’s keychain.", then); });
    }];
    [a addAction:add];
    a.preferredAction = add;
    [over presentViewController:a animated:YES completion:nil];
}
/* SideStore, alone or inside LiveContainer, gives other apps its certificate when the player agrees there: it puts the .p12 and
 * its password into the link it is given and opens that. daisy_library_link gets it. The link holds a key, so it is never logged,
 * and one that was not asked for in the last ten minutes is not taken: any app can open it. */
static NSString *const askedKey = @"DaisyAskedSideStore";
static dispatch_block_t sideStoreThen;
static void askSideStore(UIViewController *over, dispatch_block_t then) {
    NSString *back = @"transplant-library://certificate?data=$(BASE64_CERT)&password=$(PASSWORD)";
    NSURL *ask = [NSURL URLWithString:[@"sidestore://certificate?callback_template=" stringByAppendingString:
        [back stringByAddingPercentEncodingWithAllowedCharacters:NSCharacterSet.alphanumericCharacterSet]]];
    [prefs() setObject:NSDate.date forKey:askedKey];        // iOS can end this app while SideStore is in front
    sideStoreThen = then;
    __weak UIViewController *weak = over;
    [UIApplication.sharedApplication openURL:ask options:@{} completionHandler:^(BOOL taken) {
        fprintf(stderr, "Transplant signing: SideStore %s\n", taken ? "was asked for its certificate" : "is not on this device");
        if (taken) return;
        [prefs() removeObjectForKey:askedKey];
        sideStoreThen = nil;
        if (weak) daisy_tell(weak, @"SideStore did not open", @"It is not on this device. Export the certificate as a .p12 file from the app that installed Transplant, then choose that file. SideInstaller has Export on its Certificates page.");
    }];
}

// ---------------------------------------------------------------- lists

/* Sections of rows: @[title, @[row, …], note]. */
@interface DaisyRow : NSObject
@property(nonatomic) NSString *title, *detail, *symbol;
@property(nonatomic) UIView *control;
@property(nonatomic) BOOL more, later, removes, strong;     /* leads on; is not written yet; takes something away; the thing to do here */
@property(nonatomic, copy) void (^does)(void);
@end
@implementation DaisyRow
+ (DaisyRow *)named:(NSString *)title detail:(NSString *)detail symbol:(NSString *)symbol does:(void (^)(void))does {
    DaisyRow *r = [DaisyRow new];
    r.title = title;
    r.detail = detail;
    r.symbol = symbol;
    r.does = does;
    return r;
}
@end
@interface DaisyRows : DaisyPadTable
@property(nonatomic) NSArray<NSArray *> *groups;
@property(nonatomic) UIColor *ink;                  /* text on a coloured page; nil on the system's own background */
@end
@implementation DaisyRows
- (instancetype)init { return [super initWithStyle:UITableViewStyleInsetGrouped]; }
- (void)viewDidLoad {
    [super viewDidLoad];
    self.tableView.cellLayoutMarginsFollowReadableWidth = YES;
    if (_ink) { self.view.backgroundColor = UIColor.clearColor; self.view.tintColor = _ink; }
}
- (void)setGroups:(NSArray<NSArray *> *)groups { _groups = groups; [self.tableView reloadData]; self.at = self.at; }
- (DaisyRow *)row:(NSIndexPath *)at { return _groups[(NSUInteger)at.section][1][(NSUInteger)at.row]; }
- (void)later:(DaisyRow *)r why:(NSString *)why {
    __weak typeof(self) weak = self;
    r.later = YES;
    r.does = ^{ daisy_tell(weak, [r.title stringByAppendingString:@" is not ready yet"], why); };
}
- (void)done:(SEL)action { self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self action:action]; }
- (NSInteger)numberOfSectionsInTableView:(UITableView *)t { (void)t; return (NSInteger)_groups.count; }
- (NSInteger)tableView:(UITableView *)t numberOfRowsInSection:(NSInteger)s { (void)t; return (NSInteger)[_groups[(NSUInteger)s][1] count]; }
- (NSString *)words:(NSUInteger)i section:(NSInteger)s { NSString *w = _groups[(NSUInteger)s].count > i ? _groups[(NSUInteger)s][i] : nil; return w.length ? w : nil; }
- (NSString *)tableView:(UITableView *)t titleForHeaderInSection:(NSInteger)s { (void)t; return [self words:0 section:s]; }
- (NSString *)tableView:(UITableView *)t titleForFooterInSection:(NSInteger)s { (void)t; return [self words:2 section:s]; }
- (void)tableView:(UITableView *)t willDisplayHeaderView:(UIView *)v forSection:(NSInteger)s { (void)t; (void)s; if (_ink) ((UITableViewHeaderFooterView *)v).textLabel.textColor = [_ink colorWithAlphaComponent:.8]; }
- (void)tableView:(UITableView *)t willDisplayFooterView:(UIView *)v forSection:(NSInteger)s { (void)t; (void)s; if (_ink) ((UITableViewHeaderFooterView *)v).textLabel.textColor = [_ink colorWithAlphaComponent:.8]; }
- (UITableViewCell *)tableView:(UITableView *)t cellForRowAtIndexPath:(NSIndexPath *)at {
    (void)t;
    DaisyRow *r = [self row:at];
    UITableViewCell *cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    UIListContentConfiguration *c = r.detail.length > 26 || self.traitCollection.preferredContentSizeCategory >= UIContentSizeCategoryAccessibilityMedium
        ? UIListContentConfiguration.subtitleCellConfiguration : UIListContentConfiguration.valueCellConfiguration;
    c.text = r.title;
    c.secondaryText = r.later ? @"Not ready yet" : r.detail;
    c.image = r.symbol ? [UIImage systemImageNamed:r.symbol] : nil;
    c.imageProperties.reservedLayoutSize = CGSizeMake(28, 0);
    if (r.control) { c.textProperties.numberOfLines = 1; c.textProperties.adjustsFontSizeToFitWidth = YES; c.textProperties.minimumScaleFactor = .7; }
    UIColor *text = _ink ?: UIColor.labelColor, *quiet = _ink ? [_ink colorWithAlphaComponent:.72] : UIColor.secondaryLabelColor;
    c.textProperties.color = r.removes ? (_ink ? text : UIColor.systemRedColor) : r.strong && !_ink ? UIColor.tintColor : text;
    c.secondaryTextProperties.color = quiet;
    c.imageProperties.tintColor = r.removes && !_ink ? UIColor.systemRedColor : _ink ?: UIColor.tintColor;
    if (r.later) { c.textProperties.color = quiet; c.imageProperties.tintColor = quiet; }
    cell.contentConfiguration = c;
    cell.accessoryView = r.control;
    cell.accessoryType = r.more ? UITableViewCellAccessoryDisclosureIndicator : UITableViewCellAccessoryNone;
    cell.selectionStyle = r.does ? UITableViewCellSelectionStyleDefault : UITableViewCellSelectionStyleNone;
    if (r.does) cell.accessibilityTraits = UIAccessibilityTraitButton;
    if (_ink) {
        UIBackgroundConfiguration *b = UIBackgroundConfiguration.listGroupedCellConfiguration;
        b.backgroundColor = [_ink colorWithAlphaComponent:.10];
        cell.backgroundConfiguration = b;
    }
    return cell;
}
- (void)tableView:(UITableView *)t didSelectRowAtIndexPath:(NSIndexPath *)at {
    [t deselectRowAtIndexPath:at animated:YES];
    void (^does)(void) = [self row:at].does;
    if (does) does();
}
@end
static void sheet(UIViewController *over, DaisyRows *list) {
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:list];
    nav.modalPresentationStyle = UIModalPresentationFormSheet;
    [over presentViewController:nav animated:YES completion:nil];
}

// ---------------------------------------------------------------- from the Mac (ios/Nearby.h)

static DaisyGame *gameNamed(NSString *ident) { for (DaisyGame *g in daisy_games(NO)) if ([g.ident isEqual:ident]) return g; return nil; }
/* What this device says to a Mac, once. */
static DaisyNearby *nearby(void) {
    DaisyNearby *n = DaisyNearby.shared;
    if (n.take) return n;
    NSString *name = UIDevice.currentDevice.name, *plain = UIDevice.currentDevice.model;
    NSString *own = [prefs() stringForKey:@"DaisyNearbyTag"];
    if (!own) [prefs() setObject:own = [NSString stringWithFormat:@"%04X", arc4random_uniform(0x10000)] forKey:@"DaisyNearbyTag"];
    n.name = [name isEqual:plain] || !name.length ? [NSString stringWithFormat:@"%@ %@", plain, own] : name.length > 60 ? [name substringToIndex:60] : name;    // iOS keeps the real name to itself
    n.model = plain;
    n.refuse = ^NSString *(NSDictionary *what) {
        NSString *ident = what[@"game"];
        DaisyGame *g = gameNamed(ident);
        if ([ident isEqual:daisy_running()] && !daisy_running_ended()) return [NSString stringWithFormat:@"%@ is being played. Close it on this device first.", g.name ?: @"The game"];
        NSString *mine = [NSString stringWithFormat:@"%016llx", (unsigned long long)DAISY_ABI];
        if (what[@"abi"] && [what[@"kind"] isEqual:@"game"] && ![what[@"abi"] isEqual:mine])
            return @"This game was built for another version of Transplant. Install the Transplant app that was made with the one on your Mac, or build the game again.";
        if ([what[@"kind"] isEqual:@"files"] && !g) return @"Send the game before its files.";
        if ([what[@"kind"] isEqual:@"files"] && !g.external) return [g.name stringByAppendingString:@" has its files inside already."];
        return nil;
    };
    n.already = ^BOOL(NSDictionary *what) { DaisyGame *g = gameNamed(what[@"game"]); return [what[@"kind"] isEqual:@"files"] && g && daisy_game_has(g, what[@"sha256"]); };
    n.take = ^NSError *(NSDictionary *what, NSURL *file) {
        NSError *e = nil;
        if ([what[@"kind"] isEqual:@"files"]) return daisy_game_give(gameNamed(what[@"game"]), file, what[@"name"], what[@"sha256"], &e) ? nil : e;
        NSURL *named = [file.URLByDeletingLastPathComponent URLByAppendingPathComponent:what[@"name"]];     // messages say the name
        [fm() removeItemAtURL:named error:nil];
        NSString *ident = nil;
        BOOL ok = [fm() moveItemAtURL:file toURL:named error:&e] && daisy_game_add(named, &ident, &e);
        [fm() removeItemAtURL:named error:nil];
        if (ok) dispatch_async(dispatch_get_main_queue(), ^{ [prefs() setObject:ident forKey:chosenKey]; });
        return ok ? nil : e;
    };
    return n;
}
static NSString *nearbyText(DaisyNearby *n) {
    if (![n.step isEqual:@"Receiving"]) return n.step;
    return [NSString stringWithFormat:@"%d%%, %@ of %@", n.total ? (int)(n.done * 100 / n.total) : 0, sizeText(n.done), sizeText(n.total)];
}

/* New Macs see this device only while this is open. */
@interface DaisyFromMac : DaisyRows
@end
@implementation DaisyFromMac { BOOL _was; UIViewController *_question; }
- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Get from Your Mac";
    [self done:@selector(finish)];
    DaisyNearby *n = nearby();
    __weak typeof(self) weak = self;
    n.ask = ^(NSString *mac, NSString *number, void (^answer)(BOOL)) {
        typeof(self) me = weak;
        if (!me.view.window || me.presentedViewController) { answer(NO); return; }
        NSString *spaced = [NSString stringWithFormat:@"%@ %@", [number substringToIndex:3], [number substringFromIndex:3]];
        fprintf(stderr, "Transplant nearby: asking about a Mac\n");
        daisy_ask(me, spaced, [NSString stringWithFormat:@"Is this the number on %@?\n\nA paired Mac can add games to this library whenever it is open.", mac], @[
            [DaisyAnswer named:@"It Matches" kind:AnswerPlain does:^{ answer(YES); }], [DaisyAnswer named:@"Cancel" kind:AnswerCancel does:^{ answer(NO); }]]);
        me->_question = me.presentedViewController;
    };
    n.withdrawn = ^{
        typeof(self) me = weak;
        if (me && me->_question && me.presentedViewController == me->_question) [me dismissViewControllerAnimated:YES completion:^{ daisy_tell(weak, @"Pairing stopped", @"The Mac canceled it. You can start again there."); }];
    };
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(news) name:DaisyNearbyChanged object:nil];
    [self look];
}
- (void)viewDidAppear:(BOOL)animated { [super viewDidAppear:animated]; if (!nearby().pairing) nearby().pairing = YES; }
- (void)viewDidDisappear:(BOOL)animated { [super viewDidDisappear:animated]; if (!self.view.window && !self.presentedViewController) nearby().pairing = NO; }
- (void)dealloc { DaisyNearby *n = DaisyNearby.shared; n.ask = nil; n.withdrawn = nil; if (n.pairing) n.pairing = NO; }
- (void)finish { if (self.navigationController.viewControllers.firstObject == self) [self dismissViewControllerAnimated:YES completion:nil]; else [self.navigationController popViewControllerAnimated:YES]; }
- (void)goBack { [self finish]; }
- (void)news {                                              // a file that comes in changes one row, many times a second
    BOOL now = nearby().what != nil;
    NSIndexPath *top = [NSIndexPath indexPathForRow:0 inSection:0];
    UITableViewCell *cell = now && _was ? [self.tableView cellForRowAtIndexPath:top] : nil;
    if (!cell) { [self look]; return; }
    UIListContentConfiguration *c = (UIListContentConfiguration *)cell.contentConfiguration;
    c.secondaryText = nearbyText(nearby());
    cell.contentConfiguration = c;
}
- (void)look {
    __weak typeof(self) weak = self;
    DaisyNearby *n = nearby();
    NSMutableArray *groups = [NSMutableArray array], *macs = [NSMutableArray array];
    _was = n.what != nil;
    if (n.what) [groups addObject:@[[@"From " stringByAppendingString:n.from], @[[DaisyRow named:n.what.stringByDeletingPathExtension detail:nearbyText(n) symbol:@"arrow.down.circle.fill" does:nil]], @"Keep Transplant open until it is done."]];
    else if (n.problem) [groups addObject:@[@"", @[[DaisyRow named:n.problem detail:nil symbol:@"exclamationmark.triangle.fill" does:nil]]]];
    else if (n.last) [groups addObject:@[@"", @[[DaisyRow named:[([n.last.pathExtension isEqual:packageEnding] ? n.last.stringByDeletingPathExtension : n.last) stringByAppendingString:@" arrived"] detail:nil symbol:@"checkmark.circle.fill" does:nil]]]];
    for (NSDictionary *m in n.macs) {
        DaisyRow *r = [DaisyRow named:m[@"name"] detail:@"Paired" symbol:@"macbook" does:^{
            daisy_ask(weak, [NSString stringWithFormat:@"Forget %@?", m[@"name"]], @"It can no longer add games here until you pair it again.", @[
                [DaisyAnswer named:@"Keep" kind:AnswerCancel does:nil], [DaisyAnswer named:@"Forget This Mac" kind:AnswerRemoves does:^{ [nearby() forget:m[@"id"]]; }]]);
        }];
        r.more = YES;
        [macs addObject:r];
    }
    if (macs.count) [groups addObject:@[@"Your Macs", macs, @"In the Transplant app on your Mac, open a game, choose Send and pick this device."]];
    [groups addObject:@[macs.count ? @"Pair another Mac" : @"Pair your Mac", @[[DaisyRow named:n.name detail:@"Visible now" symbol:[device() isEqual:@"iPhone"] ? @"iphone" : @"ipad" does:nil]],
        @"In the Transplant app on your Mac, open a game, choose Send, then Pair next to this name. Both show a number to compare.\n\nThe two can be on the same Wi-Fi network, or just near each other with Wi-Fi on. New Macs can see this device only while this screen is open."]];
    self.groups = groups;
}
@end

// ---------------------------------------------------------------- adding a game

@interface DaisyAddGame : DaisyRows <UIDocumentPickerDelegate>
@property(nonatomic, copy) void (^added)(NSString *ident);  /* nil: something else changed */
@end
@implementation DaisyAddGame
- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Add a Game";
    [self done:@selector(finish)];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(look) name:UIApplicationDidBecomeActiveNotification object:nil];
    [self look];
}
- (void)finish { [self dismissViewControllerAnimated:YES completion:nil]; }
- (void)look {
    __weak typeof(self) weak = self;
    NSMutableArray *groups = [NSMutableArray array], *here = [NSMutableArray array];
    NSMutableSet *used = [NSMutableSet set];                // zips that a game is played from
    for (DaisyGame *g in daisy_games(NO)) { DaisyGameSource *z = [[DaisyGameSource alloc] initWithRoot:g.root]; if (z.name && !z.place) [used addObject:z.name]; }
    for (NSURL *u in inDocuments(@[packageEnding, @"p12", @"pfx", @"zip"])) {
        if ([used containsObject:u.lastPathComponent]) continue;
        BOOL zip = [u.pathExtension.lowercaseString isEqual:@"zip"], game = [u.pathExtension.lowercaseString isEqual:packageEnding];
        NSNumber *size = nil;
        [u getResourceValue:&size forKey:NSURLFileSizeKey error:nil];
        DaisyRow *r = [DaisyRow named:u.lastPathComponent.stringByDeletingPathExtension
            detail:zip ? [NSString stringWithFormat:@"Game files, %@. Open the game they belong to and Transplant uses them.", sizeText(size.unsignedLongLongValue)] : game ? [@"Game, " stringByAppendingString:sizeText(size.unsignedLongLongValue)] : @"Certificate"
            symbol:zip ? @"doc.zipper" : game ? @"plus.circle.fill" : @"key.fill" does:zip ? nil : ^{ [weak take:u]; }];
        r.strong = !zip;
        [here addObject:r];
    }
    if (here.count) [groups addObject:@[@"Found on this device", here]];
    DaisyRow *file = [DaisyRow named:@"Choose a File" detail:nil symbol:@"folder" does:^{ [weak pick]; }];
    file.more = YES;
    DaisyRow *mac = [DaisyRow named:@"Get from Your Mac" detail:nil symbol:@"macbook.and.iphone" does:^{ [weak.navigationController pushViewController:[DaisyFromMac new] animated:YES]; }];
    mac.more = YES;
    [groups addObject:@[here.count ? @"Somewhere else" : @"", @[mac, file],
        [NSString stringWithFormat:@"A game is a file that ends in .transplant. The Transplant app on your Mac makes it from a game you own and can send it here over Wi-Fi. You can also copy it into Transplant’s folder in Files, and it shows up here."]]];
    if (unsignedApp()) {
        DaisyRow *key = [DaisyRow named:@"Add Your Certificate" detail:nil symbol:@"key.fill" does:^{ [weak pickCertificate]; }];
        key.more = YES;
        NSMutableArray *ways = [NSMutableArray arrayWithObject:key];
        if (canReopen()) {
            DaisyRow *store = [DaisyRow named:@"Get from SideStore" detail:nil symbol:@"arrow.down.app" does:^{ if (weak) askSideStore(weak, ^{ [weak look]; if (weak.added) weak.added(nil); }); }];
            store.more = YES;
            [ways insertObject:store atIndex:0];
        }
        [groups addObject:@[@"Needed once", ways, @"iOS opens a game only when it is signed. Use the certificate that Transplant was signed with, from SideStore or as a .p12 file."]];
    }
    self.groups = groups;
}
- (void)take:(NSURL *)file {
    __weak typeof(self) weak = self;
    if ([file.pathExtension caseInsensitiveCompare:packageEnding] != NSOrderedSame) { addCertificate(self, file, ^{ [weak look]; if (weak.added) weak.added(nil); }); return; }
    __block NSString *ident = nil;
    during(self, @"Adding the game", ^NSError *{
        return reading(file, ^NSError *(NSURL *u) { NSError *e = nil; NSString *who = nil; BOOL ok = daisy_game_add(u, &who, &e); ident = who; return ok ? nil : e; });
    }, ^(BOOL ok) {
        typeof(self) me = weak;
        if (!ok || !me) return;
        if (me.added) me.added(ident);
        [me look];
        offerToDelete(me, file, @"Added to your library", unsignedApp() ? @"Add your signing certificate next. iOS needs the game to be signed." : @"It is signed and ready.", ^{ if (!unsignedApp()) [weak finish]; });
    });
}
- (void)pick:(NSArray<UTType *> *)types {
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types asCopy:NO];
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}
- (void)pick { [self pick:@[[UTType typeWithFilenameExtension:packageEnding] ?: UTTypeData]]; }
- (void)pickCertificate { [self pick:@[[UTType typeWithFilenameExtension:@"p12"] ?: UTTypeData, UTTypePKCS12]]; }
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)picker;
    NSURL *u = urls.firstObject;
    if (u) dispatch_async(dispatch_get_main_queue(), ^{ [self take:u]; });
}
@end

// ---------------------------------------------------------------- Transplant's settings

@interface DaisyAppSettings : DaisyRows <UIDocumentPickerDelegate>
@property(nonatomic, copy) dispatch_block_t changed;
@end
@implementation DaisyAppSettings { NSMutableDictionary<NSString *, NSString *> *_sizes; }
- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Settings";
    [self done:@selector(finish)];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(look) name:@"DaisyPadsChanged" object:nil];
    [self look];
    NSArray<DaisyGame *> *all = daisy_games(NO);
    __weak typeof(self) weak = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSMutableDictionary *sizes = [NSMutableDictionary dictionary];
        for (DaisyGame *g in all) sizes[g.name] = sizeText(daisy_game_size(g.folder) + daisy_game_size(g.root));
        dispatch_async(dispatch_get_main_queue(), ^{ typeof(self) me = weak; if (me) { me->_sizes = sizes; [me look]; } });
    });
}
- (void)finish { [self dismissViewControllerAnimated:YES completion:nil]; }
- (void)look {
    __weak typeof(self) weak = self;
    NSMutableArray *groups = [NSMutableArray array];
    NSString *pad = daisy_pad_name();
    DaisyRow *guide = [DaisyRow named:@"Buttons" detail:nil symbol:@"questionmark.circle" does:^{
        daisy_tell(weak, @"Controller buttons", @"In the library, left and right choose a game, A plays it, Y opens its page and Menu opens settings. B goes back.\n\nIn a game, hold View and Menu together to open its settings. Back to Library is there.");
    }];
    guide.more = YES;
    [groups addObject:@[@"Controller", @[[DaisyRow named:pad ?: @"No controller connected" detail:pad ? @"Connected" : nil symbol:@"gamecontroller.fill" does:nil], guide],
        pad ? @"" : @"Connect one in the Bluetooth settings of this device. Touch controls stay available in every game."]];
    if (daisy_sign_team()) {
        NSString *who = daisy_sign_name();
        NSDate *until = daisy_sign_until();
        NSInteger days = until ? (NSInteger)([until timeIntervalSinceNow] / 86400) : 0;
        NSDateFormatter *f = [NSDateFormatter new];
        f.dateStyle = NSDateFormatterMediumStyle;
        DaisyRow *key = [DaisyRow named:@"Certificate" detail:!who ? @"Not added" : !until ? @"Added" : days < 0 ? @"Expired" : [@"Until " stringByAppendingString:[f stringFromDate:until]]
                                 symbol:who && days >= 0 ? @"checkmark.seal.fill" : @"exclamationmark.triangle.fill" does:^{ [weak certificate]; }];
        key.more = YES;
        [groups addObject:@[@"Signing", @[key], who ? @"Transplant signs new games by itself." : @"iOS opens a game only when it is signed with the certificate that Transplant was signed with."]];
    }
    NSMutableArray *room = [NSMutableArray array];
    for (NSString *name in [_sizes.allKeys sortedArrayUsingSelector:@selector(localizedStandardCompare:)]) [room addObject:[DaisyRow named:name detail:_sizes[name] symbol:nil does:nil]];
    if (room.count) [groups addObject:@[@"Storage", room, @"With files and saves. A zip you play from stays where it is and is not counted."]];
    DaisyRow *cloud = [DaisyRow named:@"Sync Saves with iCloud" detail:nil symbol:@"icloud" does:nil];
    [self later:cloud why:@"Your saves will follow you between iPhone and iPad. Today they stay on this device."];
    UISwitch *samples = [UISwitch new];
    samples.on = [prefs() boolForKey:samplesKey];
    [samples addTarget:self action:@selector(samples:) forControlEvents:UIControlEventValueChanged];
    DaisyRow *show = [DaisyRow named:@"Show Sample Games" detail:nil symbol:@"sparkles.rectangle.stack" does:nil];
    show.control = samples;
    DaisyRow *macs = [DaisyRow named:@"Paired Macs" detail:nil symbol:@"macbook.and.iphone" does:^{ [weak.navigationController pushViewController:[DaisyFromMac new] animated:YES]; }];
    macs.more = YES;
    macs.detail = nearby().macs.count ? [NSString stringWithFormat:@"%lu", (unsigned long)nearby().macs.count] : @"None";
    [groups addObject:@[@"Library", @[macs, cloud, show], @"Sample games show what the library looks like in every state. They do not run."]];
    DaisyRow *logs = [DaisyRow named:@"Share Logs" detail:nil symbol:@"square.and.arrow.up" does:^{ typeof(self) me = weak; if (me) daisy_logs_share(me.at ? [me.tableView cellForRowAtIndexPath:me.at] ?: me.view : me.view, me); }];
    NSString *version = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    [groups addObject:@[@"About", @[logs, [DaisyRow named:@"Version" detail:version symbol:@"info.circle" does:nil]]]];
    self.groups = groups;
}
- (void)samples:(UISwitch *)s { [prefs() setBool:s.on forKey:samplesKey]; if (_changed) _changed(); }
- (void)certificate {
    __weak typeof(self) weak = self;
    dispatch_block_t pick = ^{
        UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[[UTType typeWithFilenameExtension:@"p12"] ?: UTTypeData, UTTypePKCS12] asCopy:NO];
        p.delegate = weak;
        [weak presentViewController:p animated:YES completion:nil];
    };
    NSURL *found = inDocuments(@[@"p12", @"pfx"]).firstObject;
    NSMutableArray *answers = [NSMutableArray array];
    if (found) [answers addObject:[DaisyAnswer named:[@"Use " stringByAppendingString:found.lastPathComponent] kind:AnswerPlain does:^{ [weak keep:found]; }]];
    [answers addObject:[DaisyAnswer named:daisy_sign_name() ? @"Choose Another File" : @"Choose File" kind:AnswerPlain does:pick]];
    if (canReopen()) [answers addObject:[DaisyAnswer named:@"Get from SideStore" kind:AnswerPlain does:^{ if (weak) askSideStore(weak, ^{ [weak look]; if (weak.changed) weak.changed(); }); }]];
    if (daisy_sign_name()) [answers addObject:[DaisyAnswer named:@"Remove Certificate" kind:AnswerRemoves does:^{ daisy_sign_forget(); [weak look]; if (weak.changed) weak.changed(); }]];
    [answers addObject:[DaisyAnswer named:@"Cancel" kind:AnswerCancel does:nil]];
    daisy_ask(self, daisy_sign_name() ?: @"Add your certificate", [NSString stringWithFormat:@"It has to be for team %@, the one Transplant was signed for.", daisy_sign_team()], answers);
}
- (void)keep:(NSURL *)file { __weak typeof(self) weak = self; addCertificate(self, file, ^{ [weak look]; if (weak.changed) weak.changed(); }); }
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)picker;
    NSURL *u = urls.firstObject;
    if (u) dispatch_async(dispatch_get_main_queue(), ^{ [self keep:u]; });
}
@end

// ---------------------------------------------------------------- buttons of the coloured screens

static UIButton *solid(NSString *title, UIColor *field, UIColor *ink) {
    UIButtonConfiguration *c = UIButtonConfiguration.filledButtonConfiguration;
    c.title = title;
    c.image = [UIImage systemImageNamed:@"play.fill"];
    c.imagePadding = 10;
    c.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    c.baseBackgroundColor = ink;
    c.baseForegroundColor = field;
    c.contentInsets = NSDirectionalEdgeInsetsMake(14, 28, 14, 32);
    c.titleLineBreakMode = NSLineBreakByTruncatingTail;
    c.titleTextAttributesTransformer = ^NSDictionary *(NSDictionary *a) {
        NSMutableDictionary *m = [a mutableCopy];
        m[NSFontAttributeName] = [[UIFontMetrics metricsForTextStyle:UIFontTextStyleTitle3] scaledFontForFont:[UIFont systemFontOfSize:20 weight:UIFontWeightBold] maximumPointSize:30];
        return m;
    };
    UIButton *b = [UIButton buttonWithConfiguration:c primaryAction:nil];
    b.preferredBehavioralStyle = UIBehavioralStylePad;
    return b;
}
static UIButton *glass(NSString *title, NSString *symbol, UIColor *ink) {
    UIButtonConfiguration *c;
    if (@available(iOS 26.0, *)) c = UIButtonConfiguration.glassButtonConfiguration;
    else { c = UIButtonConfiguration.filledButtonConfiguration; c.baseBackgroundColor = [ink colorWithAlphaComponent:.16]; }
    c.title = title;
    c.image = symbol ? [UIImage systemImageNamed:symbol withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:17 weight:UIImageSymbolWeightSemibold]] : nil;
    c.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    c.baseForegroundColor = ink;
    c.contentInsets = title ? NSDirectionalEdgeInsetsMake(14, 22, 14, 22) : NSDirectionalEdgeInsetsMake(10, 10, 10, 10);
    UIButton *b = [UIButton buttonWithConfiguration:c primaryAction:nil];
    b.preferredBehavioralStyle = UIBehavioralStylePad;
    return b;
}
static void ring(UIView *v, BOOL on, UIColor *ink) {
    v.layer.borderWidth = 0;
    CALayer *old = nil;
    for (CALayer *l in v.layer.sublayers) if ([l.name isEqual:@"ring"]) old = l;
    [old removeFromSuperlayer];
    if (!on) return;
    CALayer *l = [CALayer layer];
    l.name = @"ring";
    l.frame = CGRectInset(v.bounds, -6, -6);
    l.cornerRadius = l.frame.size.height / 2;
    l.borderWidth = 3;
    l.borderColor = ink.CGColor;
    [v.layer addSublayer:l];
}

// ---------------------------------------------------------------- a game's page

@class DaisyShelf;
@interface DaisyGamePage : UIViewController <DaisyPadMenu, UIDocumentPickerDelegate, PHPickerViewControllerDelegate>
@property(nonatomic) DaisyGame *game;
@property(nonatomic, weak) DaisyShelf *shelf;
@end
@interface DaisyShelf : UIViewController <DaisyPadMenu, UICollectionViewDataSource, UICollectionViewDelegate>
@property(nonatomic, copy) dispatch_block_t chosen, resume;
@property(nonatomic) NSString *next, *said;                 /* play this at once; tell this at once */
- (void)look;
- (void)play:(DaisyGame *)game over:(UIViewController *)over now:(BOOL)now;
@end

/* A process runs one game (ios/Library.h), so another one needs a new process. The app asks iOS for its own link more than once.
 * The first goes to this process, which ends on the answer; the next then finds no app that runs, and iOS starts it again. With
 * one request, or from an app that has left the screen, iOS does not (measured on iOS 27.2). Where it does not start again, the
 * app is closed, and does the same when the player opens it. */
extern int proc_pidpath(int pid, void *buffer, uint32_t size);
static BOOL canReopen(void) {
#if TARGET_OS_MACCATALYST
    return NO;
#else
    char path[4096] = {0};      // in LiveContainer the process is another app's, and the link would open that or nothing
    return proc_pidpath(getpid(), path, sizeof path) <= 0 || [@(path).stringByDeletingLastPathComponent.lastPathComponent isEqual:NSBundle.mainBundle.bundlePath.lastPathComponent];
#endif
}
static void reopen(DaisyGame *next) {
    if (next) {
        [prefs() setObject:next.ident forKey:nextKey];
        [prefs() setObject:next.ident forKey:chosenKey];
    }
    [prefs() synchronize];
    fprintf(stderr, "Transplant library: closing, %s is next\n", next ? next.ident.UTF8String : "the library");
    fflush(NULL);
    if (!canReopen()) _exit(0);
    UIApplication *app = UIApplication.sharedApplication;
    for (int i = 0; i < 3; i++) [app openURL:[NSURL URLWithString:@"transplant-library://open"] options:@{} completionHandler:^(BOOL taken) {
        fprintf(stderr, "Transplant library: iOS %s\n", taken ? "opens it again" : "did not take the link");
        fflush(NULL);
        _exit(0);
    }];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 4 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{ _exit(0); });
}

@implementation DaisyGamePage {
    DaisyRows *_rows;
    UIImageView *_cover;
    UILabel *_title, *_say;
    UIButton *_play, *_back;
    DaisyPadHints *_hints;
    UIColor *_field, *_ink;
    NSString *_size;
    BOOL _onPlay, _busy;
}
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (UIStatusBarAnimation)preferredStatusBarUpdateAnimation { return UIStatusBarAnimationFade; }
- (void)viewDidLoad {
    [super viewDidLoad];
    UIColor *ink = nil;
    _field = daisy_field(_game.cover, &ink);
    _ink = ink;
    self.overrideUserInterfaceStyle = [ink isEqual:UIColor.blackColor] ? UIUserInterfaceStyleLight : UIUserInterfaceStyleDark;
    self.view.backgroundColor = _field;
    self.view.tintColor = ink;
    _cover = [UIImageView new];
    _cover.contentMode = UIViewContentModeScaleAspectFill;
    _cover.clipsToBounds = YES;
    _cover.layer.cornerRadius = 14;
    _cover.layer.cornerCurve = kCACornerCurveContinuous;
    _title = [UILabel new];
    _title.textColor = ink;
    _title.numberOfLines = 3;
    _title.adjustsFontSizeToFitWidth = YES;
    _title.minimumScaleFactor = .5;
    _title.text = _game.name;
    _title.accessibilityTraits = UIAccessibilityTraitHeader;
    _say = [UILabel new];
    _say.textColor = [ink colorWithAlphaComponent:.85];
    _say.numberOfLines = 0;
    _say.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    _say.adjustsFontForContentSizeCategory = YES;
    _play = solid(@"Play", _field, ink);
    [_play addTarget:self action:@selector(play) forControlEvents:UIControlEventTouchUpInside];
    _back = glass(nil, @"chevron.backward", ink);
    _back.accessibilityLabel = @"Library";
    [_back addTarget:self action:@selector(close) forControlEvents:UIControlEventTouchUpInside];
    _hints = [DaisyPadHints new];
    _hints.ink = ink;
    _hints.hints = @[@[@(PressA), @"Select"], @[@(PressY), playText(_game)], @[@(PressB), @"Library"]];
    _busy = nearby().what != nil;
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(news) name:DaisyNearbyChanged object:nil];
    _rows = [DaisyRows new];
    _rows.ink = ink;
    __weak typeof(self) weak = self;
    _rows.above = ^BOOL(DaisyPress press) {
        typeof(self) me = weak;
        if (!me) return NO;
        if (press == PressUp) { me->_onPlay = YES; [me mark]; return YES; }
        if (press == PressA && me->_onPlay) { [me play]; return YES; }
        if (press == PressLeft || press == PressA) return YES;
        me->_onPlay = NO;
        [me mark];
        return NO;
    };
    [self addChildViewController:_rows];
    [self.view addSubview:_rows.view];
    [_rows didMoveToParentViewController:self];
    for (UIView *v in @[_cover, _title, _say, _play, _back, _hints]) [self.view addSubview:v];
    _onPlay = YES;
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(mark) name:@"DaisyPadsChanged" object:nil];
    [self look];
    DaisyGame *g = _game;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        unsigned long long n = g.sample ? 0 : daisy_game_size(g.folder) + daisy_game_size(g.root);
        dispatch_async(dispatch_get_main_queue(), ^{ typeof(self) me = weak; if (me) { me->_size = n ? sizeText(n) : nil; [me look]; } });
    });
}
- (void)mark { ring(_play, _onPlay && daisy_pad_here(), _ink); }
- (UISegmentedControl *)choice:(NSArray *)names values:(NSArray<NSNumber *> *)values key:(NSString *)key {
    UISegmentedControl *c = [[UISegmentedControl alloc] initWithItems:names];
    NSUserDefaults *d = _game.settings;
    NSUInteger at = [values indexOfObject:@([d integerForKey:key])];
    c.selectedSegmentIndex = at == NSNotFound ? 0 : (NSInteger)at;
    if (names.count > 4) for (NSUInteger i = 0; i < names.count; i++) [c setWidth:39 forSegmentAtIndex:i];      // a phone has room for the name beside five
    __weak UISegmentedControl *weak = c;
    [c addAction:[UIAction actionWithHandler:^(UIAction *a) { (void)a; [d setInteger:values[(NSUInteger)weak.selectedSegmentIndex].integerValue forKey:key]; }] forControlEvents:UIControlEventValueChanged];
    return c;
}
- (void)look {
    __weak typeof(self) weak = self;
    DaisyGame *g = _game;
    BOOL here = [g.ident isEqual:daisy_running()], live = here && !daisy_running_ended();
    _cover.image = g.cover;
    _say.text = g.sample ? [@"Sample game. " stringByAppendingString:stateText(g)] : stateText(g);
    UIButtonConfiguration *c = _play.configuration;
    c.title = playText(g);
    c.image = [@[@"Play", @"Resume"] containsObject:c.title] ? [UIImage systemImageNamed:@"play.fill"] : nil;
    _play.configuration = c;

    NSMutableArray *groups = [NSMutableArray array];
    DaisyRow *files = [DaisyRow named:@"Files, Mods and Options" detail:nil symbol:@"doc.zipper" does:^{ typeof(self) me = weak; [me.shelf play:me.game over:me now:NO]; }];
    files.more = YES;
    if (g.state == GameNeedsUpdate || live) files.does = nil, files.more = NO;
    if (live) files.detail = @"After you close the game";
    NSString *where = g.state == GameNeedsUpdate ? nil : !g.external ? @"Inside the game" : g.state == GameNeedsFiles ? @"Not added yet" : g.zip ? [NSString stringWithFormat:@"%@%@", g.zip, g.place ? [@" on " stringByAppendingString:g.place] : @""] : [@"On this " stringByAppendingString:device()];
    NSMutableArray *kept = [NSMutableArray array];
    if (g.state == GameNeedsUpdate) files = nil;
    if (where) [kept addObject:[DaisyRow named:@"Game Files" detail:where symbol:@"internaldrive" does:nil]];
    if (files) [kept addObject:files];
    if (_size) [kept addObject:[DaisyRow named:[@"Space Used on This " stringByAppendingString:device()] detail:_size symbol:@"chart.pie" does:nil]];
    if (kept.count) [groups addObject:@[@"Game", kept, g.problem ?: @""]];

    DaisyRow *rate = [DaisyRow named:@"Frame Rate" detail:nil symbol:@"speedometer" does:nil], *lines = [DaisyRow named:@"Resolution" detail:nil symbol:@"aspectratio" does:nil];
    rate.control = [self choice:@[@"Auto", @"30", @"40", @"60"] values:@[@0, @30, @40, @60] key:@"DaisyFrameRate"];
    lines.control = [self choice:@[@"Auto", @"540", @"720", @"900", @"1080"] values:@[@0, @540, @720, @900, @1080] key:@"DaisyResolution"];
    if (!live) [groups addObject:@[@"Picture", @[rate, lines], @"Auto keeps the picture smooth and the device cool. Some games have a resolution of their own."]];

    DaisyRow *backUp = [DaisyRow named:@"Back Up Saves" detail:nil symbol:@"square.and.arrow.up" does:nil], *restore = [DaisyRow named:@"Restore Saves" detail:nil symbol:@"clock.arrow.circlepath" does:nil],
             *drop = [DaisyRow named:@"Delete Saves" detail:nil symbol:@"trash" does:nil];
    [_rows later:backUp why:@"You will be able to copy this game’s saves to Files. Your saves are safe on this device, and removing the game keeps them."];
    [_rows later:restore why:@"You will be able to put a backup of your saves back."];
    [_rows later:drop why:@"Deleting saves will be its own step, apart from removing the game, and will always ask first."];
    [groups addObject:@[@"Saves", @[backUp, restore, drop]]];

    NSMutableArray *art = [NSMutableArray arrayWithArray:@[
        [DaisyRow named:@"Choose from Photos" detail:nil symbol:@"photo" does:^{ [weak photos]; }], [DaisyRow named:@"Choose from Files" detail:nil symbol:@"folder" does:^{ [weak pickCover]; }]]];
    if (g.ownCover) [art addObject:[DaisyRow named:@"Use the Original Cover" detail:nil symbol:@"arrow.uturn.backward" does:^{ typeof(self) me = weak; daisy_game_set_cover(me.game, nil); [me recolor]; }]];
    [groups addObject:@[@"Cover", art]];

    NSMutableArray *last = [NSMutableArray array];
    DaisyRow *update = [DaisyRow named:@"Update from Your Mac" detail:nil symbol:@"arrow.down.circle" does:g.sample || here ? nil : ^{ if (weak) sheet(weak, [DaisyFromMac new]); }];
    update.more = !g.sample && !here;
    if (here) update.detail = @"After you close the game";
    [last addObject:update];
    if (live) [last addObject:[DaisyRow named:@"Close Game" detail:nil symbol:@"xmark.circle" does:^{ [weak closeGame]; }]];
    DaisyRow *remove = [DaisyRow named:@"Remove from Library" detail:nil symbol:@"minus.circle" does:here || g.sample ? nil : ^{ [weak remove]; }];
    remove.removes = !here && !g.sample;
    if (here) remove.detail = @"After you close the game";
    [last addObject:remove];
    [groups addObject:@[@"", last, @"Removing a game keeps its files and saves on this device. They are there again when you add it back."]];
    _rows.groups = groups;
    [self.view setNeedsLayout];
}
- (void)news {                                              // a new version or its files came from the Mac
    BOOL was = _busy;
    _busy = nearby().what != nil;
    DaisyGame *g = was && !_busy && !_game.sample ? gameNamed(_game.ident) : nil;
    if (!g) return;
    __weak typeof(self) weak = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        DaisyGameState state = daisy_game_state(g);
        dispatch_async(dispatch_get_main_queue(), ^{ g.state = state; weak.game = g; [weak look]; });
    });
}
- (void)recolor {                                           // a new cover, a new colour: the page is made again
    [_shelf look];
    DaisyGamePage *p = [DaisyGamePage new];
    p.game = _game;
    p.shelf = _shelf;
    p.modalPresentationStyle = UIModalPresentationFullScreen;
    p.modalTransitionStyle = UIModalTransitionStyleCrossDissolve;
    UIViewController *under = self.presentingViewController;
    [under dismissViewControllerAnimated:NO completion:^{ [under presentViewController:p animated:NO completion:nil]; }];
}
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    CGRect all = self.view.bounds, safe = UIEdgeInsetsInsetRect(all, self.view.safeAreaInsets);
    BOOL wide = all.size.width > all.size.height && all.size.width > 640;
    CGFloat pad = wide ? MAX(24, all.size.width * .035) : 20, top = CGRectGetMinY(safe) + 12, left = CGRectGetMinX(safe) + pad;
    _back.frame = CGRectMake(left, top, 44, 44);
    CGSize hint = [_hints systemLayoutSizeFittingSize:UILayoutFittingCompressedSize];
    CGFloat foot = _hints.hidden ? 0 : 34;
    _hints.frame = CGRectMake(CGRectGetMaxX(safe) - pad - hint.width, CGRectGetMaxY(safe) - 30, hint.width, 24);
    CGFloat column = wide ? MIN(MAX(safe.size.width * .30, 220), 360) : safe.size.width - 2 * pad;
    if (wide) {
        _title.font = heavy(MIN(MAX(column * .115, 24), 38));
        CGFloat y = top + 60, bottom = CGRectGetMaxY(safe) - 20;
        CGFloat play = [_play sizeThatFits:CGSizeMake(column, 0)].height, say = [_say sizeThatFits:CGSizeMake(column, 0)].height;
        CGFloat title = MIN([_title sizeThatFits:CGSizeMake(column, 0)].height, _title.font.lineHeight * 3);
        CGFloat room = bottom - y - play - say - title - 44, h = MIN(room, column * 1.5);
        _cover.hidden = h < 90;
        if (_cover.hidden) h = -16;
        _cover.frame = CGRectMake(left, y, MAX(0, h) / 1.5, MAX(0, h));
        y += h + 16;
        _title.frame = CGRectMake(left, y, column, title);
        _say.frame = CGRectMake(left, y + title + 4, column, say);
        _play.frame = CGRectMake(left, y + title + say + 22, MIN(column, [_play sizeThatFits:CGSizeZero].width), play);
        CGFloat x = left + column + 16;
        _rows.view.frame = CGRectMake(x, 0, all.size.width - x - self.view.safeAreaInsets.right, all.size.height - foot - (foot ? self.view.safeAreaInsets.bottom : 0));
    } else {
        _title.font = heavy(MIN(MAX(all.size.width * .068, 24), 40));
        CGFloat y = top + 58, h = MIN(210, all.size.height * .25), x = left + h / 1.5 + 18, w = CGRectGetMaxX(safe) - pad - x;
        _cover.hidden = NO;
        _cover.frame = CGRectMake(left, y, h / 1.5, h);
        CGFloat play = [_play sizeThatFits:CGSizeMake(w, 0)].height, title = MIN([_title sizeThatFits:CGSizeMake(w, 0)].height, _title.font.lineHeight * 3), say = [_say sizeThatFits:CGSizeMake(w, 0)].height;
        _title.frame = CGRectMake(x, y, w, title);
        _say.frame = CGRectMake(x, y + title + 4, w, say);
        CGFloat under = MAX(y + h - play, y + title + say + 16);
        _play.frame = CGRectMake(x, under, MIN(w, [_play sizeThatFits:CGSizeZero].width), play);
        y = MAX(y + h, under + play) + 14;
        _rows.view.frame = CGRectMake(0, y, all.size.width, all.size.height - y - foot - (foot ? self.view.safeAreaInsets.bottom : 0));
    }
    [self mark];
}
- (void)play { [_shelf play:_game over:self now:YES]; }
- (void)close { [self dismissViewControllerAnimated:YES completion:nil]; }
- (void)padPress:(DaisyPress)press { if (press == PressY) [self play]; else if (press == PressB || press == PressMenu) [self close]; else [_rows padPress:press]; }
- (BOOL)canBecomeFirstResponder { return YES; }
- (void)viewDidAppear:(BOOL)animated { [super viewDidAppear:animated]; [self becomeFirstResponder]; [self look]; }
- (NSArray<UIKeyCommand *> *)keyCommands { return daisy_pad_keys(); }
- (void)remove {
    __weak typeof(self) weak = self;
    daisy_ask(self, [NSString stringWithFormat:@"Remove %@?", _game.name], @"Its files and saves stay on this device and are there again when you add it back.", @[
        [DaisyAnswer named:@"Keep It" kind:AnswerCancel does:nil],
        [DaisyAnswer named:@"Remove from Library" kind:AnswerRemoves does:^{ typeof(self) me = weak; daisy_game_remove(me.game); [me.shelf look]; [me close]; }]]);
}
- (void)closeGame {
    daisy_ask(self, [NSString stringWithFormat:@"Close %@?", _game.name], canReopen() ? @"Anything the game has not saved is lost. Transplant restarts and shows your library." :
        @"Anything the game has not saved is lost. Transplant closes with it. Open it again to come back to your library.", @[
        [DaisyAnswer named:@"Keep Playing" kind:AnswerCancel does:nil],
        [DaisyAnswer named:@"Close Game" kind:AnswerRemoves does:^{ reopen(nil); }]]);
}
- (void)take:(UIImage *)image {
    if (!image) { daisy_tell(self, @"That is not a picture", @"Choose a JPEG, PNG or HEIC image."); return; }
    if (daisy_game_set_cover(_game, image)) [self recolor]; else daisy_tell(self, @"That did not work", @"The cover could not be saved.");
}
- (void)photos {
    PHPickerConfiguration *c = [PHPickerConfiguration new];
    c.filter = PHPickerFilter.imagesFilter;
    PHPickerViewController *p = [[PHPickerViewController alloc] initWithConfiguration:c];
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}
- (void)picker:(PHPickerViewController *)picker didFinishPicking:(NSArray<PHPickerResult *> *)results {
    [picker dismissViewControllerAnimated:YES completion:^{
        NSItemProvider *item = results.firstObject.itemProvider;
        if (item) [item loadObjectOfClass:UIImage.class completionHandler:^(id<NSItemProviderReading> image, NSError *e) { (void)e; dispatch_async(dispatch_get_main_queue(), ^{ [self take:(UIImage *)image]; }); }];
    }];
}
- (void)pickCover {
    UIDocumentPickerViewController *p = [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:@[UTTypeImage] asCopy:YES];
    p.delegate = self;
    [self presentViewController:p animated:YES completion:nil];
}
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)picker;
    UIImage *image = [UIImage imageWithContentsOfFile:urls.firstObject.path];
    dispatch_async(dispatch_get_main_queue(), ^{ [self take:image]; });
}
@end

// ---------------------------------------------------------------- the shelf

static UIWindow *window;                                    // the library's, while it is on the screen

@interface DaisyCoverCell : UICollectionViewCell
@end
@implementation DaisyCoverCell {
@public
    UIImageView *_image;
    UILabel *_chip;
    UIView *_ring;
    CAShapeLayer *_dash;
    UIColor *_ink;
}
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    _ring = [UIView new];
    _ring.layer.cornerCurve = kCACornerCurveContinuous;
    _image = [UIImageView new];
    _image.clipsToBounds = YES;
    _image.layer.cornerRadius = 10;
    _image.layer.cornerCurve = kCACornerCurveContinuous;
    _chip = [UILabel new];
    _chip.font = [UIFont systemFontOfSize:11 weight:UIFontWeightSemibold];
    _chip.textColor = UIColor.blackColor;
    _chip.backgroundColor = [UIColor colorWithWhite:1 alpha:.94];
    _chip.textAlignment = NSTextAlignmentCenter;
    _chip.adjustsFontSizeToFitWidth = YES;
    _chip.clipsToBounds = YES;
    _dash = [CAShapeLayer layer];
    _dash.fillColor = nil;
    _dash.lineWidth = 2;
    _dash.lineDashPattern = @[@6, @5];
    [_image.layer addSublayer:_dash];
    for (UIView *v in @[_ring, _image, _chip]) [self.contentView addSubview:v];
    self.isAccessibilityElement = YES;
    self.accessibilityTraits = UIAccessibilityTraitButton;
    return self;
}
- (void)layoutSubviews {
    [super layoutSubviews];
    _image.frame = self.contentView.bounds;
    _ring.frame = CGRectInset(self.contentView.bounds, -5, -5);
    _ring.layer.cornerRadius = 15;
    _dash.frame = _image.bounds;
    _dash.path = [UIBezierPath bezierPathWithRoundedRect:CGRectInset(_image.bounds, 1, 1) cornerRadius:9].CGPath;
    CGFloat w = MIN([_chip sizeThatFits:CGSizeZero].width + 16, _image.bounds.size.width - 10);
    _chip.frame = CGRectMake((_image.bounds.size.width - w) / 2, 6, w, 20);
    _chip.layer.cornerRadius = 10;
}
- (void)choose:(BOOL)on {
    _ring.layer.borderWidth = on ? 3 : 0;
    _ring.layer.borderColor = _ink.CGColor;
    self.contentView.transform = on ? CGAffineTransformIdentity : CGAffineTransformMakeScale(.88, .88);
    self.contentView.alpha = on ? 1 : .86;
    self.accessibilityTraits = UIAccessibilityTraitButton | (on ? UIAccessibilityTraitSelected : 0);
}
@end

/* The mark, large and faint, where a game's picture would be. */
static UIImage *nothingYet(UIColor *ink) {
    return [[[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(600, 600)] imageWithActions:^(UIGraphicsImageRendererContext *x) {
        (void)x;
        [daisy_mark(300, [ink colorWithAlphaComponent:.13]) drawAtPoint:CGPointMake(170, 150)];
    }];
}

@implementation DaisyShelf {
    NSArray<DaisyGame *> *_games;
    NSInteger _at;                              // in _games, or its count for the tile that adds one
    UIColor *_field, *_ink;
    UIImageView *_art, *_mark;
    CAGradientLayer *_fade;
    UIView *_band;
    UILabel *_brand, *_title, *_say;
    UIButton *_play, *_page, *_add, *_gear;
    UICollectionView *_covers;
    UICollectionViewFlowLayout *_flow;
    DaisyPadHints *_hints;
    BOOL _busy, _awake;                                     // a game comes in; the screen stayed on before that
}
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (BOOL)canBecomeFirstResponder { return YES; }
- (NSArray<UIKeyCommand *> *)keyCommands { return daisy_pad_keys(); }
- (DaisyGame *)game { return _at < (NSInteger)_games.count ? _games[(NSUInteger)_at] : nil; }
- (void)viewDidLoad {
    [super viewDidLoad];
    _art = [UIImageView new];
    _art.contentMode = UIViewContentModeScaleAspectFill;
    _art.clipsToBounds = YES;
    _fade = [CAGradientLayer layer];
    _art.layer.mask = _fade;
    _band = [UIView new];
    _mark = [UIImageView new];
    _brand = [UILabel new];
    _brand.text = @"Transplant";
    _brand.font = [UIFont systemFontOfSize:17 weight:UIFontWeightSemibold];
    _title = [UILabel new];
    _title.numberOfLines = 2;
    _title.adjustsFontSizeToFitWidth = YES;
    _title.minimumScaleFactor = .5;
    _title.accessibilityTraits = UIAccessibilityTraitHeader;
    _say = [UILabel new];
    _say.numberOfLines = 3;
    _say.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    _say.adjustsFontForContentSizeCategory = YES;
    _flow = [UICollectionViewFlowLayout new];
    _flow.scrollDirection = UICollectionViewScrollDirectionHorizontal;
    _covers = [[UICollectionView alloc] initWithFrame:CGRectZero collectionViewLayout:_flow];
    _covers.backgroundColor = UIColor.clearColor;
    _covers.showsHorizontalScrollIndicator = NO;
    _covers.clipsToBounds = NO;
    _covers.contentInsetAdjustmentBehavior = UIScrollViewContentInsetAdjustmentNever;
    _covers.allowsFocus = NO;                               // the arrow keys come here instead
    _covers.dataSource = self;
    _covers.delegate = self;
    [_covers registerClass:DaisyCoverCell.class forCellWithReuseIdentifier:@"cover"];
    _hints = [DaisyPadHints new];
    for (UIView *v in @[_art, _band, _mark, _brand, _title, _say, _covers, _hints]) [self.view addSubview:v];
    NSNotificationCenter *nc = NSNotificationCenter.defaultCenter;
    [nc addObserver:self selector:@selector(look) name:UIApplicationDidBecomeActiveNotification object:nil];
    [nc addObserver:self selector:@selector(padsChanged) name:@"DaisyPadsChanged" object:nil];
    [nc addObserver:self selector:@selector(news) name:DaisyNearbyChanged object:nil];
    [nc addObserver:self selector:@selector(cameBack) name:UIApplicationWillEnterForegroundNotification object:nil];
    nearby().open = YES;                                    // paired Macs can send while the library is on the screen
    [self look];
}
- (void)cameBack { nearby().open = YES; }                   // iOS closes what listens in the background
- (void)news {
    DaisyNearby *n = nearby();
    BOOL busy = n.what != nil;
    _brand.text = busy ? [NSString stringWithFormat:@"%@: %@", n.what.stringByDeletingPathExtension, nearbyText(n)] : @"Transplant";
    if (busy != _busy) {
        if (busy) _awake = UIApplication.sharedApplication.idleTimerDisabled;
        UIApplication.sharedApplication.idleTimerDisabled = busy || _awake;
        _busy = busy;
        if (!busy) { _games = nil; [self look]; }           // the new game is the chosen one
    }
    [self.view setNeedsLayout];
}
- (void)padsChanged { [self.view setNeedsLayout]; }
- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self becomeFirstResponder];
    NSString *said = _said, *play = _next;
    _said = nil;
    _next = nil;
    if (said) daisy_tell(self, @"The game closed", said);
    else if (play) for (DaisyGame *g in _games) if ([g.ident isEqual:play]) { [self play:g over:self now:YES]; break; }
}
/* Reads the library again and keeps the same game chosen. */
- (void)look {
    NSString *was = self.game.ident ?: [prefs() stringForKey:chosenKey];
    BOOL onAdd = _games && !self.game;
    _games = daisy_games([prefs() boolForKey:samplesKey]);
    _at = onAdd ? (NSInteger)_games.count : 0;
    for (NSUInteger i = 0; i < _games.count && !onAdd; i++) if ([_games[i].ident isEqual:was]) _at = (NSInteger)i;
    [_covers reloadData];
    [self show:NO];
    NSArray<DaisyGame *> *all = _games;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{      // files and drives take a moment to look at
        NSMutableArray *states = [NSMutableArray array];
        for (DaisyGame *g in all) [states addObject:@(daisy_game_state(g))];
        dispatch_async(dispatch_get_main_queue(), ^{
            BOOL news = NO;
            for (NSUInteger i = 0; i < all.count; i++) { news |= all[i].state != [states[i] intValue]; all[i].state = [states[i] intValue]; }
            if (news && all == self->_games) { [self->_covers reloadData]; [self show:NO]; }
        });
    });
}
- (UIButton *)swap:(UIButton *)old for:(UIButton *)new does:(SEL)does {
    [old removeFromSuperview];
    [new addTarget:self action:does forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:new];
    return new;
}
- (void)show:(BOOL)moved {
    DaisyGame *g = self.game;
    UIColor *ink = nil;
    UIColor *own = [UIColor colorWithRed:.07 green:.30 blue:.25 alpha:1];
    _field = g ? daisy_field(g.cover, &ink) : own;
    _ink = ink ?: UIColor.whiteColor;
    if (g) [prefs() setObject:g.ident forKey:chosenKey];
    self.overrideUserInterfaceStyle = [_ink isEqual:UIColor.blackColor] ? UIUserInterfaceStyleLight : UIUserInterfaceStyleDark;
    self.view.tintColor = _ink;
    void (^paint)(void) = ^{
        self.view.backgroundColor = self->_field;
        self->_band.backgroundColor = daisy_darker(self->_field, .74);
        self->_art.image = g ? g.backdrop : nothingYet(self->_ink);
    };
    if (moved && !UIAccessibilityIsReduceMotionEnabled()) [UIView transitionWithView:self.view duration:.28 options:UIViewAnimationOptionTransitionCrossDissolve | UIViewAnimationOptionAllowUserInteraction animations:paint completion:nil];
    else paint();
    _mark.image = daisy_mark(20, _ink);
    for (UILabel *l in @[_brand, _title]) l.textColor = _ink;
    _say.textColor = [_ink colorWithAlphaComponent:.88];
    _title.text = g ? g.name : _games.count ? @"Add a Game" : @"Your Games Go Here";
    _say.text = g ? (g.sample ? [@"Sample game. " stringByAppendingString:stateText(g)] : stateText(g)) :
        @"Bring over a game you own that you prepared with Transplant on your Mac.";
    _play = [self swap:_play for:solid(g ? playText(g) : @"Add Game", _field, _ink) does:@selector(mainPressed)];
    UIButtonConfiguration *c = _play.configuration;
    if (![@[@"Play", @"Resume"] containsObject:c.title]) c.image = g ? nil : [UIImage systemImageNamed:@"plus"];
    _play.configuration = c;
    BOOL offer = !g && !_games.count;
    _page = [self swap:_page for:glass(offer ? @"Show Sample Games" : @"Game Page", nil, _ink) does:@selector(pagePressed)];
    _page.hidden = !g && !offer;
    _add = [self swap:_add for:glass(nil, @"plus", _ink) does:@selector(add)];
    _add.accessibilityLabel = @"Add a game";
    _gear = [self swap:_gear for:glass(nil, @"gearshape.fill", _ink) does:@selector(settings)];
    _gear.accessibilityLabel = @"Settings";
    _hints.ink = _ink;
    _hints.hints = g ? @[@[@(PressA), playText(g)], @[@(PressY), @"Game Page"], @[@(PressMenu), @"Settings"]] :
        offer ? @[@[@(PressA), @"Add Game"], @[@(PressY), @"Samples"], @[@(PressMenu), @"Settings"]] : @[@[@(PressA), @"Add Game"], @[@(PressMenu), @"Settings"]];
    void (^mark)(void) = ^{
        for (DaisyCoverCell *cell in self->_covers.visibleCells) { cell->_ink = self->_ink; [cell choose:[self->_covers indexPathForCell:cell].item == self->_at]; }
    };
    if (moved) [UIView animateWithDuration:UIAccessibilityIsReduceMotionEnabled() ? 0 : .22 delay:0 options:UIViewAnimationOptionAllowUserInteraction animations:mark completion:nil]; else mark();
    [self.view setNeedsLayout];
}
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    CGRect all = self.view.bounds, safe = UIEdgeInsetsInsetRect(all, self.view.safeAreaInsets);
    CGFloat W = all.size.width, H = all.size.height, pad = MAX(20, W * .035), left = CGRectGetMinX(safe) + pad, right = CGRectGetMaxX(safe) - pad;
    BOOL wide = W > H, low = H < 500;
    CGFloat top = CGRectGetMinY(safe) + (low ? 8 : 16), foot = self.view.safeAreaInsets.bottom;
    CGFloat line = _hints.hidden ? 0 : 30;
    CGFloat cover = MIN(MAX(H * (wide ? .235 : .17), 96), 220), band = cover + 36 + line + MAX(foot, low ? 6 : 12);
    _band.frame = CGRectMake(0, H - band, W, band);
    _covers.frame = CGRectMake(0, H - band, W, cover + 36);
    CGSize size = CGSizeMake(floor(cover / 1.5), cover);
    if (!CGSizeEqualToSize(_flow.itemSize, size)) { _flow.itemSize = size; [_flow invalidateLayout]; }
    _flow.minimumLineSpacing = 8;
    _covers.contentInset = UIEdgeInsetsMake(0, left, 0, W - right);
    [self reveal:NO];
    CGSize hint = [_hints systemLayoutSizeFittingSize:UILayoutFittingCompressedSize];
    _hints.frame = CGRectMake(right - hint.width, H - MAX(foot, low ? 6 : 12) - line, hint.width, 24);

    _mark.frame = CGRectMake(left, top + 12, 20, 20);
    _brand.frame = CGRectMake(left + 30, top + 7, MIN([_brand sizeThatFits:CGSizeZero].width + (_busy ? 24 : 2), right - left - 142), 30);
    _brand.textAlignment = _busy ? NSTextAlignmentCenter : NSTextAlignmentNatural;
    _brand.backgroundColor = _busy ? [_field colorWithAlphaComponent:.85] : nil;       // a picture can be under it
    _brand.layer.cornerRadius = 15;
    _brand.clipsToBounds = YES;
    _gear.frame = CGRectMake(right - 44, top, 44, 44);
    _add.frame = CGRectMake(right - 100, top, 44, 44);

    CGFloat room = H - band;                                // over the shelf
    if (wide) _art.frame = CGRectMake(W * .44, 0, W * .56, room); else _art.frame = CGRectMake(0, 0, W, _games.count && !_page.hidden ? room * .72 : room * .5);
    [CATransaction begin];
    CATransaction.disableActions = YES;
    _fade.frame = _art.bounds;
    NSMutableArray *colors = [NSMutableArray array], *stops = [NSMutableArray array];
    for (int i = 0; i <= 12; i++) {                         // eased at both ends: a straight one shows where it begins
        CGFloat t = i / 12., a = t * t * (3 - 2 * t);
        [colors addObject:(id)[UIColor colorWithWhite:0 alpha:a].CGColor];
        [stops addObject:@(t * .72)];
    }
    _fade.colors = colors;
    _fade.locations = stops;
    _fade.startPoint = wide ? CGPointMake(0, .5) : CGPointMake(.5, 1);
    _fade.endPoint = wide ? CGPointMake(1, .5) : CGPointMake(.5, 0);
    [CATransaction commit];

    CGFloat w = wide ? W * .50 - left : right - left;
    _title.font = heavy(wide ? MIN(MAX(W * .05, 32), 68) : MIN(MAX(W * .10, 34), 64));
    CGFloat title = MIN([_title sizeThatFits:CGSizeMake(w, 0)].height, _title.font.lineHeight * 2.1), say = MIN([_say sizeThatFits:CGSizeMake(w, 0)].height, _say.font.lineHeight * 3 + 4);
    CGSize play = [_play sizeThatFits:CGSizeMake(w, 0)], page = [_page sizeThatFits:CGSizeZero];
    CGFloat gap = low ? 12 : 22;
    BOOL stack = !_page.hidden && play.width + 12 + page.width > w;
    CGFloat buttons = play.height + (stack ? page.height + 10 : 0), block = title + 6 + say + gap + buttons, least = top + 52;
    if (least + block > room - 10) { title = MAX(_title.font.lineHeight * .9, room - 10 - least - (block - title)); block = title + 6 + say + gap + buttons; }
    CGFloat y = wide ? MAX(least, least + (room - least - block) * .5) : MAX(least, room - block - 22);
    _title.frame = CGRectMake(left, y, w, title);
    y += title + 6;
    _say.frame = CGRectMake(left, y, w, say);
    y += say + gap;
    _play.frame = CGRectMake(left, y, MIN(play.width, w), play.height);
    _page.frame = stack ? CGRectMake(left, y + play.height + 10, MIN(page.width, w), page.height) : CGRectMake(left + play.width + 12, y + (play.height - page.height) / 2, page.width, page.height);
}
- (void)reveal:(BOOL)animated {
    CGFloat step = _flow.itemSize.width + 8, most = _covers.contentInset.left + (CGFloat)(_games.count + 1) * step + _covers.contentInset.right - _covers.bounds.size.width;
    CGFloat x = MIN(MAX(_at * step - _covers.bounds.size.width * .4, 0), MAX(0, most)) - _covers.contentInset.left;
    if (!_covers.isDragging && !_covers.isDecelerating) [_covers setContentOffset:CGPointMake(x, 0) animated:animated];
}

- (NSInteger)collectionView:(UICollectionView *)v numberOfItemsInSection:(NSInteger)s { (void)v; (void)s; return (NSInteger)_games.count + 1; }
- (UICollectionViewCell *)collectionView:(UICollectionView *)v cellForItemAtIndexPath:(NSIndexPath *)at {
    DaisyCoverCell *cell = [v dequeueReusableCellWithReuseIdentifier:@"cover" forIndexPath:at];
    DaisyGame *g = at.item < (NSInteger)_games.count ? _games[(NSUInteger)at.item] : nil;
    cell->_ink = _ink;
    cell->_image.image = g ? g.cover : [UIImage systemImageNamed:@"plus" withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:28 weight:UIImageSymbolWeightMedium]];
    cell->_image.contentMode = g ? UIViewContentModeScaleAspectFill : UIViewContentModeCenter;
    cell->_image.tintColor = _ink;
    cell->_image.backgroundColor = g ? nil : [_ink colorWithAlphaComponent:.08];
    cell->_dash.hidden = g != nil;
    cell->_dash.strokeColor = [_ink colorWithAlphaComponent:.55].CGColor;
    cell->_chip.text = g ? chipText(g) : nil;
    cell->_chip.hidden = !cell->_chip.text;
    cell.accessibilityLabel = g ? g.name : @"Add a game";
    cell.accessibilityValue = g ? stateText(g) : nil;
    [cell setNeedsLayout];
    [cell choose:at.item == _at];
    return cell;
}
- (void)collectionView:(UICollectionView *)v didSelectItemAtIndexPath:(NSIndexPath *)at {
    (void)v;
    if (at.item == _at) { if (self.game) [self openPage]; else [self add]; }
    else [self choose:at.item];
}
- (void)choose:(NSInteger)i {
    i = MIN(MAX(i, 0), (NSInteger)_games.count);
    if (i == _at) return;
    _at = i;
    [self show:YES];
    [self.view layoutIfNeeded];
    [self reveal:!UIAccessibilityIsReduceMotionEnabled()];
    UIAccessibilityPostNotification(UIAccessibilityAnnouncementNotification, [NSString stringWithFormat:@"%@. %@", _title.text, _say.text]);
}
- (void)padPress:(DaisyPress)press {
    if (press == PressLeft || press == PressRight) [self choose:_at + (press == PressRight ? 1 : -1)];
    else if (press == PressLB || press == PressRB) [self choose:press == PressRB ? (NSInteger)_games.count - 1 : 0];
    else if (press == PressA) [self mainPressed];
    else if (press == PressY) { if (!_page.hidden) [self pagePressed]; }
    else if (press == PressMenu) [self settings];
}
- (void)mainPressed { if (self.game) [self play:self.game over:self now:YES]; else [self add]; }
- (void)pagePressed {
    if (self.game) { [self openPage]; return; }
    [prefs() setBool:YES forKey:samplesKey];
    _games = nil;                                           // the first of them, not the tile that adds one
    [self look];
}
- (void)openPage {
    DaisyGamePage *p = [DaisyGamePage new];
    p.game = self.game;
    p.shelf = self;
    p.modalPresentationStyle = UIModalPresentationFullScreen;
    p.modalTransitionStyle = UIModalTransitionStyleCrossDissolve;
    [self presentViewController:p animated:YES completion:nil];
}
- (void)add {
    DaisyAddGame *a = [DaisyAddGame new];
    __weak typeof(self) weak = self;
    a.added = ^(NSString *ident) {
        typeof(self) me = weak;
        if (!me) return;
        if (ident) { [prefs() setObject:ident forKey:chosenKey]; me->_games = nil; }
        [me look];
    };
    sheet(self, a);
}
- (void)settings {
    DaisyAppSettings *s = [DaisyAppSettings new];
    __weak typeof(self) weak = self;
    s.changed = ^{ [weak look]; };
    sheet(self, s);
}

/* now: without the game's own screen, unless its files need something. */
- (void)play:(DaisyGame *)game over:(UIViewController *)over now:(BOOL)now {
    NSString *run = daisy_running();
    if (game.sample) { daisy_tell(over, @"This is a sample", @"It shows how a game looks in your library. Add a game of your own to play."); return; }
    if (nearby().what) {
        if (![nearby().step isEqual:@"Receiving"]) { daisy_tell(over, @"One moment", [NSString stringWithFormat:@"%@ is almost ready.", nearby().what.stringByDeletingPathExtension]); return; }
        __weak typeof(self) weak = self;
        daisy_ask(over, [NSString stringWithFormat:@"Stop receiving %@?", nearby().what.stringByDeletingPathExtension], @"A game cannot come in while you play. Send it again later, and it goes on where it stopped.", @[
            [DaisyAnswer named:@"Keep Receiving" kind:AnswerCancel does:nil],
            [DaisyAnswer named:@"Stop and Play" kind:AnswerRemoves does:^{ nearby().open = NO; dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2), dispatch_get_main_queue(), ^{
                if (!nearby().what) [weak play:game over:over now:now]; nearby().open = window != nil; }); }]]);
        return;
    }
    if ([run isEqual:game.ident] && !daisy_running_ended()) { if (_resume) _resume(); return; }
    if (game.problem) { daisy_tell(over, [game.name stringByAppendingString:@" needs an update"], game.problem); return; }
    if (!game.ready && unsignedApp()) {
        daisy_ask(over, @"Add your certificate first", @"iOS runs a game only when it is signed. Use the certificate you signed Transplant with, from SideStore or as a .p12 file.", @[
            [DaisyAnswer named:@"Add Certificate" kind:AnswerPlain does:^{
                if (over == self) [self settings]; else [self dismissViewControllerAnimated:YES completion:^{ [self settings]; }]; }],
            [DaisyAnswer named:@"Not Now" kind:AnswerCancel does:nil]]);
        return;
    }
    BOOL again = [run isEqual:game.ident] && daisy_running_spent();     // its runtime runs once in a process
    if (run && (again || ![run isEqual:game.ident])) {
        if (daisy_running_ended() && canReopen()) { reopen(game); return; }      // nothing is lost, so nothing is asked
        NSString *other = run;
        for (DaisyGame *g in _games) if ([g.ident isEqual:run]) other = g.name;
        daisy_ask(over, [NSString stringWithFormat:again ? @"Play %@ again?" : @"Switch to %@?", game.name], canReopen() ?
            [NSString stringWithFormat:@"%@ closes, and anything it has not saved is lost. Transplant restarts and %@ starts.", other, game.name] : daisy_running_ended() ?
            [NSString stringWithFormat:@"iOS runs one game each time Transplant opens. Transplant closes now. Open it again and %@ starts.", game.name] :
            [NSString stringWithFormat:@"%@ closes, and anything it has not saved is lost. Transplant closes with it. Open it again and %@ starts.", other, game.name], @[
            [DaisyAnswer named:daisy_running_ended() ? @"Not Now" : [@"Keep Playing " stringByAppendingString:other] kind:AnswerCancel does:nil],
            [DaisyAnswer named:[canReopen() ? @"Switch to " : again ? @"Close and Play " : @"Close and Switch to " stringByAppendingString:game.name] kind:AnswerRemoves does:^{ reopen(game); }]]);
        return;
    }
    during(over, [@"Opening " stringByAppendingString:game.name], ^NSError *{ NSError *e = nil; return daisy_game_load(game, &e) ? nil : e; }, ^(BOOL ok) {
        if (!ok) return;
        daisy_launch_now = now;
        if (self.chosen) self.chosen();
    });
}
@end

// ---------------------------------------------------------------- the window it is in

static dispatch_block_t whenChosen;
static NSString *howItEnded;
static DaisyShelf *shelfOver(UIWindow *over) {
    DaisyShelf *shelf = [DaisyShelf new];
    __weak UIWindow *game = over;
    dispatch_block_t away = ^{ nearby().open = NO; window.hidden = YES; window = nil; [game makeKeyWindow]; };
    shelf.chosen = ^{ away(); whenChosen(); };
    shelf.resume = ^{
        away();
        [game.rootViewController becomeFirstResponder];     // a keyboard plays the game again
        daisy_hold(0);
    };
    window = [[UIWindow alloc] initWithWindowScene:over.windowScene];
    window.windowLevel = UIWindowLevelNormal + 1;
    window.rootViewController = shelf;
    return shelf;
}
void daisy_library_pause(UIWindow *over) {
    if (window) return;
    daisy_hold(1);
    [prefs() setObject:daisy_running() forKey:chosenKey];
    shelfOver(over);
    window.alpha = 0;
    [window makeKeyAndVisible];
    [UIView animateWithDuration:.2 animations:^{ window.alpha = 1; }];
    fprintf(stderr, "Transplant library: open over %s\n", daisy_running().UTF8String);
}
void daisy_library_ended(NSString *how) {
    daisy_library_over();
    howItEnded = [how hasSuffix:@"exited normally."] || [how containsString:@"(code 0"] ? nil : how;
    if (window) { window.hidden = YES; window = nil; }      // it ended behind the library
}
void daisy_library(UIWindow *over, dispatch_block_t chosen) {
    daisy_pad_start();
    daisy_library_begin();
    whenChosen = chosen;
    const char *test = getenv("PE2_GAME");          // a test adds what is in Documents and chooses the game itself
    static BOOL tested;
    if (getenv("PE2_ADD") && !tested) for (NSURL *u in inDocuments(@[packageEnding])) { NSString *who = nil; NSError *e = nil; daisy_game_add(u, &who, &e); }
    for (DaisyGame *g in test && !tested ? daisy_games(NO) : @[]) if ([g.ident isEqual:@(test)]) {
        tested = YES;
        NSError *e = nil;
        if (daisy_game_load(g, &e)) { chosen(); return; }
    }
    tested = YES;
    DaisyShelf *shelf = shelfOver(over);
    shelf.next = [prefs() stringForKey:nextKey];            // the game that the player closed the last one for
    [prefs() removeObjectForKey:nextKey];
    shelf.said = howItEnded;
    howItEnded = nil;
    [window makeKeyAndVisible];
    if (getenv("PE2_SIDESTORE")) askSideStore(shelf, nil);     // a test: the rows are only there in an app that is signed for a team
}
/* The app's own link: reopen's, which needs nothing, or SideStore's answer. */
void daisy_library_link(NSURL *url) {
    if (![url.host isEqual:@"certificate"]) return;
    NSDate *asked = [prefs() objectForKey:askedKey];
    dispatch_block_t then = sideStoreThen;
    [prefs() removeObjectForKey:askedKey];
    sideStoreThen = nil;
    NSTimeInterval ago = [asked isKindOfClass:NSDate.class] ? -asked.timeIntervalSinceNow : -1;
    if (ago < 0 || ago > 600) { fprintf(stderr, "Transplant signing: a certificate that was not asked for was left out\n"); return; }
    UIViewController *over = window.rootViewController;
    if (!over) return;
    while (over.presentedViewController && !over.presentedViewController.isBeingDismissed) over = over.presentedViewController;
    // SideStore writes the password as it is, so it can have any character: it is all that follows its name
    NSString *q = url.query ?: @"", *password = @"";
    NSRange at = [q rangeOfString:@"&password="];
    if (at.length) { password = [q substringFromIndex:NSMaxRange(at)]; password = password.stringByRemovingPercentEncoding ?: password; q = [q substringToIndex:at.location]; }
    NSString *text = [q hasPrefix:@"data="] ? [q substringFromIndex:5].stringByRemovingPercentEncoding : nil;
    NSData *p12 = text.length ? [[NSData alloc] initWithBase64EncodedString:text options:0] : nil;
    if (!p12.length) { daisy_tell(over, @"SideStore sent no certificate", @"Sign in to SideStore first, or choose the certificate as a .p12 file."); return; }
    during(over, @"Adding the certificate", ^NSError *{ NSError *e = nil; return daisy_sign_keep(p12, password, &e) ? nil : e; }, ^(BOOL ok) {
        if (!ok) return;
        if (then) then();
        if ([window.rootViewController isKindOfClass:DaisyShelf.class]) [(DaisyShelf *)window.rootViewController look];
        daisy_tell(over, @"Certificate added", @"Transplant signs your games with it. Its key stays in this device’s keychain.");
    });
}
