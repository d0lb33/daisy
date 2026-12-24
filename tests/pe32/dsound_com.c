/* Test COM creation, initialization and rejection without playing a buffer. */
typedef unsigned U;
typedef void *Ptr;
__declspec(dllimport) U __stdcall CoCreateInstance(const U *, Ptr, U, const U *, Ptr *);
static const U cls[] = {0x3901cc3f, 0x4fa484b5, 0x81aa35ba, 0x9ba0b872};
static const U iid[] = {0xc50a7e93, 0x4834f395, 0xa97ff69e, 0x6609e59d};
static const U bad[] = {0xc50a7e93, 0, 0, 0};
U entry(void) {
    Ptr obj = (Ptr)1;
    if (CoCreateInstance(cls, 0, 1, bad, &obj) != 0x80004002u || obj) return 1;
    if (CoCreateInstance(cls, (Ptr)1, 1, iid, &obj) != 0x80040110u || obj) return 2;
    if (CoCreateInstance(cls, 0, 1, iid, &obj) || !obj) return 3;
    Ptr *vt = *(Ptr **)obj;
    if (((U (__stdcall *)(Ptr, Ptr))vt[10])(obj, 0)) return 4;
    if (((U (__stdcall *)(Ptr))vt[2])(obj)) return 5;
    return 123;
}
