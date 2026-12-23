/* PE32 static TLS without a CRT. Both images own TLS. The EXE uses slot 0
   directly, and the imported DLL checks that slot during process attach. */
typedef unsigned U;
static U index = ~0u;
#ifdef LIB
static U initial = 29;
#else
static U initial = 17;
#endif
const struct { U *start, *end, *slot, *callbacks; U zero, flags; }
_tls_used = {&initial, &initial + 1, &index, 0, 0, 0};
static U **slots(void) {
    U **v;
    __asm__("movl %%fs:0x2c, %0" : "=r"(v));
    return v;
}
#ifdef LIB
static U attached;
int __stdcall entry(void *base, U why, void *reserved) {
    if (why == 1) attached = index == 1 && *slots()[0] == 17 && *slots()[index] == 29;
    return 1;
}
__declspec(dllexport) U check(void) { return attached; }
#else
__declspec(dllimport) U check(void);
U entry(void) { return (index == 0 && *slots()[0] == 17 && check()) ? 123 : 42; }
#endif
