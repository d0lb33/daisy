/* d3d9_recipes <folder>: writes a recipe for each Direct3D 9 shader on standard input, unless the folder has it.
   Input: for each, the number of its words, then the words. Prints how many are shaders. tools/find_d3d9_shaders.py
   finds them. Names and keys are those of runtime/d3d9_draw.m (d3d_harvest_shader). */
#include "../runtime/d3d9_shader.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static uint64_t fnv64(const void *p, size_t n) { const uint8_t *b = p; uint64_t h = 0xcbf29ce484222325ull; while (n--) { h ^= *b++; h *= 0x100000001b3ull; } return h; }
int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: d3d9_recipes folder < shaders\n"); return 2; }
    unsigned good = 0; uint32_t n;
    while (fread(&n, 4, 1, stdin) == 1) {
        if (!n || n > 1u << 20) return 1;
        uint32_t *code = malloc(4ull * n); if (!code || fread(code, 4, n, stdin) != n) return 1;
        shader_info_t info; char err[256] = "";
        if (!shader_info(code, n, &info, err, sizeof err)) {
            shader_recipe r; memset(&r, 0, sizeof r); r.magic = SHADER_RECIPE_MAGIC; r.kind = info.ps ? 1 : 0; r.ncode = n;
            memset(r.key.attr_slot, -1, sizeof r.key.attr_slot); for (int i = 0; i < 16; i++) r.key.samp_kind[i] = 2;
            snprintf(r.name, sizeof r.name, "%s_%016llx", info.ps ? "ps" : "vs", (unsigned long long)fnv64(code, 4ull * n));
            char path[4096], part[4110]; snprintf(path, sizeof path, "%s/%s.recipe", argv[1], r.name); snprintf(part, sizeof part, "%s.part", path);
            if (access(path, F_OK)) {
                FILE *o = fopen(part, "wb"); if (!o) { perror(part); return 1; }
                int ok = fwrite(&r, sizeof r, 1, o) == 1 && fwrite(code, 4, n, o) == n; ok &= !fclose(o);
                if (!ok || rename(part, path)) { perror(path); unlink(part); return 1; }
            }
            good++;
        }
        free(code);
    }
    printf("%u\n", good); return 0;
}
