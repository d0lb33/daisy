#import "Mods.h"
#import "../runtime/ModFS.h"
#include <copyfile.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

static NSString *fold(NSString *s) { return s.precomposedStringWithCanonicalMapping.lowercaseString; }
static NSError *problem(NSString *reason) {
    return [NSError errorWithDomain:@"DaisyMods" code:1 userInfo:@{NSLocalizedDescriptionKey:reason}];
}
static NSString *join(NSString *dir, NSString *file) { return [dir stringByAppendingPathComponent:file]; }
static NSString *storage(NSURL *root) {
    return join(root.path.stringByDeletingLastPathComponent, [@".mods-" stringByAppendingString:root.lastPathComponent]);
}
static NSString *stateFile(NSURL *root) { return join(storage(root), @"catalog.plist"); }
static NSFileManager *fm(void) { return NSFileManager.defaultManager; }
static BOOL mkdirs(NSString *dir, NSError **error) {
    return [fm() createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:error];
}
static NSString *directoryFor(NSURL *root, NSString *uid) {
    return join(join(storage(root), @"packages"), uid);
}

/* Only the launch thread builds these tables. The UI cannot change a live mount.
   Modded paths point to private, disposable COW clones, including for writes. */
static NSURL *activeRoot;
static NSString *base, *session;
static NSDictionary<NSString *,NSString *> *mounted;
static NSDictionary<NSString *,NSDictionary *> *children;
static BOOL started, skip;
void daisy_mod_skip_once(void) { skip = YES; }
NSURL *daisy_mod_root(void) { return activeRoot; }
void daisy_mod_start(NSURL *root) {
    if (started) return;
    started = YES;
    activeRoot = root;
    NSError *e = nil;
    if (![[[DaisyMods alloc] initWithRoot:root] mount:&e])
        fprintf(stderr, "DAISY Mods: using original files: %s\n", e.localizedDescription.UTF8String);
}

/* One path can hide a file or an entire directory in a lower priority package. */
static NSDictionary *winners(NSDictionary *installed, NSArray *order, NSMutableDictionary *conflicts) {
    NSMutableDictionary *byPath = [NSMutableDictionary dictionary], *dirs = [NSMutableDictionary dictionary];
    for (NSString *uid in order) {
        NSDictionary *files = installed[uid][@"files"];
        for (NSString *rel in files) {
            NSString *key = fold(rel), *other = byPath[key][0] ?: dirs[key];
            for (NSString *dir = key.stringByDeletingLastPathComponent; !other && dir.length; dir = dir.stringByDeletingLastPathComponent)
                other = byPath[dir][0];
            if (other) {
                for (NSString *owner in @[uid, other]) {
                    if (!conflicts[owner]) conflicts[owner] = [NSMutableArray array];
                    [conflicts[owner] addObject:rel];
                }
                continue;
            }
            byPath[key] = @[uid, rel, files[rel]];
            for (NSString *dir = key.stringByDeletingLastPathComponent; dir.length; dir = dir.stringByDeletingLastPathComponent)
                if (!dirs[dir]) dirs[dir] = uid;
        }
    }
    return byPath;
}

@implementation DaisyMods
- (instancetype)initWithRoot:(NSURL *)root {
    if (!(self = [super init])) return nil;
    _root = root;
    NSDictionary *catalog = [NSDictionary dictionaryWithContentsOfFile:stateFile(root)];
    _installed = catalog[@"installed"] ?: @{};
    _profiles = catalog[@"profiles"] ?: @{@"Default":@[]};
    _profile = catalog[@"profile"] ?: @"Default";
    return self;
}
- (NSArray *)order { return _profiles[_profile]; }
- (NSDictionary *)conflicts {
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    winners(_installed, self.order, result);
    return result;
}
- (BOOL)save:(NSDictionary *)mods profiles:(NSDictionary *)profiles current:(NSString *)name error:(NSError **)error {
    if (!mkdirs(storage(_root), error)) return NO;
    NSDictionary *state = @{@"installed":mods, @"profiles":profiles, @"profile":name};
    NSData *data = [NSPropertyListSerialization dataWithPropertyList:state format:NSPropertyListBinaryFormat_v1_0 options:0 error:error];
    if (![data writeToFile:stateFile(_root) options:NSDataWritingAtomic error:error]) return NO;
    _installed = [mods copy]; _profiles = [profiles copy]; _profile = [name copy];
    return YES;
}
- (BOOL)setOrder:(NSArray *)ids error:(NSError **)error {
    if ([NSSet setWithArray:ids].count != ids.count) { *error = problem(@"Duplicate mod in load order."); return NO; }
    for (NSString *uid in ids) if (!_installed[uid] || _installed[uid][@"blocked"]) {
        *error = problem(_installed[uid][@"blocked"] ?: @"Missing mod."); return NO;
    }
    NSMutableDictionary *profiles = _profiles.mutableCopy;
    profiles[_profile] = ids.copy;
    return [self save:_installed profiles:profiles current:_profile error:error];
}
- (BOOL)selectProfile:(NSString *)name create:(BOOL)create error:(NSError **)error {
    name = [name stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (!name.length || name.length > 64 || (create ? _profiles[name] != nil : _profiles[name] == nil)) {
        *error = problem(@"Choose a valid, unique profile name (1–64 characters)."); return NO;
    }
    NSMutableDictionary *profiles = _profiles.mutableCopy;
    if (create) profiles[name] = self.order;
    return [self save:_installed profiles:profiles current:name error:error];
}
- (BOOL)deleteProfile:(NSString *)name error:(NSError **)error {
    if (_profiles.count <= 1 || !_profiles[name]) { *error = problem(@"Keep at least one profile."); return NO; }
    NSMutableDictionary *profiles = _profiles.mutableCopy;
    [profiles removeObjectForKey:name];
    return [self save:_installed profiles:profiles current:profiles[_profile] ? _profile : profiles.allKeys.firstObject error:error];
}
/* The data container can move across app updates. Keep only a file identity
   for discovery, never an absolute URL. This is not an integrity check. */
static NSArray *archiveStamp(const struct stat *st) {
    return @[@(st->st_ino), @(st->st_size), @(st->st_mtimespec.tv_sec), @(st->st_mtimespec.tv_nsec)];
}
- (NSArray<NSURL *> *)pendingArchivesInDocuments:(NSURL *)documents error:(NSError **)error {
    NSFileManager *manager = fm();
    NSArray *items = [manager contentsOfDirectoryAtURL:documents includingPropertiesForKeys:@[]
                                               options:NSDirectoryEnumerationSkipsHiddenFiles error:error];
    if (!items) return nil;
    NSMutableArray *folders = [NSMutableArray array], *pending = [NSMutableArray array];
    for (NSURL *item in items)
        if ([fold(item.lastPathComponent) isEqual:@"mods"]) [folders addObject:item];
    if (!folders.count) {
        NSURL *folder = [documents URLByAppendingPathComponent:@"Mods" isDirectory:YES];
        if (![manager createDirectoryAtURL:folder withIntermediateDirectories:NO attributes:nil error:error]) return nil;
        return @[];
    }
    NSMutableSet *known = [NSMutableSet set];
    for (NSDictionary *mod in _installed.allValues)
        if (mod[@"sourceStamp"]) [known addObject:mod[@"sourceStamp"]];
    for (NSURL *folder in folders) {
        struct stat st;
        if (lstat(folder.fileSystemRepresentation, &st) || !S_ISDIR(st.st_mode)) {
            if (error) *error = problem(@"Documents/Mods must be a folder inside the app.");
            return nil;
        }
        NSArray *files = [manager contentsOfDirectoryAtURL:folder includingPropertiesForKeys:@[]
                                                   options:NSDirectoryEnumerationSkipsHiddenFiles error:error];
        if (!files) return nil;
        for (NSURL *url in files) {
            NSString *ext = url.pathExtension.lowercaseString;
            if (![ext isEqual:@"zip"] && ![ext isEqual:@"daisymod"]) continue;
            if (lstat(url.fileSystemRepresentation, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0) continue;
            if (![known containsObject:archiveStamp(&st)]) [pending addObject:url];
        }
    }
    return [pending sortedArrayUsingComparator:^NSComparisonResult(NSURL *a, NSURL *b) {
        return [a.lastPathComponent localizedStandardCompare:b.lastPathComponent];
    }];
}

- (NSString *)installFile:(int)fd stamp:(NSArray *)stamp error:(NSError **)error {
    NSString *uid = NSUUID.UUID.UUIDString, *dir = directoryFor(_root, uid);
    if (!mkdirs(dir.stringByDeletingLastPathComponent, error)) return nil;
    NSURL *url = [NSURL fileURLWithPath:dir isDirectory:YES];
    if (![fm() createDirectoryAtURL:url withIntermediateDirectories:NO attributes:nil error:error]) return nil;
    NSDictionary *metadata = daisy_unpack_mod(fd, url, error) ? daisy_mod_package(url, error) : nil;
    if (metadata) {
        NSMutableDictionary *mods = _installed.mutableCopy;
        NSMutableDictionary *record = metadata.mutableCopy;
        record[@"sourceStamp"] = stamp;
        mods[uid] = record;
        if ([self save:mods profiles:_profiles current:_profile error:error]) {
            fprintf(stderr, "DAISY Mods: installed %s (%lu files), disabled%s%s\n", [metadata[@"name"] UTF8String],
                    (unsigned long)[metadata[@"files"] count], metadata[@"blocked"] ? ": " : "", [metadata[@"blocked"] UTF8String] ?: "");
            return uid;
        }
    }
    [fm() removeItemAtURL:url error:nil];
    return nil;
}
- (NSString *)importDescriptor:(int)fd error:(NSError **)error {
    struct stat st;
    NSString *uid = nil;
    if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode))
        *error = problem(@"Cannot read this mod. Finish copying the archive and refresh the list.");
    else
        uid = [self installFile:fd stamp:archiveStamp(&st) error:error];
    if (fd >= 0) close(fd);
    return uid;
}
- (NSString *)installLocal:(NSURL *)archive error:(NSError **)error {
    /* Recheck both components in case the folder changed after discovery. */
    int dir = open(archive.URLByDeletingLastPathComponent.fileSystemRepresentation, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    int fd = dir < 0 ? -1 : openat(dir, archive.lastPathComponent.fileSystemRepresentation, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (dir >= 0) close(dir);
    return [self importDescriptor:fd error:error];
}
- (NSString *)install:(NSURL *)archive error:(NSError **)error {
    return [self importDescriptor:open(archive.fileSystemRepresentation, O_RDONLY | O_NOFOLLOW | O_NONBLOCK) error:error];
}
- (BOOL)remove:(NSString *)uid error:(NSError **)error {
    if (!_installed[uid] || ![[NSUUID alloc] initWithUUIDString:uid]) { *error = problem(@"Unknown mod."); return NO; }
    NSMutableDictionary *mods = _installed.mutableCopy, *profiles = _profiles.mutableCopy;
    [mods removeObjectForKey:uid];
    for (NSString *p in _profiles) {
        NSMutableArray *ids = [_profiles[p] mutableCopy];
        [ids removeObject:uid]; profiles[p] = ids;
    }
    if (![self save:mods profiles:profiles current:_profile error:error]) return NO;
    return [fm() removeItemAtPath:directoryFor(_root, uid) error:error];
}

/* Resolve base spelling one component at a time, caching only during mounting. */
static NSString *existing(NSString *root, NSString *rel, NSMutableDictionary *cache) {
    NSString *dir = root;
    NSUInteger remaining = rel.pathComponents.count;
    for (NSString *part in rel.pathComponents) {
        if (!cache[dir]) {
            NSMutableDictionary *items = [NSMutableDictionary dictionary];
            for (NSString *name in [fm() contentsOfDirectoryAtPath:dir error:nil]) items[fold(name)] = name;
            cache[dir] = items;
        }
        NSString *name = cache[dir][fold(part)];
        if (!name) return nil;
        dir = join(dir, name);
        struct stat st;
        if (lstat(dir.fileSystemRepresentation, &st) || S_ISLNK(st.st_mode) || (--remaining && !S_ISDIR(st.st_mode))) return @""; // unsafe parent
    }
    return dir;
}
static BOOL pristine(NSString *path, NSArray *rec) {
    if (!path) return YES;
    struct stat st;
    if (rec.count < 3 || lstat(path.fileSystemRepresentation, &st) || !S_ISREG(st.st_mode)) return NO;
    return [rec[rec.count-3] longLongValue] == st.st_size &&
           [rec[rec.count-2] longLongValue] == st.st_mtimespec.tv_sec &&
           [rec.lastObject longLongValue] == st.st_mtimespec.tv_nsec;
}
- (BOOL)mount:(NSError **)error {
    mounted = nil; children = nil;
    base = join(_root.path, @"data").stringByResolvingSymlinksInPath;
    session = join(storage(_root), @"session");
    if ([fm() fileExistsAtPath:session] && ![fm() removeItemAtPath:session error:error]) return NO;
    if (!self.order.count || skip) return YES;
    if (!mkdirs(session, error)) return NO;
    session = session.stringByResolvingSymlinksInPath;
    [[NSURL fileURLWithPath:session] setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
    NSMutableDictionary *records = [NSMutableDictionary dictionary], *cache = [NSMutableDictionary dictionary];
    for (NSString *file in @[@".daisy-seed.plist", @".daisy-import.plist"]) {
        NSDictionary *rows = [NSDictionary dictionaryWithContentsOfFile:join(_root.path, file)];
        for (NSString *rel in rows) records[fold(rel)] = rows[rel];
    }
    NSMutableSet *code = [NSMutableSet set];
    NSString *manifestPath = [NSBundle.mainBundle pathForResource:@"GameFiles" ofType:@"plist"];
    NSDictionary *manifest = manifestPath ? [NSDictionary dictionaryWithContentsOfFile:manifestPath] : nil;
    for (NSDictionary *row in manifest[@"files"]) if ([row[@"code"] boolValue]) [code addObject:fold(row[@"path"])];
    NSMutableDictionary *conflicts = [NSMutableDictionary dictionary], *paths = [NSMutableDictionary dictionary];
    NSMutableDictionary *tree = [NSMutableDictionary dictionary];
    NSDictionary *plan = winners(_installed, self.order, conflicts);
    fprintf(stderr,"DAISY Mods: profile %s, %lu enabled\n", _profile.UTF8String, (unsigned long)self.order.count);
    for (NSString *uid in conflicts)
        fprintf(stderr,"DAISY Mods: %s, %lu conflicts (first: %s)\n", [_installed[uid][@"name"] UTF8String],
                (unsigned long)[conflicts[uid] count], [conflicts[uid][0] UTF8String]);
    unsigned logged = 0;
    for (NSString *key in plan) {
        NSArray *entry = plan[key];
        NSString *uid = entry[0], *rel = entry[1], *source = join(directoryFor(_root, uid),entry[2]);
        NSString *old = existing(base, rel, cache);
        if ([code containsObject:key] || !pristine(old, records[key]) || (!old && records[key])) {
            fprintf(stderr,"DAISY Mods: preserving game-owned path %s\n", rel.UTF8String);
            continue;
        }
        NSString *dest = join(session, key);
        if (!mkdirs(dest.stringByDeletingLastPathComponent, error)) return NO;
        struct stat st;
        if (lstat(source.fileSystemRepresentation, &st) || !S_ISREG(st.st_mode) ||
            copyfile(source.fileSystemRepresentation, dest.fileSystemRepresentation, NULL, COPYFILE_DATA|COPYFILE_CLONE|COPYFILE_EXCL)) {
            *error = problem([NSString stringWithFormat:@"Cannot stage %@. Reimport the mod.", rel]); return NO;
        }
        paths[key] = dest;
        for (NSString *child = rel; child.length; child = child.stringByDeletingLastPathComponent) {
            NSString *dir = fold(child.stringByDeletingLastPathComponent);
            if (!tree[dir]) tree[dir] = [NSMutableDictionary dictionary];
            tree[dir][fold(child.lastPathComponent)] = child.lastPathComponent;
            if (dir.length && !paths[dir]) paths[dir] = existing(base,dir,cache) ?: join(session,dir);
        }
        if (logged++ < 80) fprintf(stderr,"DAISY Mods: %s <- %s\n",rel.UTF8String,[_installed[uid][@"name"] UTF8String]);
    }
    children = tree.copy;
    mounted = paths.copy;
    return YES;
}
@end

/* Called after drive mapping. Normalize relative paths against the guest's cwd.
   Compare whole components so a sibling called "data-old" never matches. */
static NSString *canonical(NSString *p) {
    /* Foundation drops /private only for paths that exist, which may exclude mod additions. */
    if ([p hasPrefix:@"/private/var/"] || [p hasPrefix:@"/private/tmp/"]) return [p substringFromIndex:8];
    return p;
}
static NSString *relativeKey(const char *path) {
    if (!mounted.count || !path || !*path) return nil;
    NSString *p = [NSString stringWithUTF8String:path];
    if (!p) return nil;
    p = [p stringByReplacingOccurrencesOfString:@"\\" withString:@"/"];
    if (!p.isAbsolutePath) p = join(fm().currentDirectoryPath, p);
    if ([p containsString:@"/."] || [p containsString:@"//"]) p = p.stringByStandardizingPath;
    p = canonical(p);
    for (NSString *root in @[base,session]) {
        NSString *r = canonical(root);
        if (p.length < r.length || [p compare:r options:NSCaseInsensitiveSearch range:NSMakeRange(0,r.length)] != NSOrderedSame) continue;
        if (p.length == r.length) return @"";
        if ([p characterAtIndex:r.length] == '/') {
            NSString *rel = [p substringFromIndex:r.length+1];
            return fold([rel hasSuffix:@"/"] ? [rel substringToIndex:rel.length-1] : rel);
        }
    }
    return nil;
}
char *daisy_mod_path(const char *path) {
    if (!mounted.count) return NULL;
    @autoreleasepool {
        NSString *key = relativeKey(path);
        if (!key.length) return NULL;
        NSString *target = mounted[key];
        if (!target) {
            NSString *parent = mounted[key.stringByDeletingLastPathComponent];
            if (parent && [parent hasPrefix:session]) target = join(parent,key.lastPathComponent);
            else if (access(path, F_OK) && ![key containsString:@"*"] && ![key containsString:@"?"])
                target = existing(base, key, [NSMutableDictionary dictionary]);
        }
        return target.length ? strdup(target.fileSystemRepresentation) : NULL;
    }
}
int daisy_mod_stat(const char *path, struct stat *st) {
    char *resolved = daisy_mod_path(path);
    int result = stat(resolved ?: path, st);
    free(resolved);
    return result;
}

struct DaisyModDir {
    DIR *stream;
    struct dirent extra;
    char **names;
    size_t count, index;
};
DaisyModDir *daisy_mod_open(const char *dir) {
    @autoreleasepool {
        char *resolved = daisy_mod_path(dir);
        DIR *stream = opendir(resolved ?: dir);
        if (!stream) { free(resolved); return NULL; }
        DaisyModDir *d = calloc(1, sizeof *d);
        d->stream = stream;
        NSString *key = relativeKey(dir);
        NSMutableDictionary *missing = key ? [children[key] mutableCopy] : nil;
        if (missing.count) {
            NSString *host = [NSString stringWithUTF8String:resolved ?: dir];
            for (NSString *name in [fm() contentsOfDirectoryAtPath:host error:nil])
                [missing removeObjectForKey:fold(name)];
            d->names = calloc(missing.count, sizeof(char *));
            for (NSString *name in missing.allValues)
                d->names[d->count++] = strdup(name.fileSystemRepresentation);
        }
        free(resolved);
        return d;
    }
}
struct dirent *daisy_mod_next(DaisyModDir *d) {
    struct dirent *e = readdir(d->stream);
    if (e || d->index == d->count) return e;
    d->extra.d_namlen = strlcpy(d->extra.d_name, d->names[d->index++], sizeof d->extra.d_name);
    return &d->extra;
}
void daisy_mod_close(DaisyModDir *d) {
    closedir(d->stream);
    for (size_t i=0; i<d->count; i++) free(d->names[i]);
    free(d->names);
    free(d);
}
