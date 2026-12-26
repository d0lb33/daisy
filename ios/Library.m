#import "Library.h"
#import "GameSign.h"
#import "LaunchOptions.h"
#import "daisy_ios.h"
#import "game_import.h"
#import "GameSource.h"
#import "Engine64.h"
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
BOOL daisy_wide;
#if TARGET_OS_MACCATALYST
const DaisyEngine64 daisy_engine64;                         // a 64-bit game runs on a Mac without this app (tools/daisy64.py)
#endif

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
static NSURL *rootOf(NSString *ident) { return [under(@"Games") URLByAppendingPathComponent:ident ?: @"none" isDirectory:YES]; }
NSURL *daisy_library_root(void) { return rootOf(chosenGame.bundleIdentifier); }
static NSURL *libraryOf(NSURL *game) { return [game URLByAppendingPathComponent:@"game.dylib"]; }
/* All the code of a package: the game, and the launcher that comes before it if it has one (ios/GuestHost.h). */
static NSArray<NSURL *> *codeOf(NSURL *game) {
    NSURL *launcher = [game URLByAppendingPathComponent:@"Frameworks/GuestLauncher.dylib"];
    return [NSFileManager.defaultManager fileExistsAtPath:launcher.path] ? @[libraryOf(game), launcher] : @[libraryOf(game)];
}
static BOOL isSigned(NSURL *game) {
    for (NSURL *u in codeOf(game)) if (!daisy_signed(u)) return NO;
    return YES;
}
/* The app holds nearly all the free addresses of an iPhone for 64-bit games. This gives some back while a library is signed or
 * loaded: iOS maps the file, and then a second time where it stays. */
static void room(NSURL *lib) {
    if (!daisy_engine64.room) return;
    NSNumber *size = nil;
    if (lib) [lib getResourceValue:&size forKey:NSURLFileSizeKey error:nil];
    daisy_engine64.room(lib ? 2 * size.unsignedLongLongValue + (64 << 20) : 0);
}
static BOOL signAll(NSURL *game, NSString *ident, NSError **error) {
    for (NSURL *u in codeOf(game)) {
        if (daisy_signed(u)) continue;
        room(u);
        BOOL ok = daisy_sign(u, [u.lastPathComponent isEqual:@"game.dylib"] ? ident : [ident stringByAppendingString:@".launcher"], error);
        room(nil);
        if (!ok) return NO;
    }
    return YES;
}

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

static NSUserDefaults *settingsOf(NSString *ident) { return [[NSUserDefaults alloc] initWithSuiteName:[@"game." stringByAppendingString:ident]]; }
static NSURL *coverOf(NSString *ident) { return [under(@"Covers") URLByAppendingPathComponent:[ident stringByAppendingString:@".jpg"]]; }
static NSString *const playedKey = @"DaisyLastPlayed";

@implementation DaisyGame { NSUserDefaults *_settings; }
- (NSURL *)root { return rootOf(_ident); }
- (NSUserDefaults *)settings { return _settings = _settings ?: settingsOf(_ident); }
- (BOOL)sample { return !_folder; }
@end

/* A cover for a game without one: its name over a scene made of the name's own numbers, the same each time. */
UIImage *daisy_drawn_cover(NSString *name, BOOL lettered) {
    uint32_t n = 2166136261u;
    for (NSUInteger i = 0; i < name.length; i++) n = (n ^ [name characterAtIndex:i]) * 16777619u;
    n ^= n >> 15;
    CGFloat hue = (n % 360) / 360., W = 600, H = 900;
    UIColor *(^shade)(CGFloat, CGFloat, CGFloat) = ^(CGFloat turn, CGFloat s, CGFloat b) { return [UIColor colorWithHue:fmod(hue + turn + 1, 1) saturation:s brightness:b alpha:1]; };
    UIGraphicsImageRendererFormat *f = UIGraphicsImageRendererFormat.preferredFormat;
    f.scale = 1;
    f.opaque = YES;
    return [[[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(W, H) format:f] imageWithActions:^(UIGraphicsImageRendererContext *x) {
        CGContextRef c = x.CGContext;
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGGradientRef sky = CGGradientCreateWithColors(space, (__bridge CFArrayRef)@[(id)shade(.04, .70, .30).CGColor, (id)shade(-.04, .58, .68).CGColor], NULL);
        CGContextDrawLinearGradient(c, sky, CGPointZero, CGPointMake(0, 640), kCGGradientDrawsAfterEndLocation);
        CGGradientRelease(sky);
        CGColorSpaceRelease(space);
        CGFloat at = 170 + n / 7 % 260, r = 95 + n / 11 % 60;
        [shade(-.09, .30, 1) setFill];
        [[UIBezierPath bezierPathWithOvalInRect:CGRectMake(at - r, 330 - r, 2 * r, 2 * r)] fill];
        for (int k = 0; k < 4; k++) {                       // hills, roofs or waves in front of the sun
            UIBezierPath *p = [UIBezierPath bezierPath];
            CGFloat y = 400 + k * 95, step = 40 + n / 13 % 50;
            [p moveToPoint:CGPointMake(0, H)];
            [p addLineToPoint:CGPointMake(0, y)];
            uint32_t m = n + (uint32_t)k * 7919;
            CGPoint last = CGPointMake(0, y);
            for (CGFloat px = 0; px <= W + step; px += step) {
                m = m * 1103515245u + 12345u;
                CGFloat up = (m >> 16) % 90;
                if (n % 3 == 0) { [p addLineToPoint:CGPointMake(px, y - up)]; [p addLineToPoint:CGPointMake(px + step, y - up)]; }
                else if (n % 3 == 1) [p addLineToPoint:CGPointMake(px + step / 2, y - up)];
                else {
                    CGPoint to = CGPointMake(px * 2, y - up);
                    [p addQuadCurveToPoint:CGPointMake((last.x + to.x) / 2, (last.y + to.y) / 2) controlPoint:last];
                    last = to;
                }
            }
            [p addLineToPoint:CGPointMake(W, H)];
            [p closePath];
            [shade(.02 * k, .66, .44 - k * .10) setFill];
            [p fill];
        }
        if (!lettered) return;
        NSMutableParagraphStyle *lines = [NSMutableParagraphStyle new];
        lines.lineHeightMultiple = .88;
        NSString *big = name.localizedUppercaseString;
        CGFloat size = 92;
        CGRect box = CGRectZero;
        NSDictionary *a = nil;
        for (; size > 30; size -= 4) {                      // no word is broken
            a = @{NSFontAttributeName: [UIFont systemFontOfSize:size weight:UIFontWeightBlack width:UIFontWidthExpanded], NSForegroundColorAttributeName: UIColor.whiteColor, NSParagraphStyleAttributeName: lines};
            CGFloat widest = 0;
            for (NSString *w in [big componentsSeparatedByString:@" "]) widest = MAX(widest, [w sizeWithAttributes:a].width);
            box = [big boundingRectWithSize:CGSizeMake(W - 80, H) options:NSStringDrawingUsesLineFragmentOrigin attributes:a context:nil];
            if (widest <= W - 80 && box.size.height < 330) break;
        }
        [big drawWithRect:CGRectMake(40, H - 48 - box.size.height, W - 80, box.size.height + 10) options:NSStringDrawingUsesLineFragmentOrigin attributes:a context:nil];
    }];
}
static void dress(DaisyGame *g) {
    UIImage *art = [UIImage imageWithContentsOfFile:coverOf(g.ident).path];
    g.ownCover = art != nil;
    for (NSString *kind in g.folder ? @[@"jpg", @"png", @"heic"] : @[])
        art = art ?: [UIImage imageWithContentsOfFile:[g.folder.path stringByAppendingPathComponent:[@"LauncherArt." stringByAppendingString:kind]]];
    g.cover = art ?: daisy_drawn_cover(g.name, YES);
    g.backdrop = art ?: daisy_drawn_cover(g.name, NO);
}
UIImage *daisy_library_cover(void) {
    DaisyGame *g = [DaisyGame new];
    g.ident = chosenGame.bundleIdentifier;
    g.folder = chosenGame.bundleURL;
    g.name = text(chosenGame.infoDictionary, @"CFBundleDisplayName") ?: g.ident;
    if (!g.ident) return nil;
    dress(g);
    return g.backdrop;
}
BOOL daisy_game_set_cover(DaisyGame *g, UIImage *cover) {
    BOOL ok = YES;
    if (cover) {
        CGFloat by = MIN(1, 1200 / MAX(cover.size.width, cover.size.height));
        CGSize size = CGSizeMake(MAX(1, round(cover.size.width * by)), MAX(1, round(cover.size.height * by)));
        UIGraphicsImageRendererFormat *f = UIGraphicsImageRendererFormat.preferredFormat;
        f.scale = 1;
        UIImage *small = [[[UIGraphicsImageRenderer alloc] initWithSize:size format:f] imageWithActions:^(UIGraphicsImageRendererContext *x) { (void)x; [cover drawInRect:(CGRect){CGPointZero, size}]; }];
        ok = [UIImageJPEGRepresentation(small, .9) writeToURL:coverOf(g.ident) atomically:YES];
    } else [fm() removeItemAtURL:coverOf(g.ident) error:nil];
    dress(g);
    return ok;
}

NSArray<DaisyGame *> *daisy_games(BOOL samples) {
    NSMutableArray *all = [NSMutableArray array];
    NSDictionary *played = [NSUserDefaults.standardUserDefaults dictionaryForKey:playedKey];
    for (NSURL *u in [fm() contentsOfDirectoryAtURL:packages() includingPropertiesForKeys:nil options:NSDirectoryEnumerationSkipsHiddenFiles error:nil]) {
        NSDictionary *info = infoOf(u);
        if (!text(info, @"CFBundleIdentifier")) continue;
        DaisyGame *g = [DaisyGame new];
        g.folder = u;
        g.ident = info[@"CFBundleIdentifier"];
        g.name = text(info, @"CFBundleDisplayName") ?: g.ident;
        g.problem = mismatch(info);
        g.ready = isSigned(u);
        g.external = [fm() fileExistsAtPath:[u URLByAppendingPathComponent:@"GameFiles.plist"].path] && ![fm() fileExistsAtPath:[u URLByAppendingPathComponent:@"data"].path];
        g.state = g.problem ? GameNeedsUpdate : g.external && ![fm() fileExistsAtPath:[g.root URLByAppendingPathComponent:@"data"].path] ? GameNeedsFiles : GameReady;
        g.played = played[g.ident];
        dress(g);
        [all addObject:g];
    }
    /* Made-up games that show every state a game can be in. They do not run. */
    NSArray *made = @[@[@"Night Harbor", @(GameReady), @""], @[@"Copper Skies", @(GameDriveAway), @"Game Drive"], @[@"Hollow Signal", @(GameNeedsFiles), @""], @[@"Green Acres", @(GameNeedsUpdate), @""]];
    for (NSArray *m in samples ? made : @[]) {
        DaisyGame *g = [DaisyGame new];
        g.name = m[0];
        g.ident = [@"sample." stringByAppendingString:[m[0] stringByReplacingOccurrencesOfString:@" " withString:@"-"]];
        g.state = [m[1] intValue];
        g.external = YES;
        g.ready = YES;
        g.zip = g.state == GameNeedsFiles ? nil : [m[0] stringByAppendingString:@".zip"];
        g.place = [m[2] length] ? m[2] : nil;
        g.problem = g.state == GameNeedsUpdate ? @"It was made for another version of Transplant." : nil;
        dress(g);
        [all addObject:g];
    }
    return [all sortedArrayUsingComparator:^NSComparisonResult(DaisyGame *a, DaisyGame *b) {
        if (a.sample != b.sample) return a.sample ? NSOrderedDescending : NSOrderedAscending;
        if (a.played || b.played) return [b.played ?: NSDate.distantPast compare:a.played ?: NSDate.distantPast];
        return [a.name localizedStandardCompare:b.name];
    }];
}
DaisyGameState daisy_game_state(DaisyGame *g) {
    if (g.sample || g.problem || !g.external) return g.state;
    DaisyGameSource *source = [[DaisyGameSource alloc] initWithRoot:g.root];
    if (![fm() contentsOfDirectoryAtPath:[g.root.path stringByAppendingPathComponent:@"data"] error:nil].count) return GameNeedsFiles;
    DaisyGameFiles *files = [[DaisyGameFiles alloc] initWithManifest:[g.folder URLByAppendingPathComponent:@"GameFiles.plist"] root:g.root];
    if (![files usesZip]) return GameReady;
    g.zip = source.name;
    g.place = source.place;
    return [source open] ? GameReady : GameDriveAway;
}
unsigned long long daisy_game_size(NSURL *folder) {
    unsigned long long total = 0;
    for (NSURL *u in folder ? [fm() enumeratorAtURL:folder includingPropertiesForKeys:@[NSURLTotalFileAllocatedSizeKey] options:0 errorHandler:nil] : nil) {
        NSNumber *n = nil;
        if ([u getResourceValue:&n forKey:NSURLTotalFileAllocatedSizeKey error:nil]) total += n.unsignedLongLongValue;
    }
    return total;
}
void daisy_game_remove(DaisyGame *g) { if (g.folder) [fm() removeItemAtURL:g.folder error:nil]; }

/* Unpacks a package beside the others and puts it in place once it is whole. An earlier version of the game goes; its files
 * and saves are elsewhere (daisy_library_root) and stay. */
BOOL daisy_game_add(NSURL *package, NSString **added, NSError **error) {
    NSString *name = nil;
    int fd = open(package.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { *error = fail(@"%@ could not be opened: %s", package.lastPathComponent, strerror(errno)); return NO; }
    NSURL *fresh = [packages() URLByAppendingPathComponent:[@".new-" stringByAppendingString:NSUUID.UUID.UUIDString] isDirectory:YES];
    BOOL ok = [fm() createDirectoryAtURL:fresh withIntermediateDirectories:YES attributes:nil error:error] && daisy_unpack_game(fd, fresh, error);
    close(fd);
    if (ok) {
        NSDictionary *info = infoOf(fresh);
        NSString *ident = text(info, @"CFBundleIdentifier"), *why = mismatch(info);
        name = text(info, @"CFBundleDisplayName") ?: ident;
        if (!ident || !info[@"TransplantABI"] || [ident rangeOfString:@"^[A-Za-z0-9][A-Za-z0-9.-]{0,99}$" options:NSRegularExpressionSearch].location == NSNotFound ||
            ![fm() fileExistsAtPath:libraryOf(fresh).path]) *error = fail(@"%@ is not a Transplant game package.", package.lastPathComponent);
        else if (why) *error = fail(@"%@ can not be added. %@", name, why);
        else {
            if (!daisy_sign_team() || daisy_sign_name()) ok = signAll(fresh, ident, error);
            NSURL *place = [packages() URLByAppendingPathComponent:[ident stringByAppendingString:@".game"] isDirectory:YES];
            NSURL *old = [packages() URLByAppendingPathComponent:[@".old-" stringByAppendingString:NSUUID.UUID.UUIDString] isDirectory:YES];
            if (ok) {
                BOOL had = [fm() moveItemAtURL:place toURL:old error:nil];
                ok = [fm() moveItemAtURL:fresh toURL:place error:error];
                if (!ok && had) [fm() moveItemAtURL:old toURL:place error:nil];
                [fm() removeItemAtURL:old error:nil];
                [place setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
            }
            if (ok) { *added = ident; fprintf(stderr, "Transplant library: added %s (%s)\n", ident.UTF8String, name.UTF8String); return YES; }
        }
    }
    [fm() removeItemAtURL:fresh error:nil];
    fprintf(stderr, "Transplant library: %s was not added: %s\n", package.lastPathComponent.UTF8String, (*error).localizedDescription.UTF8String);
    return NO;
}

static NSString *const sentKey = @"DaisySentZip";            // {name, sum} of the zip that came from a Mac
BOOL daisy_game_has(DaisyGame *g, NSString *sum) { return [[g.settings dictionaryForKey:sentKey][@"sum"] isEqual:sum] && daisy_game_state(g) == GameReady; }
BOOL daisy_game_give(DaisyGame *g, NSURL *sent, NSString *name, NSString *sum, NSError **error) {
    NSURL *docs = [fm() URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject, *zip = [docs URLByAppendingPathComponent:name];
    for (int i = 2; [fm() fileExistsAtPath:zip.path]; i++)
        zip = [docs URLByAppendingPathComponent:[NSString stringWithFormat:@"%@ %d.zip", name.stringByDeletingPathExtension, i]];
    [fm() createDirectoryAtURL:g.root withIntermediateDirectories:YES attributes:nil error:nil];
    DaisyGameFiles *files = [[DaisyGameFiles alloc] initWithManifest:[g.folder URLByAppendingPathComponent:@"GameFiles.plist"] root:g.root];
    if (!files) { *error = fail(@"%@ has its files inside already.", g.name); return NO; }
    if (![fm() moveItemAtURL:sent toURL:zip error:error]) return NO;
    DaisyGameSource *source = [[DaisyGameSource alloc] initWithRoot:g.root];
    files.streaming = YES;
    BOOL ok = [files importFrom:zip progress:^BOOL(NSString *step, unsigned long long done, unsigned long long total) { (void)step; (void)done; (void)total; return YES; } error:error];
    BOOL plays = ok && [files usesZip];                     // else all of it was unpacked and the zip is not needed
    if (plays) ok = [source remember:zip error:error]; else if (ok) [source forget];
    [files unmount];
    [g.settings setBool:plays forKey:@"DaisyPlayFromZip"];
    NSString *old = [g.settings dictionaryForKey:sentKey][@"name"];
    if (!ok || !plays) [fm() removeItemAtURL:zip error:nil];
    if (ok) {
        /* The one that an earlier send left here is no longer used. One that the player put there stays. */
        if (old.length && ![old isEqual:zip.lastPathComponent]) [fm() removeItemAtURL:[docs URLByAppendingPathComponent:old.lastPathComponent] error:nil];
        [g.settings setObject:@{@"name": plays ? zip.lastPathComponent : @"", @"sum": sum} forKey:sentKey];
    }
    fprintf(stderr, "Transplant library: files for %s: %s\n", g.ident.UTF8String, ok ? plays ? "played from the zip" : "unpacked" : (*error).localizedDescription.UTF8String);
    return ok;
}

static BOOL chosen(DaisyGame *game, double start) {
    chosenGame = [NSBundle bundleWithURL:game.folder];
    chosenSettings = settingsOf(game.ident);
    fprintf(stderr, "Transplant library: %s loaded in %.2f s, %s-bit\n", game.ident.UTF8String, NSProcessInfo.processInfo.systemUptime - start, daisy_wide ? "64" : "32");
    return YES;
}
/* Signs the game if it has to be, loads its code and points the runtime at it. Not on the main queue: signing takes time. */
BOOL daisy_game_load(DaisyGame *game, NSError **error) {
    if (game.problem) { *error = fail(@"%@", game.problem); return NO; }
    NSURL *lib = libraryOf(game.folder);
    if (!signAll(game.folder, game.ident, error)) return NO;
    double start = NSProcessInfo.processInfo.systemUptime;
    room(lib);
    void *image = dlopen(lib.fileSystemRepresentation, RTLD_NOW | RTLD_LOCAL);
    NSString *why = image ? nil : @(dlerror() ?: "no reason given");
    if (!image && daisy_engine64.logFree) daisy_engine64.logFree();
    room(nil);
    if (!image) {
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
    daisy_game64_entry_fn entry64 = (daisy_game64_entry_fn)dlsym(image, DAISY_GAME64_ENTRY);
    const daisy_game64 *w = entry64 ? entry64(&daisy_engine64.calls, sizeof engine) : NULL;
    if (w && w->magic == DAISY_GAME64_MAGIC && w->size == sizeof *w && w->abi == DAISY_ABI) {
        daisy_engine64.use(w);
        daisy_app_name_at = w->app_name;
        daisy_steam_appid_at = w->steam_appid;
        daisy_args_at = w->args;
        daisy_wide = YES;
        return chosen(game, start);
    }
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
    daisy_wide = NO;
    return chosen(game, start);
}

// ---------------------------------------------------------------- the one that runs

static NSString *running;
static BOOL ended, spent;
NSString *daisy_running(void) { return running; }
BOOL daisy_running_ended(void) { return ended; }
BOOL daisy_running_spent(void) { return spent; }
void daisy_library_spent(void) { spent = YES; }
void daisy_library_started(void) {
    running = chosenGame.bundleIdentifier;
    ended = NO;
    NSMutableDictionary *played = [[NSUserDefaults.standardUserDefaults dictionaryForKey:playedKey] mutableCopy] ?: [NSMutableDictionary dictionary];
    if (running) played[running] = [NSDate date];
    [NSUserDefaults.standardUserDefaults setObject:played forKey:playedKey];
}
void daisy_library_begin(void) {                    // for ios/LibraryUI.m: nothing is chosen yet, unless a game has the process
    if (!running) { chosenGame = nil; chosenSettings = nil; }
    for (NSURL *u in [fm() contentsOfDirectoryAtURL:packages() includingPropertiesForKeys:nil options:0 error:nil])     // of an import that was cut off
        if ([u.lastPathComponent hasPrefix:@".new-"] || [u.lastPathComponent hasPrefix:@".old-"]) [fm() removeItemAtURL:u error:nil];
}
void daisy_library_over(void) { ended = YES; }
