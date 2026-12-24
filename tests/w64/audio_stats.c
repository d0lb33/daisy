/* No output device needed. Exercise silent flags, variable packet sizes,
   repeated writes and a repeat straddling a diagnostic interval. */
#include "audio_stats.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
    w64_audio_stats s = {0};
    const uint8_t a[] = {1,2,3,4}, b[] = {1,2,3,5};
    const uint8_t zero[] = {0,0,0,0}, bias[] = {128,128};
    w64_audio_write_stats(&s, NULL, 12, 2, 0, 1);
    w64_audio_write_stats(&s, zero, 2, 2, 0, 0);
    w64_audio_write_stats(&s, bias, 2, 1, 128, 0);
    assert(s.silent_frames == 16 && s.repeated_frames == 0);
    w64_audio_write_stats(&s, a, 2, 2, 0, 0);
    w64_audio_write_stats(&s, b, 2, 2, 0, 0);
    w64_audio_write_stats(&s, b, 1, 2, 0, 0);
    w64_audio_write_stats(&s, b, 2, 2, 0, 0);
    assert(s.repeated_frames == 0 && s.submitted == 23);
    s.silent_frames = s.repeated_frames = 0;
    w64_audio_write_stats(&s, b, 2, 2, 0, 0);
    assert(s.repeated_frames == 2);
    w64_audio_write_stats(&s, NULL, 1, 2, 0, 1);
    w64_audio_write_stats(&s, b, 2, 2, 0, 0);
    assert(s.repeated_frames == 2 && s.silent_frames == 1);
    puts("PASS: WASAPI producer diagnostics");
}
