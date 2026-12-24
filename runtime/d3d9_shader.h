/* D3D9 shader bytecode -> MSL, or GLSL ES 3.00 in a browser: the bodies are the same text, and what the two languages
   say differently is behind SL_GL in the generators and macros in the GLSL prelude. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef DAISY_NOT_MAC
#define SL_GL 1
#else
#define SL_GL 0
#endif
/* The start of every GLSL shader here. The driver constants are uniforms, `drv.<member>`, as in the Metal text. */
#define SL_GLSL_PRELUDE \
"#version 300 es\nprecision highp float; precision highp int; precision highp sampler2D; precision highp samplerCube; precision highp sampler3D; precision highp sampler2DShadow;\n" \
"#define float2 vec2\n#define float3 vec3\n#define float4 vec4\n#define int4 ivec4\n#define bool4 bvec4\n#define uint4 uvec4\n#define saturate(x) clamp(x, 0.0, 1.0)\n" \
"#define fma(a, b, c) ((a) * (b) + (c))\n#define dfdx dFdx\n#define dfdy dFdy\n#define discard_fragment() discard\n" \
"struct Drv { float4 pixofs; float4 fogcolor; float4 fogparams; float4 alphatest; float4 clip[6]; uint4 misc; float4 lodbias[4]; float4 bumpmat[16]; float4 ffmisc; };\nuniform Drv drv;\n" \
"float3 s2l(float3 c) { return mix(pow((c + 0.055) / 1.055, float3(2.4)), c / 12.92, lessThanEqual(c, float3(0.04045))); }\n" \
"float3 l2s(float3 c) { c = saturate(c); return mix(1.055 * pow(c, float3(1.0 / 2.4)) - 0.055, c * 12.92, lessThanEqual(c, float3(0.0031308))); }\n"
/* The ends of the GLSL shaders. Every picture is kept with its first row first, as Direct3D has it, so y turns over here and
   nowhere else; depth goes from 0..w to -w..w. Planes the program clips by are tested for each fragment. */
#define SL_GLSL_POSITION "    %s.xy += drv.pixofs.xy * %s.w;\n    gl_Position = float4(%s.x, -%s.y, 2.0 * %s.z - %s.w, %s.w);\n"
#define SL_GLSL_CLIP "    if (drv.misc.x != 0u) for (int i = 0; i < 6; i++) if (((drv.misc.x >> i) & 1u) != 0u && dot(V_clip, drv.clip[i]) < 0.0) discard;\n"
#define SL_GLSL_FOG \
"    if (drv.fogparams.w > 0.0) {\n        float f, z = drv.misc.z != 0u ? 1.0 / gl_FragCoord.w : gl_FragCoord.z;\n" \
"        if (drv.fogparams.w == 1.0) f = V_fog;\n" \
"        else if (drv.fogparams.w == 2.0) f = (drv.fogparams.y - z) / max(drv.fogparams.y - drv.fogparams.x, 1e-6);\n" \
"        else if (drv.fogparams.w == 3.0) f = exp(-drv.fogparams.z * z);\n" \
"        else f = exp(-(drv.fogparams.z * z) * (drv.fogparams.z * z));\n" \
"        %s.rgb = mix(drv.fogcolor.rgb, %s.rgb, saturate(f));\n    }\n"
#define SL_GLSL_ALPHA_TEST \
"    if (drv.alphatest.x != 8.0) {\n        float aa = %s.a, rf = drv.alphatest.y; int fn = int(drv.alphatest.x); bool pass = true;\n" \
"        if (fn == 1) pass = false; else if (fn == 2) pass = aa < rf; else if (fn == 3) pass = aa == rf; else if (fn == 4) pass = aa <= rf;\n" \
"        else if (fn == 5) pass = aa > rf; else if (fn == 6) pass = aa != rf; else if (fn == 7) pass = aa >= rf;\n" \
"        if (!pass) discard;\n    }\n"
/* the two shaders of a program share their uniforms' names, so each gives its own constants and samplers another */
#define SL_GLSL_VS "#define C VC\n#define I VI\n#define B VB\n#define s0 vs0\n#define s1 vs1\n#define s2 vs2\n#define s3 vs3\n"
#define SL_GLSL_PS "#define C PC\n#define I PI\n#define B PB\n"
typedef struct {
    int8_t  attr_slot[16];   /* vs input v# -> Metal attribute index, -1 = not in the vertex declaration */
    uint8_t attr_int[16];    /* 1 = unsigned integer attribute, 2 = signed integer attribute */
    uint8_t samp_kind[16];   /* bound texture kind for ps1.x samplers: 2 = 2D, 3 = cube, 4 = volume */
    uint16_t depth_mask;     /* samplers bound to depth textures (shadow compare) */
    uint16_t proj_mask;      /* ps1.x: D3DTTFF_PROJECTED per stage */
    uint8_t num_rt;          /* fixed-function only; shader outputs follow the shader's own oC# writes */
    uint8_t points;          /* drawing a point list */
    char fname[32];          /* entry point (default vs_main / ps_main); the precompiled library uses vs_<hash> */
} shader_key;
/* Fixed Metal vertex attribute slot for a declaration usage/index, so a vertex shader compiles once for every
   vertex layout: the vertex descriptor adapts the layout to the shader, not the other way round. -1 = no slot. */
int attr_slot_for(int usage, int index);
#define ATTR_DEFAULT_BUFFER 30   /* constant (0,0,0,1) source for inputs a layout does not provide */
typedef struct { int n; uint8_t usage[32], index[32]; } vlink;
/* Whether a vertex shader that writes `writes` already supplies every input in `reads`. If so its plain function links
   as it is, and a variant for the pairing would be the same code under another name. */
static inline int vlink_covers(const vlink *writes, const vlink *reads) {
    for (int i = 0; i < reads->n; i++) {
        int found = 0;
        for (int j = 0; j < writes->n; j++) found |= writes->usage[j] == reads->usage[i] && writes->index[j] == reads->index[i];
        if (!found) return 0;
    }
    return 1;
}
typedef struct {
    int ps, major, minor;
    uint8_t vin_used[16], vin_usage[16], vin_index[16];
    uint32_t samp_used; uint8_t samp_type[16];
    vlink link;              /* ps: the varyings it reads; vs 3.0: those it writes */
    int max_const;
    int nconst;              /* how many float constants the code can read, 1-256: all of them if it indexes them */
} shader_info_t;
int   shader_info(const uint32_t *tok, size_t ntok, shader_info_t *info, char *err, size_t errcap);
char *shader_to_msl(const uint32_t *tok, size_t ntok, const shader_key *key, const vlink *pslink, char *err, size_t errcap);
/* fixed function */
typedef struct {
    uint32_t fvf_pos;        /* 0 = untransformed xyz (world/view/proj), 1 = pre-transformed xyzrhw */
    uint8_t has_diffuse, has_specular, has_normal, ntex, texdim[8];
    int8_t  attr_pos, attr_diffuse, attr_specular, attr_normal, attr_tex[8];
    uint8_t lighting, nstages, num_rt, points;
    struct { uint8_t colorop, colorarg1, colorarg2, colorarg0, alphaop, alphaarg1, alphaarg2, alphaarg0, resultarg, texindex, samp_kind, projected; } st[8];
} ff_key;
char *ff_vs_msl(const ff_key *k, const vlink *pslink);
char *ff_ps_msl(const ff_key *k);
/* What the build needs to make one shader. kind: 0 vertex, 1 pixel, 2 fixed-function vertex, 3 fixed-function pixel */
#define SHADER_RECIPE_MAGIC 0x31524344u
typedef struct { uint32_t magic, kind, ncode; char name[48]; shader_key key; vlink link; ff_key ff; } shader_recipe;   /* then ncode words */
