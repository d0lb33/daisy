// A launcher and the game it starts each run on a runtime of their own, so that the game finds one nothing has used. The
// game's is linked into the app as always. The launcher's is a library, GuestLauncher.dylib, which has its own copy of
// runtime/ and of the window layer, and leaves everything else to the app. The two meet here and nowhere else: the library
// is linked against no symbol of the app, because the app's executable is not always the process's (LiveContainer).
#pragma once
#import "daisy_ios.h"
#define DAISY_BACKGROUND_PLAIN
#define DAISY_ZIP_PLAIN
#include "../runtime/Background.h"
#include "../runtime/ModFS.h"
#include "../runtime/ZipFS.h"
#undef DAISY_BACKGROUND_PLAIN
#undef DAISY_ZIP_PLAIN
#import "PerfMonitor.h"
#import "TouchController.h"
#include "../runtime/guest_launch.h"

// what a runtime calls in the app: result, name, parameters, arguments
#define DAISY_HOST_CALLS(X) \
    X(void, pe2_ios_report_status, (NSString *m), (m)) \
    X(int, daisy_wait_front, (void), ()) \
    X(OSStatus, daisy_queue_pause, (AudioQueueRef q), (q)) \
    X(OSStatus, daisy_queue_stop, (AudioQueueRef q, Boolean now), (q, now)) \
    X(char *, daisy_mod_path, (const char *path), (path)) \
    X(DaisyModDir *, daisy_mod_open, (const char *dir), (dir)) \
    X(struct dirent *, daisy_mod_next, (DaisyModDir *dir), (dir)) \
    X(void, daisy_mod_close, (DaisyModDir *dir), (dir)) \
    X(int, daisy_mod_stat, (const char *path, struct stat *st), (path, st)) \
    X(FILE *, daisy_zip_fopen, (const char *path, const char *mode), (path, mode)) \
    X(FILE *, daisy_zip_fdopen, (int fd, const char *mode), (fd, mode)) \
    X(ssize_t, daisy_zip_read, (int fd, void *to, size_t n), (fd, to, n)) \
    X(ssize_t, daisy_zip_pread, (int fd, void *to, size_t n, off_t at), (fd, to, n, at)) \
    X(off_t, daisy_zip_lseek, (int fd, off_t at, int from), (fd, at, from)) \
    X(int, daisy_zip_dup, (int fd), (fd)) \
    X(int, daisy_zip_dup2, (int fd, int to), (fd, to)) \
    X(int, daisy_zip_close, (int fd), (fd)) \
    X(int, daisy_zip_map, (int fd), (fd)) \
    X(int, daisy_zip_copy, (const char *from, const char *to, copyfile_state_t state, copyfile_flags_t flags), (from, to, state, flags)) \
    X(int, daisy_zip_unpack, (const char *path), (path)) \
    X(id<CAMetalDrawable>, daisy_next_drawable, (CAMetalLayer *layer), (layer)) \
    X(void, daisy_show, (id<MTLCommandBuffer> work, id<CAMetalDrawable> drawable), (work, drawable)) \
    X(void, daisy_frame_detail, (const daisy_frame_parts *parts), (parts)) \
    X(void, daisy_frame_shown, (void), ()) \
    X(void, daisy_gpu_ran, (double start, double end), (start, end)) \
    X(uint64_t, daisy_frames, (void), ()) \
    X(int, daisy_covered, (void), ()) \
    X(uint32_t, daisy_touch_poll, (xpad physical, uint32_t *packet, xpad *out), (physical, packet, out))

typedef struct {
#define X(type, name, params, args) type (*name) params;
    DAISY_HOST_CALLS(X)
#undef X
    void *bundle;                                       // an NSBundle of the app's: the app itself, or the game's package (ios/Library.h)
    OSStatus (*daisy_queue_start)(AudioQueueRef q);     // these three are not passed on as they are
    OSStatus (*daisy_queue_dispose)(AudioQueueRef q, Boolean now);
    int (*daisy_zip_open)(const char *path, int flags, ...);
} DaisyHost;

typedef struct {
    int returned;                       // its entry point came back
    uint32_t code, caller;              // else what it ended with, and where from
    char problem[256];                  // why it could not start, or ""
} DaisyEnd;

// what the app calls in the launcher's runtime
typedef struct {
    const char *program;                // Launcher.exe
    void (*attach)(UIView *root);       // main thread, before run
    NSSet<UIPress *> *(*presses)(NSSet<UIPress *> *presses, BOOL down);
    BOOL (*wantsMouseLock)(void);
    // Before run: the game's memory, for a launcher that finds no room for its own. borrowed: it runs there.
    void (*lend)(uint8_t *base, uint64_t from, uint64_t size);
    int (*borrowed)(void);
    // Runs it until it ends, however it does, or until leave. game: the program it may start.
    void (*run)(const char *root, const char *game, DaisyEnd *end);
    double (*asked)(void);              // seconds since it asked for the game, or -1
    void (*leave)(void);                // the player does not wait for it to end
    int (*next)(pe2_handoff *what);     // what it asked for, once it has ended
    int (*end)(void);                   // not on the main thread: stops its sound and threads, then removes its windows and gives
                                        // its memory back; the number of threads that did not stop.
                                        // Borrowed memory is the app's to empty, and only when that number is 0
} DaisyLauncherGuest;

typedef const DaisyLauncherGuest *(*DaisyLauncherEntry)(const DaisyHost *host, uint32_t size);
#define DAISY_LAUNCHER_ENTRY "daisy_launcher_guest"

// ios/GuestRun.m, in both: one program from its entry point to its end, on this thread
void daisy_run_program(const char *exe, DaisyEnd *end);
extern void (*daisy_ended_elsewhere)(uint32_t code, uint32_t caller);   // ExitProcess on another thread than the program's first
