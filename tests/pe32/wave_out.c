/* waveOut as Miles and Bink use it: a silent device plays headers in order and gives them back, by function and by event. */
typedef unsigned U;
typedef struct { U data, length, recorded, user, flags, loops, next, reserved; } Header;
#define API(t) __declspec(dllimport) t __stdcall
API(U) waveOutOpen(U *, U, const void *, U, U, U);
API(U) waveOutClose(U);
API(U) waveOutPrepareHeader(U, Header *, U);
API(U) waveOutUnprepareHeader(U, Header *, U);
API(U) waveOutWrite(U, Header *, U);
API(U) waveOutReset(U);
API(U) waveOutPause(U);
API(U) waveOutRestart(U);
API(U) waveOutGetNumDevs(void);
API(U) waveOutGetDevCapsA(U, void *, U);
API(U) waveOutGetPosition(U, U *, U);
API(U) waveOutGetID(U, U *);
API(void) Sleep(U);
API(U) CreateEventA(void *, U, U, const char *);
API(U) WaitForSingleObject(U, U);
API(U) GetTickCount(void);

static const struct { short tag, channels; U rate, bytes; short align, bits, extra; } stereo = {1, 2, 22050, 88200, 4, 16, 0},
    six = {1, 6, 48000, 576000, 12, 16, 0};
static short sound[4410];                 /* 0.1 seconds */
static Header h[4];
static volatile U opened, closed, done, order, again;
static void __stdcall told(U device, U message, U instance, U header, U zero) {
    if (instance != 77) { order = 99; return; }
    if (message == 0x3bb) opened++;
    if (message == 0x3bc) closed++;
    if (message != 0x3bd) return;
    order = order * 10 + (U)((Header *)header - h) + 1;
    done++;
    if (again) { again = 0; if (waveOutWrite(device, (Header *)header, sizeof *h)) order = 98; }   /* from the callback */
}
static int wait(U n) { for (int i = 0; i < 300 && done < n; i++) Sleep(10); return done == n; }
U entry(void) {
    U w = 0, id = 9, caps[13], time[3] = {4, 0, 0};
    if (waveOutGetNumDevs() != 1 || waveOutGetDevCapsA(0xffffffff, caps, 52) || (caps[11] & 0xffff) != 2) return 1;
    if (waveOutOpen(0, 0, &stereo, 0, 0, 1) || waveOutOpen(&w, 0, &six, 0, 0, 0) != 32 || w) return 2;
    if (waveOutOpen(&w, 0xffffffff, &stereo, (U)told, 77, 0x30000) || !w || opened != 1) return 3;
    if (waveOutGetID(w, &id) || id) return 4;
    for (int i = 0; i < 4; i++) { h[i].data = (U)sound; h[i].length = sizeof sound; }
    if (waveOutWrite(w, h, sizeof *h) != 34) return 5;
    for (int i = 0; i < 4; i++) if (waveOutPrepareHeader(w, h + i, sizeof *h)) return 6;
    U from = GetTickCount();
    again = 1;
    for (int i = 0; i < 3; i++) if (waveOutWrite(w, h + i, sizeof *h)) return 7;
    if (waveOutWrite(w, h + 2, sizeof *h) != 33 || waveOutClose(w) != 33) return 8;
    if (!wait(4) || order != 1231) return 9;
    U took = GetTickCount() - from;
    if (took < 250 || took > 1500) return 10;          /* four times 0.1 seconds, less what waits in the device */
    if ((h[0].flags & 0x13) != 3 || waveOutGetPosition(w, time, 12) || time[1] != 4 * sizeof sound) return 11;
    h[3].flags |= 12; h[3].loops = 3; order = 0;       /* one header, three times */
    from = GetTickCount();
    if (waveOutWrite(w, h + 3, sizeof *h) || !wait(5) || order != 4 || GetTickCount() - from < 180) return 12;
    if (waveOutPause(w) || waveOutWrite(w, h, sizeof *h)) return 13;
    Sleep(200);
    if (done != 5 || waveOutRestart(w) || !wait(6)) return 14;
    if (waveOutWrite(w, h, sizeof *h) || waveOutWrite(w, h + 1, sizeof *h) || waveOutReset(w) || done != 8) return 15;
    for (int i = 0; i < 4; i++) if (waveOutUnprepareHeader(w, h + i, sizeof *h)) return 16;
    if (waveOutClose(w) || closed != 1 || waveOutClose(w) != 5) return 17;
    U event = CreateEventA(0, 0, 0, 0);
    if (waveOutOpen(&w, 0, &stereo, event, 0, 0x50000) || WaitForSingleObject(event, 1000)) return 18;
    if (waveOutPrepareHeader(w, h, sizeof *h) || waveOutWrite(w, h, sizeof *h) || WaitForSingleObject(event, 2000) || !(h[0].flags & 1)) return 19;
    if (waveOutClose(w)) return 20;
    return 123;
}
