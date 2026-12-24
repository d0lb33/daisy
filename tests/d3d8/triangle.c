/* SDK-free PE32 test of a guest Direct3D 8 implementation backed by DAISY's Direct3D 9.
   Use a lockable back buffer to verify Metal's output before presentation. */
typedef unsigned int U;
typedef void *Ptr;
#define IMPORT __declspec(dllimport)
typedef int (__stdcall *Proc)(Ptr, U, U, int);
typedef struct { U style; Proc proc; int cls_extra, wnd_extra; Ptr inst, icon, cursor, bg; const char *menu, *name; } Class;
typedef struct { U width, height, format, count, samples, swap; Ptr window; U windowed, depth, depthfmt, flags, refresh, interval; } Params;
typedef struct { float x, y, z, rhw; U color; } Vertex;
typedef struct { int pitch; U *bits; } Lock;
IMPORT int __stdcall DefWindowProcA(Ptr, U, U, int);
IMPORT unsigned short __stdcall RegisterClassA(const Class *);
IMPORT Ptr __stdcall CreateWindowExA(U, const char *, const char *, U, int, int, int, int, Ptr, Ptr, Ptr, Ptr);
IMPORT Ptr __stdcall GetModuleHandleA(const char *);
IMPORT void __stdcall ExitProcess(U);
IMPORT Ptr __stdcall Direct3DCreate8(U);
int printf(const char *, ...);
int _fltused = 0x9875;
#define METHOD(obj, slot, ...) ((int (__stdcall *)(Ptr, ##__VA_ARGS__))(*(Ptr **)(obj))[slot])
#define CHECK(expr) do { int hr = (expr); if (hr < 0) { printf("failure line %d hr %08x\n", __LINE__, hr); return 1; } } while (0)

static int __stdcall window_proc(Ptr w, U msg, U wp, int lp) { return DefWindowProcA(w, msg, wp, lp); }

/* Some D3D8 engines use the device as storage for shader lighting. Check
   the actual bridge and device methods, including an index beyond the
   simultaneous hardware light count. */
static int lights(Ptr dev) {
    static U input[26] = { [0] = 3, [1] = 0x3f800000, [3] = 0x3f000000,
                           [16] = 0xbf800000, [25] = 0x3e800000 };
    U output[26], enabled = 0, block = 0;
    CHECK(METHOD(dev, 44, U,Ptr)(dev, 17, input));
    CHECK(METHOD(dev, 47, U,Ptr)(dev, 17, &enabled));
    if (enabled) return 2;
    CHECK(METHOD(dev, 46, U,U)(dev, 17, 1));
    CHECK(METHOD(dev, 46, U,U)(dev, 3, 1));
    CHECK(METHOD(dev, 45, U,Ptr)(dev, 3, output));
    if (output[0] != 3 || output[1] != 0x3f800000 || output[18] != 0x3f800000) return 3;
    CHECK(METHOD(dev, 57, U,Ptr)(dev, 1, &block)); /* D3DSBT_ALL */
    CHECK(METHOD(dev, 46, U,U)(dev, 17, 0));
    CHECK(METHOD(dev, 44, U,Ptr)(dev, 17, output));
    CHECK(METHOD(dev, 54, U)(dev, block));
    CHECK(METHOD(dev, 56, U)(dev, block));
    CHECK(METHOD(dev, 47, U,Ptr)(dev, 17, &enabled));
    if (!enabled) return 4;
    CHECK(METHOD(dev, 45, U,Ptr)(dev, 17, output));
    for (U i = 0; i < 26; i++) if (input[i] != output[i]) return 5;
    /* Recording just the enable flag must not overwrite changed properties. */
    CHECK(METHOD(dev, 52)(dev)); /* BeginStateBlock */
    CHECK(METHOD(dev, 46, U,U)(dev, 17, 0));
    CHECK(METHOD(dev, 53, Ptr)(dev, &block));
    CHECK(METHOD(dev, 47, U,Ptr)(dev, 17, &enabled));
    if (!enabled) return 6;
    input[1] = 0x3e800000;
    CHECK(METHOD(dev, 44, U,Ptr)(dev, 17, input));
    CHECK(METHOD(dev, 54, U)(dev, block));
    CHECK(METHOD(dev, 56, U)(dev, block));
    CHECK(METHOD(dev, 47, U,Ptr)(dev, 17, &enabled));
    CHECK(METHOD(dev, 45, U,Ptr)(dev, 17, output));
    if (enabled || output[1] != input[1]) return 7;
    CHECK(METHOD(dev, 46, U,U)(dev, 3, 0));
    printf("D3D8 light readback and state block OK\n");
    return 0;
}

static int test(void) {
    Ptr inst = GetModuleHandleA(0);
    Class c = {3, window_proc, 0, 0, inst, 0, 0, 0, 0, "d8probe"};
    if (!RegisterClassA(&c)) return 1;
    Ptr w = CreateWindowExA(0, c.name, "DAISY D3D8", 0x10cf0000, 100, 100, 320, 240, 0, 0, inst, 0);
    if (!w) return 2;
    Ptr api = Direct3DCreate8(220), dev = 0, surface = 0;
    if (!api || METHOD(api, 4)(api) < 1) return 3;
    Params pp = {128, 128, 22, 1, 0, 1, w, 1, 0, 0, 1, 0, 0};
    CHECK(METHOD(api, 15, U,U,Ptr,U,Params *,Ptr *)(api, 0, 1, w, 0x20, &pp, &dev));
    int failure = lights(dev);
    if (failure) { printf("light test failed %d\n", failure); return 10 + failure; }
    CHECK(METHOD(dev, 50, U,U)(dev, 137, 0)); /* lighting off */
    CHECK(METHOD(dev, 50, U,U)(dev, 22, 1));  /* cull none */
    CHECK(METHOD(dev, 36, U,Ptr,U,U,float,U)(dev, 0, 0, 1, 0xff204080, 1.0f, 0));
    CHECK(METHOD(dev, 34)(dev)); /* BeginScene */
    Vertex v[] = {{16,16,.5f,1,0xffff8000}, {112,16,.5f,1,0xffff8000}, {64,112,.5f,1,0xffff8000}};
    CHECK(METHOD(dev, 76, U)(dev, 0x44)); /* SetVertexShader with XYZRHW | DIFFUSE */
    CHECK(METHOD(dev, 72, U,U,Ptr,U)(dev, 4, 1, v, sizeof *v));
    CHECK(METHOD(dev, 35)(dev)); /* EndScene */
    CHECK(METHOD(dev, 16, U,U,Ptr *)(dev, 0, 0, &surface));
    Lock lock = {0};
    CHECK(METHOD(surface, 9, Lock *,Ptr,U)(surface, &lock, 0, 0x10));
    if (!lock.bits || lock.pitch < 512) return 4;
    U center = lock.bits[64 * (lock.pitch / 4) + 64] & 0xffffff;
    U corner = lock.bits[0] & 0xffffff;
    CHECK(METHOD(surface, 10)(surface));
    CHECK(METHOD(dev, 15, Ptr,Ptr,Ptr,Ptr)(dev, 0, 0, 0, 0));
    METHOD(surface, 2)(surface);
    METHOD(dev, 2)(dev);
    METHOD(api, 2)(api);
    printf("D3D8 center %06x corner %06x\n", center, corner);
    return center != 0xff8000 || corner != 0x204080;
}
void mainCRTStartup(void) { ExitProcess(test()); }
