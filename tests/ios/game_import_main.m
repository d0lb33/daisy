/* import <manifest> <root> [source [cancel-after-bytes]]: prints the paths still missing, or the import error. */
#import "../../ios/game_import.h"
int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc < 3) return 2;
        DaisyGameFiles *g = [[DaisyGameFiles alloc] initWithManifest:[NSURL fileURLWithPath:@(argv[1])] root:[NSURL fileURLWithPath:@(argv[2])]];
        if (!g) return 2;
        NSError *error = nil;
        unsigned long long limit = argc > 4 ? strtoull(argv[4], NULL, 10) : ~0ull;
        if (argc > 3 && ![g importFrom:[NSURL fileURLWithPath:@(argv[3])]
                              progress:^BOOL(NSString *s, unsigned long long done, unsigned long long total) {
                                  (void)s; if (done > total) abort(); return done <= limit; } error:&error]) {
            puts(error.localizedDescription.UTF8String);
            return 1;
        }
        NSArray *missing = [g missing:nil error:&error];
        if (!missing) { puts(error.localizedDescription.UTF8String); return 1; }
        for (NSString *p in missing) puts(p.UTF8String);
    }
    return 0;
}
