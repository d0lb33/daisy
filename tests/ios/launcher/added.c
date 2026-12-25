/* A library that is not among the game's files, as Microsoft's are: the build puts it in the app (build_ios.py --runtime-dll). */
static int started, one = 1, *place = &one;       /* place is right only when the library was moved to its address */
int __stdcall DllMain(void *h, unsigned why, void *x) { if (why == 1) started = 40; return 1; }
__declspec(dllexport) int __stdcall added(int n) { return started + *place + n; }
