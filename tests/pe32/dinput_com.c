/* PE32 DirectInput8 COM discovery and application-defined keyboard layouts. */
typedef unsigned U;
typedef void *Ptr;
typedef U (__stdcall *One)(Ptr);
typedef U (__stdcall *Two)(Ptr, Ptr);
typedef U (__stdcall *Three)(Ptr, U, Ptr);
typedef U (__stdcall *Four)(Ptr, Ptr, Ptr, U);
typedef U (__stdcall *Five)(Ptr, U, Ptr, Ptr, U);
__declspec(dllimport) U __stdcall CoCreateInstance(const U *, Ptr, U, const U *, Ptr *);
static const U cls[] = {0x25e609e4, 0x11cfb259, 0x4544c7bf, 0x5453};
static const U iid[] = {0xbf798030, 0x4da2483a, 0x645d99aa, 0x009736ed};
static U count, devices, found;
static Ptr keyboard;
static U __stdcall device(U *info, Ptr di) {
    Ptr *vt = *(Ptr **)di;
    if (info[0] == 580 && info[1] == 0x6f1d2b61)
        ((Four)vt[3])(di, info + 1, &keyboard, 0);
    devices++;
    return 1;
}
static U __stdcall object(U *info, U *counter) {
    if (info[0] == 316 && info[1] == 0x55728220 && info[5] == 0xcd && info[6] == 0xcd04) found++;
    (*counter)++;
    return 1;
}
static U objects[] = {0, 4, 0xcd04, 0, 0, 0, 0x1c04, 0};
static U fmt[] = {24, 16, 1, 8, 2, (U)objects};
static U state[] = {0xffffffff, 0xffffffff, 0xabcdef};
U entry(void) {
    Ptr di = 0;
    if (CoCreateInstance(cls, 0, 1, cls, &di) != 0x80004002 || di) return 1;
    if (CoCreateInstance(cls, 0, 1, iid, &di) || !di) return 2;
    Ptr *vt = *(Ptr **)di;
    if (((Five)vt[4])(di, 4, device, di, 1) || devices) return 3;
    if (((Five)vt[4])(di, 0, device, di, 1) || devices != 2 || !keyboard) return 4;
    Ptr *dv = *(Ptr **)keyboard;
    if (((Four)dv[4])(keyboard, object, &count, 12) || count != 104 || found != 1) return 5;
    if (((Two)dv[11])(keyboard, fmt)) return 6;
    objects[1] = 8;
    if (((Two)dv[11])(keyboard, fmt) != 0x80070057) return 7;
    if (((One)dv[7])(keyboard)) return 8;
    if (((Three)dv[9])(keyboard, 8, 0) != 0x80070057) return 9;
    if (((Three)dv[9])(keyboard, 4, state) != 0x80070057) return 10;
    if (((Three)dv[9])(keyboard, 8, state) || state[0] || state[1] || state[2] != 0xabcdef) return 11;
    if (((One)dv[2])(keyboard) || ((One)vt[2])(di)) return 12;
    return 123;
}
