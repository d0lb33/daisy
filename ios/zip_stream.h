/* The zip behind runtime/ZipFS.h. ios/game_import.m decides which files stay in it. */
#pragma once
#import <Foundation/Foundation.h>

/* A file within the zip. offset: where its bytes start when it is stored as it is (count 0). A file in blocks
 * (ios/zip_blocks.h) has count + 1 uint64_t behind the struct, where each block starts and the last ends, then its
 * daisy_block table. size and crc are the original file's. */
typedef struct { uint64_t offset, size; uint32_t crc, count; } daisy_zip_part;

/* Reads from zip (taken over) until the next call. parts: path in the game folder, folded -> daisy_zip_part.
 * -1 and nil end it. */
void daisy_zip_mount(int zip, NSDictionary<NSString *, NSData *> *parts);
/* The same zip opened again, after its drive came back. */
void daisy_zip_remount(int zip);
/* Called on a reading thread when the zip cannot be read. It blocks until daisy_zip_remount worked and returns YES, or
 * returns NO to fail the read. */
extern BOOL (*daisy_zip_lost)(void);

/* Replaces path with a placeholder for the part named key. */
BOOL daisy_zip_leave(const char *path, NSString *key, const daisy_zip_part *part, long mtime);
/* Whether path is a placeholder, and whether the mounted zip has its contents. */
BOOL daisy_zip_placeholder(const char *path, BOOL *held);
