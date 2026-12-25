/* wmvcore.dll for 32-bit programs: Windows Media Format's reader (WMCreateReader, IWMReader), which games use to play
 * WMV files into their own textures and sound buffers.
 *
 * Apple's systems do not decode Windows Media. tools/movies.py makes an MP4 copy of each video of a game when the app is
 * built, and the app has them in Videos/. The program opens its own file, by name or as a stream, and the start of that
 * file and its size say which copy it is (key_of, and key() in tools/movies.py). The program's files stay as they are.
 *
 * A thread of the reader's own hands out the samples when they are due, as on Windows: pictures at their time, and sound
 * a little before. A program that gives the time itself (SetUserProvidedClock) gets what is due up to each time.
 */
#import "daisy_ios.h"
#import <AVFoundation/AVFoundation.h>
#include <pthread.h>
#include <time.h>
#include "../runtime/ZipFS.h"

#define E_NOTIMPL_ 0x80004001u
#define E_NOINTERFACE_ 0x80004002u
#define E_POINTER_ 0x80004003u
#define E_FAIL_ 0x80004005u
#define E_INVALIDARG_ 0x80070057u
#define NOT_FOUND 0xc00d07f0u              /* ASF_E_NOTFOUND */
#define TOO_SMALL 0xc00d0bd4u              /* NS_E_SDK_BUFFERTOOSMALL */
#define SECOND 10000000ll                  /* times are in 100 ns */
#define EARLY (SECOND / 4)                 /* how long before its time a program gets sound */
#define CHUNK 2048                         /* frames of sound in a sample. Programs have buffers of 64 KB for them */
#define KEYED 65536

enum { S_ERROR, S_OPENED, S_EOF = 4, S_END = 6, S_STARTED = 11, S_STOPPED, S_CLOSED };
enum { VIDEO, AUDIO };
enum { DO_OPENED, DO_START, DO_STOP, DO_CLOSE };
enum { F_READER, F_ADVANCED, F_HEADER, F_PROFILE, FACES };          /* one object with several interfaces */

typedef struct { int what; uint32_t ctx; int64_t at, length; float rate; } job;
typedef struct {
    __strong AVAssetReader *from; __strong AVAssetReaderTrackOutput *out;
    int64_t next, last; int have, over, fails;
    CVPixelBufferRef picture;                                        /* the sample that is next: a picture */
    int16_t *pcm; uint32_t frames, used, room; int64_t pcm_at;       /* or sound, and when its first frame is */
} track;
typedef struct {
    pthread_mutex_t m; pthread_cond_t c; int refs, quit, open; uint32_t faces;
    __strong AVURLAsset *film; __strong AVAssetTrack *tv; __strong NSArray<AVAssetTrack *> *ta;
    uint32_t w, h, rate, ch, format, chosen; int64_t length, frame; uint8_t on[2], own[2], manual;
    uint32_t cb, cbx, open_ctx;                                      /* the program's callback, and its second interface */
    job jobs[16]; int njobs;
    int playing, paused; float speed; uint32_t ctx; int64_t base, stop_at, last_at; uint64_t t0;     /* base: the film's time at t0 */
    int clocked; int64_t given; int given_new; uint32_t given_ctx;
    track t[2];
} reader;

/* ---- the program's side */
static uint32_t inv(uint32_t obj, int slot, uint32_t *args, uint32_t n) {
    uint32_t fn = ((uint32_t *)P(*(uint32_t *)P(obj)))[slot]; args[0] = obj;
    pe2_fn own = pe2_native_at(fn); return (uint32_t)(own ? own(args) : pe2_callback(fn, args, n));
}
static uint32_t release(uint32_t obj) { uint32_t a[1]; return obj ? inv(obj, 2, a, 1) : 0; }
static uint32_t ask(uint32_t obj, const uint32_t iid[4]) {
    uint32_t *g = lo_alloc(20, 1), a[3] = {0, A32(g), A32(g + 4)}; memcpy(g, iid, 16);
    uint32_t r = inv(obj, 0, a, 3), o = (int32_t)r < 0 ? 0 : g[4]; lo_free(g); return o;
}
/* A reader's thread runs the program's callbacks, so it has a Windows thread block. Those are kept for the next reader. */
static pthread_mutex_t g_tm = PTHREAD_MUTEX_INITIALIZER; static uint8_t *g_teb[16]; static int g_ntebs;
static void guest_thread(int start) {
    if (!start) {
        pe2_thread_attach(0); pthread_mutex_lock(&g_tm); if (g_ntebs < 16) g_teb[g_ntebs++] = pe2_teb; pthread_mutex_unlock(&g_tm);
        pe2_teb = 0; return;
    }
    pthread_mutex_lock(&g_tm); pe2_teb = g_ntebs ? g_teb[--g_ntebs] : 0; pthread_mutex_unlock(&g_tm);
    if (!pe2_teb) pe2_teb = pe2_new_teb(1u << 20);
    *teb32(TEB_TID) = (uint32_t)pthread_mach_thread_np(pthread_self()); pe2_thread_attach(1);
}
static void status(reader *r, uint32_t what, uint32_t hr, uint32_t ctx) {
    if (!r->cb) return;
    uint32_t *v = lo_alloc(8, 1), a[6] = {0, what, hr, 0, A32(v), ctx}; inv(r->cb, 3, a, 6); lo_free(v);
}

/* ---- a buffer for a sample (INSSBuffer), for a program that does not bring its own */
typedef struct { uint32_t vt, ref, data, len, max, pad[3]; } buffer;
static uint64_t n_INSSBuffer_AddRef(uint32_t *a);
COM_SELF(INSSBuffer, 0xe1cd3524)
COM(INSSBuffer, AddRef, 1) { return __atomic_add_fetch(&((buffer *)P(a[0]))->ref, 1, __ATOMIC_ACQ_REL); }
COM(INSSBuffer, Release, 1) {
    buffer *b = P(a[0]); uint32_t n = __atomic_sub_fetch(&b->ref, 1, __ATOMIC_ACQ_REL);
    if (!n) { lo_free(P(b->data)); lo_free(b); } return n;
}
COM(INSSBuffer, GetLength, 2) { *(uint32_t *)P(a[1]) = ((buffer *)P(a[0]))->len; return 0; }
COM(INSSBuffer, SetLength, 2) { buffer *b = P(a[0]); if (a[1] > b->max) return E_INVALIDARG_; b->len = a[1]; return 0; }
COM(INSSBuffer, GetMaxLength, 2) { *(uint32_t *)P(a[1]) = ((buffer *)P(a[0]))->max; return 0; }
COM(INSSBuffer, GetBuffer, 2) { *(uint32_t *)P(a[1]) = ((buffer *)P(a[0]))->data; return 0; }
COM(INSSBuffer, GetBufferAndLength, 3) { buffer *b = P(a[0]); *(uint32_t *)P(a[1]) = b->data; *(uint32_t *)P(a[2]) = b->len; return 0; }
static uint32_t new_buffer(uint32_t n) {
    static const char *const M[] = {"QueryInterface", "AddRef", "Release", "GetLength", "SetLength", "GetMaxLength", "GetBuffer", "GetBufferAndLength"};
    static uint32_t vt; if (!vt) vt = com_vtable("INSSBuffer", M, 8);
    void *d = lo_alloc(n, 0); if (!d) return 0;
    buffer *b = com_new(vt, sizeof *b); b->data = A32(d); b->max = b->len = n; return A32(b);
}

/* ---- pictures: the formats that Windows offers for a WMV, all made from what the decoder gives */
enum { YV12, I420, NV12, YUY2, RGB32, RGB24, FORMATS };
static const struct { uint32_t id, bits, fourcc; } FORMAT[FORMATS] = {
    {0x32315659, 12, 0x32315659}, {0x30323449, 12, 0x30323449}, {0x3231564e, 12, 0x3231564e}, {0x32595559, 16, 0x32595559},
    {0xe436eb7e, 32, 0}, {0xe436eb7d, 24, 0}};
static uint32_t row_bytes(uint32_t f, uint32_t w) { return f == RGB24 ? (w * 3 + 3) & ~3u : f == RGB32 ? w * 4 : f == YUY2 ? w * 2 : w; }
static uint32_t picture_bytes(uint32_t f, uint32_t w, uint32_t h) { return f <= NV12 ? w * h + 2 * ((w / 2) * (h / 2)) : row_bytes(f, w) * h; }
static void put_picture(uint32_t f, uint32_t w, uint32_t h, CVPixelBufferRef p, uint8_t *d) {
    CVPixelBufferLockBaseAddress(p, kCVPixelBufferLock_ReadOnly);
    uint32_t pw = (uint32_t)CVPixelBufferGetWidth(p), ph = (uint32_t)CVPixelBufferGetHeight(p); if (pw > w) pw = w; if (ph > h) ph = h;
    if (f >= RGB32) {                                                /* bottom row first, as in a BMP */
        const uint8_t *s = CVPixelBufferGetBaseAddress(p); size_t sp = CVPixelBufferGetBytesPerRow(p); uint32_t dp = row_bytes(f, w);
        for (uint32_t y = 0; y < ph; y++) {
            const uint8_t *q = s + y * sp; uint8_t *o = d + (size_t)(h - 1 - y) * dp;
            if (f == RGB32) memcpy(o, q, pw * 4); else for (uint32_t x = 0; x < pw; x++, o += 3, q += 4) { o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; }
        }
    } else {
        const uint8_t *y0 = CVPixelBufferGetBaseAddressOfPlane(p, 0), *c0 = CVPixelBufferGetBaseAddressOfPlane(p, 1);
        size_t yp = CVPixelBufferGetBytesPerRowOfPlane(p, 0), cp = CVPixelBufferGetBytesPerRowOfPlane(p, 1); uint32_t cw = w / 2, chh = h / 2;
        if (f == YUY2) {
            for (uint32_t y = 0; y < ph; y++) {
                const uint8_t *q = y0 + y * yp, *c = c0 + y / 2 * cp; uint8_t *o = d + (size_t)y * w * 2;
                for (uint32_t x = 0; x + 1 < pw; x += 2, o += 4) { o[0] = q[x]; o[1] = c[x]; o[2] = q[x + 1]; o[3] = c[x + 1]; }
            }
        } else {
            for (uint32_t y = 0; y < ph; y++) memcpy(d + (size_t)y * w, y0 + y * yp, pw);
            uint8_t *one = d + (size_t)w * h, *two = one + (size_t)cw * chh, *u = f == I420 ? one : two, *v = f == I420 ? two : one;
            for (uint32_t y = 0; y < ph / 2; y++) {
                const uint8_t *c = c0 + y * cp;
                if (f == NV12) memcpy(one + (size_t)y * cw * 2, c, pw & ~1u);
                else for (uint32_t x = 0; x < pw / 2; x++) { u[(size_t)y * cw + x] = c[2 * x]; v[(size_t)y * cw + x] = c[2 * x + 1]; }
            }
        }
    }
    CVPixelBufferUnlockBaseAddress(p, kCVPixelBufferLock_ReadOnly);
}

/* ---- the copy of a video */
static uint64_t hashed(const uint8_t *p, size_t n) { uint64_t h = 0xcbf29ce484222325ull; for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull; return h; }
static NSURL *copy_of(const uint8_t *start, size_t n, uint64_t size, const char *name) {
    NSString *key = [NSString stringWithFormat:@"%016llx-%llx", hashed(start, n), size];
    NSURL *u = [NSBundle.mainBundle URLForResource:key withExtension:@"mp4" subdirectory:@"Videos"];
    if (!u) fprintf(stderr, "wmvcore: the app has no copy of %s that it can play (%s). Install ffmpeg and build again\n", name, key.UTF8String);
    return u;
}
static NSURL *copy_of_file(uint32_t wide) {
    const uint16_t *s = P(wide); NSUInteger n = 0; while (s[n]) n++;
    NSString *path = [NSString stringWithCharacters:s length:n]; char *host = win2host(path.UTF8String); if (!host) return nil;
    FILE *f = fopen(host, "rb"); NSURL *u = nil;
    if (f) {
        uint8_t *b = malloc(KEYED); size_t got = fread(b, 1, KEYED, f); fseeko(f, 0, SEEK_END); off_t size = ftello(f); fclose(f);
        u = copy_of(b, got, (uint64_t)size, path.lastPathComponent.UTF8String); free(b);
    } else fprintf(stderr, "wmvcore: %s cannot be read\n", path.UTF8String);
    free(host); return u;
}
static NSURL *copy_of_stream(uint32_t stream) {                      /* the program's own IStream */
    uint8_t *b = lo_alloc(KEYED + 16, 1); uint32_t *v = (uint32_t *)(b + KEYED), got = 0;
    uint32_t a[5] = {0, 0, 0, 2, A32(v)}; inv(stream, 5, a, 5); uint64_t size = v[0] | (uint64_t)v[1] << 32;
    uint32_t z[5] = {0}; inv(stream, 5, z, 5);
    while (got < KEYED) {
        v[2] = 0; uint32_t q[4] = {0, A32(b + got), KEYED - got, A32(v + 2)};
        if ((int32_t)inv(stream, 3, q, 4) < 0 || !v[2] || v[2] > KEYED - got) break; got += v[2];
    }
    uint32_t y[5] = {0}; inv(stream, 5, y, 5);
    NSURL *u = copy_of(b, got, size, "a video that the game reads itself"); lo_free(b); return u;
}
static int64_t ticks(CMTime t) { return CMTIME_IS_NUMERIC(t) ? CMTimeConvertScale(t, SECOND, kCMTimeRoundingMethod_RoundHalfAwayFromZero).value : 0; }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
static uint32_t open_film(reader *r, NSURL *url) {
    if (!url) return E_FAIL_;
    AVURLAsset *film = [AVURLAsset URLAssetWithURL:url options:@{AVURLAssetPreferPreciseDurationAndTimingKey: @YES}];
    AVAssetTrack *tv = [film tracksWithMediaType:AVMediaTypeVideo].firstObject; NSArray *ta = [film tracksWithMediaType:AVMediaTypeAudio];
    if (!tv && !ta.count) { fprintf(stderr, "wmvcore: %s has nothing to play\n", url.path.UTF8String); return E_FAIL_; }
    r->film = film; r->tv = tv; r->ta = ta; r->length = ticks(film.duration); r->w = r->h = r->rate = r->ch = r->chosen = 0; r->format = YV12;
    if (tv.formatDescriptions.count) {
        CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions((__bridge CMVideoFormatDescriptionRef)tv.formatDescriptions.firstObject);
        r->w = (uint32_t)d.width & ~1u; r->h = (uint32_t)d.height & ~1u; r->frame = tv.nominalFrameRate > 0 ? (int64_t)(SECOND / tv.nominalFrameRate) : SECOND / 30;
    }
    if (ta.count) {
        AVAssetTrack *t = ta.firstObject; const AudioStreamBasicDescription *d = t.formatDescriptions.count ? CMAudioFormatDescriptionGetStreamBasicDescription((__bridge CMAudioFormatDescriptionRef)t.formatDescriptions.firstObject) : 0;
        r->rate = d ? (uint32_t)d->mSampleRate : 44100; r->ch = d && d->mChannelsPerFrame == 1 ? 1 : 2;
    }
    r->on[VIDEO] = r->on[AUDIO] = 1;
    fprintf(stderr, "wmvcore: a video of %ux%u, %.1f seconds, sound %u Hz x%u\n", r->w, r->h, (double)r->length / SECOND, r->rate, r->ch);
    return 0;
}
#pragma clang diagnostic pop

/* ---- decoding: a decoder for the pictures and one for the sound, so neither waits for the other */
static void drop(track *t) {
    if (t->picture) CVPixelBufferRelease(t->picture); t->picture = 0; t->have = 0; t->frames = t->used = 0;
    [t->from cancelReading]; t->from = nil; t->out = nil;
}
static void begin(reader *r, int k, int64_t at) {
    track *t = &r->t[k]; drop(t); t->over = 0; t->last = at;
    AVAssetTrack *src = k == VIDEO ? r->tv : r->ta.count ? r->ta[r->chosen] : nil; if (!src || !r->on[k]) { t->over = 1; return; }
    NSDictionary *want = k == VIDEO
        ? @{(id)kCVPixelBufferPixelFormatTypeKey: @(r->format >= RGB32 ? kCVPixelFormatType_32BGRA : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)}
        : @{AVFormatIDKey: @(kAudioFormatLinearPCM), AVSampleRateKey: @(r->rate), AVNumberOfChannelsKey: @(r->ch), AVLinearPCMBitDepthKey: @16,
            AVLinearPCMIsFloatKey: @NO, AVLinearPCMIsBigEndianKey: @NO, AVLinearPCMIsNonInterleaved: @NO};
    NSError *e = nil; t->from = [AVAssetReader assetReaderWithAsset:r->film error:&e];
    t->out = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:src outputSettings:want]; t->out.alwaysCopiesSampleData = NO;
    if (at > 0) t->from.timeRange = CMTimeRangeMake(CMTimeMake(at, SECOND), kCMTimePositiveInfinity);
    if (t->from && [t->from canAddOutput:t->out]) [t->from addOutput:t->out];
    if (![t->from startReading]) { fprintf(stderr, "wmvcore: cannot decode: %s\n", (t->from.error ?: e).description.UTF8String); t->over = 1; }
}
static void fetch(reader *r, int k) {                                /* have the next sample ready */
    track *t = &r->t[k];
    while (!t->have && !t->over) {
        if (k == AUDIO && (t->frames - t->used >= CHUNK)) { t->next = t->pcm_at + (int64_t)t->used * SECOND / r->rate; t->have = 1; return; }
        CMSampleBufferRef s = [t->out copyNextSampleBuffer];
        if (!s) {
            if (t->from.status == AVAssetReaderStatusFailed && t->fails++ < 40) {          /* iOS takes the decoder from an app that leaves the screen */
                if (t->fails == 1) fprintf(stderr, "wmvcore: decoding stopped: %s\n", t->from.error.description.UTF8String);
                usleep(250000); begin(r, k, t->last); if (r->quit) t->over = 1; continue;
            }
            if (k == AUDIO && t->frames > t->used) { t->next = t->pcm_at + (int64_t)t->used * SECOND / r->rate; t->have = 1; return; }
            t->over = 1; return;
        }
        int64_t at = ticks(CMSampleBufferGetPresentationTimeStamp(s)); t->fails = 0;
        if (k == VIDEO) {
            CVPixelBufferRef p = CMSampleBufferGetImageBuffer(s);
            if (p) { t->picture = CVPixelBufferRetain(p); t->next = at; t->have = 1; }
        } else {
            CMBlockBufferRef b = CMSampleBufferGetDataBuffer(s); uint32_t fb = 2 * r->ch, n = b ? (uint32_t)(CMBlockBufferGetDataLength(b) / fb) : 0, left = t->frames - t->used;
            if (n) {
                if (left) { memmove(t->pcm, t->pcm + t->used * r->ch, left * fb); t->pcm_at += (int64_t)t->used * SECOND / r->rate; } else t->pcm_at = at;
                if (left + n > t->room) t->pcm = realloc(t->pcm, (t->room = left + n + CHUNK) * fb);
                CMBlockBufferCopyDataBytes(b, 0, n * fb, t->pcm + left * r->ch); t->used = 0; t->frames = left + n;
            }
        }
        CFRelease(s);
    }
}

/* ---- the reader's thread */
static uint64_t clock_ns(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static int64_t film_now(reader *r) {
    if (r->clocked) return r->given;
    return r->base + (int64_t)((double)(clock_ns() - r->t0) / 100 * r->speed);
}
/* outputs: pictures first, then sound */
static int kind_of(reader *r, uint32_t out) { return r->tv ? out == 0 ? VIDEO : out == 1 && r->ta.count ? AUDIO : -1 : out == 0 && r->ta.count ? AUDIO : -1; }
static uint32_t output_of(reader *r, int k) { return k == VIDEO ? 0 : r->tv ? 1 : 0; }
static void deliver(reader *r, int k) {                              /* called without the lock: the program's code runs */
    track *t = &r->t[k]; uint32_t n = t->frames - t->used; if (n > CHUNK) n = CHUNK;
    uint32_t bytes = k == VIDEO ? picture_bytes(r->format, r->w, r->h) : n * 2 * r->ch, out = output_of(r, k), buf = 0, *v = lo_alloc(8, 1);
    int64_t at = t->next, len = k == VIDEO ? r->frame : (int64_t)n * SECOND / r->rate;
    if (r->own[k] && r->cbx) { uint32_t a[5] = {0, out, bytes, A32(v), r->ctx}; buf = (int32_t)inv(r->cbx, 8, a, 5) < 0 ? 0 : v[0]; }     /* none free: the sample is lost, as on Windows */
    else buf = new_buffer(bytes);
    if (buf) {
        uint32_t m[2] = {0, A32(v)}, g[2] = {0, A32(v + 1)}, s[2] = {0, bytes}; v[0] = v[1] = 0; inv(buf, 5, m, 2);
        if (v[0] >= bytes) {
            inv(buf, 4, s, 2); inv(buf, 6, g, 2);
            if (v[1]) {
                if (k == VIDEO) put_picture(r->format, r->w, r->h, t->picture, P(v[1])); else memcpy(P(v[1]), t->pcm + t->used * r->ch, bytes);
                uint32_t a[9] = {0, out, (uint32_t)at, (uint32_t)(at >> 32), (uint32_t)len, (uint32_t)(len >> 32), 1, buf, r->ctx}; inv(r->cb, 4, a, 9);
            }
        } else { static int said; if (!said++) fprintf(stderr, "wmvcore: the game's buffer of %u bytes is too small for %u\n", v[0], bytes); }
        release(buf);
    }
    lo_free(v); t->have = 0; t->last = at + len; if (at + len > r->last_at) r->last_at = at + len;
    if (k == VIDEO) { CVPixelBufferRelease(t->picture); t->picture = 0; } else t->used += n;
}
static void work(reader *r, job j) {
    switch (j.what) {
        case DO_OPENED: status(r, S_OPENED, 0, j.ctx); break;
        case DO_START:
            r->ctx = j.ctx; r->last_at = j.at;
            pthread_mutex_lock(&r->m); r->given = j.at; r->given_new = 0; pthread_mutex_unlock(&r->m);     /* the program may give the time as soon as it hears of the start */
            status(r, S_STARTED, 0, j.ctx);
            for (int k = 0; k < 2; k++) { r->t[k].fails = 0; begin(r, k, j.at); fetch(r, k); }
            pthread_mutex_lock(&r->m); r->base = j.at; r->t0 = clock_ns(); r->speed = j.rate > 0 ? j.rate : 1;
            r->stop_at = j.length > 0 ? j.at + j.length : INT64_MAX; r->playing = 1; r->paused = 0; pthread_mutex_unlock(&r->m); break;
        case DO_STOP: r->playing = 0; for (int k = 0; k < 2; k++) drop(&r->t[k]); status(r, S_STOPPED, 0, j.ctx); break;
        case DO_CLOSE:
            r->playing = 0; for (int k = 0; k < 2; k++) drop(&r->t[k]); status(r, S_CLOSED, 0, j.ctx);
            release(r->cbx); release(r->cb); r->cb = r->cbx = 0; r->film = nil; break;
    }
}
static void *reader_main(void *x) {
    reader *r = x; pthread_setname_np("video reader"); guest_thread(1); pthread_mutex_lock(&r->m);
    while (!r->quit) @autoreleasepool {
        if (r->njobs) {
            job j = r->jobs[0]; memmove(r->jobs, r->jobs + 1, sizeof(job) * --r->njobs);
            pthread_mutex_unlock(&r->m); work(r, j); pthread_mutex_lock(&r->m); continue;
        }
        if (!r->playing || r->paused) { pthread_cond_wait(&r->c, &r->m); continue; }
        pthread_mutex_unlock(&r->m); for (int k = 0; k < 2; k++) fetch(r, k); pthread_mutex_lock(&r->m);
        if (r->njobs || r->quit) continue;
        track *v = &r->t[VIDEO], *s = &r->t[AUDIO]; int64_t now = film_now(r), wake = INT64_MAX;
        for (int k = 0; k < 2; k++) if (r->t[k].have && r->t[k].next >= r->stop_at) r->t[k].over = 1, r->t[k].have = 0;
        if (v->have && !r->clocked && now - v->next > SECOND / 2) { r->base -= now - v->next; now = v->next; }     /* the app was away, or stood still: go on from here */
        int k = s->have && s->next <= now + (r->clocked ? 0 : EARLY) ? AUDIO : v->have && v->next <= now ? VIDEO : -1;
        if (k >= 0) { pthread_mutex_unlock(&r->m); deliver(r, k); pthread_mutex_lock(&r->m); continue; }
        if (r->clocked && r->given_new && r->cbx) {
            r->given_new = 0; int64_t t = r->given; uint32_t a[4] = {0, (uint32_t)t, (uint32_t)(t >> 32), r->given_ctx};
            pthread_mutex_unlock(&r->m); inv(r->cbx, 4, a, 4); pthread_mutex_lock(&r->m); continue;
        }
        if (!v->have && !s->have) {
            if (r->clocked || now >= r->last_at) {
                uint32_t ctx = r->ctx; r->playing = 0; pthread_mutex_unlock(&r->m);
                status(r, S_END, 0, ctx); status(r, S_EOF, 0, ctx); pthread_mutex_lock(&r->m); continue;
            }
            wake = r->last_at;
        }
        if (r->clocked) { pthread_cond_wait(&r->c, &r->m); continue; }
        if (v->have && v->next < wake) wake = v->next; if (s->have && s->next - EARLY < wake) wake = s->next - EARLY;
        int64_t ns = (int64_t)((double)(wake - now) * 100 / r->speed); if (ns < 200000) ns = 200000; if (ns > 100000000) ns = 100000000;
        struct timespec ts = {0, (long)ns}; pthread_cond_timedwait_relative_np(&r->c, &r->m, &ts);
    }
    pthread_mutex_unlock(&r->m);
    for (int k = 0; k < 2; k++) { drop(&r->t[k]); free(r->t[k].pcm); }
    release(r->cbx); release(r->cb); guest_thread(0);
    r->film = nil; r->tv = nil; r->ta = nil; lo_free(P(r->faces)); pthread_mutex_destroy(&r->m); pthread_cond_destroy(&r->c); free(r);
    return 0;
}

/* ---- IWMReader and the interfaces around it */
static reader *R(uint32_t *a) { reader *r; memcpy(&r, (uint32_t *)P(a[0]) + 2, sizeof r); return r; }
static uint32_t face(reader *r, int k) { return r->faces + 16 * k; }
static uint64_t r_ref(uint32_t *a) { return __atomic_add_fetch(&R(a)->refs, 1, __ATOMIC_ACQ_REL); }
static uint64_t r_release(uint32_t *a) {
    reader *r = R(a); int n = __atomic_sub_fetch(&r->refs, 1, __ATOMIC_ACQ_REL);
    if (!n) { pthread_mutex_lock(&r->m); r->quit = 1; pthread_cond_signal(&r->c); pthread_mutex_unlock(&r->m); }
    return n;
}
static uint64_t r_ask(uint32_t *a) {
    static const struct { uint32_t id; int face; } HAS[] = {{0, F_READER}, {0x96406bd6, F_READER},
        {0x96406bea, F_ADVANCED}, {0xae14a945, F_ADVANCED}, {0x96406bda, F_HEADER}, {0x15cf9781, F_HEADER}, {0x15cc68e3, F_HEADER},
        {0x96406bdb, F_PROFILE}, {0x07e72d33, F_PROFILE}, {0x00ef96cc, F_PROFILE}};
    if (!a[1] || !a[2]) return E_POINTER_; const uint32_t *g = P(a[1]);
    for (unsigned i = 0; i < sizeof HAS / sizeof *HAS; i++) if (g[0] == HAS[i].id && (g[0] || g[3] == 0x46000000)) { PUTOBJ(a[2], face(R(a), HAS[i].face)); r_ref(a); return 0; }
    fprintf(stderr, "wmvcore: a reader is asked for interface %08x, which it does not have\n", g[0]); PUTOBJ(a[2], 0); return E_NOINTERFACE_;
}
static void add_job(reader *r, job j) {
    pthread_mutex_lock(&r->m);
    if (j.what == DO_START && r->njobs && r->jobs[r->njobs - 1].what == DO_START) r->njobs--;      /* asked again before it began */
    if (r->njobs < 16) r->jobs[r->njobs++] = j;
    pthread_cond_signal(&r->c); pthread_mutex_unlock(&r->m);
}
static uint32_t opened(reader *r, NSURL *url, uint32_t cb, uint32_t ctx) {
    static const uint32_t MORE[4] = {0x96406beb, 0x11d32b2b, 0xc0006bb3, 0xff08614f};      /* IWMReaderCallbackAdvanced */
    if (!cb) return E_INVALIDARG_; if (r->open) return E_FAIL_;
    for (int i = 0; r->film && i < 400; i++) usleep(5000);          /* the last one is being closed */
    if (r->film) return E_FAIL_; uint32_t hr = open_film(r, url); if (hr) return hr;
    uint32_t a[1]; inv(cb, 1, a, 1); r->cb = cb; r->cbx = ask(cb, MORE); r->open_ctx = r->ctx = ctx; r->open = 1; add_job(r, (job){DO_OPENED, ctx}); return 0;
}
#define FACE(i) COM(i, QueryInterface, 3) { return r_ask(a); } COM(i, AddRef, 1) { return r_ref(a); } COM(i, Release, 1) { return r_release(a); }
#define OK(i, m, n) COM(i, m, n) { return 0; }
#define NO(i, m, n) COM(i, m, n) { static int said; if (!said++) fprintf(stderr, "wmvcore: " #i "::" #m " is not there yet\n"); return E_NOTIMPL_; }

static uint32_t new_props(reader *r, int kind, uint32_t format);
FACE(IWMReader)
COM(IWMReader, Open, 4) { @autoreleasepool { return a[1] ? opened(R(a), copy_of_file(a[1]), a[2], a[3]) : E_INVALIDARG_; } }
COM(IWMReader, Close, 1) { reader *r = R(a); if (!r->open) return E_FAIL_; r->open = 0; add_job(r, (job){DO_CLOSE, r->open_ctx}); return 0; }
COM(IWMReader, GetOutputCount, 2) { reader *r = R(a); *(uint32_t *)P(a[1]) = (r->tv != nil) + (r->ta.count != 0); return 0; }
COM(IWMReader, GetOutputProps, 3) { reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0) return E_INVALIDARG_; PUTOBJ(a[2], new_props(r, k, r->format)); return 0; }
COM(IWMReader, GetOutputFormatCount, 3) { reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0) return E_INVALIDARG_; *(uint32_t *)P(a[2]) = k == VIDEO ? FORMATS : 1; return 0; }
COM(IWMReader, GetOutputFormat, 4) {
    reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0 || a[2] >= (k == VIDEO ? FORMATS : 1)) return E_INVALIDARG_; PUTOBJ(a[3], new_props(r, k, a[2])); return 0;
}
COM(IWMReader, Start, 7) {
    reader *r = R(a); if (!r->open) return E_FAIL_; job j = {DO_START, a[6]}; memcpy(&j.at, a + 1, 8); memcpy(&j.length, a + 3, 8); memcpy(&j.rate, a + 5, 4);
    add_job(r, j); return 0;
}
COM(IWMReader, Stop, 1) { reader *r = R(a); if (!r->open) return E_FAIL_; add_job(r, (job){DO_STOP, r->ctx}); return 0; }
static uint32_t hold(reader *r, int paused) {
    pthread_mutex_lock(&r->m); if (!r->playing) { pthread_mutex_unlock(&r->m); return E_FAIL_; }
    if (paused && !r->paused) r->base = film_now(r); if (!paused) r->t0 = clock_ns(); r->paused = paused;
    pthread_cond_signal(&r->c); pthread_mutex_unlock(&r->m); return 0;
}
COM(IWMReader, Pause, 1) { return hold(R(a), 1); }
COM(IWMReader, Resume, 1) { reader *r = R(a); return r->paused ? hold(r, 0) : 0; }

FACE(IWMReaderAdvanced)
COM(IWMReaderAdvanced, SetUserProvidedClock, 2) { reader *r = R(a); pthread_mutex_lock(&r->m); r->clocked = a[1] != 0; pthread_mutex_unlock(&r->m); return 0; }
COM(IWMReaderAdvanced, GetUserProvidedClock, 2) { *(uint32_t *)P(a[1]) = R(a)->clocked; return 0; }
COM(IWMReaderAdvanced, DeliverTime, 3) {
    reader *r = R(a); if (!r->clocked) return E_FAIL_;
    pthread_mutex_lock(&r->m); memcpy(&r->given, a + 1, 8); r->given_new = 1; r->given_ctx = r->ctx; pthread_cond_signal(&r->c); pthread_mutex_unlock(&r->m); return 0;
}
COM(IWMReaderAdvanced, SetManualStreamSelection, 2) { R(a)->manual = a[1] != 0; return 0; }
COM(IWMReaderAdvanced, GetManualStreamSelection, 2) { *(uint32_t *)P(a[1]) = R(a)->manual; return 0; }
/* streams have numbers from 1: the sound tracks, then the pictures */
COM(IWMReaderAdvanced, SetStreamsSelected, 4) {
    reader *r = R(a); const uint16_t *s = P(a[2]); const uint32_t *on = P(a[3]); uint32_t na = (uint32_t)r->ta.count; int heard = -1, sound = 0;
    for (uint32_t i = 0; i < a[1]; i++) { if (s[i] == na + 1) r->on[VIDEO] = on[i] != 0; else if (s[i] && s[i] <= na) { sound = 1; if (on[i] && heard < 0) heard = s[i] - 1; } }
    if (sound) { r->on[AUDIO] = heard >= 0; if (heard >= 0) r->chosen = heard; } return 0;
}
COM(IWMReaderAdvanced, GetStreamSelected, 3) {
    reader *r = R(a); uint32_t n = a[1] & 0xffff, na = (uint32_t)r->ta.count; if (!n || n > na + (r->tv != nil)) return E_INVALIDARG_;
    *(uint32_t *)P(a[2]) = (n > na ? r->on[VIDEO] : r->on[AUDIO] && r->chosen == n - 1) ? 2 : 0; return 0;
}
OK(IWMReaderAdvanced, SetReceiveSelectionCallbacks, 2)
COM(IWMReaderAdvanced, GetReceiveSelectionCallbacks, 2) { *(uint32_t *)P(a[1]) = 0; return 0; }
COM(IWMReaderAdvanced, SetReceiveStreamSamples, 3) { if (!a[2]) return 0; fprintf(stderr, "wmvcore: samples as they are stored are not there yet\n"); return E_NOTIMPL_; }
COM(IWMReaderAdvanced, GetReceiveStreamSamples, 3) { *(uint32_t *)P(a[2]) = 0; return 0; }
COM(IWMReaderAdvanced, SetAllocateForOutput, 3) { reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0 || (a[2] && !r->cbx)) return E_INVALIDARG_; r->own[k] = a[2] != 0; return 0; }
COM(IWMReaderAdvanced, GetAllocateForOutput, 3) { reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0) return E_INVALIDARG_; *(uint32_t *)P(a[2]) = r->own[k]; return 0; }
OK(IWMReaderAdvanced, SetAllocateForStream, 3)
COM(IWMReaderAdvanced, GetAllocateForStream, 3) { *(uint32_t *)P(a[2]) = 0; return 0; }
OK(IWMReaderAdvanced, GetStatistics, 2)
OK(IWMReaderAdvanced, SetClientInfo, 2)
COM(IWMReaderAdvanced, GetMaxOutputSampleSize, 3) {
    reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0) return E_INVALIDARG_; *(uint32_t *)P(a[2]) = k == VIDEO ? picture_bytes(r->format, r->w, r->h) : CHUNK * 2 * r->ch; return 0;
}
COM(IWMReaderAdvanced, GetMaxStreamSampleSize, 3) { reader *r = R(a); *(uint32_t *)P(a[2]) = r->w * r->h * 2 + CHUNK * 4; return 0; }
OK(IWMReaderAdvanced, NotifyLateDelivery, 3)
OK(IWMReaderAdvanced, SetPlayMode, 2)
COM(IWMReaderAdvanced, GetPlayMode, 2) { *(uint32_t *)P(a[1]) = 1; return 0; }
COM(IWMReaderAdvanced, GetBufferProgress, 3) { *(uint32_t *)P(a[1]) = 100; memset(P(a[2]), 0, 8); return 0; }
NO(IWMReaderAdvanced, GetDownloadProgress, 4)
NO(IWMReaderAdvanced, GetSaveAsProgress, 2)
NO(IWMReaderAdvanced, SaveFileAs, 2)
NO(IWMReaderAdvanced, GetProtocolName, 3)
NO(IWMReaderAdvanced, StartAtMarker, 6)
NO(IWMReaderAdvanced, GetOutputSetting, 6)
OK(IWMReaderAdvanced, SetOutputSetting, 6)
OK(IWMReaderAdvanced, Preroll, 6)
OK(IWMReaderAdvanced, SetLogClientID, 2)
NO(IWMReaderAdvanced, GetLogClientID, 2)
OK(IWMReaderAdvanced, StopBuffering, 1)
COM(IWMReaderAdvanced, OpenStream, 4) { @autoreleasepool { return a[1] ? opened(R(a), copy_of_stream(a[1]), a[2], a[3]) : E_INVALIDARG_; } }

FACE(IWMHeaderInfo)
/* What a program asks about a file, by name */
static int fact(reader *r, const char *n, uint32_t *type, uint64_t *v) {
    *type = 0; double fps = r->frame ? (double)SECOND / r->frame : 0;
    if (r->tv && !strcasecmp(n, "WM/VideoWidth")) *v = r->w; else if (r->tv && !strcasecmp(n, "WM/VideoHeight")) *v = r->h;
    else if (r->tv && !strcasecmp(n, "WM/VideoFrameRate")) *v = (uint64_t)(fps + .5);
    else if (!strcasecmp(n, "Bitrate")) *v = (uint64_t)(r->tv.estimatedDataRate + r->ta.firstObject.estimatedDataRate);
    else if (*type = 4, !strcasecmp(n, "Duration")) *v = r->length; else if (r->tv && !strcasecmp(n, "NumberOfFrames")) *v = (uint64_t)((double)r->length / r->frame + .5);
    else if (*type = 3, !strcasecmp(n, "Seekable")) *v = 1; else if (!strcasecmp(n, "HasVideo")) *v = r->tv != nil; else if (!strcasecmp(n, "HasAudio")) *v = r->ta.count != 0;
    else if (!strcasecmp(n, "Is_Protected") || !strcasecmp(n, "Is_Trusted") || !strcasecmp(n, "HasScript") || !strcasecmp(n, "HasImage")) *v = 0;
    else return 0;
    return 1;
}
COM(IWMHeaderInfo, GetAttributeCount, 3) { *(uint16_t *)P(a[2]) = 0; return 0; }
NO(IWMHeaderInfo, GetAttributeByIndex, 8)
COM(IWMHeaderInfo, GetAttributeByName, 6) {
    reader *r = R(a); if (!a[2] || !a[5]) return E_INVALIDARG_; char n[64]; const uint16_t *s = P(a[2]); int i = 0; for (; s[i] && i < 63; i++) n[i] = (char)s[i]; n[i] = 0;
    uint32_t type; uint64_t v; if (!fact(r, n, &type, &v)) return NOT_FOUND;
    uint16_t *len = P(a[5]), need = type == 4 ? 8 : 4, had = *len; *len = need; if (a[3]) *(uint32_t *)P(a[3]) = type;
    if (!a[4]) return 0; if (had < need) return TOO_SMALL; memcpy(P(a[4]), &v, need); return 0;
}
NO(IWMHeaderInfo, SetAttribute, 6)
COM(IWMHeaderInfo, GetMarkerCount, 2) { *(uint16_t *)P(a[1]) = 0; return 0; }
NO(IWMHeaderInfo, GetMarker, 5)
NO(IWMHeaderInfo, AddMarker, 4)
NO(IWMHeaderInfo, RemoveMarker, 2)
COM(IWMHeaderInfo, GetScriptCount, 2) { *(uint16_t *)P(a[1]) = 0; return 0; }
NO(IWMHeaderInfo, GetScript, 7)
NO(IWMHeaderInfo, AddScript, 5)
NO(IWMHeaderInfo, RemoveScript, 2)
COM(IWMHeaderInfo, GetCodecInfoCount, 2) { *(uint32_t *)P(a[1]) = 0; return 0; }
NO(IWMHeaderInfo, GetCodecInfo, 9)
COM(IWMHeaderInfo, GetAttributeCountEx, 3) { *(uint16_t *)P(a[2]) = 0; return 0; }
NO(IWMHeaderInfo, GetAttributeIndices, 6)
NO(IWMHeaderInfo, GetAttributeByIndexEx, 9)
NO(IWMHeaderInfo, ModifyAttribute, 7)
NO(IWMHeaderInfo, AddAttribute, 8)
NO(IWMHeaderInfo, DeleteAttribute, 3)
NO(IWMHeaderInfo, AddCodecInfo, 6)

/* ---- the streams of a file (IWMProfile, IWMStreamConfig) */
typedef struct { uint32_t vt, ref, number, video, rate; uint16_t lang[16]; } config;
static uint32_t new_config(reader *r, uint32_t number);
FACE(IWMProfile)
COM(IWMProfile, GetVersion, 2) { *(uint32_t *)P(a[1]) = 0x00090000; return 0; }
static uint32_t no_text(uint32_t text, uint32_t len) { uint32_t had = *(uint32_t *)P(len); *(uint32_t *)P(len) = 1; if (text) { if (!had) return TOO_SMALL; *(uint16_t *)P(text) = 0; } return 0; }
COM(IWMProfile, GetName, 3) { return no_text(a[1], a[2]); }
OK(IWMProfile, SetName, 2)
COM(IWMProfile, GetDescription, 3) { return no_text(a[1], a[2]); }
OK(IWMProfile, SetDescription, 2)
COM(IWMProfile, GetStreamCount, 2) { reader *r = R(a); *(uint32_t *)P(a[1]) = (uint32_t)r->ta.count + (r->tv != nil); return 0; }
static uint32_t stream(reader *r, uint32_t n, uint32_t to) { if (!n || n > r->ta.count + (r->tv != nil)) return E_INVALIDARG_; PUTOBJ(to, new_config(r, n)); return 0; }
COM(IWMProfile, GetStream, 3) { return stream(R(a), a[1] + 1, a[2]); }
COM(IWMProfile, GetStreamByNumber, 3) { return stream(R(a), a[1] & 0xffff, a[2]); }
NO(IWMProfile, RemoveStream, 2)
NO(IWMProfile, RemoveStreamByNumber, 2)
NO(IWMProfile, AddStream, 2)
NO(IWMProfile, ReconfigStream, 2)
NO(IWMProfile, CreateNewStream, 3)
COM(IWMProfile, GetMutualExclusionCount, 2) { *(uint32_t *)P(a[1]) = 0; return 0; }
NO(IWMProfile, GetMutualExclusion, 3)
NO(IWMProfile, RemoveMutualExclusion, 2)
NO(IWMProfile, AddMutualExclusion, 2)
NO(IWMProfile, CreateNewMutualExclusion, 2)
NO(IWMProfile, GetProfileID, 2)
COM(IWMProfile, GetStorageFormat, 2) { *(uint32_t *)P(a[1]) = 1; return 0; }
NO(IWMProfile, SetStorageFormat, 2)
COM(IWMProfile, GetBandwidthSharingCount, 2) { *(uint32_t *)P(a[1]) = 0; return 0; }
NO(IWMProfile, GetBandwidthSharing, 3)
NO(IWMProfile, RemoveBandwidthSharing, 2)
NO(IWMProfile, AddBandwidthSharing, 2)
NO(IWMProfile, CreateNewBandwidthSharing, 2)
NO(IWMProfile, GetStreamPrioritization, 2)
NO(IWMProfile, SetStreamPrioritization, 2)
NO(IWMProfile, RemoveStreamPrioritization, 1)
NO(IWMProfile, CreateNewStreamPrioritization, 2)
NO(IWMProfile, GetExpectedPacketCount, 4)

static const uint32_t MAJOR[2] = {0x73646976, 0x73647561}, REST[3] = {0x00100000, 0xaa000080, 0x719b3800};        /* {vids...} and {auds...}: xxxxxxxx-0000-0010-8000-00aa00389b71 */
static void media_id(uint32_t *g, uint32_t first) {
    if (first >> 16 == 0xe436) { static const uint32_t RGB[3] = {0x11ce524f, 0x2000539f, 0x70a70baf}; g[0] = first; memcpy(g + 1, RGB, 12); } else { g[0] = first; memcpy(g + 1, REST, 12); }
}
static uint64_t n_IWMStreamConfig_AddRef(uint32_t *a);
COM_SELF(IWMStreamConfig, 0x96406bdc, 0x7688d8cb, 0xcb164104)
COM(IWMStreamConfig, AddRef, 1) { return __atomic_add_fetch(&((config *)P(a[0]))->ref, 1, __ATOMIC_ACQ_REL); }
COM(IWMStreamConfig, Release, 1) { config *c = P(a[0]); uint32_t n = __atomic_sub_fetch(&c->ref, 1, __ATOMIC_ACQ_REL); if (!n) lo_free(c); return n; }
COM(IWMStreamConfig, GetStreamType, 2) { media_id(P(a[1]), MAJOR[((config *)P(a[0]))->video ? VIDEO : AUDIO]); return 0; }
COM(IWMStreamConfig, GetStreamNumber, 2) { *(uint16_t *)P(a[1]) = (uint16_t)((config *)P(a[0]))->number; return 0; }
OK(IWMStreamConfig, SetStreamNumber, 2)
COM(IWMStreamConfig, GetStreamName, 3) { *(uint16_t *)P(a[2]) = 1; if (a[1]) *(uint16_t *)P(a[1]) = 0; return 0; }
OK(IWMStreamConfig, SetStreamName, 2)
COM(IWMStreamConfig, GetConnectionName, 3) { *(uint16_t *)P(a[2]) = 1; if (a[1]) *(uint16_t *)P(a[1]) = 0; return 0; }
OK(IWMStreamConfig, SetConnectionName, 2)
COM(IWMStreamConfig, GetBitrate, 2) { *(uint32_t *)P(a[1]) = ((config *)P(a[0]))->rate; return 0; }
OK(IWMStreamConfig, SetBitrate, 2)
COM(IWMStreamConfig, GetBufferWindow, 2) { *(uint32_t *)P(a[1]) = 3000; return 0; }
OK(IWMStreamConfig, SetBufferWindow, 2)
COM(IWMStreamConfig, GetTransportType, 2) { *(uint32_t *)P(a[1]) = 1; return 0; }
OK(IWMStreamConfig, SetTransportType, 2)
NO(IWMStreamConfig, AddDataUnitExtension, 8)
COM(IWMStreamConfig, GetDataUnitExtensionCount, 2) { *(uint16_t *)P(a[1]) = 0; return 0; }
NO(IWMStreamConfig, GetDataUnitExtension, 6)
OK(IWMStreamConfig, RemoveAllDataUnitExtensions, 1)
COM(IWMStreamConfig, GetLanguage, 3) {
    config *c = P(a[0]); uint16_t *len = P(a[2]), had = *len, n = 0; while (c->lang[n]) n++; *len = ++n; if (!a[1]) return 0; if (had < n) return TOO_SMALL; memcpy(P(a[1]), c->lang, 2 * n); return 0;
}
OK(IWMStreamConfig, SetLanguage, 2)
static uint32_t new_config(reader *r, uint32_t number) {
    static const char *const M[] = {"QueryInterface", "AddRef", "Release", "GetStreamType", "GetStreamNumber", "SetStreamNumber", "GetStreamName", "SetStreamName",
        "GetConnectionName", "SetConnectionName", "GetBitrate", "SetBitrate", "GetBufferWindow", "SetBufferWindow", "GetTransportType", "SetTransportType",
        "AddDataUnitExtension", "GetDataUnitExtensionCount", "GetDataUnitExtension", "RemoveAllDataUnitExtensions", "GetLanguage", "SetLanguage"};
    static uint32_t vt; if (!vt) vt = com_vtable("IWMStreamConfig", M, 22);
    config *c = com_new(vt, sizeof *c); c->number = number; c->video = number > r->ta.count;
    AVAssetTrack *t = c->video ? r->tv : r->ta[number - 1]; c->rate = (uint32_t)t.estimatedDataRate;
    NSString *l = t.extendedLanguageTag ?: t.languageCode; l = l.length && ![l isEqual:@"und"] ? [NSLocale canonicalLanguageIdentifierFromString:l] : @"en";
    [l getCharacters:c->lang range:NSMakeRange(0, MIN(l.length, 15u))]; return A32(c);
}

/* ---- what an output gives (IWMOutputMediaProps) */
typedef struct { uint32_t vt, ref, kind, format, w, h, rate, ch; int64_t frame; } props;
static uint64_t n_IWMOutputMediaProps_AddRef(uint32_t *a);
COM_SELF(IWMOutputMediaProps, 0x96406bd7, 0x96406bce)
COM(IWMOutputMediaProps, AddRef, 1) { return __atomic_add_fetch(&((props *)P(a[0]))->ref, 1, __ATOMIC_ACQ_REL); }
COM(IWMOutputMediaProps, Release, 1) { props *p = P(a[0]); uint32_t n = __atomic_sub_fetch(&p->ref, 1, __ATOMIC_ACQ_REL); if (!n) lo_free(p); return n; }
COM(IWMOutputMediaProps, GetType, 2) { media_id(P(a[1]), MAJOR[((props *)P(a[0]))->kind]); return 0; }
COM(IWMOutputMediaProps, GetMediaType, 3) {                          /* WM_MEDIA_TYPE, with the format's own block after it */
    props *p = P(a[0]); if (!a[2]) return E_INVALIDARG_; uint32_t *len = P(a[2]), had = *len, more = p->kind == VIDEO ? 88 : 18, need = 72 + more; *len = need;
    if (!a[1]) return 0; if (had < need) return TOO_SMALL; uint32_t *m = P(a[1]), *f = m + 18; memset(m, 0, need);
    media_id(m, MAJOR[p->kind]); m[8] = 1; m[11] = p->kind == VIDEO ? 0x05589f80 : 0x05589f81; m[12] = 0x11cec356; m[13] = 0xaa0001bf; m[14] = 0x5a595500; m[16] = more; m[17] = a[1] + 72;
    if (p->kind == VIDEO) {                                          /* WMVIDEOINFOHEADER */
        uint32_t bytes = picture_bytes(p->format, p->w, p->h); media_id(m + 4, FORMAT[p->format].id); m[10] = bytes;
        f[2] = f[6] = p->w; f[3] = f[7] = p->h; f[8] = (uint32_t)((double)bytes * 8 * SECOND / p->frame); memcpy(f + 10, &p->frame, 8);
        f[12] = 40; f[13] = p->w; f[14] = p->h; f[15] = 1 | FORMAT[p->format].bits << 16; f[16] = FORMAT[p->format].fourcc; f[17] = bytes;
    } else {                                                         /* WAVEFORMATEX */
        uint32_t al = 2 * p->ch; media_id(m + 4, 1); m[10] = al; f[0] = 1 | p->ch << 16; f[1] = p->rate; f[2] = p->rate * al; f[3] = al | 16 << 16;
    }
    return 0;
}
COM(IWMOutputMediaProps, SetMediaType, 2) {
    props *p = P(a[0]); if (!a[1]) return E_INVALIDARG_; const uint32_t *m = P(a[1]); if (p->kind == AUDIO) return m[4] == 1 ? 0 : E_INVALIDARG_;
    for (uint32_t i = 0; i < FORMATS; i++) if (m[4] == FORMAT[i].id) { p->format = i; return 0; } return E_INVALIDARG_;
}
COM(IWMOutputMediaProps, GetStreamGroupName, 3) { *(uint16_t *)P(a[2]) = 1; if (a[1]) *(uint16_t *)P(a[1]) = 0; return 0; }
COM(IWMOutputMediaProps, GetConnectionName, 3) { *(uint16_t *)P(a[2]) = 1; if (a[1]) *(uint16_t *)P(a[1]) = 0; return 0; }
static uint32_t new_props(reader *r, int kind, uint32_t format) {
    static const char *const M[] = {"QueryInterface", "AddRef", "Release", "GetType", "GetMediaType", "SetMediaType", "GetStreamGroupName", "GetConnectionName"};
    static uint32_t vt; if (!vt) vt = com_vtable("IWMOutputMediaProps", M, 8);
    props *p = com_new(vt, sizeof *p); p->kind = kind; p->format = format; p->w = r->w; p->h = r->h; p->rate = r->rate; p->ch = r->ch; p->frame = r->frame; return A32(p);
}
COM(IWMReader, SetOutputProps, 3) {
    reader *r = R(a); int k = kind_of(r, a[1]); if (k < 0 || !a[2]) return E_INVALIDARG_; const props *p = P(a[2]); if (p->kind != (uint32_t)k) return E_INVALIDARG_;
    if (k == VIDEO) { pthread_mutex_lock(&r->m); int late = r->playing; if (!late) r->format = p->format; pthread_mutex_unlock(&r->m); if (late) return E_FAIL_; } return 0;
}

NATIVE(wmvcore, WMCreateReader, 3) {
    static const char *const READER[] = {"QueryInterface", "AddRef", "Release", "Open", "Close", "GetOutputCount", "GetOutputProps", "SetOutputProps", "GetOutputFormatCount",
        "GetOutputFormat", "Start", "Stop", "Pause", "Resume"};
    static const char *const ADVANCED[] = {"QueryInterface", "AddRef", "Release", "SetUserProvidedClock", "GetUserProvidedClock", "DeliverTime", "SetManualStreamSelection",
        "GetManualStreamSelection", "SetStreamsSelected", "GetStreamSelected", "SetReceiveSelectionCallbacks", "GetReceiveSelectionCallbacks", "SetReceiveStreamSamples",
        "GetReceiveStreamSamples", "SetAllocateForOutput", "GetAllocateForOutput", "SetAllocateForStream", "GetAllocateForStream", "GetStatistics", "SetClientInfo",
        "GetMaxOutputSampleSize", "GetMaxStreamSampleSize", "NotifyLateDelivery", "SetPlayMode", "GetPlayMode", "GetBufferProgress", "GetDownloadProgress", "GetSaveAsProgress",
        "SaveFileAs", "GetProtocolName", "StartAtMarker", "GetOutputSetting", "SetOutputSetting", "Preroll", "SetLogClientID", "GetLogClientID", "StopBuffering", "OpenStream"};
    static const char *const HEADER[] = {"QueryInterface", "AddRef", "Release", "GetAttributeCount", "GetAttributeByIndex", "GetAttributeByName", "SetAttribute", "GetMarkerCount",
        "GetMarker", "AddMarker", "RemoveMarker", "GetScriptCount", "GetScript", "AddScript", "RemoveScript", "GetCodecInfoCount", "GetCodecInfo", "GetAttributeCountEx",
        "GetAttributeIndices", "GetAttributeByIndexEx", "ModifyAttribute", "AddAttribute", "DeleteAttribute", "AddCodecInfo"};
    static const char *const PROFILE[] = {"QueryInterface", "AddRef", "Release", "GetVersion", "GetName", "SetName", "GetDescription", "SetDescription", "GetStreamCount", "GetStream",
        "GetStreamByNumber", "RemoveStream", "RemoveStreamByNumber", "AddStream", "ReconfigStream", "CreateNewStream", "GetMutualExclusionCount", "GetMutualExclusion",
        "RemoveMutualExclusion", "AddMutualExclusion", "CreateNewMutualExclusion", "GetProfileID", "GetStorageFormat", "SetStorageFormat", "GetBandwidthSharingCount",
        "GetBandwidthSharing", "RemoveBandwidthSharing", "AddBandwidthSharing", "CreateNewBandwidthSharing", "GetStreamPrioritization", "SetStreamPrioritization",
        "RemoveStreamPrioritization", "CreateNewStreamPrioritization", "GetExpectedPacketCount"};
#define COUNT(x) (sizeof x / sizeof *x)
    if (!a[2]) return E_POINTER_;
    static uint32_t vt[FACES]; static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER; pthread_mutex_lock(&once);
    if (!vt[F_READER]) {
        vt[F_ADVANCED] = com_vtable("IWMReaderAdvanced", ADVANCED, COUNT(ADVANCED)); vt[F_HEADER] = com_vtable("IWMHeaderInfo", HEADER, COUNT(HEADER));
        vt[F_PROFILE] = com_vtable("IWMProfile", PROFILE, COUNT(PROFILE)); vt[F_READER] = com_vtable("IWMReader", READER, COUNT(READER));
    }
    pthread_mutex_unlock(&once);
    reader *r = (reader *)calloc(1, sizeof *r); pthread_mutex_init(&r->m, 0); pthread_cond_init(&r->c, 0); r->refs = 1;
    uint32_t *f = lo_alloc(16 * FACES, 1); r->faces = A32(f); for (int k = 0; k < FACES; k++) { f[4 * k] = vt[k]; memcpy(f + 4 * k + 2, &r, sizeof r); }
    pthread_t t; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED); pthread_attr_setstacksize(&at, 1 << 20);
    pthread_attr_set_qos_class_np(&at, QOS_CLASS_USER_INITIATED, 0); int bad = pthread_create(&t, &at, reader_main, r); pthread_attr_destroy(&at);
    if (bad) { PUTOBJ(a[2], 0); return E_FAIL_; }
    PUTOBJ(a[2], face(r, F_READER)); return 0;
}
