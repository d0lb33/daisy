/* Games that come from the Transplant app on a Mac over the air (app/transplant/Nearby.swift is the other end).
 *
 * This device offers itself with Bonjour on the local network and, without one, straight to the Mac: Apple's peer-to-peer
 * Wi-Fi. A Mac is paired once. Both make a key together (ECDH on P-256) and show six digits taken from it, and the person
 * says on both that they are the same. The Mac binds itself to its half before it sees this one's, so somebody between the
 * two has one try in a million. After that every connection is TLS with the key they share, and no other Mac gets in.
 *
 *   _transplant-pair._tcp   only while the person has the pairing screen open. Plain, and carries nothing but the pairing
 *   _transplant._tcp        for paired Macs, while the library is open
 *
 * A message is its length (4 bytes, big-endian) and a JSON object. After {"op":"put"} and the answer {"have":n} come the
 * file's bytes from n on, so a transfer that was cut off goes on where it stopped. A file is used only if its SHA-256 is right. */
#pragma once
#import <Foundation/Foundation.h>

extern NSNotificationName const DaisyNearbyChanged;         /* posted on the main queue */

@interface DaisyNearby : NSObject
@property(class, readonly) DaisyNearby *shared;
/* All of these are for the main queue. */
@property(nonatomic) NSString *name, *model;                /* of this device, as the Mac shows it */
@property(nonatomic, readonly) NSArray<NSDictionary *> *macs;      /* id and name of the paired ones */
- (void)forget:(NSString *)mac;
@property(nonatomic) BOOL pairing;                          /* new Macs can see this device */
@property(nonatomic) BOOL open;                             /* paired Macs can send */
/* Shows the number and calls answer once. withdrawn: the Mac gave up before that. */
@property(nonatomic, copy) void (^ask)(NSString *mac, NSString *number, void (^answer)(BOOL same));
@property(nonatomic, copy) void (^withdrawn)(void);
/* More for the Mac to know about this device: a JSON object. */
@property(nonatomic, copy) NSDictionary *(^about)(void);
/* Not on the main queue. why: a reason to refuse a file before it is sent, or nil. take: the whole file, checked; it may move
 * it. already: this device has it. what: kind ("game" or "files"), name, game (its bundle ID), size, sha256, abi. */
@property(nonatomic, copy) NSString *(^refuse)(NSDictionary *what);
@property(nonatomic, copy) BOOL (^already)(NSDictionary *what);
@property(nonatomic, copy) NSError *(^take)(NSDictionary *what, NSURL *file);

@property(nonatomic, readonly) NSString *from, *what, *step; /* the Mac, the file and what happens to it; what is nil at rest */
@property(nonatomic, readonly) unsigned long long done, total;
@property(nonatomic, readonly) NSString *last;              /* the last file that was taken in */
@property(nonatomic, readonly) NSString *problem;           /* why the last one was not, or why nothing can be found */
@end
