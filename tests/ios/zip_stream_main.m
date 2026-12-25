/* zip_stream <manifest> <root> <zip> <game>: files left in the zip behave like the originals in <game>. */
#import "../../ios/game_import.h"
#import "../../ios/zip_stream.h"
#import "../../ios/seed_data.h"
#include <pthread.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "../../runtime/ZipFS.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s (%s)\n", __FILE__, __LINE__, #x, strerror(errno)); exit(1); } } while (0)

static NSURL *manifest, *root, *zipURL, *moved;
static NSString *inData(NSString *rel) { return [[root.path stringByAppendingPathComponent:@"data"] stringByAppendingPathComponent:rel]; }
static const char *big, *original;
static long long blocks(const char *p) { struct stat st; CHECK(!stat(p, &st)); return st.st_blocks; }
static long long sizeOf(const char *p) { struct stat st; CHECK(!stat(p, &st)); return st.st_size; }
static BOOL placeholder(const char *p) { return daisy_zip_placeholder(p, NULL); }
static BOOL same(const char *a, const char *b) {
    NSData *x = [NSData dataWithContentsOfFile:@(a)], *y = [NSData dataWithContentsOfFile:@(b)];
    return x && [x isEqual:y];
}
static DaisyGameFiles *game(BOOL streaming) {
    DaisyGameFiles *g = [[DaisyGameFiles alloc] initWithManifest:manifest root:root];
    CHECK(g);
    g.streaming = streaming;
    return g;
}
static void install(DaisyGameFiles *g) {
    NSError *e = nil;
    if (![g importFrom:zipURL progress:nil error:&e]) { fprintf(stderr, "%s\n", e.localizedDescription.UTF8String); exit(1); }
}

/* The same calls on the streamed file and the real one. */
static void compare(unsigned seed, int rounds) {
    static __thread uint8_t a[300000], b[300000];
    int f = open(big, O_RDONLY), g = open(original, O_RDONLY), f2 = -1, g2 = -1;
    CHECK(f >= 0 && g >= 0);
    off_t size = lseek(g, 0, SEEK_END);
    CHECK(lseek(f, 0, SEEK_END) == size);
    CHECK(lseek(f, 0, SEEK_SET) == 0 && lseek(g, 0, SEEK_SET) == 0);
    for (int i = 0; i < rounds; i++) {
        size_t n = (size_t)rand_r(&seed) % sizeof a;
        int from = rand_r(&seed) % 3;
        off_t at = (off_t)(rand_r(&seed) % (size + size / 8)) - (from ? size / 2 : 0);
        ssize_t r = 0, s = 0;
        switch (rand_r(&seed) % 6) {
        case 0: { off_t x = lseek(f, at, from), y = lseek(g, at, from); CHECK(x == y); if (x < 0) CHECK(errno == EINVAL); break; }
        case 1: r = pread(f, a, n, llabs(at)); s = pread(g, b, n, llabs(at)); break;
        case 2: if (f2 < 0) { f2 = dup(f); g2 = dup(g); CHECK(f2 >= 0); } r = read(f2, a, n); s = read(g2, b, n); break;   /* one position for both */
        default: r = read(f, a, n); s = read(g, b, n);
        }
        CHECK(r == s && !memcmp(a, b, (size_t)MAX(r, 0)));
    }
    CHECK(pread(f, NULL, 10, 0) == -1 && errno == EFAULT);
    if (f2 >= 0) { close(f2); close(g2); }
    CHECK(!close(f) && !close(g));
    CHECK(close(f) == -1);
}
static void stdio(void) {
    static char a[70000], b[70000];
    FILE *f = fopen(big, "rb"), *g = fopen(original, "rb");
    CHECK(f && g);
    struct stat st;
    CHECK(!fstat(fileno(f), &st) && st.st_size == sizeOf(original));
    unsigned seed = 3;
    for (int i = 0; i < 400; i++) {
        size_t n = (size_t)rand_r(&seed) % sizeof a;
        if (i % 5 == 0) { long at = rand_r(&seed) % (st.st_size + 1000); CHECK(!fseek(f, at, SEEK_SET) && !fseek(g, at, SEEK_SET)); }
        if (i % 7 == 0) CHECK(!fseek(f, -(long)(n % 1000), SEEK_END) && !fseek(g, -(long)(n % 1000), SEEK_END));
        CHECK(fread(a, 1, n, f) == fread(b, 1, n, g) && !memcmp(a, b, n) && ftell(f) == ftell(g) && !feof(f) == !feof(g) && getc(f) == getc(g));
    }
    fclose(f); fclose(g);
    f = fdopen(open(big, O_RDONLY), "rb"); g = fopen(original, "rb");
    CHECK(fread(a, 1, sizeof a, f) == sizeof a && fread(b, 1, sizeof b, g) == sizeof b && !memcmp(a, b, sizeof a));
    fclose(f); fclose(g);
}
static void *reader(void *seed) { compare((unsigned)(uintptr_t)seed, 1500); return NULL; }

/* The drive: closed under the readers, then back under another name. */
static _Atomic int losses;
static BOOL lostForGood(void) { losses++; return NO; }
static BOOL lostAndBack(void) {
    losses++;
    int fd = open(moved.fileSystemRepresentation, O_RDONLY);
    CHECK(fd >= 0);
    daisy_zip_remount(fd);
    return YES;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        CHECK(argc == 5);
        manifest = [NSURL fileURLWithPath:@(argv[1])]; root = [NSURL fileURLWithPath:@(argv[2])]; zipURL = [NSURL fileURLWithPath:@(argv[3])];
        if (!strcmp(argv[4], "open")) { install(game(YES)); return 0; }       /* how long that takes, for a game with many files */
        big = strdup(inData(@"Data/big.pak").fileSystemRepresentation);
        original = strdup([@(argv[4]) stringByAppendingPathComponent:@"Data/big.pak"].fileSystemRepresentation);

        /* installed once, without the space */
        DaisyGameFiles *g = game(YES);
        install(g);
        CHECK(placeholder(big) && blocks(big) == 0 && sizeOf(big) == sizeOf(original) && [g usesZip]);
        CHECK(g.streamedBytes == (unsigned long long)sizeOf(original));
        CHECK([[g missing:nil error:nil] isEqual:@[]]);
        CHECK(!placeholder(inData(@"Game.exe").fileSystemRepresentation));
        [g unmount];
        CHECK([[g missing:nil error:nil] isEqual:@[@"Data/big.pak"]]);          /* the drive is away */
        g = game(YES);
        CHECK([g mount:zipURL error:nil] && [[g missing:nil error:nil] isEqual:@[]]);

        compare(1, 6000);
        stdio();
        pthread_t t[6];
        for (int i = 0; i < 6; i++) pthread_create(&t[i], NULL, reader, (void *)(uintptr_t)(i + 10));
        for (int i = 0; i < 6; i++) pthread_join(t[i], NULL);

        /* reads that begin and end around whole blocks, larger than what is kept */
        long long whole = sizeOf(original);
        uint8_t *x = malloc((size_t)whole + 1), *y = malloc((size_t)whole + 1);
        int f = open(big, O_RDONLY), h2 = open(original, O_RDONLY);
        for (long long from = 0, k = 256 << 10; from < whole + k; from += k)
            for (int d = -1; d < 2; d++) if (from + d >= 0) for (long long n = k - 1; n < whole; n = n * 2 + 1)
                CHECK(pread(f, x, (size_t)n, from + d) == pread(h2, y, (size_t)n, from + d) && !memcmp(x, y, (size_t)MIN(n, MAX(0, whole - from - d))));
        free(x); free(y); close(f); close(h2);

        /* A number used again for an ordinary file reads that file. */
        f = open(big, O_RDONLY);
        close(f);
        int again = (open)(inData(@"settings.ini").fileSystemRepresentation, O_RDONLY);  /* by code that knows no zip */
        char three[4] = {0};
        CHECK(again == f && read(again, three, 3) == 3 && !strcmp(three, "q=1"));
        close(again);

        /* the zip disappears */
        moved = [zipURL.URLByDeletingLastPathComponent URLByAppendingPathComponent:@"again.zip"];
        CHECK([NSFileManager.defaultManager copyItemAtURL:zipURL toURL:moved error:nil]);
        f = open(big, O_RDONLY);
        int nothing[2];
        CHECK(!pipe(nothing));
        static char byte[256 << 10];                                            /* a whole block, which is never kept */
        daisy_zip_lost = lostForGood;
        daisy_zip_remount((dup)(nothing[0]));                                  /* reads fail from here, as with no drive */
        CHECK(read(f, byte, sizeof byte) == -1 && errno == EIO && losses == 1);
        daisy_zip_lost = lostAndBack;
        compare(2, 200);
        CHECK(losses == 2 && read(f, byte, sizeof byte) == sizeof byte);
        close(f);

        /* another version of the file, of the same size, is not this one */
        NSURL *fresh = [zipURL.URLByDeletingLastPathComponent URLByAppendingPathComponent:@"other-version.zip"];
        DaisyGameFiles *v = game(YES);
        CHECK([v mount:fresh error:nil] && [[v missing:nil error:nil] isEqual:@[@"Data/big.pak"]]);
        CHECK(open(big, O_RDONLY) == -1);
        CHECK([g mount:zipURL error:nil] && ![g reconnect:fresh] && [g reconnect:moved] && [[g missing:nil error:nil] isEqual:@[]]);

        /* renamed, copied, mapped, written, deleted */
        const char *other = strdup(inData(@"Data/other.pak").fileSystemRepresentation), *copy = strdup(inData(@"copy.pak").fileSystemRepresentation);
        CHECK(!rename(big, other));
        CHECK(!copyfile(other, copy, NULL, COPYFILE_DATA) && !placeholder(copy) && same(copy, original) && placeholder(other));
        CHECK(!rename(other, big));
        f = open(big, O_RDONLY);
        int m = daisy_zip_map(f);
        CHECK(m >= 0 && !placeholder(big) && same(big, original));
        uint8_t *p = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, m, 0), head[4096];
        CHECK(p != MAP_FAILED && pread(f, head, sizeof head, 0) == 4096 && !memcmp(p, head, 4096));
        munmap(p, 4096); close(m); close(f);
        CHECK([[g missing:nil error:nil] isEqual:@[]]);
        install(g);                                                             /* takes the space back */
        CHECK(placeholder(big));
        f = open(big, O_RDWR);
        CHECK(f >= 0 && !placeholder(big) && pwrite(f, "mine", 4, 0) == 4);
        close(f);
        install(g);
        CHECK(!placeholder(big) && !same(big, original));                       /* the game's own now */
        CHECK(!unlink(big));
        CHECK([[g missing:nil error:nil] isEqual:@[]]);

        /* off: unpacked and checked in full; on again: from an installed game */
        [NSFileManager.defaultManager removeItemAtURL:root error:nil];
        g = game(YES);
        install(g);
        CHECK(placeholder(big));
        g = game(NO);
        CHECK([[g missing:nil error:nil] isEqual:@[@"Data/big.pak"]]);
        install(g);
        CHECK(!placeholder(big) && same(big, original) && ![g usesZip]);
        g = game(YES);
        install(g);
        CHECK(placeholder(big));
        f = open(big, O_WRONLY | O_TRUNC);                                       /* replaced without reading it first */
        CHECK(f >= 0 && !placeholder(big) && sizeOf(big) == 0 && write(f, "new", 3) == 3);
        close(f);
        FILE *h = fopen(big, "rb");
        CHECK(h && fgetc(h) == 'n');
        fclose(h);

        /* a build that carries the game, installed over one that played from the zip */
        [NSFileManager.defaultManager removeItemAtURL:root error:nil];
        CHECK(daisy_seed_writable_data(root, YES, nil, nil) && same(big, original));
        install(game(YES));
        CHECK(placeholder(big));
        CHECK(daisy_seed_writable_data(root, YES, nil, nil) && !placeholder(big) && same(big, original));
    }
    puts("ok");
    return 0;
}
