#if defined(DAISY_BUILDER) || defined(DAISY_IOS_D3D9)
/* D3D9 fixed function -> MSL. Covers what 2D overlays, menus and simple geometry use: pre-transformed (XYZRHW)
 * and world/view/projection transformed vertices, vertex diffuse/specular, texture coordinate transforms, and the
 * texture stage cascade (COLOROP/ALPHAOP). Lighting is reduced to material/vertex colour.
 *
 * Constant layout in C[] for fixed-function draws (filled by the device):
 *   C[0..3]   world*view*projection (column vectors)   C[8]  viewport x, y, width, height
 *   C[10]     material diffuse   C[11] ambient          C[12] texture factor (TFACTOR)
 *   C[13..20] per-stage D3DTSS_CONSTANT                  C[16+4*i .. 19+4*i] texture transform of stage i (i<8)
 * (stage constants are rarely used; they overlap the transforms only when both are, which no 2005 game did)
 */
#include "d3d9_shader.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *s; size_t n, cap; } sb;
static void sbf(sb *b, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int k = vsnprintf(b->s ? b->s + b->n : 0, b->s ? b->cap - b->n : 0, fmt, ap);
        va_end(ap);
        if (b->s && b->n + k < b->cap) { b->n += k; return; }
        b->cap = (b->cap + k + 1) * 2; b->s = realloc(b->s, b->cap);
    }
}
static const char *PRE = SL_GL ? SL_GLSL_PRELUDE :
"#include <metal_stdlib>\nusing namespace metal;\n"
"struct Drv { float4 pixofs; float4 fogcolor; float4 fogparams; float4 alphatest; float4 clip[6]; uint4 misc; float4 lodbias[4]; float4 bumpmat[16]; float4 ffmisc; };\n"
"static inline float3 s2l(float3 c) { return select(pow((c + 0.055) / 1.055, 2.4), c / 12.92, c <= 0.04045); }\n"
"static inline float3 l2s(float3 c) { c = saturate(c); return select(1.055 * pow(c, 1.0/2.4) - 0.055, c * 12.92, c <= 0.0031308); }\n";

static const char *USAGE[] = {"pos", "bw", "bi", "nrm", "psz", "tex", "tan", "bin", "tf", "post", "col", "fog", "dep", "smp"};
char *ff_vs_msl(const ff_key *k, const vlink *pslink) {
    sb b = {0};
    sbf(&b, "%s", PRE);
    if (SL_GL) {                               /* inputs: position, colours, then the eight coordinates */
        sbf(&b, SL_GLSL_VS "uniform float4 C[64];\nuniform uint bgra;\nout float V_fog;\nout float4 V_clip;\nout float4 V_col0;\nout float4 V_col1;\nlayout(location = 0) in float4 Apos;\n");
        if (k->attr_diffuse >= 0) sbf(&b, "layout(location = 1) in float4 Adiffuse;\n");
        if (k->attr_specular >= 0) sbf(&b, "layout(location = 2) in float4 Aspecular;\n");
        for (int i = 0; i < 8; i++) { sbf(&b, "out float4 V_tex%d;\n", i); if (k->attr_tex[i] >= 0) sbf(&b, "layout(location = %d) in float4 At%d;\n", 3 + i, i); }
        for (int i = 0; pslink && i < pslink->n; i++) {
            int u = pslink->usage[i], x = pslink->index[i];
            if (!((u == 10 && x < 2) || (u == 5 && x < 8)) && u < 14) sbf(&b, "out float4 V_%s%d;\n", USAGE[u], x);
        }
        sbf(&b, "struct VSIn { float4 pos, diffuse, specular, t0, t1, t2, t3, t4, t5, t6, t7; };\nstruct V2F { float4 col0, col1, tex0, tex1, tex2, tex3, tex4, tex5, tex6, tex7; float fog; };\n"
                "void main() {\n    VSIn pin; V2F o;\n    pin.pos = Apos;\n");
        if (k->attr_diffuse >= 0) sbf(&b, "    pin.diffuse = (bgra & 2u) != 0u ? Adiffuse.zyxw : Adiffuse;\n");
        if (k->attr_specular >= 0) sbf(&b, "    pin.specular = (bgra & 4u) != 0u ? Aspecular.zyxw : Aspecular;\n");
        for (int i = 0; i < 8; i++) if (k->attr_tex[i] >= 0) sbf(&b, "    pin.t%d = At%d;\n", i, i);
        goto body;
    }
    sbf(&b, "struct V2F {\n    float4 pos [[position]];\n    float4 col0 [[user(col0)]];\n    float4 col1 [[user(col1)]];\n");
    for (int i = 0; i < 8; i++) sbf(&b, "    float4 tex%d [[user(tex%d)]];\n", i, i);
    /* extra varyings a shader-model pixel shader may read when paired with fixed-function vertices */
    for (int i = 0; pslink && i < pslink->n; i++) {
        int u = pslink->usage[i], x = pslink->index[i];
        if ((u == 10 && x < 2) || (u == 5 && x < 8)) continue;
        static const char *n[] = {"pos", "bw", "bi", "nrm", "psz", "tex", "tan", "bin", "tf", "post", "col", "fog", "dep", "smp"};
        sbf(&b, "    float4 %s%d [[user(%s%d)]];\n", u < 14 ? n[u] : "unk", x, u < 14 ? n[u] : "unk", x);
    }
    sbf(&b, "    float fog [[user(fog)]];\n    float clip [[clip_distance]] [6];\n");
    if (k->points) sbf(&b, "    float psize [[point_size]];\n");
    sbf(&b, "};\nstruct VSIn {\n");
    sbf(&b, "    float4 pos [[attribute(%d)]];\n", k->attr_pos);
    if (k->attr_diffuse >= 0) sbf(&b, "    float4 diffuse [[attribute(%d)]];\n", k->attr_diffuse);
    if (k->attr_specular >= 0) sbf(&b, "    float4 specular [[attribute(%d)]];\n", k->attr_specular);
    for (int i = 0; i < 8; i++) if (k->attr_tex[i] >= 0) sbf(&b, "    float4 t%d [[attribute(%d)]];\n", i, k->attr_tex[i]);
    sbf(&b, "};\nvertex V2F vs_main(VSIn pin [[stage_in]], constant float4 *C [[buffer(0)]], constant Drv &drv [[buffer(3)]]) {\n    V2F o;\n");
body:
    if (k->fvf_pos == 1) {
        /* pre-transformed: screen x, y, depth z, rhw */
        sbf(&b, "    float w = pin.pos.w != 0.0 ? 1.0 / pin.pos.w : 1.0;\n"
                "    float2 ndc = float2((pin.pos.x - C[8].x) / C[8].z * 2.0 - 1.0, 1.0 - (pin.pos.y - C[8].y) / C[8].w * 2.0);\n"
                "    float4 p = float4(ndc * w, pin.pos.z * w, w);\n");
    } else {
        sbf(&b, "    float4 p0 = float4(pin.pos.xyz, 1.0);\n    float4 p = float4(dot(C[0], p0), dot(C[1], p0), dot(C[2], p0), dot(C[3], p0));\n");
    }
    sbf(&b, "    o.col0 = %s;\n", k->attr_diffuse >= 0 ? (k->lighting ? "pin.diffuse" : "pin.diffuse") : (k->lighting ? "C[10]" : "float4(1.0)"));
    sbf(&b, "    o.col1 = %s;\n", k->attr_specular >= 0 ? "pin.specular" : "float4(0.0)");
    for (int i = 0; i < 8; i++) {
        if (k->attr_tex[i] >= 0) {
            /* D3D9 pads texture coordinates before the texture matrix: 1D (u,1,0,0), 2D (u,v,1,0) - so a 2D
               transform translates through its third row (_31,_32) - 3D (u,v,w,1) */
            int dim = k->texdim[i];
            const char *pad = dim <= 1 ? "float4(pin.t%d.x, 1.0, 0.0, 0.0)" : dim == 2 ? "float4(pin.t%d.xy, 1.0, 0.0)" : dim == 3 ? "float4(pin.t%d.xyz, 1.0)" : "pin.t%d";
            char padx[64]; snprintf(padx, sizeof padx, pad, i);
            sbf(&b, "    { float4 t = %s;\n", padx);
            sbf(&b, "      o.tex%d = ((drv.misc.w >> %d) & 1u) != 0u ? float4(dot(C[16+4*%d], t), dot(C[17+4*%d], t), dot(C[18+4*%d], t), dot(C[19+4*%d], t)) : pin.t%d; }\n", i, i, i, i, i, i, i);
        } else sbf(&b, "    o.tex%d = float4(0.0, 0.0, 0.0, 1.0);\n", i);
    }
    if (SL_GL) {
        for (int i = 0; pslink && i < pslink->n; i++) {
            int u = pslink->usage[i], x = pslink->index[i];
            if (!((u == 10 && x < 2) || (u == 5 && x < 8)) && u < 14) sbf(&b, "    V_%s%d = float4(0.0);\n", USAGE[u], x);
        }
        for (int i = 0; i < 8; i++) sbf(&b, "    V_tex%d = o.tex%d;\n", i, i);
        sbf(&b, "    V_col0 = o.col0; V_col1 = o.col1; V_fog = %s; V_clip = p;\n", k->attr_specular >= 0 ? "pin.specular.a" : "1.0");
        if (k->points) sbf(&b, "    gl_PointSize = max(drv.ffmisc.x, 1.0);\n");
        sbf(&b, SL_GLSL_POSITION "}\n", "p", "p", "p", "p", "p", "p", "p"); return b.s;
    }
    for (int i = 0; pslink && i < pslink->n; i++) {
        int u = pslink->usage[i], x = pslink->index[i];
        if ((u == 10 && x < 2) || (u == 5 && x < 8)) continue;
        static const char *n[] = {"pos", "bw", "bi", "nrm", "psz", "tex", "tan", "bin", "tf", "post", "col", "fog", "dep", "smp"};
        sbf(&b, "    o.%s%d = float4(0.0);\n", u < 14 ? n[u] : "unk", x);
    }
    sbf(&b, "    o.fog = %s;\n", k->attr_specular >= 0 ? "pin.specular.a" : "1.0");
    if (k->points) sbf(&b, "    o.psize = max(drv.ffmisc.x, 1.0);\n");
    sbf(&b, "    for (int i = 0; i < 6; i++) o.clip[i] = (drv.misc.x >> i) & 1 ? dot(p, drv.clip[i]) : 1.0;\n");
    sbf(&b, "    p.xy += drv.pixofs.xy * p.w;\n    o.pos = p;\n    return o;\n}\n");
    return b.s;
}

/* one texture-stage argument */
static void arg(sb *b, char *o, size_t cap, int a, int stage, int alpha) {
    const char *base;
    char tmp[64];
    switch (a & 0xf) {
    case 0: base = "pin.col0"; break;
    case 1: base = stage == 0 ? "pin.col0" : "cur"; break;
    case 2: snprintf(tmp, sizeof tmp, "tx%d", stage); base = tmp; break;
    case 3: base = "C[12]"; break;
    case 4: base = "pin.col1"; break;
    case 5: base = "tmp"; break;
    case 6: snprintf(tmp, sizeof tmp, "C[13 + %d]", stage); base = tmp; break;
    default: base = "cur";
    }
    char v[96];
    if (a & 0x20) snprintf(v, sizeof v, "float4((%s).a)", base); else snprintf(v, sizeof v, "(%s)", base);
    if (a & 0x10) snprintf(o, cap, "(1.0 - %s)", v); else snprintf(o, cap, "%s", v);
    (void)b; (void)alpha;
}
static void op(sb *b, const char *dst, const char *sw, int opc, const char *a1, const char *a2, const char *a0, int stage) {
    char e[600];
    switch (opc) {
    case 2: snprintf(e, sizeof e, "%s", a1); break;
    case 3: snprintf(e, sizeof e, "%s", a2); break;
    case 4: snprintf(e, sizeof e, "%s * %s", a1, a2); break;
    case 5: snprintf(e, sizeof e, "2.0 * %s * %s", a1, a2); break;
    case 6: snprintf(e, sizeof e, "4.0 * %s * %s", a1, a2); break;
    case 7: snprintf(e, sizeof e, "%s + %s", a1, a2); break;
    case 8: snprintf(e, sizeof e, "%s + %s - 0.5", a1, a2); break;
    case 9: snprintf(e, sizeof e, "2.0 * (%s + %s - 0.5)", a1, a2); break;
    case 10: snprintf(e, sizeof e, "%s - %s", a1, a2); break;
    case 11: snprintf(e, sizeof e, "%s + %s - %s * %s", a1, a2, a1, a2); break;
    case 12: snprintf(e, sizeof e, "mix(%s, %s, pin.col0.a)", a2, a1); break;
    case 13: snprintf(e, sizeof e, "mix(%s, %s, tx%d.a)", a2, a1, stage); break;
    case 14: snprintf(e, sizeof e, "mix(%s, %s, C[12].a)", a2, a1); break;
    case 15: snprintf(e, sizeof e, "%s + %s * (1.0 - tx%d.a)", a1, a2, stage); break;
    case 16: snprintf(e, sizeof e, "mix(%s, %s, %s.a)", a2, a1, stage ? "cur" : "pin.col0"); break;
    case 18: snprintf(e, sizeof e, "%s + %s.a * %s", a1, a1, a2); break;
    case 19: snprintf(e, sizeof e, "%s * %s + %s.a", a1, a2, a1); break;
    case 20: snprintf(e, sizeof e, "(1.0 - %s.a) * %s + %s", a1, a2, a1); break;
    case 21: snprintf(e, sizeof e, "(1.0 - %s) * %s + %s.a", a1, a2, a1); break;
    case 24: snprintf(e, sizeof e, "float4(saturate(dot((%s).rgb - 0.5, (%s).rgb - 0.5) * 4.0))", a1, a2); break;
    case 25: snprintf(e, sizeof e, "%s + %s * %s", a0, a1, a2); break;
    case 26: snprintf(e, sizeof e, "mix(%s, %s, %s)", a2, a1, a0); break;
    default: snprintf(e, sizeof e, "%s", a1);
    }
    sbf(b, "    %s.%s = saturate(%s).%s;\n", dst, sw, e, sw);
}

char *ff_ps_msl(const ff_key *k) {
    sb b = {0};
    sbf(&b, "%s", PRE);
    if (SL_GL) {
        sbf(&b, SL_GLSL_PS "uniform float4 C[64];\nin float V_fog;\nin float4 V_clip;\nin float4 V_col0;\nin float4 V_col1;\nlayout(location = 0) out float4 F0;\n");
        for (int i = 0; i < 8; i++) sbf(&b, "in float4 V_tex%d;\n", i);
        for (int s = 0; s < k->nstages && k->st[s].colorop != 1; s++) sbf(&b, "uniform %s s%d;\n", k->st[s].samp_kind == 3 ? "samplerCube" : k->st[s].samp_kind == 4 ? "sampler3D" : "sampler2D", s);
        sbf(&b, "struct PSIn { float4 col0, col1, tex0, tex1, tex2, tex3, tex4, tex5, tex6, tex7; };\nvoid main() {\n" SL_GLSL_CLIP
                "    PSIn pin = PSIn(V_col0, V_col1, V_tex0, V_tex1, V_tex2, V_tex3, V_tex4, V_tex5, V_tex6, V_tex7);\n    float4 cur = pin.col0, tmp = float4(0.0);\n");
        goto body;
    }
    sbf(&b, "struct PSIn {\n    float4 pos [[position]];\n    float4 col0 [[user(col0)]];\n    float4 col1 [[user(col1)]];\n");
    for (int i = 0; i < 8; i++) sbf(&b, "    float4 tex%d [[user(tex%d)]];\n", i, i);
    sbf(&b, "    float fog [[user(fog)]];\n};\nstruct PSOut {\n");
    int ncol = k->num_rt ? k->num_rt : 1;
    for (int i = 0; i < ncol; i++) sbf(&b, "    float4 c%d [[color(%d)]];\n", i, i);
    sbf(&b, "};\nfragment PSOut ps_main(PSIn pin [[stage_in]], constant float4 *C [[buffer(0)]], constant Drv &drv [[buffer(3)]]");
    for (int s = 0; s < k->nstages; s++) {
        if (k->st[s].colorop == 1) break;
        int ty = k->st[s].samp_kind ? k->st[s].samp_kind : 2;
        sbf(&b, ", %s<float> s%d [[texture(%d)]], sampler ss%d [[sampler(%d)]]", ty == 3 ? "texturecube" : ty == 4 ? "texture3d" : "texture2d", s, s, s, s);
    }
    sbf(&b, ") {\n    PSOut out;\n    float4 cur = pin.col0, tmp = float4(0.0);\n    (void)tmp;\n");
body:
    for (int s = 0; s < k->nstages; s++) {
        if (k->st[s].colorop == 1) break;
        int ty = k->st[s].samp_kind ? k->st[s].samp_kind : 2, ti = k->st[s].texindex & 7;
        const char *sw = ty == 2 ? "xy" : "xyz";
        if (SL_GL) {
            char at[48]; snprintf(at, sizeof at, k->st[s].projected ? "pin.tex%d.%s / pin.tex%d.w" : "pin.tex%d.%s", ti, sw, ti);
            sbf(&b, "    float4 tx%d = texture(s%d, %s, drv.lodbias[%d].%c);\n", s, s, at, s / 4, "xyzw"[s % 4]);
        } else if (k->st[s].projected) sbf(&b, "    float4 tx%d = s%d.sample(ss%d, pin.tex%d.%s / pin.tex%d.w, bias(drv.lodbias[%d / 4][%d %% 4]));\n", s, s, s, ti, sw, ti, s, s);
        else sbf(&b, "    float4 tx%d = s%d.sample(ss%d, pin.tex%d.%s, bias(drv.lodbias[%d / 4][%d %% 4]));\n", s, s, s, ti, sw, s, s);
        sbf(&b, "    if (((drv.misc.y >> %d) & 1u) != 0u) tx%d.rgb = s2l(tx%d.rgb);\n", s, s, s);
        char a1[96], a2[96], a0[96], b1[96], b2[96], b0[96];
        arg(&b, a1, sizeof a1, k->st[s].colorarg1, s, 0); arg(&b, a2, sizeof a2, k->st[s].colorarg2, s, 0); arg(&b, a0, sizeof a0, k->st[s].colorarg0, s, 0);
        arg(&b, b1, sizeof b1, k->st[s].alphaarg1, s, 1); arg(&b, b2, sizeof b2, k->st[s].alphaarg2, s, 1); arg(&b, b0, sizeof b0, k->st[s].alphaarg0, s, 1);
        const char *dst = k->st[s].resultarg == 5 ? "tmp" : "cur";
        sbf(&b, "    {\n    float4 nc = %s;\n", dst);
        op(&b, "nc", "rgb", k->st[s].colorop, a1, a2, a0, s);
        if (k->st[s].alphaop != 1) op(&b, "nc", "a", k->st[s].alphaop, b1, b2, b0, s);
        sbf(&b, "    %s = nc;\n    }\n", dst);
    }
    /* specular add, fog, alpha test, sRGB write */
    sbf(&b, "    if (drv.ffmisc.y != 0.0) cur.rgb = saturate(cur.rgb + pin.col1.rgb);\n");
    if (SL_GL) {
        sbf(&b, SL_GLSL_FOG, "cur", "cur"); sbf(&b, SL_GLSL_ALPHA_TEST, "cur");
        sbf(&b, "    if (drv.alphatest.z != 0.0) cur.rgb = l2s(cur.rgb);\n    F0 = cur;\n}\n"); return b.s;
    }
    sbf(&b, "    if (drv.fogparams.w > 0.0) {\n"
            "        float z = drv.misc.z ? pin.pos.w : pin.pos.z, f;\n"
            "        if (drv.fogparams.w == 1.0) f = pin.fog;\n"
            "        else if (drv.fogparams.w == 2.0) f = (drv.fogparams.y - z) / max(drv.fogparams.y - drv.fogparams.x, 1e-6);\n"
            "        else if (drv.fogparams.w == 3.0) f = exp(-drv.fogparams.z * z);\n"
            "        else f = exp(-(drv.fogparams.z * z) * (drv.fogparams.z * z));\n"
            "        cur.rgb = mix(drv.fogcolor.rgb, cur.rgb, saturate(f));\n    }\n");
    sbf(&b, "    if (drv.alphatest.x != 8.0) {\n"
            "        float aa = cur.a, rf = drv.alphatest.y; int fn = int(drv.alphatest.x); bool pass = true;\n"
            "        if (fn == 1) pass = false; else if (fn == 2) pass = aa < rf; else if (fn == 3) pass = aa == rf; else if (fn == 4) pass = aa <= rf;\n"
            "        else if (fn == 5) pass = aa > rf; else if (fn == 6) pass = aa != rf; else if (fn == 7) pass = aa >= rf;\n"
            "        if (!pass) discard_fragment();\n    }\n");
    sbf(&b, "    if (drv.alphatest.z != 0.0) cur.rgb = l2s(cur.rgb);\n");
    for (int i = 0; i < ncol; i++) sbf(&b, "    out.c%d = cur;\n", i);
    sbf(&b, "    return out;\n}\n");
    return b.s;
}
#endif
