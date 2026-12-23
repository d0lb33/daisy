// Standalone simulator probe. Restrict all test files to the caller's temporary directory.
#import "../../ios/Diagnostics.m"
#include <assert.h>
int main(int argc, char **argv) {
    @autoreleasepool {
        assert(argc == 3);
        folder = [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]] isDirectory:YES];
        started = NSProcessInfo.processInfo.systemUptime;
        setvbuf(stderr, NULL, _IONBF, 0);
        assert(rotate());
        snapshot("launch");
        if (!strcmp(argv[2], "first")) {
            reportException([NSException exceptionWithName:@"Example" reason:@"probe" userInfo:nil]);
            fprintf(stderr,"abrupt exit marker\n");
            _exit(0);
        }
        assert(!strcmp(argv[2], "second"));
        fprintf(stderr,"second launch marker\n");
        NSString *prior = [NSString stringWithContentsOfURL:logURL(@"Previous.log") encoding:NSUTF8StringEncoding error:nil];
        NSString *live = [NSString stringWithContentsOfURL:logURL(@"Current.log") encoding:NSUTF8StringEncoding error:nil];
        assert([prior containsString:@"abrupt exit marker"] && [prior containsString:@"uncaught Example"]);
        assert([live containsString:@"second launch marker"] && [live containsString:@"footprint="]);
        assert(![live containsString:@"abrupt exit marker"]);
        puts("Passed abrupt exit, exception recording and previous launch recovery");
    }
}
