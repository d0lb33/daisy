/* A tiny 64-bit Windows Direct3D 11 program: creates a device, compiles one HLSL pixel shader with D3DCompile,
   creates it, and binds it so the Mac shader helper is asked to rewrite its bytecode. */
typedef unsigned int UINT;
typedef int HRESULT;
typedef unsigned long long SIZE_T;
typedef struct { void **vt; } COM;
__declspec(dllimport) HRESULT __stdcall D3D11CreateDevice(void *, int, void *, UINT, const void *, UINT, UINT, void **, UINT *, void **);
__declspec(dllimport) HRESULT __stdcall D3DCompile(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, void **, void **);
__declspec(dllimport) int __cdecl printf(const char *, ...);
__declspec(dllimport) int __cdecl fflush(void *);

int main(void) {
    void *dev = 0, *ctx = 0; UINT level = 0;
    HRESULT hr = D3D11CreateDevice(0, 2, 0, 0, 0, 0, 7, &dev, &level, &ctx);
    printf("helper: device %08x\n", (unsigned)hr); fflush(0);
    if (hr || !dev || !ctx) return 1;
    static const char source[] = "float4 main() : SV_Target { return float4(0.25, 0.5, 0.75, 1.0); }";
    void *code = 0, *err = 0;
    hr = D3DCompile(source, sizeof source - 1, "helper.hlsl", 0, 0, "main", "ps_5_0", 0, 0, &code, &err);
    printf("helper: compile %08x\n", (unsigned)hr); fflush(0);
    if (hr || !code) return 2;
    COM *blob = code; void *bytes = ((void *(__stdcall *)(COM *))blob->vt[3])(blob);
    SIZE_T size = ((SIZE_T (__stdcall *)(COM *))blob->vt[4])(blob);
    printf("helper: bytecode %llu\n", size); fflush(0);
    if (!bytes || !size) return 3;
    COM *ps = 0;
    hr = ((HRESULT (__stdcall *)(void *, const void *, SIZE_T, void *, void **))((COM *)dev)->vt[15])(dev, bytes, size, 0, (void **)&ps);
    printf("helper: pixel shader %08x\n", (unsigned)hr); fflush(0);
    if (hr || !ps) return 4;
    ((void (__stdcall *)(void *, void *, void **, UINT))((COM *)ctx)->vt[9])(ctx, ps, 0, 0);
    printf("helper: done\n"); fflush(0);
    return 0;
}
