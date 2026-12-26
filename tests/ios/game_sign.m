/* game_sign <identity.p12, password "test"> <package.transplant> <new folder> [issuer.der ...]: unpacks a package and signs its
 * library, and its launcher if it has one, as the app does on a device (ios/game_import.m, ios/GameSign.m), with a made-up identity that stays in memory.
 * With - for the identity it signs for nobody, which this Mac and a simulator run. They run nothing with a made-up one. */
#include "../../ios/GameSign.m"
#import "../../ios/game_import.h"

NSArray<NSData *> *testIssuers;
#define MUST(ok, ...) do { if (!(ok)) { fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); return 1; } } while (0)

int main(int argc, char **argv) {
    @autoreleasepool {
        MUST(argc > 3, "usage");
        NSURL *folder = [NSURL fileURLWithPath:@(argv[3]) isDirectory:YES], *lib = [folder URLByAppendingPathComponent:@"game.dylib"];
        [NSFileManager.defaultManager createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:nil error:nil];
        NSError *e = nil;
        int zip = open(argv[2], O_RDONLY);
        MUST(daisy_unpack_game(zip, folder, &e), "%s", e.localizedDescription.UTF8String);
        close(zip);
        NSURL *launcher = [folder URLByAppendingPathComponent:@"Frameworks/GuestLauncher.dylib"];
        NSArray *code = [launcher checkResourceIsReachableAndReturnError:nil] ? @[lib, launcher] : @[lib];
        for (NSURL *u in code) MUST(!signatureIn(u.fileSystemRepresentation), "the package was signed already");
        if (!strcmp(argv[1], "-")) {
            for (NSURL *u in code) MUST(daisy_sign(u, @"local.test.game", &e), "%s", e.localizedDescription.UTF8String);
            return 0;
        }
        CFArrayRef items = NULL;
        OSStatus s = SecPKCS12Import((__bridge CFDataRef)[NSData dataWithContentsOfFile:@(argv[1])],
            (__bridge CFDictionaryRef)@{(__bridge id)kSecImportExportPassphrase: @"test", (__bridge id)kSecImportToMemoryOnly: @YES}, &items);
        MUST(!s, "the identity did not open (%d)", (int)s);
        NSArray *opened = CFBridgingRelease(items);
        SecIdentityRef who = (__bridge SecIdentityRef)opened.firstObject[(__bridge id)kSecImportItemIdentity];
        NSData *cert = certificateOf(who);
        NSMutableArray *from = [NSMutableArray array];
        for (int i = 4; i < argc; i++) [from addObject:[NSData dataWithContentsOfFile:@(argv[i])]];
        testIssuers = from;
        MUST(endOf(cert).timeIntervalSinceNow > 0, "the last day was not read");
        MUST(!chainOf(cert, @[]) && chainOf(cert, from).count == from.count, "the chain is wrong");
        /* twice: the second time there is a signature to replace */
        for (int i = 0; i < 2; i++) for (NSURL *u in code) {
            NSMutableData *file = [NSMutableData dataWithContentsOfURL:u];
            MUST(signMapped(file.mutableBytes, file.length, u.fileSystemRepresentation, @"local.test.game", who, teamOf(cert), &e), "%s", e.localizedDescription.UTF8String);
        }
        NSData *signature = signatureIn(lib.fileSystemRepresentation);
        MUST([teamIn(signature) isEqual:@"TESTTEAM01"] && certificatesIn(signature).count == 1 + from.count, "the signature reads back wrong");
        MUST([identifierIn(signature) isEqual:@"local.test.game"] && !appIdentifierIn(signature), "the name reads back wrong");
        /* a library is signed under the app ID of the app's entitlements, unless that stands for many */
        for (NSString *full in @[@"TESTTEAM01.local.app.TESTTEAM01", @"TESTTEAM01.*"]) {
            NSData *x = [NSPropertyListSerialization dataWithPropertyList:@{@"application-identifier": full} format:NSPropertyListXMLFormat_v1_0 options:0 error:nil];
            uint32_t head[3] = {OSSwapHostToBigInt32(1), OSSwapHostToBigInt32(5), OSSwapHostToBigInt32(20)};
            NSString *got = appIdentifierIn(blob(0xfade0cc0, all(@[[NSData dataWithBytes:head length:12], blob(0xfade7171, x)])));
            MUST([full hasSuffix:@"*"] ? !got : [got isEqual:@"local.app.TESTTEAM01"], "the app ID reads back wrong: %s", got.UTF8String);
        }
        /* what is no library is refused, and says so */
        NSMutableData *junk = [NSMutableData dataWithLength:100000];
        MUST(!signMapped(junk.mutableBytes, junk.length, "/dev/null", @"x", who, @"T", &e) && e, "junk was signed");
        puts("game signing: passed");
    }
    return 0;
}
