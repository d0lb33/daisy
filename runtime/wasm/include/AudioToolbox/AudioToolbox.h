/* Core Audio's output queue as the mixers use it (runtime/dsound.c, runtime/xaudio32.c), on the browser's audio: web_host.c */
#pragma once
#include <stdint.h>
#include <stdbool.h>
typedef int OSStatus; typedef struct AudioQueue *AudioQueueRef;
typedef struct { uint32_t mAudioDataByteSize; void *mAudioData; } AudioQueueBuffer, *AudioQueueBufferRef;
typedef struct { double mSampleRate; uint32_t mFormatID, mFormatFlags, mBytesPerPacket, mFramesPerPacket, mBytesPerFrame, mChannelsPerFrame, mBitsPerChannel, mReserved; } AudioStreamBasicDescription;
#define kAudioFormatLinearPCM 1
#define kAudioFormatFlagIsFloat 1
#define kAudioFormatFlagIsPacked 8
typedef void (*AudioQueueOutputCallback)(void *, AudioQueueRef, AudioQueueBufferRef);
OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *f, AudioQueueOutputCallback cb, void *ud, void *loop, void *mode, uint32_t flags, AudioQueueRef *out);
OSStatus AudioQueueAllocateBuffer(AudioQueueRef q, uint32_t n, AudioQueueBufferRef *b);
OSStatus AudioQueueEnqueueBuffer(AudioQueueRef q, AudioQueueBufferRef b, uint32_t n, const void *d);
OSStatus AudioQueueStart(AudioQueueRef q, const void *t);
OSStatus AudioQueueStop(AudioQueueRef q, bool now);
