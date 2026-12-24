/* A thread that waits for another one in a loop may rest; loops that work must not notice (spin.sh). */
typedef unsigned u32; typedef long long i64; typedef void *H;
#define W(r) __declspec(dllimport) r __stdcall
W(int) QueryPerformanceCounter(i64 *); W(void) Sleep(u32); W(H) CreateThread(void *, u32, u32 (__stdcall *)(void *), void *, u32, u32 *);
W(u32) WaitForSingleObject(H, u32); W(int) GetExitCodeThread(H, u32 *);

static i64 now(void) { i64 t; QueryPerformanceCounter(&t); return t; }          /* 10 MHz */
static volatile u32 head, tail, ring[64]; static volatile unsigned char quit; static volatile int flag, ping, pong;
/* a render thread: takes commands from a ring, and looks at a flag while it is empty */
static u32 __stdcall consumer(void *x) {
    u32 sum = 0;
    for (;;) {
        while (head == tail) if (quit) return sum;
        sum += ring[tail & 63]; tail = tail + 1;
    }
}
static volatile i64 set;
static u32 __stdcall setter(void *x) { Sleep(20); set = now(); flag = 1; return 0; }
static u32 __stdcall answer(void *x) { for (int i = 1; i <= 20000; i++) { while (ping != i) ; pong = i; } return 0; }
static __declspec(noinline) u32 length(const volatile char *s) { u32 n = 0; while (s[n]) n++; return n; }
typedef struct node { struct node *volatile next; } node;
static __declspec(noinline) node *last(node *n) { while (n->next) n = n->next; return n; }
static node nodes[5000]; static volatile char text[5001];

u32 __stdcall entry(void) {
    u32 id, sum = 0, got = 0; H h;
    for (int i = 0; i < 5000; i++) { text[i] = 'x'; nodes[i].next = i < 4999 ? &nodes[i + 1] : 0; }
    if (length(text) != 5000 || last(nodes) != &nodes[4999]) return 1;
    h = CreateThread(0, 0, consumer, 0, 0, &id);
    for (u32 i = 1; i <= 2000; i++) { while (head - tail == 64) ; ring[head & 63] = i; head = head + 1; sum += i; if (i % 40 == 0) Sleep(16); }
    while (head != tail) ;
    quit = 1; WaitForSingleObject(h, 5000); GetExitCodeThread(h, &got); if (got != sum) return 2;
    h = CreateThread(0, 0, answer, 0, 0, &id); i64 t = now();                    /* short waits stay short */
    for (int i = 1; i <= 20000; i++) { ping = i; while (pong != i) ; }
    t = now() - t; WaitForSingleObject(h, 5000); if (t > 20000000) return 3;
    int late = 0;                                                               /* a long wait ends soon after the write */
    for (int i = 0; i < 10; i++) { flag = 0; h = CreateThread(0, 0, setter, 0, 0, &id); while (!flag) ; late += now() - set > 100000; WaitForSingleObject(h, 1000); }
    return late > 5 ? 4 : 123;
}
