/* waveOut for 32-bit programs, on Core Audio: the sound output of the Miles and Bink libraries and of older programs.
 * Every open device has an output queue at the program's own rate, which pulls samples from the headers the program
 * wrote. A header is done when its last sample has been taken. The program hears of it as it asked to: in a callback
 * function, which runs on the queue's thread with a Windows thread block, by an event or by a message, and always in the
 * header's flags. Mono and stereo, 8 to 32 bits or float: other formats are refused, as by a stereo card.
 */
#include "pe2.h"
#include <AudioToolbox/AudioToolbox.h>
#include "Background.h"
#include <mach/mach.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { waveBase = 0x62000, waveDevices = 16, waveBuffers = 3 };
enum { okay = 0, badDevice = 2, badHandle = 5, noMemory = 7, badParam = 11, badFormat = 32, stillPlaying = 33, unprepared = 34 };
enum { hdrDone = 1, hdrPrepared = 2, hdrBegin = 4, hdrEnd = 8, hdrQueued = 16 };
enum { womOpen = 0x3bb, womClose = 0x3bc, womDone = 0x3bd };

typedef struct { uint32_t data, length, recorded, user, flags, loops, next, reserved; } WaveHeader;
_Static_assert(sizeof(WaveHeader) == 32, "WAVEHDR x86 size");

typedef struct {
    pthread_mutex_t lock;
    int open, paused, floating;
    AudioQueueRef queue;
    uint32_t rate, channels, bits, frames, callback, instance, how, volume;
    uint32_t *headers, count, room, at, offset;      /* headers in order; at: the one that plays, after others only in a loop */
    uint32_t loops; int looping;
    uint64_t played;                                 /* frames taken since the last reset */
} WaveOut;
static WaveOut g_wave[waveDevices] = {[0 ... waveDevices - 1] = {.lock = PTHREAD_MUTEX_INITIALIZER}};
static pthread_mutex_t g_opening = PTHREAD_MUTEX_INITIALIZER;
extern uint64_t pe2_set_event_native(gp h);

static WaveOut *wave(uint32_t handle) {
    uint32_t i = handle - waveBase;
    return i < waveDevices && g_wave[i].open ? &g_wave[i] : NULL;
}
static uint32_t handle_of(const WaveOut *w) { return waveBase + (uint32_t)(w - g_wave); }

/* Tell the program, with the device unlocked: it may write the next header from its callback. */
static void tell(uint32_t handle, uint32_t how, uint32_t to, uint32_t instance, uint32_t message, uint32_t header) {
    if (!to) return;
    uint32_t args[5] = {handle, message, instance, header, 0};
    if (how == 3) {
        if (!pe2_teb) { pe2_teb = pe2_new_teb(1u << 20); *teb32(TEB_TID) = (uint32_t)pthread_mach_thread_np(pthread_self()); pe2_thread_attach(1); }
        pe2_callback(to, args, 5);
    } else if (how == 5) pe2_set_event_native(to);
    else if (how == 1 || how == 2) {
        uint32_t post[4] = {to, message, handle, header};
        pe2_fn fn = pe2_native_fn("user32.dll", how == 1 ? "PostMessageA" : "PostThreadMessageA");
        if (fn) fn(post);
    }
}

static float sample(const WaveOut *w, const uint8_t *p) {
    switch (w->bits) {
    case 8: return (p[0] - 128) / 128.0f;
    case 16: { int16_t v; memcpy(&v, p, 2); return v / 32768.0f; }
    case 24: return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) / 2147483648.0f;
    default: { if (w->floating) { float f; memcpy(&f, p, 4); return f; } int32_t v; memcpy(&v, p, 4); return v / 2147483648.0f; }
    }
}
/* The header that plays has ended. Moves on and puts those the program gets back in done; returns how many. */
static uint32_t advance(WaveOut *w, uint32_t *done) {
    WaveHeader *h = P(w->headers[w->at]);
    w->offset = 0;
    if (!w->looping && h->flags & hdrBegin && h->loops > 1) { w->looping = 1; w->loops = h->loops; }
    if (w->looping) {
        if (!(h->flags & hdrEnd)) {
            if (w->at + 1 < w->count) { w->at++; return 0; }
        } else if (--w->loops) { w->at = 0; return 0; }
    }
    uint32_t n = w->at + 1;
    memcpy(done, w->headers, n * sizeof *done);
    memmove(w->headers, w->headers + n, (w->count - n) * sizeof *done);
    w->count -= n; w->at = 0; w->looping = 0;
    return n;
}
static void finish(uint32_t header) {
    WaveHeader *h = P(header);
    __atomic_store_n(&h->flags, (h->flags & ~hdrQueued) | hdrDone, __ATOMIC_RELEASE);
}

static void pull(void *context, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    WaveOut *w = context;
    float *out = buffer->mAudioData;
    uint32_t i = 0, ndone = 0, *done = NULL;
    pthread_mutex_lock(&w->lock);
    uint32_t frames = w->frames, step = w->channels * w->bits / 8;
    float left = (w->volume & 0xffff) / 65535.0f, right = (w->volume >> 16) / 65535.0f;
    if (w->count) done = malloc(w->count * sizeof *done);
    while (done && !w->paused && w->count && i < frames) {
        WaveHeader *h = P(w->headers[w->at]);
        const uint8_t *p = (const uint8_t *)P(h->data) + w->offset;
        for (; i < frames && w->offset + step <= h->length; i++, p += step, w->offset += step) {
            float l = sample(w, p), r = w->channels > 1 ? sample(w, p + w->bits / 8) : l;
            out[2 * i] = l * left; out[2 * i + 1] = r * right;
            w->played++;
        }
        if (w->offset + step <= h->length) break;
        if (!h->length) h->flags &= ~(uint32_t)(hdrBegin | hdrEnd);      /* nothing to repeat */
        ndone += advance(w, done + ndone);
    }
    static int said;
    for (uint32_t k = 0; !said && k < 2 * i; k++) if (out[k] > 0.002f || out[k] < -0.002f) { said = 1; fprintf(stderr, "waveOut: first sound played\n"); }
    uint32_t how = w->how, to = w->callback, instance = w->instance;
    pthread_mutex_unlock(&w->lock);
    memset(out + 2 * i, 0, (frames - i) * 2 * sizeof *out);
    buffer->mAudioDataByteSize = frames * 2 * sizeof *out;
    AudioQueueEnqueueBuffer(queue, buffer, 0, NULL);
    for (uint32_t k = 0; k < ndone; k++) { finish(done[k]); tell(handle_of(w), how, to, instance, womDone, done[k]); }
    free(done);
}

NATIVE(winmm, waveOutOpen, 6) {      /* handle, device, format, callback, instance, flags */
    if (a[1] && a[1] != 0xffffffffu) return badDevice;
    if (!a[2]) return badParam;
    const uint8_t *f = P(a[2]);
    uint16_t tag, channels, bits; uint32_t rate;
    memcpy(&tag, f, 2); memcpy(&channels, f + 2, 2); memcpy(&rate, f + 4, 4); memcpy(&bits, f + 14, 2);
    if (tag == 0xfffe) memcpy(&tag, f + 24, 2);
    if (channels < 1 || channels > 2 || rate < 1000 || rate > 192000 ||
        !(tag == 1 ? bits == 8 || bits == 16 || bits == 24 || bits == 32 : tag == 3 && bits == 32)) return badFormat;
    if (a[5] & 1) return okay;       /* WAVE_FORMAT_QUERY */
    if (!a[0]) return badParam;
    pthread_mutex_lock(&g_opening);
    WaveOut *w = NULL;
    for (int i = 0; i < waveDevices && !w; i++) if (!g_wave[i].open) w = &g_wave[i];
    AudioStreamBasicDescription d = {.mSampleRate = rate, .mFormatID = kAudioFormatLinearPCM, .mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
        .mChannelsPerFrame = 2, .mBitsPerChannel = 32, .mBytesPerFrame = 8, .mFramesPerPacket = 1, .mBytesPerPacket = 8};
    AudioQueueRef queue = NULL;
    OSStatus st = w ? AudioQueueNewOutput(&d, pull, w, NULL, NULL, 0, &queue) : 0;
    if (!w || st) {
        pthread_mutex_unlock(&g_opening);
        fprintf(stderr, "waveOut: %s %d\n", w ? "Core Audio gives no output" : "too many devices are open", (int)st);
        return noMemory;
    }
    pthread_mutex_lock(&w->lock);
    w->queue = queue; w->rate = rate; w->channels = channels; w->bits = bits; w->floating = tag == 3;
    w->frames = rate / 100; w->callback = a[3]; w->instance = a[4]; w->how = a[5] >> 16 & 7; w->volume = 0xffffffffu;
    w->count = w->at = w->offset = 0; w->looping = w->paused = 0; w->played = 0; w->open = 1;
    pthread_mutex_unlock(&w->lock);
    pthread_mutex_unlock(&g_opening);
    *(uint32_t *)P(a[0]) = handle_of(w);
    tell(handle_of(w), w->how, w->callback, w->instance, womOpen, 0);
    for (int i = 0; i < waveBuffers; i++) {
        AudioQueueBufferRef b;
        if (AudioQueueAllocateBuffer(queue, w->frames * 8, &b)) break;
        memset(b->mAudioData, 0, w->frames * 8); b->mAudioDataByteSize = w->frames * 8;
        AudioQueueEnqueueBuffer(queue, b, 0, NULL);
    }
    st = AudioQueueStart(queue, NULL);
    fprintf(stderr, "waveOut: %u Hz, %u channels, %u bits: Core Audio output %s\n", rate, channels, bits, st ? "failed to start" : "running");
    return okay;
}
NATIVE(winmm, waveOutPrepareHeader, 3) {
    if (!wave(a[0])) return badHandle;
    if (!a[1] || a[2] < sizeof(WaveHeader)) return badParam;
    ((WaveHeader *)P(a[1]))->flags |= hdrPrepared;
    return okay;
}
NATIVE(winmm, waveOutUnprepareHeader, 3) {
    if (!wave(a[0])) return badHandle;
    if (!a[1]) return badParam;
    WaveHeader *h = P(a[1]);
    if (h->flags & hdrQueued) return stillPlaying;
    h->flags &= ~(uint32_t)hdrPrepared;
    return okay;
}
NATIVE(winmm, waveOutWrite, 3) {
    WaveOut *w = wave(a[0]);
    if (!w) return badHandle;
    if (!a[1] || a[2] < sizeof(WaveHeader)) return badParam;
    WaveHeader *h = P(a[1]);
    if (!(h->flags & hdrPrepared)) return unprepared;
    if (h->flags & hdrQueued) return stillPlaying;
    pthread_mutex_lock(&w->lock);
    if (w->count == w->room) {
        uint32_t room = w->room ? 2 * w->room : 32, *more = realloc(w->headers, room * sizeof *more);
        if (!more) { pthread_mutex_unlock(&w->lock); return noMemory; }
        w->headers = more; w->room = room;
    }
    h->flags = (h->flags & ~(uint32_t)hdrDone) | hdrQueued;
    w->headers[w->count++] = a[1];
    pthread_mutex_unlock(&w->lock);
    return okay;
}
NATIVE(winmm, waveOutReset, 1) {     /* the program gets all its headers back at once */
    WaveOut *w = wave(a[0]);
    if (!w) return badHandle;
    pthread_mutex_lock(&w->lock);
    uint32_t n = w->count, *all = w->headers;
    w->headers = NULL; w->room = w->count = w->at = w->offset = 0; w->looping = w->paused = 0; w->played = 0;
    pthread_mutex_unlock(&w->lock);
    for (uint32_t i = 0; i < n; i++) { finish(all[i]); tell(a[0], w->how, w->callback, w->instance, womDone, all[i]); }
    free(all);
    return okay;
}
NATIVE(winmm, waveOutClose, 1) {
    WaveOut *w = wave(a[0]);
    if (!w) return badHandle;
    pthread_mutex_lock(&w->lock);
    uint32_t left = w->count;
    AudioQueueRef queue = w->queue;
    if (!left) w->queue = NULL;
    pthread_mutex_unlock(&w->lock);
    if (left) return stillPlaying;
    if (!queue) return badHandle;    /* another thread closes it */
    AudioQueueDispose(queue, true);
    uint32_t how = w->how, to = w->callback, instance = w->instance;
    pthread_mutex_lock(&g_opening);
    w->open = 0;
    pthread_mutex_unlock(&g_opening);
    tell(a[0], how, to, instance, womClose, 0);
    return okay;
}
static uint32_t set_paused(uint32_t handle, int paused) {
    WaveOut *w = wave(handle);
    if (!w) return badHandle;
    pthread_mutex_lock(&w->lock); w->paused = paused; pthread_mutex_unlock(&w->lock);
    return okay;
}
NATIVE(winmm, waveOutPause, 1) { return set_paused(a[0], 1); }
NATIVE(winmm, waveOutRestart, 1) { return set_paused(a[0], 0); }
NATIVE(winmm, waveOutBreakLoop, 1) {
    WaveOut *w = wave(a[0]);
    if (!w) return badHandle;
    pthread_mutex_lock(&w->lock); if (w->looping) w->loops = 1; pthread_mutex_unlock(&w->lock);
    return okay;
}
NATIVE(winmm, waveOutGetPosition, 3) {       /* MMTIME: the kind asked for, then the value */
    WaveOut *w = wave(a[0]);
    if (!w) return badHandle;
    if (!a[1] || a[2] < 8) return badParam;
    uint32_t *t = P(a[1]);
    pthread_mutex_lock(&w->lock);
    if (t[0] == 1) t[1] = (uint32_t)(w->played * 1000 / w->rate);
    else if (t[0] == 2) t[1] = (uint32_t)w->played;
    else { t[0] = 4; t[1] = (uint32_t)(w->played * w->channels * w->bits / 8); }
    pthread_mutex_unlock(&w->lock);
    return okay;
}
/* The device number stands for the handle too; before a device is open there is no volume to keep. */
NATIVE(winmm, waveOutSetVolume, 2) { WaveOut *w = wave(a[0]); if (w) w->volume = a[1]; return w || !a[0] || a[0] == 0xffffffffu ? okay : badHandle; }
NATIVE(winmm, waveOutGetVolume, 2) { if (!a[1]) return badParam; WaveOut *w = wave(a[0]); *(uint32_t *)P(a[1]) = w ? w->volume : 0xffffffffu; return okay; }
NATIVE(winmm, waveOutGetID, 2) { if (!wave(a[0])) return badHandle; if (!a[1]) return badParam; *(uint32_t *)P(a[1]) = 0; return okay; }
NATIVE(winmm, waveOutGetNumDevs, 0) { return 1; }
static uint32_t caps(uint32_t device, uint32_t to, uint32_t size, uint32_t wide) {
    static const char name[] = "Speakers";
    uint8_t c[84] = {0};
    uint32_t version = 0x0a00, formats = 0xfff, support = 0x0c, at = 8 + 32 * wide;     /* 11 to 44 kHz; volume for each side */
    uint16_t channels = 2;
    if (device && device != 0xffffffffu && !wave(device)) return badDevice;
    if (!to) return badParam;
    memcpy(c + 4, &version, 4);
    for (uint32_t i = 0; i < sizeof name; i++) c[8 + i * wide] = (uint8_t)name[i];
    memcpy(c + at, &formats, 4); memcpy(c + at + 4, &channels, 2); memcpy(c + at + 8, &support, 4);
    if (size > at + 12) size = at + 12;
    memcpy(P(to), c, size);
    return okay;
}
NATIVE(winmm, waveOutGetDevCapsA, 3) { return caps(a[0], a[1], a[2], 1); }
NATIVE(winmm, waveOutGetDevCapsW, 3) { return caps(a[0], a[1], a[2], 2); }
