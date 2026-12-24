/* Core Audio's output queue as the mixers use it (runtime/dsound.c, runtime/xaudio32.c), on the browser's audio: web_host.c */
#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef int OSStatus; typedef struct AudioQueue *AudioQueueRef;
typedef struct { uint32_t mAudioDataByteSize; void *mAudioData, *mUserData; } AudioQueueBuffer, *AudioQueueBufferRef;
typedef struct { double mSampleRate; uint32_t mFormatID, mFormatFlags, mBytesPerPacket, mFramesPerPacket, mBytesPerFrame, mChannelsPerFrame, mBitsPerChannel, mReserved; } AudioStreamBasicDescription;
#define kAudioFormatLinearPCM 1
#define kAudioFormatFlagIsFloat 1
#define kAudioFormatFlagIsPacked 8
#define kAudioFormatFlagIsSignedInteger 4
typedef void (*AudioQueueOutputCallback)(void *, AudioQueueRef, AudioQueueBufferRef);
OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *f, AudioQueueOutputCallback cb, void *ud, void *loop, void *mode, uint32_t flags, AudioQueueRef *out);
OSStatus AudioQueueAllocateBuffer(AudioQueueRef q, uint32_t n, AudioQueueBufferRef *b);
OSStatus AudioQueueEnqueueBuffer(AudioQueueRef q, AudioQueueBufferRef b, uint32_t n, const void *d);
OSStatus AudioQueueStart(AudioQueueRef q, const void *t);
OSStatus AudioQueueStop(AudioQueueRef q, bool now);
/* used by the 64-bit runtime only (w64/game.m, w64/sys.m); there is no sound in */
typedef uint32_t UInt32; typedef struct { int none; } AudioStreamPacketDescription; typedef struct { double mSampleTime; uint32_t mFlags; } AudioTimeStamp;
#define kAudioTimeStampSampleTimeValid 1
typedef void (*AudioQueueInputCallback)(void *, AudioQueueRef, AudioQueueBufferRef, const AudioTimeStamp *, UInt32, const AudioStreamPacketDescription *);
static inline OSStatus AudioQueueNewInput(const AudioStreamBasicDescription *f, AudioQueueInputCallback cb, void *ud, void *loop, void *mode, uint32_t flags, AudioQueueRef *out) { (void)f; (void)cb; (void)ud; (void)loop; (void)mode; (void)flags; (void)out; return -1; }
OSStatus AudioQueueFreeBuffer(AudioQueueRef q, AudioQueueBufferRef b);
OSStatus AudioQueuePause(AudioQueueRef q);
OSStatus AudioQueueReset(AudioQueueRef q);
OSStatus AudioQueueDispose(AudioQueueRef q, bool now);
OSStatus AudioQueueGetCurrentTime(AudioQueueRef q, void *line, AudioTimeStamp *t, void *gap);
