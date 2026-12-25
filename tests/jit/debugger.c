/* The iPhone half of w64/jit_mem.c on a Mac: executable memory from a debugger, through StikDebug's protocol (tests/jit/debugger.sh).
   Without a debugger there is none, and nothing stops. */
#include <TargetConditionals.h>
#undef TARGET_OS_IOS
#define TARGET_OS_IOS 1
#undef TARGET_OS_SIMULATOR
#define TARGET_OS_SIMULATOR 0
#include "../../w64/jit_mem.c"
#include <libkern/OSCacheControl.h>
int main(void) {
    ptrdiff_t to = 0; uint8_t *run = jit_memory(1 << 20, &to); FILE *f = fopen(RESULT, "w");
    if (!run) { fprintf(f, "none %llu\n", command(PREPARE, 0, 1 << 20)); return 0; }
    for (uint32_t k = 41; k < 43; k++) {                                /* also after the debugger has gone: mov w0, k; ret */
        uint32_t code[] = {0x52800000u | k << 5, 0xd65f03c0u}; __builtin_memcpy(run + to, code, sizeof code); sys_icache_invalidate(run, sizeof code);
        fprintf(f, "%d ", ((int (*)(void))run)());
    }
    fprintf(f, "\n"); return 0;
}
