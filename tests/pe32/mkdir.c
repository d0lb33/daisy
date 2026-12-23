__declspec(dllimport) int __stdcall MakeSureDirectoryPathExists(const char *);
unsigned entry(void) {
    if (!MakeSureDirectoryPathExists("C:\\New Dir\\sub\\settings")) return 41;
    if (!MakeSureDirectoryPathExists("C:\\New Dir\\sub\\settings")) return 42;
    if (!MakeSureDirectoryPathExists("C:\\New Dir\\more\\")) return 43;
    if (MakeSureDirectoryPathExists("C:\\blocked\\sub\\")) return 44;
    return 123;
}
