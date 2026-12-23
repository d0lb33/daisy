/* Game files for apps built with --external-data (ios/game_import.m). The bundle holds GameFiles.plist, a list of paths,
 * sizes and SHA-256 hashes. The files themselves come from a zip or folder and stay in <root>/data across app updates. */
#pragma once
#import <Foundation/Foundation.h>

/* Bytes done of total for the current step. Return NO to cancel. Called on the working thread. */
typedef BOOL (^DaisyProgress)(NSString *step, unsigned long long done, unsigned long long total);

@interface DaisyGameFiles : NSObject
/* nil when the manifest is missing or unreadable. */
- (instancetype)initWithManifest:(NSURL *)manifest root:(NSURL *)root;
@property(nonatomic, readonly) NSUInteger fileCount;
@property(nonatomic, readonly) unsigned long long totalBytes;

/* Paths not yet installed in the version this app needs, or nil with *error. Files an earlier build left in data/ are
 * hashed once and adopted. A file the program has changed since it was installed counts as installed. */
- (NSArray<NSString *> *)missing:(DaisyProgress)progress error:(NSError **)error;

/* Installs whatever is missing from a zip or folder. An extra top folder, other files and a zip holding only the missing
 * files are all fine. Only paths in the manifest are ever written, and only after their hash matches. Returns NO with
 * *error when files are still missing afterwards; the good ones are kept, so another attempt continues from there. */
- (BOOL)importFrom:(NSURL *)source progress:(DaisyProgress)progress error:(NSError **)error;
@end
