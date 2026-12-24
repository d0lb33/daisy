/* conv12 asks Apple's converter for macOS 14. Loaded with DYLD_INSERT_LIBRARIES, this has it make iOS or iOS simulator
   libraries instead: DAISY_SC_OS is the converter's number for the system (1 iOS, 3 iOS simulator), DAISY_SC_MIN the
   version. tools/convert_learned_stages.py --sdk builds and uses it. */
#include <stdlib.h>
void IRCompilerSetMinimumDeploymentTarget(void *compiler, int os, const char *version);
static void target(void *compiler, int os, const char *version) {
    const char *o = getenv("DAISY_SC_OS"), *v = getenv("DAISY_SC_MIN");
    IRCompilerSetMinimumDeploymentTarget(compiler, o ? atoi(o) : os, v ? v : version);
}
__attribute__((used, section("__DATA,__interpose"))) static const struct { void *now, *was; } swap[] = {
    {(void *)target, (void *)IRCompilerSetMinimumDeploymentTarget}};
