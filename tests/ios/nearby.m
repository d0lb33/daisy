/* The device's side of ios/Nearby.h as a command, for nearby.sh. It agrees to every number, or to none with DAISY_NEARBY_TEST_NO,
 * and says what it was given. */
#import "../../ios/Nearby.h"
int main(void) {
    DaisyNearby *n = DaisyNearby.shared;
    NSString *dir = @(getenv("DAISY_NEARBY_TEST_DIR"));
    n.name = @"Test iPad";
    n.ask = ^(NSString *mac, NSString *number, void (^answer)(BOOL)) { printf("number %s from %s\n", number.UTF8String, mac.UTF8String); fflush(stdout); answer(!getenv("DAISY_NEARBY_TEST_NO")); };
    n.withdrawn = ^{ puts("withdrawn"); fflush(stdout); };
    n.refuse = ^NSString *(NSDictionary *w) { return [w[@"game"] isEqual:@"test.refused"] ? @"Not this one" : nil; };
    n.already = ^BOOL(NSDictionary *w) { return [w[@"game"] isEqual:@"test.already"]; };
    n.take = ^NSError *(NSDictionary *w, NSURL *file) {
        [NSFileManager.defaultManager moveItemAtURL:file toURL:[NSURL fileURLWithPath:[dir stringByAppendingPathComponent:[@"got-" stringByAppendingString:w[@"name"]]]] error:nil];
        printf("took %s %s\n", [w[@"kind"] UTF8String], [w[@"name"] UTF8String]);
        fflush(stdout);
        return nil;
    };
    n.open = YES;
    n.pairing = YES;
    dispatch_main();
}
