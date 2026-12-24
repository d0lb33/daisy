/* What a draw is made of, from the Direct3D state alone: the vertex layout, and the constants and keys of the shaders and
 * of the fixed-function stages. Shared by the Metal (d3d9_draw.m) and OpenGL ES (portable/d3d9_gl.c) renderers. */
#pragma once
#include "d3d9_priv.h"
#include <stdlib.h>

/* layout must match `struct Drv` in the generated MSL (d3d9_shader.c / d3d9_ff.c) */
typedef struct { float pixofs[4], fogcolor[4], fogparams[4], alphatest[4], clip[6][4]; uint32_t misc[4]; float lodbias[4][4]; float bumpmat[16][4]; float ffmisc[4]; } drv_t;

/* ---------------- vertex declarations ---------------- */
typedef struct { uint16_t stream, offset; uint8_t type, method, usage, index; } elem;
static int fvf_decl(uint32_t fvf, elem *e) {
    int n = 0; uint16_t off = 0;
    uint32_t pos = fvf & 0x400e;
    if (pos == 4) { e[n++] = (elem){0, off, 3, 0, 9, 0}; off += 16; }
    else if (pos) {
        e[n++] = (elem){0, off, 2, 0, 0, 0}; off += 12;
        int nb = pos >= 6 && pos <= 0xe ? (pos - 4) / 2 : 0;   /* XYZB1..5 */
        if (nb) { e[n++] = (elem){0, off, (uint8_t)(nb - 1 > 3 ? 3 : nb - 1), 0, 1, 0}; off += 4 * nb; }
        if (pos == 0x4002) { e[n++] = (elem){0, off, 2, 0, 3, 0}; off += 4; }   /* XYZW */
    }
    if (fvf & 0x10) { e[n++] = (elem){0, off, 2, 0, 3, 0}; off += 12; }
    if (fvf & 0x20) { e[n++] = (elem){0, off, 0, 0, 4, 0}; off += 4; }
    if (fvf & 0x40) { e[n++] = (elem){0, off, 4, 0, 10, 0}; off += 4; }
    if (fvf & 0x80) { e[n++] = (elem){0, off, 4, 0, 10, 1}; off += 4; }
    int nt = (fvf >> 8) & 0xf;
    for (int i = 0; i < nt && i < 8; i++) {
        int f = (fvf >> (16 + 2 * i)) & 3; int comps = f == 0 ? 2 : f == 1 ? 3 : f == 2 ? 4 : 1;
        e[n++] = (elem){0, off, (uint8_t)(comps - 1), 0, 5, (uint8_t)i}; off += 4 * comps;
    }
    return n;
}

static void mat_mul(const float *a, const float *b, float *r) {
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { float s = 0; for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j]; r[i * 4 + j] = s; }
}
static void argb(uint32_t c, float *o) { o[0] = ((c >> 16) & 255) / 255.0f; o[1] = ((c >> 8) & 255) / 255.0f; o[2] = (c & 255) / 255.0f; o[3] = (c >> 24) / 255.0f; }

static uint32_t vcount(uint32_t prim, uint32_t n) {
    switch (prim) { case 1: return n; case 2: return 2 * n; case 3: return n + 1; case 4: return 3 * n; case 5: case 6: return n + 2; default: return 0; }
}

/* the fixed-function stages in use: no pixel shader, no vertex shader, or neither */
static void ff_state(ff_key *f, const dstate *s, const elem *el, int nel, const res *vs, const res *ps, int nrt, int points) {
    if (!ps) {                                  /* fixed-function pixel stage */
        f->num_rt = nrt; f->points = points;
        for (int i = 0; i < 8; i++) {
            const uint32_t *t = s->tss[i];
            f->st[i].colorop = t[1]; f->st[i].colorarg1 = t[2]; f->st[i].colorarg2 = t[3]; f->st[i].colorarg0 = t[26];
            f->st[i].alphaop = t[4]; f->st[i].alphaarg1 = t[5]; f->st[i].alphaarg2 = t[6]; f->st[i].alphaarg0 = t[27];
            f->st[i].resultarg = t[28]; f->st[i].texindex = t[11] & 7; f->st[i].projected = (t[24] & 0x100) != 0;
            res *tx = R(s->tex[i]);
            f->st[i].samp_kind = tx ? (tx->kind == K_CUBE ? 3 : tx->kind == K_VOL ? 4 : 2) : 2;
            if (t[1] == 1) break;
            if (!tx && (t[2] == 2 || t[3] == 2 || t[5] == 2 || t[6] == 2)) { /* reads a texture that is not bound: reads (0,0,0,1) */ }
            f->nstages = i + 1;
        }
    }
    if (!vs) {
        f->attr_pos = 0; f->attr_diffuse = f->attr_specular = f->attr_normal = -1; memset(f->attr_tex, -1, 8);
        for (int e = 0; e < nel; e++) {
            /* fixed-function inputs use the same fixed slots as shaders (attr_slot_for) */
            if (el[e].usage == 9 && el[e].index == 0) f->fvf_pos = 1;
            else if (el[e].usage == 10 && el[e].index == 0) f->attr_diffuse = 5;
            else if (el[e].usage == 10 && el[e].index == 1) f->attr_specular = 6;
            else if (el[e].usage == 3 && el[e].index == 0) f->attr_normal = 3;
            else if (el[e].usage == 5 && el[e].index < 8) { f->attr_tex[el[e].index] = 10 + el[e].index; f->texdim[el[e].index] = el[e].type + 1; }
        }
        f->lighting = s->rs[137] && f->attr_normal >= 0;
        f->points = points; f->num_rt = nrt;
    }
}

/* struct Drv: what D3D9 does outside the program's shaders */
static void driver_constants(drv_t *v, const dstate *s, const res *vs, const res *ps, uint32_t vw, uint32_t vh) {
    const uint32_t *rs = s->rs;
    memset(v, 0, sizeof *v);
    v->pixofs[0] = 1.0f / vw; v->pixofs[1] = -1.0f / vh;
    argb(rs[34], v->fogcolor);
    v->fogparams[0] = f_of(rs[36]); v->fogparams[1] = f_of(rs[37]); v->fogparams[2] = f_of(rs[38]);
    static int nofog = -1; if (nofog < 0) nofog = getenv("PE2_NOFOG") != 0;
    if (rs[28] && !nofog) {
        uint32_t tm = rs[35], vm = rs[140];
        if (tm) v->fogparams[3] = tm == 3 ? 2 : tm == 1 ? 3 : 4;
        else if (vs && (!ps || ps->info.major < 3)) v->fogparams[3] = 1;
        else if (vm) v->fogparams[3] = vm == 3 ? 2 : vm == 1 ? 3 : 4;
        else v->fogparams[3] = 1;
    }
    static int noat = -1; if (noat < 0) noat = getenv("PE2_NOATEST") != 0;
    v->alphatest[0] = rs[15] && !noat ? (float)rs[25] : 8.0f;
    v->alphatest[1] = (rs[24] & 0xff) / 255.0f; v->alphatest[2] = rs[194] ? 1.0f : 0.0f;
    memcpy(v->clip, s->clip, sizeof v->clip);
    v->misc[0] = rs[152] & 0x3f;
    for (int i = 0; i < 16; i++) if (s->samp[i][11]) v->misc[1] |= 1u << i;
    v->misc[2] = s->xf[3][15] != 1.0f;
    for (int i = 0; i < 8; i++) if (s->tss[i][24] & 0xff) v->misc[3] |= 1u << i;
    for (int i = 0; i < 16; i++) v->lodbias[i / 4][i % 4] = f_of(s->samp[i][8]);
    for (int i = 0; i < 8; i++) {
        v->bumpmat[i][0] = f_of(s->tss[i][7]); v->bumpmat[i][1] = f_of(s->tss[i][8]); v->bumpmat[i][2] = f_of(s->tss[i][9]); v->bumpmat[i][3] = f_of(s->tss[i][10]);
        v->bumpmat[8 + i][0] = f_of(s->tss[i][22]); v->bumpmat[8 + i][1] = f_of(s->tss[i][23]);
    }
    v->ffmisc[0] = f_of(rs[154]); v->ffmisc[1] = rs[29] ? 1.0f : 0.0f;
}

/* C[] of the fixed-function vertex stage (d3d9_ff.c) */
static void fixed_constants(float (*C)[4], const dstate *s) {
    memset(C, 0, 64 * sizeof *C);
    float wv[16], wvp[16]; mat_mul(s->xf[256], s->xf[2], wv); mat_mul(wv, s->xf[3], wvp);
    for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) C[j][i] = wvp[i * 4 + j];
    for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) C[4 + j][i] = wv[i * 4 + j];
    C[8][0] = s->vp[0]; C[8][1] = s->vp[1]; C[8][2] = s->vp[2]; C[8][3] = s->vp[3];
    memcpy(C[10], s->material, 16); argb(s->rs[139], C[11]); argb(s->rs[60], C[12]);
    for (int st = 0; st < 8; st++) { const float *m = s->xf[16 + st]; for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) C[16 + 4 * st + j][i] = m[i * 4 + j]; }
}
