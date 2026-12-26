#import "Nearby.h"
#import <CommonCrypto/CommonCrypto.h>
#import <Network/Network.h>
#import <Security/Security.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

NSNotificationName const DaisyNearbyChanged = @"DaisyNearbyChanged";
static const char *const pairService = "_transplant-pair._tcp", *const sendService = "_transplant._tcp";
enum { LONGEST = 256 << 10, CHUNK = 1 << 20, KEY = 32 };
typedef void (^Got)(NSDictionary *message);                 /* nil: the connection is over */

// ---------------------------------------------------------------- messages

static void sendMessage(nw_connection_t c, NSDictionary *message, dispatch_block_t then) {
    NSData *j = [NSJSONSerialization dataWithJSONObject:message options:0 error:nil];
    uint32_t n = htonl((uint32_t)j.length);
    NSMutableData *d = [NSMutableData dataWithBytes:&n length:4];
    [d appendData:j];
    dispatch_data_t out = dispatch_data_create(d.bytes, d.length, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
    nw_connection_send(c, out, NW_CONNECTION_DEFAULT_MESSAGE_CONTEXT, true, ^(nw_error_t e) { (void)e; if (then) then(); });
}
static void sendLast(nw_connection_t c, NSDictionary *message) { sendMessage(c, message, ^{ nw_connection_cancel(c); }); }
static NSData *flat(dispatch_data_t d) {
    NSMutableData *all = [NSMutableData data];
    if (d) dispatch_data_apply(d, ^bool(dispatch_data_t r, size_t at, const void *p, size_t n) { (void)r; (void)at; [all appendBytes:p length:n]; return true; });
    return all;
}
static void message(nw_connection_t c, Got got) {
    nw_connection_receive(c, 4, 4, ^(dispatch_data_t d, nw_content_context_t x, bool end, nw_error_t e) {
        (void)x; (void)end;
        if (e || !d || dispatch_data_get_size(d) != 4) { got(nil); return; }
        uint32_t n;
        [flat(d) getBytes:&n length:4];
        n = ntohl(n);
        if (!n || n > LONGEST) { got(nil); return; }
        nw_connection_receive(c, n, n, ^(dispatch_data_t body, nw_content_context_t x2, bool end2, nw_error_t e2) {
            (void)x2; (void)end2;
            id m = !e2 && body && dispatch_data_get_size(body) == n ? [NSJSONSerialization JSONObjectWithData:flat(body) options:0 error:nil] : nil;
            got([m isKindOfClass:NSDictionary.class] ? m : nil);
        });
    });
}
static NSString *text(NSDictionary *m, NSString *key, NSUInteger longest) {
    NSString *s = [m[key] isKindOfClass:NSString.class] ? m[key] : nil;
    if (!s.length || s.length > longest || [s rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].length) return nil;
    return s;
}
static NSData *bytes(NSDictionary *m, NSString *key, NSUInteger size) {
    NSString *s = text(m, key, 400);
    NSData *d = s ? [[NSData alloc] initWithBase64EncodedString:s options:0] : nil;
    return d.length == size ? d : nil;
}
static NSString *base64(NSData *d) { return [d base64EncodedStringWithOptions:0]; }

// ---------------------------------------------------------------- the key both make

static NSData *sha(NSArray<NSData *> *parts) {
    CC_SHA256_CTX x;
    CC_SHA256_Init(&x);
    for (NSData *p in parts) {                              // each with its length, so no two lists look the same
        uint32_t n = htonl((uint32_t)p.length);
        CC_SHA256_Update(&x, &n, 4);
        CC_SHA256_Update(&x, p.bytes, (CC_LONG)p.length);
    }
    NSMutableData *d = [NSMutableData dataWithLength:32];
    CC_SHA256_Final(d.mutableBytes, &x);
    return d;
}
static NSData *mac(NSData *key, NSData *d) {
    NSMutableData *out = [NSMutableData dataWithLength:32];
    CCHmac(kCCHmacAlgSHA256, key.bytes, key.length, d.bytes, d.length, out.mutableBytes);
    return out;
}
static NSData *utf(NSString *s) { return [s dataUsingEncoding:NSUTF8StringEncoding]; }
static BOOL same(NSData *a, NSData *b) { return a.length == b.length && a.length && !timingsafe_bcmp(a.bytes, b.bytes, a.length); }
static NSData *randomBytes(size_t n) {
    NSMutableData *d = [NSMutableData dataWithLength:n];
    return SecRandomCopyBytes(kSecRandomDefault, n, d.mutableBytes) ? nil : d;
}
static NSDictionary *curve(void) {
    static NSDictionary *d;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ d = @{(__bridge id)kSecAttrKeyType: (__bridge id)kSecAttrKeyTypeECSECPrimeRandom, (__bridge id)kSecAttrKeySizeInBits: @256}; });
    return d;
}
static NSData *agree(SecKeyRef mine, NSData *theirs) {
    NSMutableDictionary *kind = [curve() mutableCopy];
    kind[(__bridge id)kSecAttrKeyClass] = (__bridge id)kSecAttrKeyClassPublic;
    SecKeyRef other = SecKeyCreateWithData((__bridge CFDataRef)theirs, (__bridge CFDictionaryRef)kind, NULL);
    if (!other) return nil;                                 // not a point of the curve
    NSData *d = CFBridgingRelease(SecKeyCopyKeyExchangeResult(mine, kSecKeyAlgorithmECDHKeyExchangeStandard, other, (__bridge CFDictionaryRef)@{}, NULL));
    CFRelease(other);
    return d;
}

// ---------------------------------------------------------------- the Macs this device knows

#ifdef DAISY_NEARBY_TEST                                    // tests/ios/nearby.m: a command line has no keychain of its own
static NSMutableDictionary<NSString *, NSData *> *kept;
static NSURL *keptIn(void) { return [NSURL fileURLWithPath:[@(getenv("DAISY_NEARBY_TEST_DIR")) stringByAppendingPathComponent:@"kept.plist"]]; }
static BOOL keep(NSString *ident, NSData *d) { kept = kept ?: [NSMutableDictionary dictionary]; kept[ident] = d; return [kept writeToURL:keptIn() error:nil]; }
static NSArray<NSData *> *keptOnes(void) { kept = kept ?: [[NSDictionary dictionaryWithContentsOfURL:keptIn() error:nil] mutableCopy]; return kept.allValues ?: @[]; }
#else
static NSDictionary *item(NSString *ident) {
    NSMutableDictionary *q = [@{(__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword, (__bridge id)kSecAttrService: @"Transplant paired Mac"} mutableCopy];
    if (ident) q[(__bridge id)kSecAttrAccount] = ident;
    return q;
}
/* An app signed without a keychain group has no keychain. The pairings are then in a file that is locked with the device. */
static NSURL *without(void) {
    NSURL *u = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
    [NSFileManager.defaultManager createDirectoryAtURL:u withIntermediateDirectories:YES attributes:nil error:nil];
    return [u URLByAppendingPathComponent:@"Paired Macs.plist"];
}
static BOOL keepWithout(NSString *ident, NSData *d) {
    NSMutableDictionary *all = [[NSDictionary dictionaryWithContentsOfURL:without() error:nil] mutableCopy] ?: [NSMutableDictionary dictionary];
    if (!d && !all[ident]) return YES;
    all[ident] = d;
    NSData *file = [NSPropertyListSerialization dataWithPropertyList:all format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil];
    NSURL *u = without();
    BOOL ok = [file writeToURL:u options:NSDataWritingAtomic | NSDataWritingFileProtectionComplete error:nil];
    [u setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
    return ok;
}
static BOOL keep(NSString *ident, NSData *d) {
    SecItemDelete((__bridge CFDictionaryRef)item(ident));
    keepWithout(ident, nil);
    if (!d) return YES;
    NSMutableDictionary *q = [item(ident) mutableCopy];
    q[(__bridge id)kSecValueData] = d;
    q[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly;
    OSStatus s = SecItemAdd((__bridge CFDictionaryRef)q, NULL);
    if (!s) return YES;
    BOOL ok = keepWithout(ident, d);
    fprintf(stderr, "Transplant nearby: no keychain (%d), the pairing is %s\n", (int)s, ok ? "in a file" : "lost");
    return ok;
}
static NSArray<NSData *> *keptOnes(void) {
    NSMutableDictionary *q = [item(nil) mutableCopy];
    q[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitAll;
    q[(__bridge id)kSecReturnAttributes] = @YES;
    CFTypeRef found = NULL;
    NSMutableArray *all = [NSMutableArray arrayWithArray:[NSDictionary dictionaryWithContentsOfURL:without() error:nil].allValues ?: @[]];
    if (SecItemCopyMatching((__bridge CFDictionaryRef)q, &found)) return all;
    for (NSDictionary *a in CFBridgingRelease(found)) {     // the data of all at once is not given everywhere
        NSMutableDictionary *one = [item(a[(__bridge id)kSecAttrAccount]) mutableCopy];
        one[(__bridge id)kSecReturnData] = @YES;
        CFTypeRef d = NULL;
        if (!SecItemCopyMatching((__bridge CFDictionaryRef)one, &d)) [all addObject:CFBridgingRelease(d)];
    }
    return all;
}
#endif
static NSArray<NSDictionary *> *knownMacs(void) {           // id, name, key
    NSMutableArray *all = [NSMutableArray array];
    for (NSData *d in keptOnes()) {
        NSDictionary *m = [NSPropertyListSerialization propertyListWithData:d options:0 format:NULL error:nil];
        if ([m isKindOfClass:NSDictionary.class] && text(m, @"id", 80) && [m[@"key"] isKindOfClass:NSData.class] && [m[@"key"] length] == KEY) [all addObject:m];
    }
    return [all sortedArrayUsingComparator:^NSComparisonResult(NSDictionary *a, NSDictionary *b) { return [a[@"name"] localizedStandardCompare:b[@"name"]]; }];
}
static NSString *ownID(void) {
    NSUserDefaults *d = NSUserDefaults.standardUserDefaults;
    NSString *s = [d stringForKey:@"DaisyNearbyID"];
    if (!s) [d setObject:s = NSUUID.UUID.UUIDString forKey:@"DaisyNearbyID"];
    return s;
}

// ---------------------------------------------------------------- this device

@implementation DaisyNearby {
    dispatch_queue_t _q;                                    // everything below belongs to it
    nw_listener_t _pairs, _sends;
    nw_connection_t _asking, _sending;                      // one of each at a time
    NSString *_sender;
    BOOL _taking, _receives;
    NSMutableArray<nw_connection_t> *_watching;
    NSString *_run, *_runBefore;                            // of the app: which log an offset is in
    CFAbsoluteTime _said, _began, _stoppedAt;                /* _began: this file, from _from0 bytes on */
    unsigned long long _from0;
}
+ (DaisyNearby *)shared {
    static DaisyNearby *one;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ one = [DaisyNearby new]; });
    return one;
}
- (instancetype)init {
    self = [super init];
    _q = dispatch_queue_create("daisy.nearby", DISPATCH_QUEUE_SERIAL);
    _name = @"This device";
    _model = @"";
    _watching = [NSMutableArray array];
    NSUserDefaults *d = NSUserDefaults.standardUserDefaults;
    _runBefore = [d stringForKey:@"DaisyLogRun"];
    [d setObject:_run = NSUUID.UUID.UUIDString forKey:@"DaisyLogRun"];
    return self;
}
- (NSArray<NSDictionary *> *)macs {
    NSMutableArray *all = [NSMutableArray array];
    for (NSDictionary *m in knownMacs()) [all addObject:@{@"id": m[@"id"], @"name": m[@"name"] ?: @"Mac"}];
    return all;
}
- (void)tell:(void (^)(void))change {
    dispatch_async(dispatch_get_main_queue(), ^{ change(); [NSNotificationCenter.defaultCenter postNotificationName:DaisyNearbyChanged object:self]; });
}
- (void)forget:(NSString *)ident {
    keep(ident, nil);
    dispatch_async(_q, ^{ if ([self->_sender isEqual:ident] && self->_sending) nw_connection_cancel(self->_sending); for (nw_connection_t c in self->_watching) nw_connection_cancel(c); });
    [self listen];                                          // the listener has the keys it began with
    [self tell:^{}];
}

- (nw_listener_t)listenTo:(const char *)service keys:(NSArray<NSDictionary *> *)keys name:(NSString *)name took:(void (^)(nw_connection_t))took {
    nw_parameters_configure_protocol_block_t tcp = ^(nw_protocol_options_t o) {
        nw_tcp_options_set_enable_keepalive(o, true);       // a Mac that is gone does not keep the place
        nw_tcp_options_set_keepalive_idle_time(o, 10);
        nw_tcp_options_set_keepalive_interval(o, 5);
        nw_tcp_options_set_keepalive_count(o, 4);
    };
    nw_parameters_configure_protocol_block_t tls = !keys ? NW_PARAMETERS_DISABLE_PROTOCOL : ^(nw_protocol_options_t o) {
        sec_protocol_options_t s = nw_tls_copy_sec_protocol_options(o);
        for (NSDictionary *m in keys) {
            NSData *k = m[@"key"], *i = utf(m[@"id"]);
            sec_protocol_options_add_pre_shared_key(s, dispatch_data_create(k.bytes, k.length, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT),
                dispatch_data_create(i.bytes, i.length, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT));
        }
        sec_protocol_options_append_tls_ciphersuite(s, (tls_ciphersuite_t)TLS_PSK_WITH_AES_128_GCM_SHA256);
        sec_protocol_options_set_min_tls_protocol_version(s, tls_protocol_version_TLSv12);
    };
    nw_parameters_t p = nw_parameters_create_secure_tcp(tls, tcp);
    nw_parameters_set_include_peer_to_peer(p, true);
    nw_listener_t l = nw_listener_create(p);
    if (!l) return nil;
    nw_advertise_descriptor_t ad = nw_advertise_descriptor_create_bonjour_service(name.UTF8String, service, NULL);
    nw_txt_record_t record = nw_txt_record_create_dictionary();
    NSString *ident = ownID();
    nw_txt_record_set_key(record, "id", (const uint8_t *)ident.UTF8String, strlen(ident.UTF8String));
    nw_advertise_descriptor_set_txt_record_object(ad, record);
#ifndef DAISY_NEARBY_TEST                                   // the test connects to the port
    nw_listener_set_advertise_descriptor(l, ad);
#endif
    nw_listener_set_queue(l, _q);
    nw_listener_set_new_connection_limit(l, NW_LISTENER_INFINITE_CONNECTION_LIMIT);
    nw_listener_set_new_connection_handler(l, ^(nw_connection_t c) { took(c); });
    __weak typeof(self) weak = self;
    __weak nw_listener_t on = l;
    nw_listener_set_state_changed_handler(l, ^(nw_listener_state_t state, nw_error_t e) {
        if (state == nw_listener_state_ready) fprintf(stderr, "Transplant nearby: %s on port %d\n", service, nw_listener_get_port(on));
        if (state != nw_listener_state_failed && state != nw_listener_state_waiting) return;
        int code = e ? nw_error_get_error_code(e) : 0;
        fprintf(stderr, "Transplant nearby: %s stopped (%d)\n", service, code);
        [weak tell:^{ typeof(self) me = weak; if (me) me->_problem = @"This device cannot be found. Allow Local Network for Transplant in Settings > Privacy & Security, and turn Wi-Fi on."; }];
    });
    nw_listener_start(l);
    return l;
}
- (void)setPairing:(BOOL)on {
    _pairing = on;
    if (on) _problem = nil;
    NSString *name = _name;
    dispatch_async(_q, ^{
        if (self->_pairs) nw_listener_cancel(self->_pairs);
        self->_pairs = nil;
        if (!on) { if (self->_asking) nw_connection_cancel(self->_asking); return; }
        __weak typeof(self) weak = self;
        self->_pairs = [self listenTo:pairService keys:nil name:name took:^(nw_connection_t c) { [weak meet:c]; }];
    });
}
- (void)setOpen:(BOOL)on { _open = on; [self listen]; }
- (void)setLogs:(BOOL)on { _logs = on; [self listen]; }
- (void)listen {
    BOOL on = _open, logs = _logs;
    NSArray *keys = on || logs ? knownMacs() : @[];
    NSString *name = _name;
    dispatch_async(_q, ^{
        if (self->_sends) nw_listener_cancel(self->_sends);
        self->_sends = nil;
        self->_receives = on;
        if (!on && self->_sending) nw_connection_cancel(self->_sending);
        if (!logs) for (nw_connection_t c in self->_watching) nw_connection_cancel(c);
        __weak typeof(self) weak = self;
        if (keys.count) self->_sends = [self listenTo:sendService keys:keys name:name took:^(nw_connection_t c) { [weak receive:c]; }];
    });
}
- (void)start:(nw_connection_t)c over:(dispatch_block_t)over {
    nw_connection_set_queue(c, _q);
    [self when:c over:over];
    nw_connection_start(c);
}
- (void)when:(nw_connection_t)c over:(dispatch_block_t)over {
    nw_connection_set_state_changed_handler(c, ^(nw_connection_state_t state, nw_error_t e) {
        (void)e;
        if (state == nw_connection_state_failed) nw_connection_cancel(c);
        else if (state == nw_connection_state_cancelled) { nw_connection_set_state_changed_handler(c, NULL); over(); }
    });
}
- (void)after:(double)seconds do:(dispatch_block_t)what { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), _q, what); }

// ---------------------------------------------------------------- pairing

- (void)meet:(nw_connection_t)c {
    __block BOOL answered = NO, began = NO, waits = NO;      // the last: the person here agreed, the one there has not
    [self start:c over:^{
        if (self->_asking == c) self->_asking = nil;
        if (began && !answered) dispatch_async(dispatch_get_main_queue(), ^{ if (self.withdrawn) self.withdrawn(); });
        if (waits) [self tell:^{ self->_problem = @"The Mac did not finish pairing. Try again."; }];
        answered = YES;
    }];
    [self after:10 do:^{ if (!began) nw_connection_cancel(c); }];
    message(c, ^(NSDictionary *hello) {
        NSString *who = text(hello, @"name", 80), *ident = text(hello, @"id", 80);
        NSData *bound = bytes(hello, @"commit", 32);
        if (!who || !ident || !bound || ![hello[@"v"] isEqual:@1]) { sendLast(c, @{@"error": @"This device has another version of Transplant. Update both"}); return; }
        if (self->_asking) { sendLast(c, @{@"error": @"This device is being paired with another Mac"}); return; }
        self->_asking = c;
        began = YES;
        answered = YES;                                     // nothing is shown yet
        [self after:120 do:^{ if (self->_asking == c) nw_connection_cancel(c); }];
        SecKeyRef mine = SecKeyCreateRandomKey((__bridge CFDictionaryRef)curve(), NULL);
        SecKeyRef open = mine ? SecKeyCopyPublicKey(mine) : NULL;
        NSData *own = open ? CFBridgingRelease(SecKeyCopyExternalRepresentation(open, NULL)) : nil, *nonce = randomBytes(32);
        if (open) CFRelease(open);
        id key = CFBridgingRelease(mine);
        if (!own || !nonce) { nw_connection_cancel(c); return; }
        NSString *name = self->_name, *me = ownID();
        sendMessage(c, @{@"name": name, @"id": me, @"model": self->_model, @"key": base64(own), @"nonce": base64(nonce)}, nil);
        message(c, ^(NSDictionary *half) {
            NSData *theirs = bytes(half, @"key", 65), *n = bytes(half, @"nonce", 32);
            NSData *secret = theirs && n && same(sha(@[theirs, n]), bound) ? agree((__bridge SecKeyRef)key, theirs) : nil;
            if (!secret) { nw_connection_cancel(c); return; }
            NSData *all = sha(@[utf(@"transplant pairing 1"), utf(ident), utf(who), theirs, n, utf(me), utf(name), own, nonce]);
            NSData *root = mac(all, secret), *digits = mac(root, utf(@"number"));
            uint64_t d;
            [digits getBytes:&d length:8];
            NSString *number = [NSString stringWithFormat:@"%06llu", CFSwapInt64BigToHost(d) % 1000000];
            __block BOOL here = NO, there = NO;
            dispatch_block_t both = ^{
                if (!here || !there) return;
                waits = NO;
                BOOL ok = keep(ident, [NSPropertyListSerialization dataWithPropertyList:@{@"id": ident, @"name": who, @"key": mac(root, utf(@"key"))} format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil]);
                if (ok) fprintf(stderr, "Transplant nearby: paired with a Mac\n");
                [self tell:^{ if (!ok) self->_problem = @"The pairing could not be saved on this device. Forget it on the Mac and try again."; [self listen]; }];       // with the new key
                [self after:1 do:^{ nw_connection_cancel(c); }];
            };
            answered = NO;
            message(c, ^(NSDictionary *yes) {
                if (!same(bytes(yes, @"ok", 32), mac(root, utf(@"mac")))) { nw_connection_cancel(c); return; }
                there = YES;
                both();
            });
            dispatch_async(dispatch_get_main_queue(), ^{
                __block BOOL once = NO;
                void (^answer)(BOOL) = ^(BOOL match) {
                    if (once) return;
                    once = YES;
                    dispatch_async(self->_q, ^{
                        if (self->_asking != c) return;     // too late
                        answered = YES;
                        if (!match) { sendLast(c, @{@"error": @"Pairing was canceled on the other device"}); return; }
                        here = waits = YES;
                        sendMessage(c, @{@"ok": base64(mac(root, utf(@"device")))}, both);
                    });
                };
                if (self.ask) self.ask(who, number, answer); else answer(NO);
            });
        });
    });
}

// ---------------------------------------------------------------- receiving

static NSURL *incoming(void) {
    NSURL *u = [[NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject URLByAppendingPathComponent:@"Incoming" isDirectory:YES];
#ifdef DAISY_NEARBY_TEST
    u = [NSURL fileURLWithPath:@(getenv("DAISY_NEARBY_TEST_DIR")) isDirectory:YES];
#endif
    [NSFileManager.defaultManager createDirectoryAtURL:u withIntermediateDirectories:YES attributes:nil error:nil];
    [u setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil];
    return u;
}
static void sweep(NSURL *folder, NSString *but) {           // parts that nobody came back for
    for (NSURL *u in [NSFileManager.defaultManager contentsOfDirectoryAtURL:folder includingPropertiesForKeys:@[NSURLContentModificationDateKey] options:0 error:nil]) {
        NSDate *d = nil;
        [u getResourceValue:&d forKey:NSURLContentModificationDateKey error:nil];
        if (![u.lastPathComponent isEqual:but] && -d.timeIntervalSinceNow > 7 * 86400) [NSFileManager.defaultManager removeItemAtURL:u error:nil];
    }
}
static NSString *digestOf(NSURL *file, void (^news)(unsigned long long done)) {
    int fd = open(file.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nil;
    CC_SHA256_CTX x;
    CC_SHA256_Init(&x);
    NSMutableData *b = [NSMutableData dataWithLength:CHUNK];
    ssize_t n;
    unsigned long long done = 0;
    CFAbsoluteTime said = CFAbsoluteTimeGetCurrent();
    while ((n = read(fd, b.mutableBytes, CHUNK)) > 0) {
        CC_SHA256_Update(&x, b.bytes, (CC_LONG)n);
        done += (unsigned long long)n;
        if (CFAbsoluteTimeGetCurrent() - said > .15) { said = CFAbsoluteTimeGetCurrent(); news(done); }
    }
    close(fd);
    uint8_t h[32];
    CC_SHA256_Final(h, &x);
    NSMutableString *s = [NSMutableString string];
    for (int i = 0; i < 32; i++) [s appendFormat:@"%02x", h[i]];
    return n ? nil : s;
}
// ---------------------------------------------------------------- the log, read from the Mac

static NSString *ownBuild(void) { return [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleVersion"] ?: @"0"; }
- (void)watch:(nw_connection_t)c hello:(NSDictionary *)hello {
    NSString *run = text(hello, @"run", 80);
    unsigned long long from = [hello[@"from"] isKindOfClass:NSNumber.class] && [hello[@"from"] longLongValue] > 0 ? [hello[@"from"] unsignedLongLongValue] : 0;
    dispatch_async(dispatch_get_main_queue(), ^{
        BOOL may = self.logs;
        NSURL *folder = self.logFolder;
        NSDictionary *me = @{@"v": @1, @"name": self.name, @"model": self.model, @"build": ownBuild(), @"log": @(may && folder), @"run": self->_run};
        dispatch_async(self->_q, ^{
            if (!may || !folder || self->_watching.count > 3) { sendLast(c, me); return; }
            [self->_watching addObject:c];
            [self when:c over:^{ [self->_watching removeObject:c]; [self tell:^{ self->_watched = self->_watching.count > 0; }]; }];
            [self tell:^{ self->_watched = YES; }];
            BOOL same = [run isEqual:self->_run], before = run && [run isEqual:self->_runBefore];
            sendMessage(c, me, nil);
            NSURL *now = [folder URLByAppendingPathComponent:@"Current.log"];
            struct stat st;
            unsigned long long size = !stat(now.fileSystemRepresentation, &st) ? (unsigned long long)st.st_size : 0, last = 2 << 20;
            dispatch_block_t current = ^{ [self feed:c file:now run:self->_run from:same ? MIN(from, size) : size > last ? size - last : 0 then:nil]; };
            if (before) [self feed:c file:[folder URLByAppendingPathComponent:@"Previous.log"] run:run from:from then:current]; else current();
        });
    });
}
/* What the file has from `at` on. With `then` that is all, and it is over; without, more comes as it is written. */
- (void)feed:(nw_connection_t)c file:(NSURL *)file run:(NSString *)run from:(unsigned long long)at then:(dispatch_block_t)then {
    if (![_watching containsObject:c]) return;
    NSMutableData *d = [NSMutableData dataWithLength:128 << 10];
    int fd = open(file.fileSystemRepresentation, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd >= 0 ? pread(fd, d.mutableBytes, d.length, (off_t)at) : -1;
    if (fd >= 0) close(fd);
    if (n <= 0) {
        if (then) then(); else [self after:.25 do:^{ [self feed:c file:file run:run from:at then:nil]; }];
        return;
    }
    d.length = (NSUInteger)n;
    sendMessage(c, @{@"run": run, @"at": @(at), @"bytes": base64(d)}, ^{ [self feed:c file:file run:run from:at + (unsigned long long)n then:then]; });
}

- (void)clear { _item = nil; _last = nil; _problem = nil; [self tell:^{}]; }
- (void)stop {
    dispatch_async(_q, ^{
        if (!self->_sending || self->_taking) return;
        self->_stoppedAt = CFAbsoluteTimeGetCurrent();
        nw_connection_cancel(self->_sending);
        [self tell:^{ self->_what = self->_step = self->_problem = nil; self->_item = nil; }];
    });
}
- (void)receive:(nw_connection_t)c {
    [self start:c over:^{
        if (self->_sending != c) return;
        self->_sending = nil;
        self->_sender = nil;
        if (!self->_taking) [self tell:^{
            if (self->_what) self->_problem = [NSString stringWithFormat:@"The connection to %@ ended. Send it again, and it goes on where it stopped.", self->_from];
            self->_what = self->_step = nil;
        }];
    }];
    message(c, ^(NSDictionary *hello) {
        NSString *who = text(hello, @"name", 80), *ident = text(hello, @"id", 80);
        if (!who || !ident || ![hello[@"v"] isEqual:@1]) { sendLast(c, @{@"error": @"This device has another version of Transplant. Update both"}); return; }
        if ([hello[@"for"] isEqual:@"watch"]) { [self watch:c hello:hello]; return; }
        if (!self->_receives) { sendLast(c, @{@"error": @"A game is being played there. Open its library and send again"}); return; }
        if (self->_taking || (self->_sending && ![self->_sender isEqual:ident])) { sendLast(c, @{@"error": @"This device is busy with another game. Try again in a moment"}); return; }
        /* The Mac takes a lost connection for bad luck and comes back. This time it was the person here. */
        BOOL again = [hello[@"again"] isKindOfClass:NSNumber.class] ? [hello[@"again"] boolValue] : YES, was = CFAbsoluteTimeGetCurrent() - self->_stoppedAt < 15;
        self->_stoppedAt = 0;
        if (was && again) { sendLast(c, @{@"error": @"It was stopped on the device. Send it again, and it goes on where it stopped"}); return; }
        nw_connection_t old = self->_sending;
        self->_sending = c;                                 // the same Mac again: its old connection is lost
        self->_sender = ident;
        if (old) nw_connection_cancel(old);
        [self tell:^{ self->_from = who; self->_problem = nil; }];
        dispatch_async(dispatch_get_main_queue(), ^{
            NSMutableDictionary *me = [@{@"v": @1, @"name": self.name, @"model": self.model, @"takes": @[@"game", @"files", @"app"], @"build": ownBuild()} mutableCopy];
            if (self.about) [me addEntriesFromDictionary:self.about()];
            dispatch_async(self->_q, ^{ sendMessage(c, me, nil); [self next:c]; });
        });
    });
}
- (void)next:(nw_connection_t)c {
    message(c, ^(NSDictionary *m) {
        if (!m || ![m[@"op"] isEqual:@"put"]) { nw_connection_cancel(c); return; }
        NSString *name = text(m, @"name", 200), *kind = text(m, @"kind", 10), *sum = text(m, @"sha256", 64), *game = text(m, @"game", 100), *abi = text(m, @"abi", 40), *title = text(m, @"title", 200);
        unsigned long long size = [m[@"size"] isKindOfClass:NSNumber.class] && [m[@"size"] longLongValue] > 0 ? [m[@"size"] unsignedLongLongValue] : 0;
        NSCharacterSet *hex = [NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdef"];
        if (!name || [name hasPrefix:@"."] || ![name isEqual:name.lastPathComponent] || !size || sum.length != 64 || [sum rangeOfCharacterFromSet:hex.invertedSet].length || !game ||
            ![name.pathExtension.lowercaseString isEqual:@{@"game": @"transplant", @"files": @"zip", @"app": @"ipa"}[kind ?: @""]]) { nw_connection_cancel(c); return; }
        NSMutableDictionary *what = [@{@"kind": kind, @"name": name, @"size": @(size), @"sha256": sum, @"game": game} mutableCopy];
        if (abi) what[@"abi"] = abi;
        if (title.length) what[@"title"] = title;
        int part = [m[@"part"] isKindOfClass:NSNumber.class] ? [m[@"part"] intValue] : 1, of = [m[@"of"] isKindOfClass:NSNumber.class] ? [m[@"of"] intValue] : 1;
        if (part >= 1 && part <= of && of < 100) { what[@"part"] = @(part); what[@"of"] = @(of); }
        BOOL more = part < of;                              // another one follows: it is not over between the two
        void (^no)(NSString *) = ^(NSString *why) {
            [self tell:^{ self->_problem = why; self->_what = self->_step = nil; self->_item = what; }];
            sendMessage(c, @{@"error": why}, nil);
            [self next:c];
        };
        NSString *why = self.refuse ? self.refuse(what) : nil;
        if (why) { no(why); return; }
        if (self.already && self.already(what)) {
            [self tell:^{ self->_last = name; self->_problem = nil; self->_item = what; self->_what = more ? name : nil; self->_step = more ? @"Next file" : nil; }];
            sendMessage(c, @{@"same": @YES}, nil);
            [self next:c];
            return;
        }
        NSURL *folder = incoming(), *file = [folder URLByAppendingPathComponent:[sum stringByAppendingString:@".part"]];
        sweep(folder, file.lastPathComponent);
        struct stat st;
        unsigned long long have = !stat(file.fileSystemRepresentation, &st) ? (unsigned long long)st.st_size : 0;
        if (have > size) have = 0;
        NSNumber *room = nil;
        [folder getResourceValue:&room forKey:NSURLVolumeAvailableCapacityForImportantUsageKey error:nil];
        if (room && room.unsignedLongLongValue < size - have + (200ull << 20)) {
            no([NSString stringWithFormat:@"There is not enough room for %@. It needs %@ and %@ is free.", name,
                [NSByteCountFormatter stringFromByteCount:(long long)(size - have) countStyle:NSByteCountFormatterCountStyleFile], [NSByteCountFormatter stringFromByteCount:room.longLongValue countStyle:NSByteCountFormatterCountStyleFile]]);
            return;
        }
        int fd = open(file.fileSystemRepresentation, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0 || ftruncate(fd, (off_t)have) || lseek(fd, (off_t)have, SEEK_SET) < 0) { if (fd >= 0) close(fd); no(@"The file could not be written on this device."); return; }
        [self tell:^{ self->_what = name; self->_step = @"Receiving"; self->_done = have; self->_total = size; self->_problem = nil; self->_item = what; self->_left = 0; }];
        self->_began = CFAbsoluteTimeGetCurrent();
        self->_from0 = have;
        sendMessage(c, @{@"have": @(have)}, nil);
        [self fill:fd from:have of:size on:c then:^(BOOL ok) {
            close(fd);
            if (!ok) { nw_connection_cancel(c); return; }
            self->_taking = YES;
            [self tell:^{ self->_step = @"Checking"; self->_done = 0; self->_left = 0; }];
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                NSError *e = nil;
                NSString *wrong = nil;
                if (![digestOf(file, ^(unsigned long long n) { [self tell:^{ self->_done = n; }]; }) isEqual:sum]) wrong = @"The file was damaged on the way. Send it again.";
                else {
                    [self tell:^{ self->_step = [kind isEqual:@"game"] ? @"Adding to your library" : [kind isEqual:@"app"] ? @"Saving" : @"Preparing the game files"; self->_done = size; }];
                    e = self.take ? self.take(what, file) : nil;
                    wrong = e ? e.localizedDescription ?: @"It could not be added." : nil;
                }
                [NSFileManager.defaultManager removeItemAtURL:file error:nil];
                dispatch_async(self->_q, ^{
                    self->_taking = NO;
                    if (wrong) { no(wrong); return; }
                    [self tell:^{ self->_last = name; self->_what = more ? name : nil; self->_step = more ? @"Next file" : nil; self->_problem = nil; }];
                    sendMessage(c, @{@"ok": @YES}, nil);
                    [self next:c];
                });
            });
        }];
    });
}
- (void)fill:(int)fd from:(unsigned long long)at of:(unsigned long long)size on:(nw_connection_t)c then:(void (^)(BOOL))then {
    if (at == size) { then(YES); return; }
    nw_connection_receive(c, 1, (uint32_t)MIN(size - at, (unsigned long long)CHUNK), ^(dispatch_data_t d, nw_content_context_t x, bool end, nw_error_t e) {
        (void)x; (void)end;
        __block BOOL ok = d != nil;
        size_t n = d ? dispatch_data_get_size(d) : 0;
        if (d) dispatch_data_apply(d, ^bool(dispatch_data_t r, size_t from, const void *p, size_t len) {
            (void)r; (void)from;
            for (size_t w = 0; w < len;) { ssize_t k = write(fd, (const char *)p + w, len - w); if (k <= 0) { ok = NO; return false; } w += (size_t)k; }
            return true;
        });
        if (!ok || !n) { then(NO); return; }
        CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
        if (now - self->_said > .15) {
            self->_said = now;
            double took = now - self->_began, rate = took > 2 ? (double)(at + n - self->_from0) / took : 0;
            [self tell:^{ self->_done = at + n; self->_left = rate > 0 ? (double)(size - at - n) / rate : 0; }];
        }
        if (e && at + n < size) { then(NO); return; }
        [self fill:fd from:at + n of:size on:c then:then];
    });
}
@end
