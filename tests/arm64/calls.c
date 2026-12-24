/* Calls that never return and returns nothing called for, by the million: the arm64 path makes each call of the program a
   call of the processor (runtime/arm64/pinned.h) and must neither run out of stack nor lose its way. 32 and 64-bit.
   It prints: left 2000000 made 2000000 down 10100000 deep 72006000, slots 1 2, odd 2, deep 72006000 */
int printf(const char *, ...);
__declspec(dllimport) unsigned long __stdcall GetTickCount(void);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) unsigned long __stdcall TlsAlloc(void);
__declspec(dllimport) void *__stdcall TlsGetValue(unsigned long);
__declspec(dllimport) int __stdcall TlsSetValue(unsigned long, void *);
__declspec(dllimport) void *__stdcall CreateThread(void *, __SIZE_TYPE__, unsigned long(__stdcall *)(void *), void *, unsigned long, unsigned long *);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
__declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);
__declspec(dllimport) void __stdcall RaiseException(unsigned long, unsigned long, unsigned long, const __UINTPTR_TYPE__ *);
#ifdef __x86_64__
#define A "%%rax"
#define SP "%%rsp"
#define W "8"
#define AT(l, r) "leaq " l "(%%rip), " r "\n"
#else
#define A "%%eax"
#define SP "%%esp"
#define W "4"
#define AT(l, r) "movl $" l ", " r "\n"
#endif
static unsigned left(unsigned n) {      /* every call is left by a jump */
    unsigned k = 0;
    __asm__ volatile(AT("3f", A) "1: call 2f\n int3\n2: add $" W ", " SP "\n jmp *" A "\n3: inc %0\n cmp %1, %0\n jb 1b\n" : "+r"(k) : "r"(n) : "eax", "memory", "cc");
    return k;
}
static unsigned made(unsigned n) {      /* every return goes to an address that was put there */
    unsigned k = 0;
    __asm__ volatile("1:\n" AT("2f", A) "push " A "\n ret\n int3\n2: inc %0\n cmp %1, %0\n jb 1b\n" : "+r"(k) : "r"(n) : "eax", "memory", "cc");
    return k;
}
static int down(int n) { volatile int a[4]; a[n & 3] = n; return n ? down(n - 1) + a[n & 3] : 0; }
static unsigned long slot;              /* a slot this thread never set, asked for by a function the first thread has called already */
static unsigned long __stdcall other(void *p) { *(int *)p = TlsGetValue(slot) == 0; TlsSetValue(slot, p); *(int *)p += TlsGetValue(slot) == p; return 0; }
static unsigned long __stdcall deep(void *p) { *(int *)p = down(12000); return 0; }      /* nearly all of the stack Windows gives a thread */
#ifdef __x86_64__
/* a fiber the first thread made and another one runs: what it asks about its thread is answered by the one it runs on */
__declspec(dllimport) void *ConvertThreadToFiber(void *);
__declspec(dllimport) void *CreateFiber(__SIZE_TYPE__, void (*)(void *), void *);
__declspec(dllimport) void SwitchToFiber(void *);
static void *fiber, *back; static unsigned long ids[2];
static void job(void *p) { (void)GetCurrentThreadId(); ids[1] = GetCurrentThreadId(); TlsSetValue(slot, &ids); *(int *)p = TlsGetValue(slot) == &ids; SwitchToFiber(back); }
static unsigned long odd(void *p) { ids[0] = GetCurrentThreadId(); back = ConvertThreadToFiber(0); SwitchToFiber(fiber); *(int *)p += ids[0] == ids[1]; return 0; }
static void before(void *p) { ConvertThreadToFiber(0); fiber = CreateFiber(0, job, p); }
#else
/* an exception caught in a thread's first function, which then returns with no call to Windows between */
__attribute__((naked)) static unsigned long __stdcall odd(void *p) {
    __asm__("pushl 4(%esp)\n pushl $1f\n pushl %fs:0\n movl %esp, %fs:0\n pushl $0\n pushl $0\n pushl $0\n pushl $0xe0000001\n calll _RaiseException@16\n int3\n"
            "1: movl 8(%esp), %esp\n popl %fs:0\n popl %eax\n popl %eax\n movl $2, (%eax)\n retl $4\n");
}
static void before(void *p) { (void)p; (void)RaiseException; }
#endif
void mainCRTStartup(void) {
    unsigned a = 0, b = 0, c = 0;
    for (int i = 0; i < 2000; i++) { a += left(1000); (void)GetTickCount(); b += made(1000); c += down(100); }
    printf("left %u made %u down %u deep %d\n", a, b, c, down(12000));
    int ok = 0; slot = TlsAlloc(); TlsSetValue(slot, &ok); int mine = TlsGetValue(slot) == &ok;
    WaitForSingleObject(CreateThread(0, 0, other, &ok, 0, 0), 5000);
    printf("slots %d %d\n", mine, ok);
    before(&ok); ok = 0; WaitForSingleObject(CreateThread(0, 0, odd, &ok, 0, 0), 5000); printf("odd %d\n", ok);
    ok = 0; WaitForSingleObject(CreateThread(0, 0, deep, &ok, 0, 0), 5000); printf("deep %d\n", ok);
    ExitProcess(0);
}
