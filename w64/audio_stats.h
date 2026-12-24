#pragma once
#include <stdint.h>
#include <stddef.h>

/* Producer-side diagnostics. Keep a rolling checksum, never PCM. Adjacent
   identical non-silent writes are a clue, not proof of an audible glitch. */
typedef struct {
    uint64_t last, silent_frames, repeated_frames, submitted;
    uint32_t last_frames;
} w64_audio_stats;

static inline void w64_audio_write_stats(w64_audio_stats *s, const uint8_t *data,
        uint32_t frames, size_t stride, uint8_t zero, int silent) {
    if (!frames) return;
    uint64_t tag = UINT64_C(14695981039346656037);
    unsigned changed = 0;
    if (!silent) {
        for (size_t i = 0; i < frames * stride; ++i) {
            changed |= data[i] ^ zero;
            tag = (tag ^ data[i]) * UINT64_C(1099511628211);
        }
    }
    s->submitted += frames;
    if (!changed) {
        s->silent_frames += frames;
        s->last_frames = 0;
        return;
    }
    if (s->last_frames == frames && s->last == tag) s->repeated_frames += frames;
    s->last = tag;
    s->last_frames = frames;
}
