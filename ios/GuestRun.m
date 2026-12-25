// The first thread of a Windows program, and the ways it ends. In the app and in GuestLauncher.dylib alike (GuestHost.h).
#import "GuestHost.h"
#include <pthread.h>
#include <setjmp.h>

static _Thread_local jmp_buf leave;
static _Thread_local int armed;
static _Thread_local uint32_t exitCode, exitCaller;
void (*daisy_ended_elsewhere)(uint32_t code, uint32_t caller);

void pe2_host_exit(uint32_t code, uint32_t caller) {
    if (armed) {
        exitCode = code;
        exitCaller = caller;
        longjmp(leave, 1);
    }
    if (daisy_ended_elsewhere) daisy_ended_elsewhere(code, caller);
    pthread_exit(NULL);
}

void daisy_run_program(const char *exe, DaisyEnd *end) {
    armed = 1;
    if (setjmp(leave) == 0) {
        pe2_run(exe);
        end->returned = 1;
    } else {
        end->returned = 0;
        end->code = exitCode;
        end->caller = exitCaller;
    }
    armed = 0;
}

/* Where the app keeps what it brought along, such as the Runtime folder (runtime/loader.c). */
const char *pe2_ios_resources(void) {
    static char path[1024];
    static dispatch_once_t once;
    dispatch_once(&once, ^{ strlcpy(path, NSBundle.mainBundle.resourcePath.fileSystemRepresentation ?: ".", sizeof path); });
    return path;
}

uint32_t pe2_ios_image_bytes(uint32_t address) {
    extern const pe2_modreg pe2_modules[];
    for (const pe2_modreg *r = pe2_modules; r->name; r++) {
        uint32_t off = address - r->desc->base;
        if (off < r->size) return r->size - off;
    }
    return 0;
}
