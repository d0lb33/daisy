/* dxbc_main: per line of the input, "<file>\t<name>[\t<geometry shader>]", what w64/dxbc.c makes of a shader, for tests/ios/test_dxbc.py.
   Written as "<length of source> <length of bindings>\n" and the two texts, or "-1 <length>\n" and the reason. */
#include "../../w64/dxbc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static char *file(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb"); if (!f) { perror(p); exit(1); }
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f); char *b = malloc(*n + 1); if (fread(b, 1, *n, f) != *n) exit(1); fclose(f); return b;
}
int main(void) {
    char line[4096];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0; char *at = line, *path = strsep(&at, "\t"), *name = strsep(&at, "\t"), *metal, *bind, why[200] = ""; size_t n, gn = 0;
        char *code = file(path, &n), *gs = at ? file(at, &gn) : 0;
        if (daisy_dxbc(code, n, name, gs, gn, &metal, &bind, why, sizeof why)) printf("%zu %zu\n%s%s", metal ? strlen(metal) : 0, strlen(bind), metal ? metal : "", bind);
        else printf("-1 %zu\n%s", strlen(why), why);
        free(metal); free(bind); free(code); free(gs);
    }
}
