/* Reads large game files straight from the game zip. A placeholder names its part of the zip in an extended attribute, so
 * it can be renamed. The descriptor a game gets is one of the placeholder, which answers fstat and F_GETPATH by itself. */
#define DAISY_ZIP_PLAIN
#ifndef DAISY_ZIP
#define DAISY_ZIP 1
#endif
#import "zip_stream.h"
#import "zip_blocks.h"
#include "../runtime/ZipFS.h"
#include <errno.h>
#include <mach/mach.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <zlib.h>

enum { FDS = 65536, AHEAD = 2 << 20, KEPT = 24 };
static const char attr[] = "daisy.zip";                 /* crc32 as 8 hex digits, then the key */
static const char backup[] = "com.apple.metadata:com_apple_backup_excludeItem";

typedef struct { CFDataRef data; const daisy_zip_part *part; off_t at; uint64_t next, asked; int refs; } stream;
static stream *streams[FDS];
static os_unfair_lock lock = OS_UNFAIR_LOCK_INIT;       /* streams, their positions and parts */
static NSDictionary<NSString *, NSData *> *parts;
static _Atomic int zip = -1;
static _Atomic unsigned mounts;
static pthread_mutex_t losing = PTHREAD_MUTEX_INITIALIZER, unpacking = PTHREAD_MUTEX_INITIALIZER;
BOOL (*daisy_zip_lost)(void);

/* Blocks unpacked lately, so that small reads in order unpack each one once. They belong to the mounted zip. */
typedef struct { const daisy_zip_part *part; uint32_t block; int users; BOOL ready; uint64_t used; uint8_t *bytes; } kept;
static kept blocks[KEPT];
static uint64_t uses;
static pthread_mutex_t keeping = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t kept_ready = PTHREAD_COND_INITIALIZER;
static daisy_block_room *rooms[8];                      /* spare ones */

void daisy_zip_mount(int fd, NSDictionary *held) {
    pthread_mutex_lock(&keeping);
    for (int i = 0; i < KEPT; i++) blocks[i].part = NULL;
    pthread_mutex_unlock(&keeping);
    os_unfair_lock_lock(&lock);
    parts = held.copy;
    os_unfair_lock_unlock(&lock);
    int was = atomic_exchange(&zip, fd);
    if (was >= 0) close(was);
}
void daisy_zip_remount(int fd) {
    int was = atomic_load(&zip);
    if (was < 0) atomic_store(&zip, fd);
    else { dup2(fd, was); close(fd); }                  /* a read under way never sees another file under the old number */
    atomic_fetch_add(&mounts, 1);
}

static BOOL named(const char *path, NSString **key, uint32_t *crc) {
    char v[1100];
    ssize_t n = getxattr(path, attr, v, sizeof v - 1, 0, 0);
    if (n < 9) return NO;
    v[n] = 0;
    unsigned c;
    if (sscanf(v, "%8x", &c) != 1) return NO;
    if (crc) *crc = c;
    if (key) *key = @(v + 8);
    return YES;
}
static NSData *find(const char *path) {                  /* its daisy_zip_part */
    @autoreleasepool {
        NSString *key = nil;
        uint32_t crc;
        struct stat st;
        if (!named(path, &key, &crc) || stat(path, &st)) return nil;
        os_unfair_lock_lock(&lock);
        NSData *d = parts[key];
        os_unfair_lock_unlock(&lock);
        const daisy_zip_part *part = d.bytes;
        return part && part->crc == crc && part->size == (uint64_t)st.st_size ? d : nil;
    }
}
BOOL daisy_zip_placeholder(const char *path, BOOL *held) {
    if (!named(path, NULL, NULL)) return NO;
    if (held) *held = find(path) != nil;
    return YES;
}

BOOL daisy_zip_leave(const char *path, NSString *key, const daisy_zip_part *part, long mtime) {
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.daisy-zip", path) >= (int)sizeof tmp) { errno = ENAMETOOLONG; return NO; }
    unlink(tmp);
    int fd = open(tmp, O_RDWR | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return NO;
    NSData *v = [[NSString stringWithFormat:@"%08x%@", part->crc, key] dataUsingEncoding:NSUTF8StringEncoding];
    struct timespec t = {.tv_sec = mtime}, times[] = {t, t};
    BOOL ok = !ftruncate(fd, (off_t)part->size) && !fsetxattr(fd, attr, v.bytes, v.length, 0, 0) && !futimens(fd, times) && !rename(tmp, path);
    int e = errno;
    close(fd);
    if (!ok) unlink(tmp);
    errno = e;
    return ok;
}

/* From the zip itself. A failure that is not the caller's is the zip's: its drive was unplugged, or the file was cut short. */
static ssize_t fetch(void *to, size_t n, uint64_t at) {
    size_t done = 0;
    while (done < n) {
        unsigned seen = atomic_load(&mounts);
        ssize_t r = pread(atomic_load(&zip), (char *)to + done, n - done, (off_t)(at + done));
        if (r > 0) { done += (size_t)r; continue; }
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EFAULT || errno == EINVAL)) return -1;
        pthread_mutex_lock(&losing);
        BOOL again = seen != atomic_load(&mounts) || (daisy_zip_lost && daisy_zip_lost());
        pthread_mutex_unlock(&losing);
        if (!again) { errno = EIO; return -1; }
    }
    return (ssize_t)done;
}

static size_t length(const daisy_zip_part *p, uint32_t block) { return (size_t)MIN((uint64_t)DAISY_BLOCK, p->size - (uint64_t)block * DAISY_BLOCK); }
static const uint64_t *starts(const daisy_zip_part *p) { return (const uint64_t *)(p + 1); }
static BOOL unpack_block(const daisy_zip_part *p, uint32_t block, void *to) {
    const uint64_t *start = starts(p);
    const daisy_block *b = (const daisy_block *)(start + p->count + 1) + block;
    if (b->layout == DAISY_BLOCK_RAW && fetch(to, b->packed, start[block]) < 0) return NO;
    daisy_block_room *room = NULL;
    pthread_mutex_lock(&keeping);
    for (int i = 0; i < 8 && !room; i++) { room = rooms[i]; rooms[i] = NULL; }
    pthread_mutex_unlock(&keeping);
    if (!room && !(room = daisy_block_room_new())) { errno = ENOMEM; return NO; }
    BOOL raw = b->layout == DAISY_BLOCK_RAW, ok = NO;
    for (int tries = 0; tries < 2 && !ok; tries++) {     /* a drive on its way out can hand over wrong bytes */
        if ((!raw || tries) && fetch(raw ? to : daisy_block_packed(room), b->packed, start[block]) < 0) break;
        if (!(ok = daisy_block_unpack(room, b, raw ? to : daisy_block_packed(room), to, length(p, block)))) errno = EIO;
    }
    int e = errno;
    if (!ok) fprintf(stderr, "DAISY Zip: block %u of a file of %llu bytes could not be read: %s\n", block, (unsigned long long)p->size, strerror(e));
    pthread_mutex_lock(&keeping);
    for (int i = 0; i < 8 && room; i++) if (!rooms[i]) { rooms[i] = room; room = NULL; }
    pthread_mutex_unlock(&keeping);
    daisy_block_room_free(room);
    errno = e;
    return ok;
}
/* n bytes from `skip` on of a block, by way of the kept ones. */
static BOOL block_read(const daisy_zip_part *p, uint32_t block, size_t skip, void *to, size_t n) {
    kept *k = NULL;
    BOOL mine = NO, ok = YES;
    pthread_mutex_lock(&keeping);
    for (int i = 0; i < KEPT && !k; i++) if (blocks[i].part == p && blocks[i].block == block) k = &blocks[i];
    if (!k) {
        for (int i = 0; i < KEPT; i++) if (!blocks[i].users && (!k || blocks[i].used < k->used)) k = &blocks[i];
        if (k && !k->bytes) k->bytes = malloc(DAISY_BLOCK);
        if (k && !k->bytes) k = NULL;
        if (k) { k->part = p; k->block = block; k->ready = NO; mine = YES; }
    }
    if (k) { k->users++; k->used = ++uses; }
    while (k && !mine && !k->ready && k->part) pthread_cond_wait(&kept_ready, &keeping);
    BOOL failed = k && !mine && !k->ready;              /* the thread that was unpacking it could not */
    pthread_mutex_unlock(&keeping);
    if (!k || failed) {                                 /* all in use */
        uint8_t *own = malloc(DAISY_BLOCK);
        if (!own) errno = ENOMEM;
        if ((ok = own && unpack_block(p, block, own))) memcpy(to, own + skip, n);
        int e = errno;
        free(own);
        errno = e;
    } else {
        if (mine) ok = unpack_block(p, block, k->bytes);
        if (ok) memcpy(to, k->bytes + skip, n);
    }
    if (!k) return ok;
    int e = errno;
    pthread_mutex_lock(&keeping);
    if (mine) {
        if (ok) k->ready = YES;
        else k->part = NULL;
        pthread_cond_broadcast(&kept_ready);
    }
    k->users--;
    pthread_mutex_unlock(&keeping);
    errno = e;
    return ok;
}
/* pread fails for a pointer it cannot write to. Unpacking straight to one would crash instead. */
static BOOL writable(const void *to, size_t n) {
    for (vm_address_t p = (vm_address_t)to, end = p + n; p < end;) {
        vm_address_t at = p;
        vm_size_t size = 0;
        vm_region_basic_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t object = MACH_PORT_NULL;
        if (vm_region_64(mach_task_self(), &at, &size, VM_REGION_BASIC_INFO_64, (vm_region_info_t)&info, &count, &object) || at > p || !(info.protection & VM_PROT_WRITE)) return NO;
        p = at + size;
    }
    return YES;
}
static ssize_t part_read(const daisy_zip_part *p, void *to, size_t n, uint64_t at) {
    if (at >= p->size) return 0;
    if (n > p->size - at) n = (size_t)(p->size - at);
    if (!p->count) return fetch(to, n, p->offset + at);
    if (!writable(to, n)) { errno = EFAULT; return -1; }
    for (size_t done = 0; done < n;) {
        uint32_t block = (uint32_t)((at + done) / DAISY_BLOCK);
        size_t skip = (size_t)((at + done) % DAISY_BLOCK), all = length(p, block), m = MIN(n - done, all - skip);
        if (!(m == all ? unpack_block(p, block, (char *)to + done) : block_read(p, block, skip, (char *)to + done, m))) return -1;
        done += m;
    }
    return (ssize_t)n;
}

static stream *hold(int fd) {
    if (fd < 0 || fd >= FDS) return NULL;
    os_unfair_lock_lock(&lock);
    stream *s = streams[fd];
    if (s) s->refs++;
    os_unfair_lock_unlock(&lock);
    return s;
}
static void drop(stream *s) {
    os_unfair_lock_lock(&lock);
    int left = --s->refs;
    os_unfair_lock_unlock(&lock);
    if (!left) { CFRelease(s->data); free(s); }
}
static void set(int fd, stream *s) {                    /* s arrives with a reference */
    if (fd < 0 || fd >= FDS) return;
    os_unfair_lock_lock(&lock);
    stream *was = streams[fd];
    streams[fd] = s;
    os_unfair_lock_unlock(&lock);
    if (was) drop(was);
}

/* iOS reads ahead per file, and here every file is the same one: games that read several at once would each time look like
 * a jump. So a stream that is read in order asks for what comes next. */
static ssize_t stream_read(stream *s, void *to, size_t n, uint64_t at) {
    struct radvisory ahead = {0};
    os_unfair_lock_lock(&lock);
    const daisy_zip_part *p = s->part;
    uint64_t end = at + n;
    if (at != s->next) s->asked = 0;
    else if (end + AHEAD / 2 > s->asked && end < p->size) {
        uint64_t from = MAX(s->asked, end), upto = MIN(end + AHEAD, p->size), a = p->offset + from, b = p->offset + upto;
        if (p->count) { a = starts(p)[from / DAISY_BLOCK]; b = starts(p)[(upto + DAISY_BLOCK - 1) / DAISY_BLOCK]; }
        ahead = (struct radvisory){(off_t)a, (int)(b - a)};
        s->asked = upto;
    }
    s->next = end;
    os_unfair_lock_unlock(&lock);
    if (ahead.ra_count > 0) fcntl(atomic_load(&zip), F_RDADVISE, &ahead);
    return part_read(p, to, n, at);
}

/* path, which is a placeholder, becomes the real file, checked against the zip's own checksum. */
static int unpack(const char *path, const char *dest, const daisy_zip_part *part) {
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.daisy-zip", dest) >= (int)sizeof tmp) { errno = ENAMETOOLONG; return -1; }
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return -1;
    enum { CHUNK = 1 << 20 };
    char *b = malloc(CHUNK), v[256];
    uLong crc = crc32(0, NULL, 0);
    int e = 0;
    for (uint64_t at = 0; at < part->size && !e;) {
        ssize_t n = part_read(part, b, CHUNK, at);
        if (n <= 0) { e = n ? errno : EIO; break; }
        crc = crc32(crc, (void *)b, (uInt)n);
        for (ssize_t w, k = 0; k < n; k += w) if ((w = write(fd, b + k, (size_t)(n - k))) <= 0) { if (w < 0 && errno == EINTR) { w = 0; continue; } e = errno ?: EIO; break; }
        at += (uint64_t)n;
    }
    free(b);
    if (!e && crc != part->crc) e = EIO;
    struct stat st;
    ssize_t skip = getxattr(path, backup, v, sizeof v, 0, 0);
    if (skip > 0) fsetxattr(fd, backup, v, (size_t)skip, 0, 0);
    if (!e && !stat(path, &st)) {                       /* still the file that was installed (game_import.m) */
        struct timespec times[] = {st.st_mtimespec, st.st_mtimespec};
        futimens(fd, times);
    }
    if (close(fd) && !e) e = errno;
    if (!e && rename(tmp, dest)) e = errno;
    if (e) unlink(tmp);
    errno = e;
    return e ? -1 : 0;
}
static int unpack_for(const char *path, const char *why) {
    pthread_mutex_lock(&unpacking);
    int r = 0;
    if (named(path, NULL, NULL)) {                      /* else another thread was first */
        NSData *d = find(path);
        const daisy_zip_part *part = d.bytes;
        if (d) {
            r = unpack(path, path, part);
            int e = errno;
            fprintf(stderr, "DAISY Zip: %s %s (%.1f MB, %s)%s%s\n", r ? "could not unpack" : "unpacked", strrchr(path, '/') ? strrchr(path, '/') + 1 : path,
                    (double)part->size / 1e6, why, r ? ": " : "", r ? strerror(e) : "");
            errno = e;
        } else { r = -1; errno = EIO; }
    }
    int e = errno;
    pthread_mutex_unlock(&unpacking);
    errno = e;
    return r;
}
int daisy_zip_unpack(const char *path) { return unpack_for(path, "for a system framework"); }

int daisy_zip_open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    int mode = flags & O_CREAT ? va_arg(ap, int) : 0;
    va_end(ap);
    if (atomic_load(&zip) >= 0 && path && !((flags & O_CREAT) && (flags & O_EXCL)) && named(path, NULL, NULL)) {
        if ((flags & O_ACCMODE) == O_RDONLY && !(flags & O_TRUNC)) {
            NSData *d = find(path);
            if (!d) { errno = EIO; return -1; }
            int fd = open(path, O_EVTONLY | (flags & O_CLOEXEC));
            if (fd < 0 || fd >= FDS) { if (fd >= 0) { close(fd); errno = EMFILE; } return -1; }
            stream *s = calloc(1, sizeof *s);
            s->data = CFBridgingRetain(d);
            s->part = (const daisy_zip_part *)CFDataGetBytePtr(s->data);
            s->refs = 1;
            set(fd, s);
            return fd;
        }
        if (flags & O_TRUNC) removexattr(path, attr, 0);
        else if (unpack_for(path, "opened for writing")) return -1;
    }
    int fd = open(path, flags, mode);
    if (fd >= 0) set(fd, NULL);
    return fd;
}

ssize_t daisy_zip_pread(int fd, void *to, size_t n, off_t at) {
    stream *s = hold(fd);
    if (!s) return pread(fd, to, n, at);
    ssize_t r = -1;
    if (at < 0) errno = EINVAL;
    else r = stream_read(s, to, n, (uint64_t)at);
    drop(s);
    return r;
}
ssize_t daisy_zip_read(int fd, void *to, size_t n) {
    stream *s = hold(fd);
    if (!s) return read(fd, to, n);
    os_unfair_lock_lock(&lock);
    off_t at = s->at;
    os_unfair_lock_unlock(&lock);
    ssize_t r = stream_read(s, to, n, (uint64_t)at);
    os_unfair_lock_lock(&lock);
    if (r > 0) s->at = at + r;
    os_unfair_lock_unlock(&lock);
    drop(s);
    return r;
}
off_t daisy_zip_lseek(int fd, off_t at, int from) {
    stream *s = hold(fd);
    if (!s) return lseek(fd, at, from);
    os_unfair_lock_lock(&lock);
    off_t base = from == SEEK_SET ? 0 : from == SEEK_CUR ? s->at : from == SEEK_END ? (off_t)s->part->size : -1, to;
    BOOL ok = base >= 0 && !__builtin_add_overflow(base, at, &to) && to >= 0;
    if (ok) s->at = to;
    os_unfair_lock_unlock(&lock);
    drop(s);
    if (!ok) { errno = EINVAL; return -1; }
    return to;
}
int daisy_zip_dup(int fd) {
    stream *s = hold(fd);
    int d = dup(fd);
    if (d >= 0) set(d, s);
    else if (s) { int e = errno; drop(s); errno = e; }
    return d;
}
int daisy_zip_dup2(int fd, int to) {
    stream *s = hold(fd);
    int d = dup2(fd, to);
    if (d >= 0) set(d, s);
    else if (s) { int e = errno; drop(s); errno = e; }
    return d;
}
int daisy_zip_close(int fd) {
    set(fd, NULL);                                      /* first: another thread may get this number at once */
    return close(fd);
}
int daisy_zip_map(int fd) {
    char path[PATH_MAX];
    stream *s = hold(fd);
    if (!s) return dup(fd);
    drop(s);
    if (fcntl(fd, F_GETPATH, path) || unpack_for(path, "mapped into memory")) return -1;
    return open(path, O_RDONLY);
}
int daisy_zip_copy(const char *from, const char *to, copyfile_state_t state, copyfile_flags_t flags) {
    if (!named(from, NULL, NULL)) return copyfile(from, to, state, flags);
    NSData *d = find(from);
    if (!d) { errno = EIO; return -1; }
    return unpack(from, to, d.bytes);
}

static int file_read(void *fd, char *to, int n) { return (int)daisy_zip_read((int)(intptr_t)fd, to, (size_t)n); }
static fpos_t file_seek(void *fd, fpos_t at, int from) { return daisy_zip_lseek((int)(intptr_t)fd, at, from); }
static int file_close(void *fd) { return daisy_zip_close((int)(intptr_t)fd); }
FILE *daisy_zip_fdopen(int fd, const char *mode) {
    FILE *f = fdopen(fd, mode);
    stream *s = f ? hold(fd) : NULL;
    if (!s) return f;
    drop(s);
    f->_cookie = (void *)(intptr_t)fd;                  /* fileno stays right, for a game that asks its length */
    f->_read = file_read;
    f->_seek = file_seek;
    f->_close = file_close;
    return f;
}
FILE *daisy_zip_fopen(const char *path, const char *mode) {
    if (atomic_load(&zip) < 0 || !path || !named(path, NULL, NULL)) return fopen(path, mode);
    if (mode[0] == 'w') removexattr(path, attr, 0);
    else if (mode[0] == 'a' || strchr(mode, '+')) { if (unpack_for(path, "opened for writing")) return NULL; }
    else {
        int fd = daisy_zip_open(path, O_RDONLY);
        FILE *f = fd < 0 ? NULL : daisy_zip_fdopen(fd, "r");
        if (!f && fd >= 0) daisy_zip_close(fd);
        return f;
    }
    return fopen(path, mode);
}
