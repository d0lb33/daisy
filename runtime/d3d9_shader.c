/* Direct3D 9 shader bytecode (vs/ps 1.1 - 3.0) -> Metal Shading Language.
 *
 * Every register is a float4 variable. Float constants come from a buffer (with `def` values folded in for direct
 * reads), integer and boolean constants from their own buffers. Vertex inputs are bound by (usage, index) to the
 * vertex declaration the draw uses; outputs and pixel inputs meet in a varying struct named by (usage, index), so a
 * vertex shader and a pixel shader written separately still link. The fixed-function parts that D3D9 applies after a
 * pixel shader (fog for ps < 3.0, alpha test, sRGB write) and the half-pixel offset after a vertex shader are added
 * here from a small "driver constants" buffer, so changing those states never recompiles a shader.
 */
#include "d3d9_shader.h"
#include <math.h>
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

enum { R_TEMP = 0, R_INPUT = 1, R_CONST = 2, R_ADDR = 3, R_RASTOUT = 4, R_ATTROUT = 5, R_OUTPUT = 6, R_CONSTINT = 7,
       R_COLOROUT = 8, R_DEPTHOUT = 9, R_SAMPLER = 10, R_CONST2 = 11, R_CONST3 = 12, R_CONST4 = 13, R_CONSTBOOL = 14,
       R_LOOP = 15, R_TEMPF16 = 16, R_MISC = 17, R_LABEL = 18, R_PRED = 19 };

static int regtype(uint32_t t) { return ((t >> 28) & 7) | ((t >> 8) & 0x18); }

/* operand counts (destination + sources) for shader model 1, which has no length field */
static int sm1_len(int op, int ps, int minor) {
    switch (op) {
    case 0: return 0; case 1: return 2; case 2: case 3: return 3; case 4: return 4; case 5: return 3;
    case 6: case 7: return 2; case 8: case 9: case 10: case 11: case 12: case 13: return 3;
    case 14: case 15: case 16: return 2; case 17: return 3; case 18: return 4; case 19: return 2;
    case 20: case 21: case 22: case 23: case 24: return 3; case 31: return 2; case 78: case 79: return 2;
    case 80: return 4; case 81: return 5; case 88: return 4; case 89: return 3;
    case 64: return ps && minor >= 4 ? 2 : 1;                /* texcoord / texcrd */
    case 65: return 1;                                        /* texkill */
    case 66: return ps && minor >= 4 ? 2 : 1;                 /* tex / texld */
    case 67: case 68: case 69: case 70: case 71: case 72: case 73: case 74: case 82: case 83: case 84: case 85: case 86: case 77: return 2;
    case 76: return 3; case 87: return 1;
    case 0xFFFD: return 0;
    default: return -1;
    }
}

typedef struct { uint32_t tok, rel; int has_rel; } param;
typedef struct { int op, ctrl, pred_on; uint32_t itok; param pred; param dst; param src[4]; int nsrc; uint32_t extra[6]; int nextra; int start; } insn;

typedef struct {
    const uint32_t *tok; size_t ntok;
    int ps, major, minor;
    insn *ins; int nins;
    /* declarations */
    struct { int used, usage, index; } vin[16], vout[16], pin[16];
    int samp_type[16];                 /* 2 = 2D, 3 = cube, 4 = volume (0 = unknown, ps1.x) */
    uint32_t samp_used;
    float defc[256][4]; uint8_t defc_set[256];
    int32_t defi[16][4]; uint8_t defi_set[16];
    uint32_t defb[16]; uint8_t defb_set[16];
    int labels[2048];                  /* label number -> instruction index */
    uint32_t temps_used, outs_written, colors_written, texout_written, tex_used_ps1;
    int writes_fog, writes_pts, writes_depth, uses_vpos, uses_vface, uses_rel_c, uses_a0, uses_aL, uses_p0;
    int max_const;
    char err[256];
} prog;

static int parse(prog *p) {
    const uint32_t *t = p->tok; size_t n = p->ntok, i = 1;
    uint32_t ver = t[0];
    p->ps = (ver >> 16) == 0xFFFF; p->major = (ver >> 8) & 0xff; p->minor = ver & 0xff;
    if ((ver >> 16) != 0xFFFF && (ver >> 16) != 0xFFFE) { snprintf(p->err, sizeof p->err, "bad version %#x", ver); return -1; }
    int cap = 256; p->ins = malloc(sizeof(insn) * cap);
    memset(p->labels, -1, sizeof p->labels);
    while (i < n) {
        uint32_t it = t[i];
        int op = it & 0xffff;
        if (op == 0xFFFF) break;
        if (op == 0xFFFE) { i += 1 + ((it >> 16) & 0x7fff); continue; }      /* comment */
        insn in; memset(&in, 0, sizeof in);
        in.op = op; in.ctrl = (it >> 16) & 0xff; in.itok = it; in.start = (int)i;
        int len;
        if (p->major >= 2) len = (it >> 24) & 0xf;
        else {
            len = sm1_len(op, p->ps, p->minor);
            if (len < 0) { snprintf(p->err, sizeof p->err, "unknown sm1 opcode %d", op); return -1; }
            /* sm1 relative-addressed sources have no extra token; dcl in vs1.1 is usage + dst */
        }
        i++;
        size_t end = i + len;
        if (end > n) { snprintf(p->err, sizeof p->err, "truncated at op %d", op); return -1; }
        if (op == 0xFFFD) { if (p->nins == cap) p->ins = realloc(p->ins, sizeof(insn) * (cap *= 2)); p->ins[p->nins++] = in; continue; }
        if (op == 31) {                                       /* dcl: usage/sampler token + dst */
            in.extra[0] = t[i++]; in.nextra = 1;
            in.dst.tok = t[i++];
        } else if (op == 81) {                                /* def c#, 4 floats */
            in.dst.tok = t[i++]; for (int k = 0; k < 4; k++) in.extra[k] = t[i++]; in.nextra = 4;
        } else if (op == 48) {
            in.dst.tok = t[i++]; for (int k = 0; k < 4; k++) in.extra[k] = t[i++]; in.nextra = 4;
        } else if (op == 47) {
            in.dst.tok = t[i++]; in.extra[0] = t[i++]; in.nextra = 1;
        } else {
            int has_dst = !(op == 0 || op == 25 || op == 26 || op == 27 || op == 28 || op == 29 || op == 30 || op == 38 || op == 39 ||
                            op == 40 || op == 41 || op == 42 || op == 43 || op == 44 || op == 45 || op == 96 ||
                            (op == 65));
            if (op == 65) { in.dst.tok = t[i++]; }            /* texkill: the "dst" is the tested register */
            else if (has_dst) {
                in.dst.tok = t[i++];
                if ((in.dst.tok >> 13) & 1 && p->major >= 3) { in.dst.rel = t[i++]; in.dst.has_rel = 1; }
            }
            if (it & (1u << 28)) { in.pred_on = 1; in.pred.tok = t[i++]; }
            while (i < end && in.nsrc < 4) {
                param s = {t[i++], 0, 0};
                if ((s.tok >> 13) & 1) {
                    s.has_rel = 1;
                    if (p->major >= 2) s.rel = t[i++];
                    else s.rel = 0;                            /* vs1.1: implicit a0.x */
                }
                in.src[in.nsrc++] = s;
            }
            if (p->major >= 2 && i != end) i = end;
        }
        if (p->nins == cap) p->ins = realloc(p->ins, sizeof(insn) * (cap *= 2));
        p->ins[p->nins++] = in;
    }
    return 0;
}

/* ---------- declarations pass ---------- */
static void scan(prog *p) {
    p->max_const = -1;
    for (int k = 0; k < p->nins; k++) {
        insn *in = &p->ins[k];
        int dt = regtype(in->dst.tok), dn = in->dst.tok & 0x7ff;
        if (in->op == 31) {
            uint32_t u = in->extra[0];
            int usage = u & 0x1f, index = (u >> 16) & 0xf;
            if (dt == R_SAMPLER) { if (dn < 16) { p->samp_type[dn] = (u >> 27) & 0xf; p->samp_used |= 1u << dn; } }
            else if (dt == R_INPUT && !p->ps) { if (dn < 16) { p->vin[dn].used = 1; p->vin[dn].usage = usage; p->vin[dn].index = index; } }
            else if (dt == R_INPUT && p->ps) {
                if (dn < 16) { p->pin[dn].used = 1; p->pin[dn].usage = p->major >= 3 ? usage : 10; p->pin[dn].index = p->major >= 3 ? index : dn; }
            }
            else if (dt == R_ADDR && p->ps) { /* ps2 dcl t#: texcoord inputs */ }
            else if (dt == R_OUTPUT && !p->ps) { if (dn < 16) { p->vout[dn].used = 1; p->vout[dn].usage = usage; p->vout[dn].index = index; } }
            else if (dt == R_MISC) { if (dn == 0) p->uses_vpos = 1; else p->uses_vface = 1; }
            continue;
        }
        if (in->op == 81) { if (dn < 256) { for (int c = 0; c < 4; c++) memcpy(&p->defc[dn][c], &in->extra[c], 4); p->defc_set[dn] = 1; } continue; }
        if (in->op == 48) { if (dn < 16) { memcpy(p->defi[dn], in->extra, 16); p->defi_set[dn] = 1; } continue; }
        if (in->op == 47) { if (dn < 16) { p->defb[dn] = in->extra[0]; p->defb_set[dn] = 1; } continue; }
        if (in->op == 30) { int l = in->src[0].tok & 0x7ff; if (l < 2048) p->labels[l] = k; }
        if (in->dst.tok) {
            if (dt == R_TEMP) p->temps_used |= 1u << (dn & 31);
            if (dt == R_RASTOUT && dn == 1) p->writes_fog = 1;
            if (dt == R_RASTOUT && dn == 2) p->writes_pts = 1;
            if (dt == R_ATTROUT) p->outs_written |= 1u << (16 + dn);
            if (dt == R_OUTPUT && !p->ps && p->major < 3) p->texout_written |= 1u << dn;
            if (dt == R_COLOROUT) p->colors_written |= 1u << dn;
            if (dt == R_DEPTHOUT) p->writes_depth = 1;
            if (dt == R_ADDR && !p->ps) p->uses_a0 = 1;
            if (dt == R_PRED) p->uses_p0 = 1;
            if (dt == R_ADDR && p->ps && p->major < 2) p->tex_used_ps1 |= 1u << dn;
        }
        for (int s = 0; s < in->nsrc; s++) {
            int st = regtype(in->src[s].tok), sn = in->src[s].tok & 0x7ff;
            if (st == R_CONST && sn > p->max_const) p->max_const = sn;
            if (st == R_CONST && in->src[s].has_rel) p->uses_rel_c = 1;
            if (st == R_TEMP) p->temps_used |= 1u << (sn & 31);
            if (st == R_LOOP) p->uses_aL = 1;
            if (st == R_ADDR && !p->ps) p->uses_a0 = 1;
            if (st == R_MISC) { if (sn == 0) p->uses_vpos = 1; else p->uses_vface = 1; }
            if (st == R_INPUT && p->ps && p->major < 3 && sn < 2) { p->pin[sn].used = 1; p->pin[sn].usage = 10; p->pin[sn].index = sn; }
            if (st == R_ADDR && p->ps && p->major < 2) p->tex_used_ps1 |= 1u << sn;
            if (st == R_ADDR && p->ps && p->major == 2) p->tex_used_ps1 |= 1u << sn;
        }
        /* ps1.x texture instructions use the sampler of the destination register's number */
        if (p->ps && p->major < 2 && (in->op == 66 || (in->op >= 67 && in->op <= 77 && in->op != 71 && in->op != 73) || in->op == 83 || in->op == 82)) {
            p->samp_used |= 1u << dn; p->tex_used_ps1 |= 1u << dn;
        }
        if (p->ps && p->major < 2 && in->op == 64) p->tex_used_ps1 |= 1u << (p->minor >= 4 ? (in->src[0].tok & 0x7ff) : dn);
        if (p->ps && p->major < 2 && p->minor >= 4 && in->op == 66 && regtype(in->src[0].tok) == R_ADDR) p->tex_used_ps1 |= 1u << (in->src[0].tok & 0x7ff);
    }
}

/* ---------- operand formatting ---------- */
typedef struct { prog *p; sb *b; const shader_key *key; int loop_depth; char vary_prefix[8]; } gen;

static const char *SW = "xyzw";
static void swz(char *o, uint32_t tok) {
    uint32_t s = (tok >> 16) & 0xff;
    o[0] = '.'; for (int i = 0; i < 4; i++) o[1 + i] = SW[(s >> (2 * i)) & 3]; o[5] = 0;
}

static void reg_name(gen *g, char *o, size_t cap, uint32_t tok, int is_dst, const param *pr) {
    prog *p = g->p; int t = regtype(tok), n = tok & 0x7ff;
    switch (t) {
    case R_TEMP: case R_TEMPF16: snprintf(o, cap, "r%d", n); break;
    case R_INPUT:
        if (p->ps) {
            if (p->major >= 3 && pr && pr->has_rel) { snprintf(o, cap, "vin_rel_unsupported"); break; }
            snprintf(o, cap, "v%d", n);
        } else snprintf(o, cap, "v%d", n);
        break;
    case R_CONST: case R_CONST2: case R_CONST3: case R_CONST4: {
        int base = n + (t == R_CONST2 ? 2048 : t == R_CONST3 ? 4096 : t == R_CONST4 ? 6144 : 0);
        if (pr && pr->has_rel) {
            const char *idx = "a0.x";
            if (p->major >= 2) {
                int rt = regtype(pr->rel), comp = (pr->rel >> 16) & 3;
                idx = rt == R_LOOP ? "aL" : comp == 0 ? "a0.x" : comp == 1 ? "a0.y" : comp == 2 ? "a0.z" : "a0.w";
            }
            snprintf(o, cap, "C[clamp(%s + %d, 0, 255)]", idx, base);
        } else if (base < 256 && p->defc_set[base]) snprintf(o, cap, "D%d", base);
        else snprintf(o, cap, "C[%d]", base);
        break;
    }
    case R_ADDR: snprintf(o, cap, p->ps ? "t%d" : "a0f", n); if (p->ps) {} break;
    case R_RASTOUT: snprintf(o, cap, n == 0 ? "oPos" : n == 1 ? "oFog" : "oPts"); break;
    case R_ATTROUT: snprintf(o, cap, "oD%d", n); break;
    case R_OUTPUT: snprintf(o, cap, p->major >= 3 ? "o%d" : "oT%d", n); break;
    case R_CONSTINT: if (p->defi_set[n]) snprintf(o, cap, "float4(DI%d)", n); else snprintf(o, cap, "float4(I[%d])", n); break;
    case R_COLOROUT: snprintf(o, cap, "oC%d", n); break;
    case R_DEPTHOUT: snprintf(o, cap, "oDepth"); break;
    case R_SAMPLER: snprintf(o, cap, "s%d", n); break;
    case R_CONSTBOOL: snprintf(o, cap, "float4(%s)", p->defb_set[n] ? (p->defb[n] ? "1.0" : "0.0") : "0.0"); if (!p->defb_set[n]) snprintf(o, cap, "float4(B[%d] != 0u ? 1.0 : 0.0)", n); break;
    case R_LOOP: snprintf(o, cap, "float4(aL)"); break;
    case R_MISC: snprintf(o, cap, n == 0 ? "vPos" : "vFace"); break;
    case R_PRED: snprintf(o, cap, "p0"); break;
    default: snprintf(o, cap, "/*reg%d*/r0", t);
    }
    (void)is_dst;
}

/* a source operand as a float4 expression, with swizzle and modifier */
static void src(gen *g, char *o, size_t cap, const param *s) {
    char r[96], z[8]; reg_name(g, r, sizeof r, s->tok, 0, s); swz(z, s->tok);
    int t = regtype(s->tok);
    char base[160];
    if (t == R_LOOP || t == R_CONSTBOOL || t == R_CONSTINT) snprintf(base, sizeof base, "(%s)%s", r, z);
    else snprintf(base, sizeof base, "%s%s", r, z);
    switch ((s->tok >> 24) & 0xf) {
    case 0: snprintf(o, cap, "%s", base); break;
    case 1: snprintf(o, cap, "(-%s)", base); break;
    case 2: snprintf(o, cap, "(%s - 0.5)", base); break;
    case 3: snprintf(o, cap, "(-(%s - 0.5))", base); break;
    case 4: snprintf(o, cap, "(2.0 * %s - 1.0)", base); break;
    case 5: snprintf(o, cap, "(-(2.0 * %s - 1.0))", base); break;
    case 6: snprintf(o, cap, "(1.0 - %s)", base); break;
    case 7: snprintf(o, cap, "(2.0 * %s)", base); break;
    case 8: snprintf(o, cap, "(-2.0 * %s)", base); break;
    case 9: snprintf(o, cap, "(%s / %s%s.zzzz)", base, r, ""); break;
    case 10: snprintf(o, cap, "(%s / %s.wwww)", base, r); break;
    case 11: snprintf(o, cap, "abs(%s)", base); break;
    case 12: snprintf(o, cap, "(-abs(%s))", base); break;
    case 13: snprintf(o, cap, "(1.0 - %s)", base); break;      /* not (bool) */
    default: snprintf(o, cap, "%s", base);
    }
}
static void srcx(gen *g, char *o, size_t cap, const param *s) {   /* first component of the swizzled source */
    char t[256]; src(g, t, sizeof t, s); snprintf(o, cap, "(%s).x", t);
}

static void mask_str(char *o, uint32_t tok) {
    uint32_t m = (tok >> 16) & 0xf; int k = 0; o[k++] = '.';
    for (int i = 0; i < 4; i++) if (m >> i & 1) o[k++] = SW[i];
    o[k] = 0; if (k == 1) strcpy(o, ".xyzw");
}

/* write `expr` (a float4 expression) to the destination with mask, saturate and ps1.x shift */
static void store(gen *g, const insn *in, const char *expr) {
    char d[96], m[8]; reg_name(g, d, sizeof d, in->dst.tok, 1, &in->dst); mask_str(m, in->dst.tok);
    int mod = (in->dst.tok >> 20) & 0xf, shift = (in->dst.tok >> 24) & 0xf;
    char e[1200];
    const char *sc = shift == 1 ? "2.0 * " : shift == 2 ? "4.0 * " : shift == 3 ? "8.0 * " : shift == 0xF ? "0.5 * " : shift == 0xE ? "0.25 * " : shift == 0xD ? "0.125 * " : "";
    snprintf(e, sizeof e, "%s(%s)", sc, expr);
    char e2[1300];
    if (mod & 1) snprintf(e2, sizeof e2, "saturate(%s)", e); else snprintf(e2, sizeof e2, "%s", e);
    int t = regtype(in->dst.tok);
    if (t == R_RASTOUT && (in->dst.tok & 0x7ff) != 0) { sbf(g->b, "    %s = (%s).x;\n", d, e2); return; }   /* oFog, oPts scalar */
    if (t == R_DEPTHOUT) { sbf(g->b, "    %s = (%s).x;\n", d, e2); return; }
    if (t == R_ADDR && !g->p->ps) {                                   /* a0: integer register */
        char mm[8]; mask_str(mm, in->dst.tok);
        if (in->op == 46) sbf(g->b, "    a0f%s = (%s)%s; a0 = int4(round(a0f));\n", mm, e2, mm);
        else sbf(g->b, "    a0f%s = (%s)%s; a0 = int4(floor(a0f));\n", mm, e2, mm);
        return;
    }
    if (t == R_PRED) { sbf(g->b, "    p0%s = (%s)%s;\n", m, e2, m); return; }
    if (in->pred_on) {
        char pz[8]; swz(pz, in->pred.tok); int neg = ((in->pred.tok >> 24) & 0xf) == 13;
        sbf(g->b, SL_GL ? "    { float4 _v = %s; bool4 _p = %s(p0%s, float4(0.0));\n" : "    { float4 _v = %s; bool4 _p = %s(p0%s != 0.0);\n", e2, SL_GL ? (neg ? "equal" : "notEqual") : neg ? "!" : "", pz);
        for (int i = 0; i < 4; i++) if (((in->dst.tok >> 16) >> i) & 1) sbf(g->b, "      if (_p.%c) %s.%c = _v.%c;\n", SW[i], d, SW[i], SW[i]);
        sbf(g->b, "    }\n");
        return;
    }
    sbf(g->b, "    %s%s = (%s)%s;\n", d, m, e2, m);
}

/* a component by component choice, `no` or `yes`, by comparing two float4 expressions */
static void choose(char *o, size_t cap, const char *no, const char *yes, const char *x, const char *cmp, const char *y) {
    if (!SL_GL) { snprintf(o, cap, "select(%s, %s, %s %s %s)", no, yes, x, cmp, y); return; }
    const char *f = !strcmp(cmp, "<") ? "lessThan" : !strcmp(cmp, "<=") ? "lessThanEqual" : !strcmp(cmp, ">") ? "greaterThan" : !strcmp(cmp, ">=") ? "greaterThanEqual" : !strcmp(cmp, "==") ? "equal" : !strcmp(cmp, "!=") ? "notEqual" : 0;
    if (f) snprintf(o, cap, "mix(%s, %s, %s(%s, float4(%s)))", no, yes, f, x, y); else snprintf(o, cap, "%s", no);
}
static const char *cmp_op(int c) { return c == 1 ? ">" : c == 2 ? "==" : c == 3 ? ">=" : c == 4 ? "<" : c == 5 ? "!=" : c == 6 ? "<=" : "false&&"; }

/* sample sampler `sn` at float4 coords `co`; mode 0 plain, 1 projected, 2 bias (w), 3 lod (w), 4 grad */
static void sample(gen *g, char *o, size_t cap, int sn, const char *co, int mode, const char *gx, const char *gy) {
    int ty = g->p->samp_type[sn]; if (!ty) ty = g->key->samp_kind[sn] ? g->key->samp_kind[sn] : 2;
    int depth = (g->key->depth_mask >> sn) & 1;
    char c[512];
    if (SL_GL) {                               /* a sampler holds its texture here, and says its level in the function's name */
        if (depth && ty == 2) {
            if (mode == 1) snprintf(o, cap, "float4(textureLod(s%d, float3((%s).xy, (%s).z) / (%s).w, 0.0))", sn, co, co, co);
            else snprintf(o, cap, "float4(textureLod(s%d, (%s).xyz, 0.0))", sn, co);
            return;
        }
        const char *w = ty == 3 || ty == 4 ? "xyz" : "xy";
        if (mode == 1) snprintf(c, sizeof c, "(%s).%s / (%s).w", co, w, co); else snprintf(c, sizeof c, "(%s).%s", co, w);
        if (mode == 3) snprintf(o, cap, "srgb_in(textureLod(s%d, %s, (%s).w), %d)", sn, c, co, sn);
        else if (!g->p->ps) snprintf(o, cap, "srgb_in(textureLod(s%d, %s, 0.0), %d)", sn, c, sn);
        else if (mode == 4) snprintf(o, cap, "srgb_in(textureGrad(s%d, %s, (%s).%s, (%s).%s), %d)", sn, c, gx, w, gy, w, sn);
        else if (mode == 2) snprintf(o, cap, "srgb_in(texture(s%d, %s, (%s).w + drv.lodbias[%d].%c), %d)", sn, c, co, sn / 4, SW[sn % 4], sn);
        else snprintf(o, cap, "srgb_in(texture(s%d, %s, drv.lodbias[%d].%c), %d)", sn, c, sn / 4, SW[sn % 4], sn);
        return;
    }
    if (depth && ty == 2) {
        /* hardware shadow map: compare against z (projected) */
        if (mode == 1) snprintf(o, cap, "float4(s%d.sample_compare(ss%d, (%s).xy / (%s).w, saturate((%s).z / (%s).w)))", sn, sn, co, co, co, co);
        else snprintf(o, cap, "float4(s%d.sample_compare(ss%d, (%s).xy, saturate((%s).z)))", sn, sn, co, co);
        return;
    }
    const char *sw = ty == 3 || ty == 4 ? "xyz" : "xy";
    if (mode == 1) snprintf(c, sizeof c, "(%s).%s / (%s).w", co, sw, co); else snprintf(c, sizeof c, "(%s).%s", co, sw);
    char opt[256] = "";
    if (mode == 2) snprintf(opt, sizeof opt, ", bias((%s).w + drv.lodbias[%d / 4][%d %% 4])", co, sn, sn);
    else if (mode == 3) snprintf(opt, sizeof opt, ", level((%s).w)", co);
    else if (mode == 4) {
        if (ty == 3) snprintf(opt, sizeof opt, ", gradientcube((%s).xyz, (%s).xyz)", gx, gy);
        else if (ty == 4) snprintf(opt, sizeof opt, ", gradient3d((%s).xyz, (%s).xyz)", gx, gy);
        else snprintf(opt, sizeof opt, ", gradient2d((%s).xy, (%s).xy)", gx, gy);
    } else if (g->p->ps) snprintf(opt, sizeof opt, ", bias(drv.lodbias[%d / 4][%d %% 4])", sn, sn);
    if (!g->p->ps && mode != 3) snprintf(opt, sizeof opt, ", level(0.0)");
    snprintf(o, cap, "srgb_in(s%d.sample(ss%d, %s%s), %d, drv)", sn, sn, c, opt, sn);
}

static void emit_body(gen *g, int from, int to, int depth);

static void emit_insn(gen *g, int k, int depth) {
    prog *p = g->p; insn *in = &p->ins[k];
    char a[512], b[512], c[512], d[512], e[3000];
    const param *S = in->src;
    switch (in->op) {
    case 0: case 31: case 81: case 48: case 47: case 0xFFFD: return;
    case 1: src(g, a, sizeof a, &S[0]); store(g, in, a); return;
    case 2: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "%s + %s", a, b); store(g, in, e); return;
    case 3: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "%s - %s", a, b); store(g, in, e); return;
    case 4: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); src(g, c, sizeof c, &S[2]); snprintf(e, sizeof e, "fma(%s, %s, %s)", a, b, c); store(g, in, e); return;
    case 5: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "%s * %s", a, b); store(g, in, e); return;
    case 6: srcx(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "float4(d3d_rcp(%s))", a); store(g, in, e); return;
    case 7: srcx(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "float4(d3d_rsq(%s))", a); store(g, in, e); return;
    case 8: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "float4(dot((%s).xyz, (%s).xyz))", a, b); store(g, in, e); return;
    case 9: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "float4(dot(%s, %s))", a, b); store(g, in, e); return;
    case 10: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "min(%s, %s)", a, b); store(g, in, e); return;
    case 11: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "max(%s, %s)", a, b); store(g, in, e); return;
    case 12: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); choose(e, sizeof e, "float4(0.0)", "float4(1.0)", a, "<", b); store(g, in, e); return;
    case 13: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); choose(e, sizeof e, "float4(0.0)", "float4(1.0)", a, ">=", b); store(g, in, e); return;
    case 14: case 78: srcx(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "float4(exp2(%s))", a); store(g, in, e); return;
    case 15: case 79: srcx(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "float4(d3d_log(%s))", a); store(g, in, e); return;
    case 16: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "d3d_lit(%s)", a); store(g, in, e); return;
    case 17: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "float4(1.0, (%s).y * (%s).y, (%s).z, (%s).w)", a, b, a, b); store(g, in, e); return;
    case 18: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); src(g, c, sizeof c, &S[2]); snprintf(e, sizeof e, "mix(%s, %s, %s)", c, b, a); store(g, in, e); return;
    case 19: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "(%s - floor(%s))", a, a); store(g, in, e); return;
    case 20: case 21: case 22: case 23: case 24: {
        int rows = in->op == 20 ? 4 : in->op == 21 ? 3 : in->op == 22 ? 4 : in->op == 23 ? 3 : 2;
        int dp4 = in->op == 20 || in->op == 21;
        src(g, a, sizeof a, &S[0]);
        char parts[4][400];
        for (int r = 0; r < rows; r++) {
            param m = S[1]; m.tok = (m.tok & ~0x7ffu) | ((m.tok & 0x7ff) + r);
            src(g, b, sizeof b, &m);
            snprintf(parts[r], sizeof parts[r], dp4 ? "dot(%s, %s)" : "dot((%s).xyz, (%s).xyz)", a, b);
        }
        if (rows == 4) snprintf(e, sizeof e, "float4(%s, %s, %s, %s)", parts[0], parts[1], parts[2], parts[3]);
        else if (rows == 3) snprintf(e, sizeof e, "float4(%s, %s, %s, 0.0)", parts[0], parts[1], parts[2]);
        else snprintf(e, sizeof e, "float4(%s, %s, 0.0, 0.0)", parts[0], parts[1]);
        store(g, in, e); return;
    }
    case 25: case 26: {                                             /* call / callnz: inline the subroutine */
        int l = S[0].tok & 0x7ff; int at = l < 2048 ? p->labels[l] : -1;
        if (at < 0 || depth > 8) { sbf(g->b, "    /* call to missing label %d */\n", l); return; }
        int end = at + 1; while (end < p->nins && p->ins[end].op != 30) end++;
        if (in->op == 26) {
            src(g, a, sizeof a, &S[1]);
            int neg = ((S[1].tok >> 24) & 0xf) == 13;
            sbf(g->b, "    if (%s(%s).x != 0.0) {\n", neg ? "0.0 == " : "", a);
        } else sbf(g->b, "    {\n");
        sbf(g->b, "    do {\n");
        emit_body(g, at + 1, end, depth + 1);
        sbf(g->b, "    } while (false);\n    }\n");
        return;
    }
    case 27: {                                                      /* loop aL, i# */
        int n = S[1].tok & 0x7ff; char iv[32]; snprintf(iv, sizeof iv, p->defi_set[n] ? "DI%d" : "I[%d]", n);
        sbf(g->b, "    { int _lc%d = %s.x; aL = %s.y; for (int _li%d = 0; _li%d < min(_lc%d, 255); _li%d++, aL += %s.z) {\n",
            depth * 8 + g->loop_depth, iv, iv, g->loop_depth, g->loop_depth, depth * 8 + g->loop_depth, g->loop_depth, iv);
        g->loop_depth++; return;
    }
    case 38: {                                                      /* rep i# */
        int n = S[0].tok & 0x7ff; char iv[32]; snprintf(iv, sizeof iv, p->defi_set[n] ? "DI%d" : "I[%d]", n);
        sbf(g->b, "    { for (int _ri%d = 0; _ri%d < min(%s.x, 255); _ri%d++) {\n", g->loop_depth, g->loop_depth, iv, g->loop_depth);
        g->loop_depth++; return;
    }
    case 29: case 39: g->loop_depth--; sbf(g->b, "    } }\n"); return;
    case 28: if (depth > 0) sbf(g->b, "    break;\n"); return;   /* ret: leave the inlined subroutine (do/while) */
    case 30: return;
    case 40: { src(g, a, sizeof a, &S[0]); sbf(g->b, "    if ((%s).x != 0.0) {\n", a); return; }
    case 41: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); sbf(g->b, "    if ((%s).x %s (%s).x) {\n", a, cmp_op(in->ctrl), b); return;
    case 42: sbf(g->b, "    } else {\n"); return;
    case 43: sbf(g->b, "    }\n"); return;
    case 44: sbf(g->b, "    break;\n"); return;
    case 45: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); sbf(g->b, "    if ((%s).x %s (%s).x) break;\n", a, cmp_op(in->ctrl), b); return;
    case 96: { src(g, a, sizeof a, &S[0]); sbf(g->b, "    if ((%s).x != 0.0) break;\n", a); return; }
    case 32: srcx(g, a, sizeof a, &S[0]); srcx(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "float4(pow(abs(%s), %s))", a, b); store(g, in, e); return;
    case 33: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); snprintf(e, sizeof e, "float4(cross((%s).xyz, (%s).xyz), 0.0)", a, b); store(g, in, e); return;
    case 34: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "sign(%s)", a); store(g, in, e); return;
    case 35: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "abs(%s)", a); store(g, in, e); return;
    case 36: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "float4((%s).xyz * d3d_rsq(dot((%s).xyz, (%s).xyz)), (%s).w * d3d_rsq(dot((%s).xyz, (%s).xyz)))", a, a, a, a, a, a); store(g, in, e); return;
    case 37: srcx(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "float4(cos(%s), sin(%s), 0.0, 0.0)", a, a); store(g, in, e); return;
    case 46: src(g, a, sizeof a, &S[0]); store(g, in, a); return;
    case 88: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); src(g, c, sizeof c, &S[2]); choose(e, sizeof e, c, b, a, ">=", "0.0"); store(g, in, e); return;
    case 80:
        src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); src(g, c, sizeof c, &S[2]);
        if (p->ps && p->major == 1 && p->minor < 4) snprintf(e, sizeof e, SL_GL ? "mix(%s, %s, bool4((%s).w > 0.5))" : "select(%s, %s, bool4((%s).w > 0.5))", c, b, a);
        else choose(e, sizeof e, c, b, a, ">", "0.5");
        store(g, in, e); return;
    case 90: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); srcx(g, c, sizeof c, &S[2]); snprintf(e, sizeof e, "float4(dot((%s).xy, (%s).xy) + %s)", a, b, c); store(g, in, e); return;
    case 91: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "dfdx(%s)", a); store(g, in, e); return;
    case 92: src(g, a, sizeof a, &S[0]); snprintf(e, sizeof e, "dfdy(%s)", a); store(g, in, e); return;
    case 94: src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); choose(e, sizeof e, "float4(0.0)", "float4(1.0)", a, cmp_op(in->ctrl), b); store(g, in, e); return;
    case 65: {                                                      /* texkill */
        char r[96]; reg_name(g, r, sizeof r, in->dst.tok, 0, 0);
        if (p->major >= 2) sbf(g->b, SL_GL ? "    if (any(lessThan(%s, float4(0.0)))) discard_fragment();\n" : "    if (any(%s < 0.0)) discard_fragment();\n", r);
        else sbf(g->b, SL_GL ? "    if (any(lessThan(%s.xyz, float3(0.0)))) discard_fragment();\n" : "    if (any(%s.xyz < 0.0)) discard_fragment();\n", r);
        return;
    }
    case 66: {                                                      /* texld (ps2+: dst, coord, sampler) / tex (ps1) */
        if (p->major >= 2) {
            int sn = S[1].tok & 0x7ff; src(g, a, sizeof a, &S[0]);
            int mode = in->ctrl == 1 ? 1 : in->ctrl == 2 ? 2 : 0;
            sample(g, e, sizeof e, sn, a, mode, 0, 0);
            /* the sampler swizzle applies to the result */
            char z[8]; swz(z, S[1].tok); char e2[3100]; snprintf(e2, sizeof e2, "(%s)%s", e, z);
            store(g, in, e2);
        } else if (p->minor >= 4) {                                 /* ps1.4 texld r#, t#/r# */
            int sn = in->dst.tok & 0x7ff; char r[96];
            reg_name(g, r, sizeof r, S[0].tok, 0, 0);
            int m = (S[0].tok >> 24) & 0xf;
            char co[200]; if (m == 9) snprintf(co, sizeof co, "float4(%s.xy / %s.z, 0.0, 1.0)", r, r); else if (m == 10) snprintf(co, sizeof co, "float4(%s.xyz / %s.w, 1.0)", r, r); else snprintf(co, sizeof co, "%s", r);
            sample(g, e, sizeof e, sn, co, 0, 0, 0); store(g, in, e);
        } else {                                                    /* ps1.1-1.3 tex t#: sample with texcoord # */
            int sn = in->dst.tok & 0x7ff; char co[32]; snprintf(co, sizeof co, "tc%d", sn);
            sample(g, e, sizeof e, sn, co, g->key->proj_mask >> sn & 1, 0, 0); store(g, in, e);
        }
        return;
    }
    case 64: {                                                      /* texcoord (ps1.1-1.3) / texcrd (ps1.4) */
        if (p->minor >= 4) {
            char r[96]; reg_name(g, r, sizeof r, S[0].tok, 0, 0); int m = (S[0].tok >> 24) & 0xf;
            if (m == 9) snprintf(e, sizeof e, "float4(%s.xy / %s.z, 1.0, 1.0)", r, r); else if (m == 10) snprintf(e, sizeof e, "float4(%s.xyz / %s.w, 1.0)", r, r);
            else snprintf(e, sizeof e, "float4(%s.xyz, 1.0)", r);
        } else snprintf(e, sizeof e, "float4(saturate(tc%d.xyz), 1.0)", in->dst.tok & 0x7ff);
        store(g, in, e); return;
    }
    case 95: { int sn = S[1].tok & 0x7ff; src(g, a, sizeof a, &S[0]); sample(g, e, sizeof e, sn, a, 3, 0, 0); char z[8]; swz(z, S[1].tok); char e2[3100]; snprintf(e2, sizeof e2, "(%s)%s", e, z); store(g, in, e2); return; }
    case 93: { int sn = S[1].tok & 0x7ff; src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[2]); src(g, c, sizeof c, &S[3]); sample(g, e, sizeof e, sn, a, 4, b, c); store(g, in, e); return; }
    case 89: { src(g, a, sizeof a, &S[0]); src(g, b, sizeof b, &S[1]); int st = in->dst.tok & 0x7ff;
        snprintf(e, sizeof e, "float4((%s).x + drv.bumpmat[%d].x * (%s).x + drv.bumpmat[%d].z * (%s).y, (%s).y + drv.bumpmat[%d].y * (%s).x + drv.bumpmat[%d].w * (%s).y, 0.0, 0.0)", a, st, b, st, b, a, st, b, st, b);
        store(g, in, e); return; }
    case 67: case 68: {                                             /* texbem(l) t(dst), t(src) */
        int sn = in->dst.tok & 0x7ff; char r[96]; reg_name(g, r, sizeof r, S[0].tok, 0, 0);
        snprintf(d, sizeof d, "float4(tc%d.x + drv.bumpmat[%d].x * %s.x + drv.bumpmat[%d].z * %s.y, tc%d.y + drv.bumpmat[%d].y * %s.x + drv.bumpmat[%d].w * %s.y, 0.0, 1.0)", sn, sn, r, sn, r, sn, sn, r, sn, r);
        sample(g, e, sizeof e, sn, d, 0, 0, 0);
        if (in->op == 68) { char e2[3200]; snprintf(e2, sizeof e2, "float4((%s).rgb * saturate(%s.z * drv.bumpmat[%d + 8].x + drv.bumpmat[%d + 8].y), (%s).a)", e, r, sn, sn, e); store(g, in, e2); }
        else store(g, in, e);
        return;
    }
    case 69: case 70: case 82: {                                    /* texreg2ar / texreg2gb / texreg2rgb */
        int sn = in->dst.tok & 0x7ff; char r[96]; reg_name(g, r, sizeof r, S[0].tok, 0, 0);
        snprintf(d, sizeof d, in->op == 69 ? "float4(%s.w, %s.x, 0.0, 1.0)" : in->op == 70 ? "float4(%s.y, %s.z, 0.0, 1.0)" : "float4(%s.xyz, 1.0)", r, r);
        sample(g, e, sizeof e, sn, d, 0, 0, 0); store(g, in, e); return;
    }
    /* ps1.1-1.3 texture matrix ops. texm3x2pad/texm3x3pad tN, tS compute one row, dot(texcoord N, tS); the last
       instruction of the group (its register is the pad's + rows - 1) computes the final row and uses all of them.
       A pad's row is its register minus the group's first register. */
    case 71: case 73: {
        int dn = in->dst.tok & 0x7ff, last = -1, rows = in->op == 71 ? 2 : 3; char r[96]; reg_name(g, r, sizeof r, S[0].tok, 0, 0);
        for (int j = k + 1; j < p->nins && j < k + 3; j++) { int o = p->ins[j].op; if (o == 72 || o == 74 || o == 76 || o == 77 || o == 84 || o == 86) { last = p->ins[j].dst.tok & 0x7ff; break; } }
        int row = last < 0 ? 0 : dn - (last - rows + 1); if (row < 0 || row >= rows) row = 0;
        sbf(g->b, "    tm[%d] = dot(tc%d.xyz, %s.xyz);\n", row, dn, r);
        return;
    }
    case 72: case 74: case 86: case 76: case 77: case 84: {
        int dn = in->dst.tok & 0x7ff, rows = in->op == 72 || in->op == 84 ? 2 : 3; char r[96]; reg_name(g, r, sizeof r, S[0].tok, 0, 0);
        sbf(g->b, "    tm[%d] = dot(tc%d.xyz, %s.xyz);\n", rows - 1, dn, r);
        if (in->op == 72) { sample(g, e, sizeof e, dn, "float4(tm[0], tm[1], 0.0, 1.0)", 0, 0, 0); store(g, in, e); return; }   /* texm3x2tex */
        if (in->op == 84) {                                         /* texm3x2depth: z/w into the register; depth output is not written */
            snprintf(e, sizeof e, "float4(tm[1] == 0.0 ? 1.0 : tm[0] / tm[1])"); store(g, in, e); return; }
        if (in->op == 86) { store(g, in, "float4(tm[0], tm[1], tm[2], 1.0)"); return; }                                          /* texm3x3 */
        if (in->op == 74) { sample(g, e, sizeof e, dn, "float4(tm[0], tm[1], tm[2], 1.0)", 0, 0, 0); store(g, in, e); return; }  /* texm3x3tex */
        /* texm3x3spec (eye from a constant) / texm3x3vspec (eye from the three texcoords' w): reflect the eye about the normal */
        char eye[160];
        if (in->op == 76) { char c[96]; src(g, c, sizeof c, &S[1]); snprintf(eye, sizeof eye, "(%s).xyz", c); }
        else snprintf(eye, sizeof eye, "float3(tc%d.w, tc%d.w, tc%d.w)", dn - 2, dn - 1, dn);
        sbf(g->b, "    { float3 n = float3(tm[0], tm[1], tm[2]), ey = %s; float3 rf = 2.0 * n * dot(n, ey) / max(dot(n, n), 1e-20) - ey;\n", eye);
        sample(g, e, sizeof e, dn, "float4(rf, 1.0)", 0, 0, 0); store(g, in, e); sbf(g->b, "    }\n");
        return;
    }
    case 83: {                                                      /* texdp3tex: sample at (dot(texcoord, src), 0) */
        int dn = in->dst.tok & 0x7ff; char r[96], co[200]; reg_name(g, r, sizeof r, S[0].tok, 0, 0);
        snprintf(co, sizeof co, "float4(dot(tc%d.xyz, %s.xyz), 0.0, 0.0, 1.0)", dn, r); sample(g, e, sizeof e, dn, co, 0, 0, 0); store(g, in, e); return;
    }
    case 85: {                                                      /* texdp3: the dot product, replicated */
        int dn = in->dst.tok & 0x7ff; char r[96]; reg_name(g, r, sizeof r, S[0].tok, 0, 0);
        snprintf(e, sizeof e, "float4(dot(tc%d.xyz, %s.xyz))", dn, r); store(g, in, e); return;
    }
    case 87:
        sbf(g->b, "    /* ps1.4 texdepth not supported */\n");
        snprintf(p->err, sizeof p->err, "unsupported ps1.x texture op %d", in->op);
        return;
    default:
        sbf(g->b, "    /* unsupported opcode %d */\n", in->op);
        snprintf(p->err, sizeof p->err, "unsupported opcode %d", in->op);
    }
    (void)d;
}

static void emit_body(gen *g, int from, int to, int depth) {
    prog *p = g->p;
    for (int k = from; k < to; k++) {
        if (p->ins[k].op == 30 && depth == 0) {             /* subroutine bodies follow the main ret; skip them */
            int e = k + 1; while (e < to && p->ins[e].op != 30) e++;
            k = e - 1; continue;
        }
        if (p->ins[k].op == 28 && depth == 0) break;        /* main ret */
        if (p->ins[k].op == 30) break;
        emit_insn(g, k, depth);
    }
}

/* ---------- shared prelude ---------- */
static const char *PRELUDE = SL_GL ? SL_GLSL_PRELUDE
"float d3d_rcp(float x) { return x == 1.0 ? 1.0 : 1.0 / x; }\n"
"float d3d_rsq(float x) { float a = abs(x); return a == 1.0 ? 1.0 : inversesqrt(a); }\n"
"float d3d_log(float x) { float a = abs(x); return a == 0.0 ? uintBitsToFloat(0xff800000u) : log2(a); }\n"
"float4 d3d_lit(float4 s) { float4 d = float4(1.0, 0.0, 0.0, 1.0); if (s.x > 0.0) { d.y = s.x; if (s.y > 0.0) d.z = pow(s.y, clamp(s.w, -127.9961, 127.9961)); } return d; }\n"
"float4 srgb_in(float4 c, int s) { return ((drv.misc.y >> s) & 1u) != 0u ? float4(s2l(c.rgb), c.a) : c; }\n" :
"#include <metal_stdlib>\nusing namespace metal;\n"
"struct Drv { float4 pixofs; float4 fogcolor; float4 fogparams; float4 alphatest; float4 clip[6]; uint4 misc; float4 lodbias[4]; float4 bumpmat[16]; float4 ffmisc; };\n"
"static inline float d3d_rcp(float x) { return x == 1.0 ? 1.0 : 1.0 / x; }\n"
"static inline float d3d_rsq(float x) { float a = abs(x); return a == 1.0 ? 1.0 : rsqrt(a); }\n"
"static inline float d3d_log(float x) { float a = abs(x); return a == 0.0 ? -INFINITY : log2(a); }\n"
"static inline float4 d3d_lit(float4 s) { float4 d = float4(1.0, 0.0, 0.0, 1.0); if (s.x > 0.0) { d.y = s.x; if (s.y > 0.0) d.z = pow(s.y, clamp(s.w, -127.9961, 127.9961)); } return d; }\n"
"static inline float3 s2l(float3 c) { return select(pow((c + 0.055) / 1.055, 2.4), c / 12.92, c <= 0.04045); }\n"
"static inline float3 l2s(float3 c) { c = saturate(c); return select(1.055 * pow(c, 1.0/2.4) - 0.055, c * 12.92, c <= 0.0031308); }\n"
"static inline float4 srgb_in(float4 c, int s, constant Drv &drv) { return (drv.misc.y >> s) & 1 ? float4(s2l(c.rgb), c.a) : c; }\n";

static const char *usage_name(int u) {
    static const char *n[] = {"pos", "bw", "bi", "nrm", "psz", "tex", "tan", "bin", "tf", "post", "col", "fog", "dep", "smp"};
    return u >= 0 && u < 14 ? n[u] : "unk";
}

/* the varying slot name for (usage, index) */
static void vary_name(char *o, size_t cap, int usage, int index) { snprintf(o, cap, "%s%d", usage_name(usage), index); }

/* decide the vertex outputs of a vs (as (usage,index) pairs) */
typedef struct { int usage, index; char reg[16]; } vout;
static int vs_outputs(prog *p, vout *o) {
    int n = 0;
    if (p->major >= 3) {
        for (int i = 0; i < 16; i++) if (p->vout[i].used && !(p->vout[i].usage == 0 && p->vout[i].index == 0) && p->vout[i].usage != 9) {
            o[n].usage = p->vout[i].usage; o[n].index = p->vout[i].index; snprintf(o[n].reg, 16, "o%d", i); n++;
        }
    } else {
        for (int i = 0; i < 8; i++) if (p->texout_written >> i & 1) { o[n].usage = 5; o[n].index = i; snprintf(o[n].reg, 16, "oT%d", i); n++; }
        for (int i = 0; i < 2; i++) if (p->outs_written >> (16 + i) & 1) { o[n].usage = 10; o[n].index = i; snprintf(o[n].reg, 16, "oD%d", i); n++; }
    }
    return n;
}
static int vs3_pos_reg(prog *p) {
    for (int i = 0; i < 16; i++) if (p->vout[i].used && (p->vout[i].usage == 0 || p->vout[i].usage == 9) && p->vout[i].index == 0) return i;
    return -1;
}

static void declare_temps(gen *g) {
    prog *p = g->p;
    sbf(g->b, "    float4 r0 = float4(0.0), r1 = float4(0.0), r2 = float4(0.0), r3 = float4(0.0), r4 = float4(0.0), r5 = float4(0.0), r6 = float4(0.0), r7 = float4(0.0);\n");
    for (int i = 8; i < 32; i++) if (p->temps_used >> i & 1) sbf(g->b, "    float4 r%d = float4(0.0);\n", i);
    sbf(g->b, "    float4 a0f = float4(0.0); int4 a0 = int4(0); int aL = 0; float4 p0 = float4(0.0);%s\n", SL_GL ? "" : " (void)a0f; (void)a0; (void)aL; (void)p0;");
    for (int i = 0; i < 256; i++) if (p->defc_set[i])
        sbf(g->b, "    const float4 D%d = float4(%.9g, %.9g, %.9g, %.9g);\n", i, p->defc[i][0], p->defc[i][1], p->defc[i][2], p->defc[i][3]);
    for (int i = 0; i < 16; i++) if (p->defi_set[i]) sbf(g->b, "    const int4 DI%d = int4(%d, %d, %d, %d);\n", i, p->defi[i][0], p->defi[i][1], p->defi[i][2], p->defi[i][3]);
}

/* ---------- vertex shader ---------- */
int attr_slot_for(int usage, int index) {
    switch (usage) {
    case 0: case 9: return index == 0 ? 0 : index == 1 ? 18 : -1;      /* POSITION / POSITIONT */
    case 1: return index == 0 ? 1 : index == 1 ? 26 : -1;               /* BLENDWEIGHT */
    case 2: return index == 0 ? 2 : index == 1 ? 27 : -1;               /* BLENDINDICES */
    case 3: return index == 0 ? 3 : index == 1 ? 19 : -1;               /* NORMAL */
    case 4: return index == 0 ? 4 : -1;                                 /* PSIZE */
    case 10: return index == 0 ? 5 : index == 1 ? 6 : index == 2 ? 24 : index == 3 ? 25 : -1;   /* COLOR (vegetation uses COLOR2) */
    case 6: return index == 0 ? 7 : -1;                                 /* TANGENT */
    case 7: return index == 0 ? 8 : -1;                                 /* BINORMAL */
    case 11: return index == 0 ? 9 : -1;                                /* FOG */
    case 5: return index < 8 ? 10 + index : index < 12 ? 20 + (index - 8) : -1;   /* TEXCOORD0-11 */
    case 8: return index == 0 ? 28 : -1;                                /* TESSFACTOR */
    case 12: return index == 0 ? 29 : -1;                               /* DEPTH */
    default: return -1;
    }
}
/* the size of C[] in GLSL: what the code can read, as shader_info gives the device */
static int vs_consts(prog *p) { return p->uses_rel_c || p->max_const > 251 ? 256 : p->max_const + 5; }
static char *gen_vs(prog *p, const shader_key *key, const vlink *pslink) {
    sb b = {0}; gen g = {p, &b, key, 0, ""};
    sbf(&b, "%s", PRELUDE);
    vout outs[32]; int nout = vs_outputs(p, outs);
    /* the varying struct carries everything the vs writes and everything the paired ps reads */
    vout all[48]; int nall = 0;
    for (int i = 0; i < nout; i++) all[nall++] = outs[i];
    /* shader model 1/2: always carry the full standard set (oT0-7, oD0-1; unwritten ones are 0) so the vertex shader
       links with any pixel shader and compiles exactly once */
    if (p->major < 3) {
        for (int i = 0; i < 10; i++) {
            int u = i < 8 ? 5 : 10, x = i < 8 ? i : i - 8, found = 0;
            for (int j = 0; j < nall; j++) if (all[j].usage == u && all[j].index == x) found = 1;
            if (!found) { all[nall].usage = u; all[nall].index = x; snprintf(all[nall].reg, 16, i < 8 ? "oT%d" : "oD%d", x); nall++; }
        }
    }
    for (int i = 0; pslink && i < pslink->n; i++) {
        int found = 0; for (int j = 0; j < nall; j++) if (all[j].usage == pslink->usage[i] && all[j].index == pslink->index[i]) found = 1;
        if (!found && nall < 48) { all[nall].usage = pslink->usage[i]; all[nall].index = pslink->index[i]; all[nall].reg[0] = 0; nall++; }
    }
    if (SL_GL) {                               /* the program's own numbers for inputs; 16 is all WebGL has */
        for (int i = 0; i < nall; i++) { char vn[16]; vary_name(vn, sizeof vn, all[i].usage, all[i].index); sbf(&b, "out float4 V_%s;\n", vn); }
        sbf(&b, SL_GLSL_VS "out float V_fog;\nout float4 V_clip;\nuniform float4 C[%d];\nuniform int4 I[16];\nuniform uint B[16];\nuniform uint bgra;\n", vs_consts(p));
        for (int i = 0; i < 16; i++) if (p->vin[i].used && attr_slot_for(p->vin[i].usage, p->vin[i].index) >= 0) sbf(&b, "layout(location = %d) in float4 A%d;\n", i, i);
        for (int s = 0; s < 4; s++) if (p->samp_used >> s & 1) sbf(&b, "uniform sampler2D s%d;\n", s);
        sbf(&b, "void main() {\n");
        declare_temps(&g);
        goto body;
    }
    sbf(&b, "struct V2F {\n    float4 pos [[position]];\n");
    for (int i = 0; i < nall; i++) { char vn[16]; vary_name(vn, sizeof vn, all[i].usage, all[i].index); sbf(&b, "    float4 %s [[user(%s)]];\n", vn, vn); }
    sbf(&b, "    float fog [[user(fog)]];\n    float clip [[clip_distance]] [6];\n");
    if (key->points) sbf(&b, "    float psize [[point_size]];\n");
    sbf(&b, "};\n");
    int nattr = 0;
    /* inputs sit at fixed slots by usage (attr_slot_for): the vertex descriptor adapts each layout to them, and
       inputs a layout lacks read the constant (0,0,0,1) buffer, so one compiled shader serves every layout */
    for (int i = 0; i < 16; i++) if (p->vin[i].used && attr_slot_for(p->vin[i].usage, p->vin[i].index) >= 0) nattr++;
    if (nattr) {
        sbf(&b, "struct VSIn {\n");
        for (int i = 0; i < 16; i++) if (p->vin[i].used && attr_slot_for(p->vin[i].usage, p->vin[i].index) >= 0)
            sbf(&b, "    float4 v%d [[attribute(%d)]];\n", i, attr_slot_for(p->vin[i].usage, p->vin[i].index));
        sbf(&b, "};\n");
    }
    sbf(&b, "vertex V2F %s(%sconstant float4 *C [[buffer(0)]], constant int4 *I [[buffer(1)]], constant uint *B [[buffer(2)]], constant Drv &drv [[buffer(3)]]",
        key->fname[0] ? key->fname : "vs_main", nattr ? "VSIn in [[stage_in]], " : "");
    for (int s = 0; s < 4; s++) if (p->samp_used >> s & 1) sbf(&b, ", texture2d<float> s%d [[texture(%d)]], sampler ss%d [[sampler(%d)]]", s, s, s, s);
    sbf(&b, ") {\n    V2F out;\n");
    declare_temps(&g);
body:
    for (int i = 0; i < 16; i++) {
        if (!p->vin[i].used) continue;
        if (attr_slot_for(p->vin[i].usage, p->vin[i].index) >= 0) sbf(&b, SL_GL ? "    float4 v%d = ((bgra >> %d) & 1u) != 0u ? A%d.zyxw : A%d;\n" : "    float4 v%d = in.v%d;\n", i, i, i, i);
        else sbf(&b, "    float4 v%d = float4(0.0, 0.0, 0.0, 1.0);\n", i);
    }
    if (p->major >= 3) { for (int i = 0; i < 16; i++) if (p->vout[i].used) sbf(&b, "    float4 o%d = float4(0.0);\n", i); }
    else {
        sbf(&b, "    float4 oPos = float4(0.0, 0.0, 0.0, 1.0); float oFog = 1.0; float oPts = 1.0; float4 oD0 = float4(0.0), oD1 = float4(0.0);%s\n", SL_GL ? "" : " (void)oPts;");
        for (int i = 0; i < 8; i++) sbf(&b, "    float4 oT%d = float4(0.0);\n", i);
    }
    emit_body(&g, 0, p->nins, 0);
    if (p->major >= 3) {
        int pr = vs3_pos_reg(p); sbf(&b, "    float4 oPos = %s%d;\n", pr >= 0 ? "o" : "float4(0.0,0.0,0.0,1.0) + 0.0*", pr >= 0 ? pr : 0);
        int fogr = -1; for (int i = 0; i < 16; i++) if (p->vout[i].used && p->vout[i].usage == 11) fogr = i;
        sbf(&b, "    float oFog = %s;\n", fogr >= 0 ? "0.0" : "1.0");
        if (fogr >= 0) sbf(&b, "    oFog = o%d.x;\n", fogr);
    }
    for (int i = 0; i < nall; i++) {
        char vn[16]; vary_name(vn, sizeof vn, all[i].usage, all[i].index);
        const char *at = SL_GL ? "V_" : "out.";
        if (all[i].reg[0]) sbf(&b, "    %s%s = %s;\n", at, vn, all[i].reg);
        else sbf(&b, "    %s%s = float4(0.0);\n", at, vn);
    }
    if (SL_GL) {
        sbf(&b, "    V_fog = oFog;\n    V_clip = oPos;\n");
        if (key->points) sbf(&b, "    gl_PointSize = max(drv.ffmisc.x, 1.0);\n");
        sbf(&b, SL_GLSL_POSITION "}\n", "oPos", "oPos", "oPos", "oPos", "oPos", "oPos", "oPos"); return b.s;
    }
    sbf(&b, "    out.fog = oFog;\n");
    if (key->points) sbf(&b, "    out.psize = %s;\n", p->writes_pts || p->major >= 3 ? "max(drv.ffmisc.x, 1.0)" : "max(drv.ffmisc.x, 1.0)");
    sbf(&b, "    for (int i = 0; i < 6; i++) out.clip[i] = (drv.misc.x >> i) & 1 ? dot(oPos, drv.clip[i]) : 1.0;\n");
    /* D3D9 pixel centers sit half a pixel off GL/Metal ones */
    sbf(&b, "    oPos.xy += drv.pixofs.xy * oPos.w;\n    out.pos = oPos;\n    return out;\n}\n");
    return b.s;
}

/* ---------- pixel shader ---------- */
static char *gen_ps(prog *p, const shader_key *key) {
    sb b = {0}; gen g = {p, &b, key, 0, ""};
    sbf(&b, "%s", PRELUDE);
    if (SL_GL) {
        for (int i = 0; i < 16; i++) if (p->pin[i].used && (p->major >= 3 || i < 2)) {
            char vn[16]; vary_name(vn, sizeof vn, p->major >= 3 ? p->pin[i].usage : 10, p->major >= 3 ? p->pin[i].index : i); sbf(&b, "in float4 V_%s;\n", vn); }
        for (int i = 0; i < 8; i++) if (p->major < 3 && (p->tex_used_ps1 >> i & 1)) sbf(&b, "in float4 V_tex%d;\n", i);
        sbf(&b, "in float V_fog;\nin float4 V_clip;\n");
        for (int i = 0; i < 4; i++) if (!i || p->colors_written >> i & 1) sbf(&b, "layout(location = %d) out float4 F%d;\n", i, i);
        sbf(&b, SL_GLSL_PS "uniform float4 C[%d];\nuniform int4 I[16];\nuniform uint B[16];\n", vs_consts(p) > 224 ? 224 : vs_consts(p));
        for (int s = 0; s < 16; s++) if (p->samp_used >> s & 1) {
            int ty = p->samp_type[s] ? p->samp_type[s] : key->samp_kind[s] ? key->samp_kind[s] : 2;
            sbf(&b, "uniform %s s%d;\n", (key->depth_mask >> s & 1) && ty == 2 ? "sampler2DShadow" : ty == 3 ? "samplerCube" : ty == 4 ? "sampler3D" : "sampler2D", s);
        }
        sbf(&b, "void main() {\n" SL_GLSL_CLIP);
        declare_temps(&g);
        sbf(&b, "    float4 vPos = float4(floor(gl_FragCoord.xy), 0.0, 0.0); float4 vFace = float4(gl_FrontFacing ? 1.0 : -1.0);\n    float tm[3]; tm[0] = 0.0; tm[1] = 0.0; tm[2] = 0.0;\n");
        if (p->major >= 3) { for (int i = 0; i < 16; i++) if (p->pin[i].used) { char vn[16]; vary_name(vn, sizeof vn, p->pin[i].usage, p->pin[i].index); sbf(&b, "    float4 v%d = V_%s;\n", i, vn); } }
        else {
            for (int i = 0; i < 2; i++) if (p->pin[i].used) sbf(&b, "    float4 v%d = saturate(V_col%d);\n", i, i); else sbf(&b, "    float4 v%d = float4(0.0);\n", i);
            for (int i = 0; i < 8; i++) {
                if (p->tex_used_ps1 >> i & 1) sbf(&b, "    float4 tc%d = V_tex%d;\n", i, i); else sbf(&b, "    float4 tc%d = float4(0.0);\n", i);
                sbf(&b, "    float4 t%d = tc%d;\n", i, i);
            }
        }
        for (int i = 0; i < 4; i++) sbf(&b, "    float4 oC%d = float4(0.0);\n", i);
        sbf(&b, "    float oDepth = gl_FragCoord.z;\n");
        emit_body(&g, 0, p->nins, 0);
        if (p->major < 2) sbf(&b, "    oC0 = r0;\n");
        if (p->major < 3) sbf(&b, SL_GLSL_FOG, "oC0", "oC0");
        sbf(&b, SL_GLSL_ALPHA_TEST, "oC0"); sbf(&b, "    if (drv.alphatest.z != 0.0) oC0.rgb = l2s(oC0.rgb);\n");
        for (int i = 0; i < 4; i++) if (!i || p->colors_written >> i & 1) sbf(&b, "    F%d = oC%d;\n", i, i);
        if (p->writes_depth) sbf(&b, "    gl_FragDepth = saturate(oDepth);\n");
        sbf(&b, "}\n"); return b.s;
    }
    sbf(&b, "struct PSIn {\n    float4 pos [[position]];\n");
    int ninp = 0;
    if (p->major >= 3) {
        for (int i = 0; i < 16; i++) if (p->pin[i].used) {
            char vn[16]; vary_name(vn, sizeof vn, p->pin[i].usage, p->pin[i].index);
            sbf(&b, "    float4 v%d [[user(%s)]]%s;\n", i, vn, p->pin[i].usage == 10 ? "" : ""); ninp++;
        }
    } else {
        for (int i = 0; i < 2; i++) if (p->pin[i].used) { char vn[16]; vary_name(vn, sizeof vn, 10, i); sbf(&b, "    float4 v%d [[user(%s)]];\n", i, vn); }
        for (int i = 0; i < 8; i++) if (p->tex_used_ps1 >> i & 1) { char vn[16]; vary_name(vn, sizeof vn, 5, i); sbf(&b, "    float4 tc%d [[user(%s)]];\n", i, vn); }
        sbf(&b, "    float fog [[user(fog)]];\n");
    }
    sbf(&b, "};\nstruct PSOut {\n");
    int ncol = 1;                     /* the outputs the shader writes, not the bound targets: one function per shader */
    for (int i = 1; i < 4; i++) if (p->colors_written >> i & 1) ncol = i + 1;
    for (int i = 0; i < ncol; i++) sbf(&b, "    float4 c%d [[color(%d)]];\n", i, i);
    if (p->writes_depth) sbf(&b, "    float depth [[depth(any)]];\n");
    sbf(&b, "};\n");
    sbf(&b, "fragment PSOut %s(PSIn in [[stage_in]], constant float4 *C [[buffer(0)]], constant int4 *I [[buffer(1)]], constant uint *B [[buffer(2)]], constant Drv &drv [[buffer(3)]], bool vFaceB [[front_facing]]",
        key->fname[0] ? key->fname : "ps_main");
    for (int s = 0; s < 16; s++) if (p->samp_used >> s & 1) {
        int ty = p->samp_type[s] ? p->samp_type[s] : key->samp_kind[s] ? key->samp_kind[s] : 2;
        if ((key->depth_mask >> s & 1) && ty == 2) sbf(&b, ", depth2d<float> s%d [[texture(%d)]], sampler ss%d [[sampler(%d)]]", s, s, s, s);
        else sbf(&b, ", %s<float> s%d [[texture(%d)]], sampler ss%d [[sampler(%d)]]", ty == 3 ? "texturecube" : ty == 4 ? "texture3d" : "texture2d", s, s, s, s);
    }
    sbf(&b, ") {\n    PSOut out;\n");
    declare_temps(&g);
    sbf(&b, "    float4 vPos = float4(in.pos.xy, 0.0, 0.0); float4 vFace = float4(vFaceB ? 1.0 : -1.0); (void)vPos; (void)vFace;\n");
    sbf(&b, "    float tm[3] = {0.0, 0.0, 0.0}; (void)tm;\n");
    if (p->major >= 3) { for (int i = 0; i < 16; i++) if (p->pin[i].used) sbf(&b, "    float4 v%d = in.v%d;\n", i, i); }
    else {
        for (int i = 0; i < 2; i++) sbf(&b, "    float4 v%d = %s;\n", i, p->pin[i].used ? (i ? "saturate(in.v1)" : "saturate(in.v0)") : "float4(0.0)");
        for (int i = 0; i < 8; i++) {
            if (p->tex_used_ps1 >> i & 1) sbf(&b, "    float4 tc%d = in.tc%d;\n", i, i);
            else sbf(&b, "    float4 tc%d = float4(0.0);\n", i);
            /* ps2.x reads texcoords as t#; ps1.x t# registers start as the coordinates, then hold sample results */
            sbf(&b, "    float4 t%d = tc%d;\n", i, i);
        }
    }
    for (int i = 0; i < 4; i++) sbf(&b, "    float4 oC%d = float4(0.0);\n", i);
    sbf(&b, "    float oDepth = in.pos.z; (void)oDepth;\n");
    emit_body(&g, 0, p->nins, 0);
    if (p->major < 2) sbf(&b, "    oC0 = r0;\n");
    /* fixed-function tail: fog (ps < 3.0), alpha test, sRGB write */
    if (p->major < 3) {
        sbf(&b, "    if (drv.fogparams.w > 0.0) {\n"
                "        float f;\n"
                "        float z = drv.misc.z ? in.pos.w : in.pos.z;\n"
                "        if (drv.fogparams.w == 1.0) f = in.fog;\n"
                "        else if (drv.fogparams.w == 2.0) f = (drv.fogparams.y - z) / max(drv.fogparams.y - drv.fogparams.x, 1e-6);\n"
                "        else if (drv.fogparams.w == 3.0) f = exp(-drv.fogparams.z * z);\n"
                "        else f = exp(-(drv.fogparams.z * z) * (drv.fogparams.z * z));\n"
                "        oC0.rgb = mix(drv.fogcolor.rgb, oC0.rgb, saturate(f));\n    }\n");
    }
    sbf(&b, "    if (drv.alphatest.x != 8.0) {\n"
            "        float aa = oC0.a, rf = drv.alphatest.y; int fn = int(drv.alphatest.x); bool pass = true;\n"
            "        if (fn == 1) pass = false; else if (fn == 2) pass = aa < rf; else if (fn == 3) pass = aa == rf; else if (fn == 4) pass = aa <= rf;\n"
            "        else if (fn == 5) pass = aa > rf; else if (fn == 6) pass = aa != rf; else if (fn == 7) pass = aa >= rf;\n"
            "        if (!pass) discard_fragment();\n    }\n");
    sbf(&b, "    if (drv.alphatest.z != 0.0) oC0.rgb = l2s(oC0.rgb);\n");
    for (int i = 0; i < ncol; i++) sbf(&b, "    out.c%d = oC%d;\n", i, i);
    if (p->writes_depth) sbf(&b, "    out.depth = saturate(oDepth);\n");
    sbf(&b, "    return out;\n}\n");
    return b.s;
}

int shader_info(const uint32_t *tok, size_t ntok, shader_info_t *info, char *err, size_t errcap) {
    prog p; memset(&p, 0, sizeof p); p.tok = tok; p.ntok = ntok;
    if (parse(&p)) { snprintf(err, errcap, "%s", p.err); free(p.ins); return -1; }
    scan(&p);
    memset(info, 0, sizeof *info);
    info->ps = p.ps; info->major = p.major; info->minor = p.minor;
    for (int i = 0; i < 16; i++) { info->vin_used[i] = p.vin[i].used; info->vin_usage[i] = p.vin[i].usage; info->vin_index[i] = p.vin[i].index; }
    info->samp_used = p.samp_used;
    for (int i = 0; i < 16; i++) info->samp_type[i] = p.samp_type[i];
    /* the varyings a pixel shader reads */
    if (p.ps) {
        if (p.major >= 3) { for (int i = 0; i < 16; i++) if (p.pin[i].used && info->link.n < 32) { info->link.usage[info->link.n] = p.pin[i].usage; info->link.index[info->link.n++] = p.pin[i].index; } }
        else {
            for (int i = 0; i < 2; i++) if (p.pin[i].used) { info->link.usage[info->link.n] = 10; info->link.index[info->link.n++] = i; }
            for (int i = 0; i < 8; i++) if (p.tex_used_ps1 >> i & 1) { info->link.usage[info->link.n] = 5; info->link.index[info->link.n++] = i; }
        }
    }
    else if (p.major >= 3) {
        vout outs[32]; int n = vs_outputs(&p, outs);
        for (int i = 0; i < n && info->link.n < 32; i++) { info->link.usage[info->link.n] = (uint8_t)outs[i].usage; info->link.index[info->link.n++] = (uint8_t)outs[i].index; }
    }
    info->max_const = p.max_const;
    info->nconst = p.uses_rel_c || p.max_const > 251 ? 256 : p.max_const + 5;   /* a matrix operand names the first of up to 4 rows */
    free(p.ins);
    return 0;
}

#if defined(DAISY_BUILDER) || defined(DAISY_IOS_D3D9)
char *shader_to_msl(const uint32_t *tok, size_t ntok, const shader_key *key, const vlink *pslink, char *err, size_t errcap) {
    prog p; memset(&p, 0, sizeof p); p.tok = tok; p.ntok = ntok;
    if (parse(&p)) { snprintf(err, errcap, "%s", p.err); free(p.ins); return 0; }
    scan(&p);
    char *s = p.ps ? gen_ps(&p, key) : gen_vs(&p, key, pslink);
    if (p.err[0]) snprintf(err, errcap, "%s", p.err); else if (errcap) err[0] = 0;
    free(p.ins);
    return s;
}
#endif
