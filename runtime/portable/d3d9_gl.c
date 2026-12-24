/* Direct3D 9 on OpenGL ES 3 and WebGL 2, which is the same with less: the resources, the draws and the frame. What a program holds and sets is d3d9_common.h, and the
 * shaders come from d3d9_shader.c and d3d9_ff.c as GLSL.
 *
 * The program's thread owns the context, so every call here finishes where it is made. The app around the game shows a
 * finished frame and waits for the screen (page.h). All pictures, the back buffer too, are kept with their first row first.
 */
#include "../d3d9_priv.h"
#include "../d3d9_drawstate.h"
#include "page.h"
#include <GLES3/gl3.h>
#ifndef __EMSCRIPTEN__
extern void (*host_gl_mask)(GLuint, GLboolean, GLboolean, GLboolean, GLboolean);     /* glColorMaski, 0 when there is none */
#endif
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdatomic.h>

static int g_tr = -1, g_has;                       /* g_has: host_gl_open's answer */
#define TR(...) do { if (g_tr < 0) g_tr = getenv("PE2_TRACE_D3D") != 0; if (g_tr) fprintf(stderr, __VA_ARGS__); } while (0)
void pe2_window_size(gp h, int *cw, int *ch);
void pe2_d3d_caps(uint32_t *c);
device *g_dev; uint64_t pe2_frame_no(void);
static double secs(void) { return mach_absolute_time() / 1e9; }

/* ---------------- formats: WebGL has neither BGRA nor swizzles, so most are rewritten as RGBA8 on upload */
enum { CV_BGRA = CV_888 + 1, CV_BGRX, CV_A8, CV_L8, CV_A8L8, CV_RGBX, CV_U16, CV_S16 };
#define BC1 0x83F1
#define BC2 0x83F2
#define BC3 0x83F3
#define RGBA8(d3d, bpp, cv) {d3d, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, bpp, 1, cv, 0, 0}
#define DEPTH(d3d, bpp, stencil) {d3d, stencil ? GL_DEPTH24_STENCIL8 : bpp == 2 ? GL_DEPTH_COMPONENT16 : GL_DEPTH_COMPONENT24, 0, 0, bpp, 1, 0, 1, stencil}
static const fmtinfo FMTS[] = {
    RGBA8(20, 3, CV_888), RGBA8(21, 4, CV_BGRA), RGBA8(22, 4, CV_BGRX), RGBA8(23, 2, CV_565), RGBA8(24, 2, CV_X1555), RGBA8(25, 2, CV_1555), RGBA8(26, 2, CV_4444),
    RGBA8(28, 1, CV_A8), RGBA8(32, 4, 0), RGBA8(33, 4, CV_RGBX), RGBA8(50, 1, CV_L8), RGBA8(51, 2, CV_A8L8),
    {31, GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, 4, 1, 0, 0, 0},
    /* 16 bits a channel are half floats here: OpenGL ES has no such format of its own */
    {34, GL_RG16F, GL_RG, GL_FLOAT, 4, 1, CV_U16, 0, 0}, {36, GL_RGBA16F, GL_RGBA, GL_FLOAT, 8, 1, CV_U16, 0, 0}, {64, GL_RG16F, GL_RG, GL_FLOAT, 4, 1, CV_S16, 0, 0},
    {60, GL_RG8_SNORM, GL_RG, GL_BYTE, 2, 1, 0, 0, 0}, {63, GL_RGBA8_SNORM, GL_RGBA, GL_BYTE, 4, 1, 0, 0, 0},
    {111, GL_R16F, GL_RED, GL_HALF_FLOAT, 2, 1, 0, 0, 0}, {112, GL_RG16F, GL_RG, GL_HALF_FLOAT, 4, 1, 0, 0, 0}, {113, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 8, 1, 0, 0, 0},
    {114, GL_R32F, GL_RED, GL_FLOAT, 4, 1, 0, 0, 0}, {115, GL_RG32F, GL_RG, GL_FLOAT, 8, 1, 0, 0, 0}, {116, GL_RGBA32F, GL_RGBA, GL_FLOAT, 16, 1, 0, 0, 0},
    {0x31545844, BC1, 0, 0, 8, 4, 0, 0, 0}, {0x32545844, BC2, 0, 0, 16, 4, 0, 0, 0}, {0x33545844, BC2, 0, 0, 16, 4, 0, 0, 0},
    {0x34545844, BC3, 0, 0, 16, 4, 0, 0, 0}, {0x35545844, BC3, 0, 0, 16, 4, 0, 0, 0},
    DEPTH(75, 4, 1), DEPTH(77, 4, 1), DEPTH(0x5A544E49, 4, 1), DEPTH(71, 4, 0), DEPTH(80, 2, 0), DEPTH(70, 2, 0),
};
static const fmtinfo *fmt_of(uint32_t f) { for (size_t i = 0; i < sizeof FMTS / sizeof *FMTS; i++) if (FMTS[i].d3d == f) return &FMTS[i]; return 0; }

/* Outside a scene the context is free after each call, inside one when another thread asks: a thread that keeps it while it
 * does something else would stop the one that draws. L.A. Noire shows its loading screen from a second thread. */
static _Thread_local int t_scene;                                    /* this thread began one */
static void drawn(const device *d) { (void)d; host_gl_give(t_scene); }
#include "../d3d9_common.h"

/* ---------------- what the context has: a draw changes little of it */
typedef struct { uint32_t tex, target, sampler; } unit;
static struct {
    unit u[21]; int active;                         /* 16 of the pixel stage, 4 of the vertex stage, one for uploads */
    uint32_t fbo, prog, array, element;
    struct { uint32_t buf, off, stride, type, rate; uint8_t on; } at[16];
    int known;                                      /* the state below has been set once */
    uint32_t blend, bf[4], bo[2], mask, zen, zw, zf, cull, scissor, sten; int32_t sc[4], vp[4]; float vpz[2], bc[4], bias, slope;
    uint32_t st[12];
} on;
static uint32_t g_target[5] = {0, GL_TEXTURE_2D, GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_3D};   /* by kind: 2 = 2D, 3 = cube, 4 = 3D */
static int kind_of(const res *t) { return t->kind == K_CUBE ? 3 : t->kind == K_VOL ? 4 : 2; }
static void use_unit(int i) { if (on.active != i) { glActiveTexture(GL_TEXTURE0 + i); on.active = i; } }
static void bind_tex(int i, uint32_t target, uint32_t tex) { if (on.u[i].tex != tex || on.u[i].target != target) { use_unit(i); glBindTexture(target, tex); on.u[i].tex = tex; on.u[i].target = target; } }
static void bind_fbo(uint32_t f) { if (on.fbo != f) { glBindFramebuffer(GL_FRAMEBUFFER, f); on.fbo = f; } }
static void gl_check(const char *what) {
    static int left = 12; GLenum e; if (left <= 0) return;
    while (left > 0 && (e = glGetError())) { left--; fprintf(stderr, "d3d: OpenGL error %#x at %s (frame %llu)\n", e, what, pe2_frame_no()); }
}

/* ---------------- framebuffers */
typedef struct { uint32_t tex[5]; uint16_t sub[5]; uint32_t fbo; } fbent;     /* four colours and a depth: texture, face * 16 + level */
static fbent g_fb[128]; static int g_nfb;
static void attach(int point, const res *s) {
    const res *t = s->parent;
    if (t->kind == K_VOL) glFramebufferTextureLayer(GL_FRAMEBUFFER, point, t->tex, s->level, 0);
    else glFramebufferTexture2D(GL_FRAMEBUFFER, point, t->kind == K_CUBE ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + s->face : GL_TEXTURE_2D, t->tex, s->level);
}
static uint32_t made(res *t);
static uint32_t ready(res *t) { return host_gl_take() ? made(t) : 0; }
static uint32_t framebuffer(res *const rt[4], const res *ds) {
    fbent k; memset(&k, 0, sizeof k); const res *a[5] = {rt[0], rt[1], rt[2], rt[3], ds};
    for (int i = 0; i < 5; i++) if (a[i]) { k.tex[i] = made(a[i]->parent); k.sub[i] = a[i]->face * 16 + a[i]->level; }
    for (int i = 0; i < g_nfb; i++) if (!memcmp(&g_fb[i], &k, offsetof(fbent, fbo))) return g_fb[i].fbo;
    if (g_nfb == 128) { glDeleteFramebuffers(1, &g_fb[0].fbo); if (on.fbo == g_fb[0].fbo) on.fbo = 0; memmove(g_fb, g_fb + 1, sizeof(fbent) * 127); g_nfb--; }
    glGenFramebuffers(1, &k.fbo); bind_fbo(k.fbo);
    GLenum bufs[4]; int n = 0;
    for (int i = 0; i < 4; i++) { bufs[i] = GL_NONE; if (rt[i]) { attach(GL_COLOR_ATTACHMENT0 + i, rt[i]); bufs[i] = GL_COLOR_ATTACHMENT0 + i; n = i + 1; } }
    if (ds) attach(ds->fi->stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT, ds);
    if (n) glDrawBuffers(n, bufs);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) fprintf(stderr, "d3d: framebuffer %#x: colour %#x %ux%u, depth %#x\n", st, rt[0] ? rt[0]->fmt : 0, rt[0] ? rt[0]->w : 0, rt[0] ? rt[0]->h : 0, ds ? ds->fmt : 0);
    g_fb[g_nfb++] = k; return k.fbo;
}
static res *depth_in_use(device *d) { return d->ds && d->rt[0] && d->ds->w >= d->rt[0]->w && d->ds->h >= d->rt[0]->h ? d->ds : 0; }
static uint32_t one_target(res *s) { res *rt[4] = {0}; if (s->fi->depth) return framebuffer(rt, s); rt[0] = s; return framebuffer(rt, 0); }
static void whole(void) {                                          /* a clear or a copy reaches everything */
    if (on.scissor != 0) { glDisable(GL_SCISSOR_TEST); on.scissor = 0; }
    if (on.mask != 0xffff) { glColorMask(1, 1, 1, 1); on.mask = 0xffff; }
    if (on.zw != 1) { glDepthMask(1); on.zw = 1; }
}

/* ---------------- textures */
static res *tex_create(device *d, int kind, uint32_t w, uint32_t h, uint32_t dep, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool) {
    const fmtinfo *fi = fmt_of(fmt);
    if (!fi) { fprintf(stderr, "d3d: texture format %#x not supported\n", fmt); return 0; }
    if (!w) w = 1; if (!h) h = 1; if (!dep) dep = 1;
    res *t = res_new(kind);
    t->fmt = fmt; t->usage = usage; t->pool = pool; t->w = w; t->h = h; t->d = dep; t->fi = fi;
    uint32_t maxl = mipcount(w, h, kind == K_VOL ? dep : 1);
    t->levels = levels == 0 || levels > maxl ? maxl : levels;
    if (usage & 0x400) t->levels = maxl;           /* D3DUSAGE_AUTOGENMIPMAP */
    t->faces = kind == K_CUBE ? 6 : 1;
    uint32_t nsub = t->levels * t->faces;
    t->sub_obj = calloc(nsub, 4); t->shadow = calloc(nsub, sizeof(uint8_t *)); t->pitch = calloc(nsub, 4); t->slice = calloc(nsub, 4);
    t->stale = calloc(nsub, 1); d->n_tex++; return t;
}
static uint8_t *scratch(uint32_t n) { static uint8_t *p; static uint32_t cap; if (n > cap) { free(p); cap = n * 3 / 2 + 65536; p = malloc(cap); } return p; }
static void swap_rb(const uint8_t *src, uint8_t *dst, uint32_t n, uint32_t alpha) {
    const uint32_t *s = (const uint32_t *)src; uint32_t *o = (uint32_t *)dst;
    for (uint32_t x = 0; x < n; x++) { uint32_t v = s[x]; o[x] = (v & 0xff00ff00u) | (v >> 16 & 255) | (v & 255) << 16 | alpha; }
}
static void to_rgba(const fmtinfo *fi, const uint8_t *s, uint8_t *o, uint32_t w) {
    switch (fi->cv) {
    case CV_BGRA: swap_rb(s, o, w, 0); return;
    case CV_BGRX: swap_rb(s, o, w, 0xff000000u); return;
    case CV_RGBX: for (uint32_t x = 0; x < w; x++) ((uint32_t *)o)[x] = ((const uint32_t *)s)[x] | 0xff000000u; return;
    case CV_A8: for (uint32_t x = 0; x < w; x++) ((uint32_t *)o)[x] = (uint32_t)s[x] << 24; return;
    case CV_L8: for (uint32_t x = 0; x < w; x++) ((uint32_t *)o)[x] = s[x] * 0x010101u | 0xff000000u; return;
    case CV_A8L8: for (uint32_t x = 0; x < w; x++) ((uint32_t *)o)[x] = s[2 * x] * 0x010101u | (uint32_t)s[2 * x + 1] << 24; return;
    default: convert_row(fi, s, o, w); swap_rb(o, o, w, 0);
    }
}
static void readback(device *d, res *t, uint32_t l, uint32_t face) {
    t->gpu_dirty = 0;
    if (!ready(t) || (t->fi->cv != CV_BGRA && t->fi->cv != CV_BGRX && t->fmt != 32)) return;
    uint32_t w, h, dd; level_dims(t, l, &w, &h, &dd); uint8_t *o = t->shadow[face * t->levels + l];
    bind_fbo(one_target(surface_for(t, l, face))); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, o); drawn(d);
    if (t->fmt != 32) swap_rb(o, o, w * h, 0);
}
static uint8_t *lock_sub(device *d, res *t, uint32_t l, uint32_t face, uint32_t *pitch_out, uint32_t *slice_out) {
    uint32_t i = face * t->levels + l, pitch, rows, w, h, dd; level_pitch(t, l, &pitch, &rows); level_dims(t, l, &w, &h, &dd);
    if (!t->shadow[i]) { t->shadow[i] = SH_ALLOC(pitch * rows * dd); t->pitch[i] = pitch; t->slice[i] = pitch * rows; if (!t->shadow[i]) fprintf(stderr, "d3d: out of memory for a %ux%u texture\n", w, h); }
    if (t->gpu_dirty) readback(d, t, l, face);
    *pitch_out = pitch; if (slice_out) *slice_out = pitch * rows;
    return t->shadow[i];
}
/* DXT1 to DXT5 as RGBA8, for a context that cannot read them */
static int unpacks(const fmtinfo *fi);
static void dxt_block(const uint8_t *b, uint32_t fmt, uint8_t out[4][4][4]) {
    uint8_t a[4][4]; int bc1 = fmt == BC1; const uint8_t *c = bc1 ? b : b + 8; uint16_t c0 = c[0] | c[1] << 8, c1 = c[2] | c[3] << 8; int p[4][4];
    for (int k = 0; k < 2; k++) { uint16_t v = k ? c1 : c0; int r = v >> 11, g = v >> 5 & 63, l = v & 31; p[k][0] = r << 3 | r >> 2; p[k][1] = g << 2 | g >> 4; p[k][2] = l << 3 | l >> 2; p[k][3] = 255; }
    int three = bc1 && c0 <= c1;
    for (int k = 0; k < 3; k++) { p[2][k] = three ? (p[0][k] + p[1][k]) / 2 : (2 * p[0][k] + p[1][k]) / 3; p[3][k] = three ? 0 : (p[0][k] + 2 * p[1][k]) / 3; }
    p[2][3] = 255; p[3][3] = three ? 0 : 255;
    if (fmt == BC2) for (int i = 0; i < 16; i++) a[i / 4][i % 4] = (b[i / 2] >> (i & 1) * 4 & 15) * 17;
    else if (fmt == BC3) {
        int e[8] = {b[0], b[1]}; uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << 8 * i;
        for (int i = 2; i < 8; i++) e[i] = e[0] > e[1] ? ((8 - i) * e[0] + (i - 1) * e[1]) / 7 : i < 6 ? ((6 - i) * e[0] + (i - 1) * e[1]) / 5 : i == 6 ? 0 : 255;
        for (int i = 0; i < 16; i++) a[i / 4][i % 4] = e[bits >> 3 * i & 7];
    }
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { const int *q = p[c[4 + y] >> 2 * x & 3]; for (int k = 0; k < 4; k++) out[y][x][k] = q[k]; if (!bc1) out[y][x][3] = a[y][x]; }
}
static void dxt_unpack(const uint8_t *s, uint32_t fmt, uint32_t w, uint32_t h, uint32_t dd, uint8_t *o) {
    uint32_t n = fmt == BC1 ? 8 : 16;
    for (uint32_t z = 0; z < dd; z++, o += w * h * 4) for (uint32_t y = 0; y < h; y += 4) for (uint32_t x = 0; x < w; x += 4, s += n) {
        uint8_t b[4][4][4]; dxt_block(s, fmt, b); uint32_t cw = w - x < 4 ? w - x : 4, ch = h - y < 4 ? h - y : 4;
        for (uint32_t j = 0; j < ch; j++) memcpy(o + ((y + j) * w + x) * 4, b[j], cw * 4);
    }
}
static void send_sub(device *d, res *t, uint32_t l, uint32_t face) {
    double t0 = secs(); uint32_t i = face * t->levels + l, pitch, rows, w, h, dd; level_pitch(t, l, &pitch, &rows); level_dims(t, l, &w, &h, &dd);
    if (!t->tex || !t->shadow[i] || t->fi->depth) return;
    const uint8_t *data = t->shadow[i]; uint32_t n = pitch * rows * dd;
    if (t->fi->cv >= CV_U16) {
        uint32_t c = t->fi->bpp / 2; float *o = (float *)scratch(w * h * dd * c * 4), *q = o;
        for (uint32_t y = 0; y < h * dd; y++) { const uint16_t *s = (const uint16_t *)(data + y * pitch); for (uint32_t x = 0; x < w * c; x++) { float v = t->fi->cv == CV_U16 ? s[x] / 65535.0f : (int16_t)s[x] / 32767.0f; *q++ = v < -1 ? -1 : v; } }
        data = (uint8_t *)o; n = w * h * dd * c * 4;
    } else if (t->fi->cv) {
        uint8_t *o = scratch(w * h * dd * 4);
        for (uint32_t y = 0; y < h * dd; y++) to_rgba(t->fi, data + y * pitch, o + y * w * 4, w);
        data = o; n = w * h * dd * 4;
    }
    int raw = unpacks(t->fi); if (raw) { uint8_t *o = scratch(w * h * dd * 4); dxt_unpack(data, t->fi->gl, w, h, dd, o); data = o; n = w * h * dd * 4; }
    int k = kind_of(t); bind_tex(20, g_target[k], t->tex); GLenum at = k == 3 ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : g_target[k];
    if (t->fi->block == 4 && !raw) { if (k == 4) glCompressedTexSubImage3D(at, l, 0, 0, 0, w, h, dd, t->fi->gl, n, data); else glCompressedTexSubImage2D(at, l, 0, 0, w, h, t->fi->gl, n, data); }
    else if (k == 4) glTexSubImage3D(at, l, 0, 0, 0, w, h, dd, raw ? GL_RGBA : t->fi->layout, raw ? GL_UNSIGNED_BYTE : t->fi->type, data);
    else glTexSubImage2D(at, l, 0, 0, w, h, raw ? GL_RGBA : t->fi->layout, raw ? GL_UNSIGNED_BYTE : t->fi->type, data);
    if ((t->usage & 0x400) && l == 0 && t->levels > 1) glGenerateMipmap(g_target[k]);
    gl_check("texture upload");
    d->t_upload += secs() - t0; d->n_up++; d->up_bytes += n;
}
/* A program may load on any thread, but the context answers to one at a time. So making and writing a texture is done in
 * memory, and the thread that draws makes it and sends what was written when it first uses it. */
static void upload_sub(device *d, res *t, uint32_t l, uint32_t face) { (void)d; t->stale[face * t->levels + l] = 1; atomic_store(&t->any_stale, 1); }
static int unpacks(const fmtinfo *fi) { return fi->block == 4 && !(g_has & GL_S3TC); }
#ifndef __EMSCRIPTEN__
/* what a program never wrote reads as zeros, not as what the memory held before */
static void blank(res *t, uint32_t l, uint32_t face) {
    uint32_t w, h, dd, pitch, rows; level_dims(t, l, &w, &h, &dd); level_pitch(t, l, &pitch, &rows); int k = kind_of(t), packed = t->fi->block == 4 && !unpacks(t->fi);
    uint32_t n = packed ? pitch * rows * dd : w * h * dd * 16; uint8_t *z = calloc(1, n); GLenum at = k == 3 ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : g_target[k];
    GLenum layout = t->fi->layout && !packed ? t->fi->layout : GL_RGBA, type = t->fi->type ? t->fi->type : GL_UNSIGNED_BYTE;
    if (packed) { if (k == 4) glCompressedTexSubImage3D(at, l, 0, 0, 0, w, h, dd, t->fi->gl, n, z); else glCompressedTexSubImage2D(at, l, 0, 0, w, h, t->fi->gl, n, z); }
    else if (k == 4) glTexSubImage3D(at, l, 0, 0, 0, w, h, dd, layout, type, z); else glTexSubImage2D(at, l, 0, 0, w, h, layout, type, z);
    free(z);
}
#endif
static uint32_t made(res *t) {                     /* for a thread that has the context */
    if (t->pool == 2 || t->pool == 3) return 0;          /* system memory and scratch are only ever copied from or to */
    if (t->tex && !atomic_load_explicit(&t->any_stale, memory_order_relaxed)) return t->tex;
    device *d = g_dev; const fmtinfo *fi = t->fi;
    if (!t->tex) {
        glGenTextures(1, &t->tex); int k = kind_of(t); bind_tex(20, g_target[k], t->tex);
        GLenum as = unpacks(fi) ? GL_RGBA8 : fi->gl;
        if (k == 4) glTexStorage3D(GL_TEXTURE_3D, t->levels, as, t->w, t->h, t->d); else glTexStorage2D(g_target[k], t->levels, as, t->w, t->h);
        gl_check("texture storage");
#ifndef __EMSCRIPTEN__
        /* a channel the format does not have reads as 1 (WebGL has no swizzles: 0 there) */
        if (fi->layout == GL_RED || fi->layout == GL_RG) { glTexParameteri(g_target[k], GL_TEXTURE_SWIZZLE_B, GL_ONE); if (fi->layout == GL_RED) glTexParameteri(g_target[k], GL_TEXTURE_SWIZZLE_G, GL_ONE); }
#endif
#ifndef __EMSCRIPTEN__                             /* (a browser does this by itself) */
        if (!fi->depth) for (uint32_t i = 0; i < t->levels * t->faces; i++) if (!t->stale[i]) blank(t, i % t->levels, i / t->levels);
        gl_check("clearing a texture");
#endif
        if (fi->depth && t->kind == K_TEX) {       /* a new depth surface is far away everywhere */
            uint32_t was = on.fbo; bind_fbo(one_target(surface_for(t, 0, 0))); whole(); float one = 1; int zero = 0;
            glClearBufferfv(GL_DEPTH, 0, &one); if (fi->stencil) glClearBufferiv(GL_STENCIL, 0, &zero); if (was != ~0u) bind_fbo(was);
        }
    }
    if (atomic_exchange(&t->any_stale, 0)) for (uint32_t i = 0; i < t->levels * t->faces; i++) if (t->stale[i]) { t->stale[i] = 0; send_sub(d, t, i % t->levels, i / t->levels); }
    return t->tex;
}

/* ---------------- buffers: the program writes its own copy, and a draw sends what changed */
static backing *bk_new(uint32_t size) {
    backing *b = calloc(1, sizeof *b); b->size = (size + 0xfff) & ~0xfffu; gp a = pages_alloc(b->size);
    if (!a) { fprintf(stderr, "d3d: out of low memory for a %u byte buffer\n", size); free(b); return 0; }
    b->mem = P(a); return b;
}
static void bk_send(device *d, backing *b, int index) {
    if (b->buf && b->lo >= b->hi) return;
    double t0 = secs(); GLenum target = index ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER; uint32_t *bound = index ? &on.element : &on.array;
    int fresh = !b->buf; if (fresh) glGenBuffers(1, &b->buf);
    if (*bound != b->buf) { glBindBuffer(target, b->buf); *bound = b->buf; }
    if (fresh) { glBufferData(target, b->size, b->mem, GL_DYNAMIC_DRAW); b->lo = 0; b->hi = b->size; }
    else glBufferSubData(target, b->lo, b->hi - b->lo, b->mem + b->lo);
    d->t_upload += secs() - t0; d->n_up++; d->up_bytes += b->hi - b->lo; b->lo = b->hi = 0;
}
static void bk_trim(device *d) { (void)d; }
static void res_free(device *d, res *t) {
    (void)d;
    if (t->shadow) {
        if (t->tex) {
            for (int i = 0; i < g_nfb;) { int uses = 0; for (int k = 0; k < 5; k++) uses |= g_fb[i].tex[k] == t->tex;
                if (uses) { glDeleteFramebuffers(1, &g_fb[i].fbo); if (on.fbo == g_fb[i].fbo) on.fbo = 0; g_fb[i] = g_fb[--g_nfb]; } else i++; }
            for (int i = 0; i < 21; i++) if (on.u[i].tex == t->tex) on.u[i].tex = 0;
            glDeleteTextures(1, &t->tex); t->tex = 0;
        }
        for (uint32_t i = 0; i < t->levels * t->faces; i++) { if (t->shadow[i]) SH_FREE(t->shadow[i]); if (t->sub_obj[i]) spare(R(t->sub_obj[i])); }
        free(t->stale); t->stale = 0; free(t->sub_obj); free(t->shadow); free(t->pitch); free(t->slice); t->sub_obj = t->pitch = t->slice = 0; t->shadow = 0; t->levels = 0;
    }
    if (t->bk) {
        if (t->bk->buf) { for (int i = 0; i < 16; i++) if (on.at[i].buf == t->bk->buf) on.at[i].buf = 0; if (on.array == t->bk->buf) on.array = 0; if (on.element == t->bk->buf) on.element = 0; glDeleteBuffers(1, &t->bk->buf); }
        pages_free(A32(t->bk->mem), t->bk->size); free(t->bk); t->bk = 0;
    }
    g_freed++; spare(t);
}

/* ---------------- the device and its frames */
static void make_backbuffer(device *d) {
    uint32_t w = d->pp[0], h = d->pp[1];
    if (!w || !h) { int cw, ch; pe2_window_size(d->hwnd, &cw, &ch); w = cw; h = ch; d->pp[0] = w; d->pp[1] = h; }
    uint32_t f = d->pp[2] == 22 || d->pp[2] == 0 ? 21 : d->pp[2];
    res *bb = d->bb, *ds = d->ds_auto;
    d->bb = surf_create(d, w, h, f, 1);
    d->ds_auto = d->pp[9] ? surf_create(d, w, h, d->pp[10], 2) : 0;
    d->rt[0] = d->bb; d->ds = d->ds_auto;
    if (bb) res_release(bb); if (ds) res_release(ds);
    host_gl_size(w, h);
    extern void pe2_set_mode(gp, int, int); if (!d->pp[8]) pe2_set_mode(d->hwnd, w, h);
    set_default_viewport(d);
}
COM(IDirect3D9, CreateDevice, 7) {
    uint32_t ppv[14]; gp ph = pp_in(ppv, P(a[5])); uint32_t *pp = ppv;
    fprintf(stderr, "d3d: CreateDevice %ux%u fmt %u windowed %u depth %u/%u\n", pp[0], pp[1], pp[2], pp[8], pp[9], pp[10]);
    device *d = calloc(1, sizeof *d);
    if (!g_has && !(g_has = host_gl_open(pp[0] ? pp[0] : 640, pp[1] ? pp[1] : 480))) { host_status("There is no OpenGL ES 3 or WebGL 2 here for the game."); return D3DERR_NOTAVAILABLE; }
    if (!(g_has & GL_S3TC)) fprintf(stderr, "d3d: no DXT textures here: they are unpacked, at four to eight times the memory\n");
    g_dev = d; glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glPixelStorei(GL_PACK_ALIGNMENT, 1); glDisable(GL_DITHER); on.mask = 0xffff; on.zw = 1;
    memcpy(d->pp, pp, 56); d->hwnd = ph ? ph : a[3];
    state_defaults(d); make_backbuffer(d); state_defaults(d); set_default_viewport(d);
    if (!g_dev_vt) g_dev_vt = com_vtable("IDirect3DDevice9", DEV_M, 119);
    d->obj = LO32(com_new(g_dev_vt, 16)); PUTOBJ(a[6], d->obj);
    fprintf(stderr, "d3d: %s, extensions %#x\n", (const char *)glGetString(GL_RENDERER), g_has); gl_check("CreateDevice"); host_gl_give(0);
    return D3D_OK;
}
static uint64_t g_total_frames;
uint64_t pe2_frame_no(void) { return g_total_frames; }
/* PE2_SHOT_EVERY=n and PE2_SHOT_DIR: every n-th frame the game drew, as a PPM file */
static void dump_frame(device *d) {
    static int every = -1; if (every < 0) every = getenv("PE2_SHOT_DIR") ? getenv("PE2_SHOT_EVERY") ? atoi(getenv("PE2_SHOT_EVERY")) : 300 : 0;
    if (every <= 0 || g_total_frames % every) return;
    uint32_t w = d->bb->w, h = d->bb->h; uint8_t *p = malloc(w * h * 4); bind_fbo(one_target(d->bb)); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, p);
    char path[600]; snprintf(path, sizeof path, "%s/frame_%06llu.ppm", getenv("PE2_SHOT_DIR"), g_total_frames); FILE *f = fopen(path, "wb");
    if (f) { fprintf(f, "P6\n%u %u\n255\n", w, h); for (uint32_t i = 0; i < w * h; i++) fwrite(p + 4 * i, 1, 3, f); fclose(f); }
    free(p);
}
static struct { double t0, last, worst; int n, late; device sum; } g_rep;
static void frame_report(device *d) {
    double now = secs(), t = g_rep.last ? now - g_rep.last : 0; g_rep.last = now; if (!g_rep.t0) g_rep.t0 = now;
    if (t > 0.05) g_rep.late++; if (t > g_rep.worst) g_rep.worst = t;
    g_rep.n++;
    if (now - g_rep.t0 < 5) return;
    double k = 1e3 / g_rep.n; int n = g_rep.n;
    fprintf(stderr, "d3d: %.1f fps, %llu draws/frame, %d late, worst %.0f ms; per frame: draws %.1f ms, uploads %.1f ms (%.1f of %.2f MB), waits %.1f ms, shaders %.1f ms (%u made), %.1f textures made\n",
            n / (now - g_rep.t0), d->draws / n, g_rep.late, 1e3 * g_rep.worst, k * d->t_draw, k * d->t_upload, (double)d->n_up / n, d->up_bytes / 1048576.0 / n, k * d->t_wait, k * d->t_shader, d->n_prog, (double)d->n_tex / n);
    g_rep.t0 = now; g_rep.n = g_rep.late = 0; g_rep.worst = 0; d->draws = 0; d->n_up = d->n_tex = d->n_prog = 0; d->up_bytes = 0; d->t_draw = d->t_upload = d->t_wait = d->t_shader = 0;
}
static uint32_t present(device *d) {
    if (!host_gl_take()) return D3D_OK;
    g_total_frames++; dump_frame(d);
    uint32_t w = d->bb->w, h = d->bb->h, f = one_target(d->bb);
    whole(); glBindFramebuffer(GL_READ_FRAMEBUFFER, f); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); on.fbo = ~0u;
    glBlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);          /* the page has its first row last */
    gl_check("present");
    double waited = host_gl_show();
    d->t_wait += waited; if (waited > 1) g_rep.last = 0;                /* the time away is no frame */
    res_sweep(d); frame_report(d); host_gl_give(0);                     /* the next frame may be another thread's */
    extern void pe2_pump_events(void), pe2_autoclick_frame(uint64_t); pe2_autoclick_frame(g_total_frames); pe2_pump_events();
    return D3D_OK;
}
COM(IDirect3DDevice9, Present, 5) { return present(g_dev); }
COM(D3DSwap, Present, 6) { return present(g_dev); }
COM(IDirect3DDevice9, GetBackBuffer, 5) { DEV; d->bb->ref++; PUTOBJ(a[4], d->bb->obj); return D3D_OK; }
COM(IDirect3DDevice9, Reset, 2) {
    DEV; uint32_t ppv[14]; pp_in(ppv, P(a[1])); fprintf(stderr, "d3d: Reset %ux%u fmt %u windowed %u\n", ppv[0], ppv[1], ppv[2], ppv[8]);
    if (!host_gl_take()) return D3DERR_INVALIDCALL;
    memcpy(d->pp, ppv, 56); for (int i = 1; i < 4; i++) d->rt[i] = 0;
    make_backbuffer(d); state_defaults(d); set_default_viewport(d); host_gl_give(0); return D3D_OK;
}

/* ---------------- making and locking */
static uint32_t out_obj(gp pp, res *r) { if (!r) return D3DERR_INVALIDCALL; PUTOBJ(pp, r->obj); return D3D_OK; }
COM(IDirect3DDevice9, CreateTexture, 9) { DEV; TR("d3d: CreateTexture %ux%u lv %u usage %#x fmt %#x pool %u\n", a[1], a[2], a[3], a[4], a[5], a[6]); return out_obj(a[7], tex_create(d, K_TEX, a[1], a[2], 1, a[3], a[4], a[5], a[6])); }
COM(IDirect3DDevice9, CreateVolumeTexture, 10) { DEV; return out_obj(a[8], tex_create(d, K_VOL, a[1], a[2], a[3], a[4], a[5], a[6], a[7])); }
COM(IDirect3DDevice9, CreateCubeTexture, 8) { DEV; return out_obj(a[6], tex_create(d, K_CUBE, a[1], a[1], 1, a[2], a[3], a[4], a[5])); }
COM(IDirect3DDevice9, CreateRenderTarget, 9) { DEV; return out_obj(a[7], surf_create(d, a[1], a[2], a[3], 1)); }
COM(IDirect3DDevice9, CreateDepthStencilSurface, 9) { DEV; return out_obj(a[7], surf_create(d, a[1], a[2], a[3], 2)); }
COM(IDirect3DDevice9, CreateOffscreenPlainSurface, 7) { DEV; return out_obj(a[5], surf_create(d, a[1], a[2], a[3], 0)); }
static res *buf_create(int kind, uint32_t len, uint32_t usage, uint32_t fmt_or_fvf, uint32_t pool) {
    res *b = res_new(kind); b->size = len ? len : 4; b->usage = usage; b->fvf = b->fmt = fmt_or_fvf; b->pool = pool; b->bk = bk_new(b->size); return b->bk ? b : 0;
}
COM(IDirect3DDevice9, CreateVertexBuffer, 7) { return out_obj(a[5], buf_create(K_VB, a[1], a[2], a[3], a[4])); }
COM(IDirect3DDevice9, CreateIndexBuffer, 7) { return out_obj(a[5], buf_create(K_IB, a[1], a[2], a[3], a[4])); }
#define BASETEX(I) \
    COM(I, SetLOD, 2) { return 0; } COM(I, GetLOD, 1) { return 0; } \
    COM(I, GetLevelCount, 1) { return R(a[0])->levels; } \
    COM(I, SetAutoGenFilterType, 2) { return D3D_OK; } COM(I, GetAutoGenFilterType, 1) { return 2; } \
    COM(I, GenerateMipSubLevels, 1) { res *t = R(a[0]); if (t->levels > 1 && ready(t)) { int k = kind_of(t); bind_tex(20, g_target[k], t->tex); glGenerateMipmap(g_target[k]); drawn(g_dev); } return 0; }
BASETEX(D3DTexture) BASETEX(D3DCube) BASETEX(D3DVolTex)
static uint32_t lock_rect(res *t, uint32_t l, uint32_t face, gp lr, gp rect) {
    uint32_t pitch; uint8_t *p = lock_sub(g_dev, t, l, face, &pitch, 0); if (!p) return D3DERR_INVALIDCALL;
    if (rect) { int32_t *rc = P(rect); p += t->fi->block == 4 ? (rc[1] / 4) * pitch + (rc[0] / 4) * t->fi->bpp : rc[1] * pitch + rc[0] * t->fi->bpp; }
    uint32_t *o = P(lr); o[0] = pitch; PUTPTR(lr + sizeof(gp), p); return D3D_OK;
}
static uint32_t lock_box(res *t, uint32_t l, gp lb) { uint32_t pitch, slice; uint8_t *p = lock_sub(g_dev, t, l, 0, &pitch, &slice); uint32_t *o = P(lb); o[0] = pitch; o[1] = slice; PUTPTR(A32(o + 2), p); return D3D_OK; }
COM(D3DTexture, LockRect, 5) { res *t = R(a[0]); if (a[1] >= t->levels) return D3DERR_INVALIDCALL; t->locked_off = a[4]; return lock_rect(t, a[1], 0, a[2], a[3]); }
COM(D3DTexture, UnlockRect, 2) { res *t = R(a[0]); if (!(t->locked_off & 0x10)) upload_sub(g_dev, t, a[1], 0); return D3D_OK; }
COM(D3DTexture, AddDirtyRect, 2) { return D3D_OK; }
COM(D3DCube, LockRect, 6) { res *t = R(a[0]); t->locked_off = a[5]; return lock_rect(t, a[2], a[1], a[3], a[4]); }
COM(D3DCube, UnlockRect, 3) { res *t = R(a[0]); if (!(t->locked_off & 0x10)) upload_sub(g_dev, t, a[2], a[1]); return D3D_OK; }
COM(D3DCube, AddDirtyRect, 3) { return D3D_OK; }
COM(D3DVolTex, LockBox, 5) { return lock_box(R(a[0]), a[1], a[2]); }
COM(D3DVolTex, UnlockBox, 2) { upload_sub(g_dev, R(a[0]), a[1], 0); return D3D_OK; }
COM(D3DVolTex, AddDirtyBox, 2) { return D3D_OK; }
COM(D3DVolume, LockBox, 4) { res *s = R(a[0]); return lock_box(s->parent, s->level, a[1]); }
COM(D3DVolume, UnlockBox, 1) { res *s = R(a[0]); upload_sub(g_dev, s->parent, s->level, 0); return 0; }
COM(D3DSurface, LockRect, 4) { res *s = R(a[0]); s->locked_off = a[3]; return lock_rect(s->parent, s->level, s->face, a[1], a[2]); }
COM(D3DSurface, UnlockRect, 1) { res *s = R(a[0]); if (!(s->locked_off & 0x10)) upload_sub(g_dev, s->parent, s->level, s->face); return 0; }
static uint32_t buf_lock(res *b, uint32_t off, uint32_t len, gp pp, uint32_t flags) {
    if (!b->bk) return D3DERR_INVALIDCALL;
    if (!(flags & 0x10)) {
        /* Only dynamic and managed buffers promise that writes stay in the locked range. A length of 0 is the rest. */
        uint32_t lo = off < b->size ? off : b->size, hi = !len || len > b->size - lo ? b->size : lo + len;
        if (!(b->usage & 0x200) && b->pool != 1) { lo = 0; hi = b->size; }
        backing *k = b->bk; if (k->lo >= k->hi) { k->lo = lo; k->hi = hi; } else { if (lo < k->lo) k->lo = lo; if (hi > k->hi) k->hi = hi; }
    }
    PUTPTR(pp, b->bk->mem + off); return D3D_OK;
}
COM(D3DVB, Lock, 5) { return buf_lock(R(a[0]), a[1], a[2], a[3], a[4]); }
COM(D3DVB, Unlock, 1) { return D3D_OK; }
COM(D3DVB, GetDesc, 2) { res *b = R(a[0]); uint32_t *o = P(a[1]); o[0] = 0; o[1] = 6; o[2] = b->usage; o[3] = b->pool; o[4] = b->size; o[5] = b->fvf; return 0; }
COM(D3DIB, Lock, 5) { return buf_lock(R(a[0]), a[1], a[2], a[3], a[4]); }
COM(D3DIB, Unlock, 1) { return D3D_OK; }
COM(D3DIB, GetDesc, 2) { res *b = R(a[0]); uint32_t *o = P(a[1]); o[0] = b->fmt; o[1] = 7; o[2] = b->usage; o[3] = b->pool; o[4] = b->size; return 0; }

/* ---------------- copies */
static void blit_copy(res *src, const int32_t *sr, res *dst, const int32_t *dr, int linear) {
    if (!ready(src->parent) || !ready(dst->parent)) return;
    int32_t s[4] = {0, 0, src->w, src->h}, t[4] = {0, 0, dst->w, dst->h}; if (sr) memcpy(s, sr, 16); if (dr) memcpy(t, dr, 16);
    uint32_t from = one_target(src), to = one_target(dst); whole();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, from); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to); on.fbo = ~0u;
    glBlitFramebuffer(s[0], s[1], s[2], s[3], t[0], t[1], t[2], t[3], src->fi->depth ? GL_DEPTH_BUFFER_BIT : GL_COLOR_BUFFER_BIT, linear && !src->fi->depth ? GL_LINEAR : GL_NEAREST);
    dst->parent->gpu_dirty = 1; gl_check("StretchRect");
}
COM(IDirect3DDevice9, StretchRect, 6) { blit_copy(R(a[1]), a[2] ? P(a[2]) : 0, R(a[3]), a[4] ? P(a[4]) : 0, a[5] == 2); drawn(g_dev); return 0; }
COM(IDirect3DDevice9, UpdateSurface, 5) {
    DEV; res *s = R(a[1]), *t = R(a[3]); uint32_t sp, dp; uint8_t *sm = lock_sub(d, s->parent, s->level, s->face, &sp, 0), *dm = lock_sub(d, t->parent, t->level, t->face, &dp, 0);
    int32_t r[4] = {0, 0, s->w, s->h}, at[2] = {0, 0}; if (a[2]) memcpy(r, P(a[2]), 16); if (a[4]) memcpy(at, P(a[4]), 8);
    uint32_t b = s->fi->block, w = (r[2] - r[0] + b - 1) / b * s->fi->bpp, rows = (r[3] - r[1] + b - 1) / b;
    for (uint32_t y = 0; y < rows; y++) memcpy(dm + (at[1] / b + y) * dp + at[0] / b * s->fi->bpp, sm + (r[1] / b + y) * sp + r[0] / b * s->fi->bpp, w);
    upload_sub(d, t->parent, t->level, t->face); return 0;
}
COM(IDirect3DDevice9, UpdateTexture, 3) {
    DEV; res *s = R(a[1]), *t = R(a[2]);
    for (uint32_t f = 0; f < t->faces; f++) for (uint32_t l = 0; l < t->levels && l < s->levels; l++) {
        uint32_t sp, dp, sl, dl, w, h, dd; uint8_t *sm = lock_sub(d, s, l, f, &sp, &sl), *dm = lock_sub(d, t, l, f, &dp, &dl); level_dims(t, l, &w, &h, &dd);
        memcpy(dm, sm, (sl < dl ? sl : dl) * dd); upload_sub(d, t, l, f);
    }
    return 0;
}
COM(IDirect3DDevice9, GetRenderTargetData, 3) {
    DEV; res *s = R(a[1]), *t = R(a[2]); uint32_t sp, dp; s->parent->gpu_dirty = 1;
    uint8_t *sm = lock_sub(d, s->parent, s->level, s->face, &sp, 0), *dm = lock_sub(d, t->parent, t->level, t->face, &dp, 0);
    for (uint32_t y = 0; y < s->h && y < t->h; y++) memcpy(dm + y * dp, sm + y * sp, sp < dp ? sp : dp);
    return 0;
}
COM(IDirect3DDevice9, GetFrontBufferData, 3) { return D3D_OK; }
static void clear_color(int i, uint32_t c, const res *s) { float v[4]; argb(c, v); if (s->fmt == 22 || s->fmt == 33) v[3] = 1; glClearBufferfv(GL_COLOR, i, v); }
static void clear_in(const int32_t *r) { if (on.scissor != 1) { glEnable(GL_SCISSOR_TEST); on.scissor = 1; } if (memcmp(on.sc, r, 16)) { memcpy(on.sc, r, 16); glScissor(r[0], r[1], r[2], r[3]); } }
COM(IDirect3DDevice9, ColorFill, 4) {
    res *s = R(a[1]); if (!ready(s->parent)) return 0; bind_fbo(one_target(s)); whole();
    if (a[2]) { int32_t *r = P(a[2]), b[4] = {r[0], r[1], r[2] - r[0], r[3] - r[1]}; clear_in(b); }
    clear_color(0, a[3], s); s->parent->gpu_dirty = 1; drawn(g_dev); return 0;
}
COM(IDirect3DDevice9, SetRenderTarget, 3) {
    DEV; if (a[1] > 3) return D3DERR_INVALIDCALL; res *s = R(a[2]); if (!s && a[1] == 0) return D3DERR_INVALIDCALL;
    d->rt[a[1]] = s; if (a[1] == 0) set_default_viewport(d); return D3D_OK;
}
COM(IDirect3DDevice9, GetRenderTarget, 3) { DEV; res *s = a[1] < 4 ? d->rt[a[1]] : 0; if (!s) return 0x8876086Cu; s->ref++; PUTOBJ(a[2], s->obj); return 0; }
COM(IDirect3DDevice9, SetDepthStencilSurface, 2) { DEV; d->ds = R(a[1]); return 0; }
COM(IDirect3DDevice9, GetDepthStencilSurface, 2) { DEV; if (!d->ds) { *(uint32_t *)P(a[1]) = 0; return 0x8876086Cu; } d->ds->ref++; PUTOBJ(a[1], d->ds->obj); return 0; }
COM(IDirect3DDevice9, Clear, 7) {
    DEV; uint32_t flags = a[3]; res *ds = depth_in_use(d); if (!ds) flags &= 1; else if (!ds->fi->stencil) flags &= 3;
    if (!host_gl_take()) return D3D_OK;
    bind_fbo(framebuffer(d->rt, ds)); whole();
    /* only the viewport is cleared, and with rectangles only the parts of it they cover */
    int32_t w = d->rt[0]->w, h = d->rt[0]->h, v[4] = {d->s.vp[0], d->s.vp[1], d->s.vp[0] + d->s.vp[2], d->s.vp[1] + d->s.vp[3]};
    if (d->s.rs[174]) { const int32_t *q = d->s.scissor; if (q[0] > v[0]) v[0] = q[0]; if (q[1] > v[1]) v[1] = q[1]; if (q[2] < v[2]) v[2] = q[2]; if (q[3] < v[3]) v[3] = q[3]; }
    if (flags & 4 && on.st[7] != 0xff) { glStencilMask(0xff); on.st[7] = 0xff; }
    for (uint32_t i = 0; i < (a[1] && a[2] ? a[1] : 1); i++) {
        int32_t r[4]; memcpy(r, v, 16);
        if (a[1] && a[2]) { const int32_t *q = (int32_t *)P(a[2]) + 4 * i; if (q[0] > r[0]) r[0] = q[0]; if (q[1] > r[1]) r[1] = q[1]; if (q[2] < r[2]) r[2] = q[2]; if (q[3] < r[3]) r[3] = q[3]; }
        if (r[0] < 0) r[0] = 0; if (r[1] < 0) r[1] = 0; if (r[2] > w) r[2] = w; if (r[3] > h) r[3] = h;
        if (r[2] <= r[0] || r[3] <= r[1]) continue;
        if (r[0] || r[1] || r[2] != w || r[3] != h) { int32_t b[4] = {r[0], r[1], r[2] - r[0], r[3] - r[1]}; clear_in(b); }
        if (flags & 1) for (int k = 0; k < 4; k++) if (d->rt[k]) clear_color(k, a[4], d->rt[k]);
        float z = f_of(a[5]); GLint s = a[6] & 0xff;
        if ((flags & 6) == 6) glClearBufferfi(GL_DEPTH_STENCIL, 0, z, s); else if (flags & 2) glClearBufferfv(GL_DEPTH, 0, &z); else if (flags & 4) glClearBufferiv(GL_STENCIL, 0, &s);
    }
    for (int k = 0; k < 4; k++) if (d->rt[k]) d->rt[k]->parent->gpu_dirty = 1;
    gl_check("Clear"); drawn(d); return D3D_OK;
}

/* ---------------- programs: a vertex and a pixel shader linked, and the constants they already have */
typedef struct { uint32_t vs, ps; shader_key pk; uint8_t points; ff_key ff; } pkey;
typedef struct program {
    pkey k; uint32_t id; struct program *next;
    int8_t loc[31];                                /* input slot (attr_slot_for) -> attribute number, -1 = not read */
    uint32_t inputs; int32_t bgra_at, vc, pc, vi, pi, vb, pb, dl[9]; int nv, np, vwhole, pwhole; uint32_t bgra;
    int fresh; drv_t dv; float (*vsf)[4], (*psf)[4]; int32_t vsi[16][4], psi[16][4]; uint32_t vsb[16], psb[16];
} program;
/* A driver keeps only as much of an array of constants as the shader reads, and what is past that may be another one's place.
 * An index the shader works out keeps the whole array. Elements must follow each other for a part to be sent. */
static void active_sizes(program *p) {
    GLint n = 0, size; GLenum type; char name[64]; glGetProgramiv(p->id, GL_ACTIVE_UNIFORMS, &n);
    for (int i = 0; i < n; i++) {
        glGetActiveUniform(p->id, i, sizeof name, 0, &size, &type, name); int v = !strcmp(name, "VC[0]") || !strcmp(name, "VC");
        if (!v && strcmp(name, "PC[0]") && strcmp(name, "PC")) continue;
        if (v && size < p->nv) p->nv = size; if (!v && size < p->np) p->np = size;
        int32_t at = v ? p->vc : p->pc; if (size > 1 && glGetUniformLocation(p->id, v ? "VC[1]" : "PC[1]") != at + 1) *(v ? &p->vwhole : &p->pwhole) = 1;
    }
}
typedef struct { uint64_t h; uint32_t id; } shader_obj;
static uint64_t fnv64(const void *p, size_t n) { const uint8_t *b = p; uint64_t h = 0xcbf29ce484222325ull; while (n--) { h ^= *b++; h *= 0x100000001b3ull; } return h; }
static uint32_t compile(GLenum kind, char *text, const char *what) {   /* the same text is one shader */
    static shader_obj *all; static int n, cap; if (!text) return 0;
    uint64_t h = fnv64(text, strlen(text)) ^ kind; for (int i = 0; i < n; i++) if (all[i].h == h) { free(text); return all[i].id; }
    uint32_t s = glCreateShader(kind); const char *t = text; glShaderSource(s, 1, &t, 0); glCompileShader(s);
    static int show = -1; if (show < 0) show = getenv("PE2_SHOW_SHADERS") != 0;
    GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok || show) { char log[2000] = ""; if (!ok) glGetShaderInfoLog(s, sizeof log, 0, log); static int said; if (show || said++ < 4) fprintf(stderr, "d3d: %s shader %s: %s\n%s\n", what, ok ? "text" : "did not compile", log, text); }
    free(text); if (n == cap) { cap = cap ? cap * 2 : 64; all = realloc(all, cap * sizeof *all); } all[n++] = (shader_obj){h, ok ? s : 0}; return ok ? s : 0;
}
static program *make_program(device *d, const pkey *k, res *vs, res *ps) {
    double t0 = secs(); program *p = calloc(1, sizeof *p); p->k = *k; memset(p->loc, -1, sizeof p->loc);
    vlink link = {0}; if (ps) link = ps->info.link; char err[512] = ""; shader_key vk; memset(&vk, 0, sizeof vk); vk.points = k->points;
    char *vt = vs ? shader_to_msl(vs->code, vs->ncode, &vk, link.n ? &link : 0, err, sizeof err) : ff_vs_msl(&k->ff, link.n ? &link : 0);
    if (!vt || err[0]) fprintf(stderr, "d3d: vertex shader %u: %s\n", k->vs, err); err[0] = 0;
    char *pt = ps ? shader_to_msl(ps->code, ps->ncode, &k->pk, 0, err, sizeof err) : ff_ps_msl(&k->ff);
    if (!pt || err[0]) fprintf(stderr, "d3d: pixel shader %u: %s\n", k->ps, err);
    uint32_t v = compile(GL_VERTEX_SHADER, vt, "vertex"), f = compile(GL_FRAGMENT_SHADER, pt, "pixel"); GLint ok = 0; d->n_prog++;
    if (v && f) {
        p->id = glCreateProgram(); glAttachShader(p->id, v); glAttachShader(p->id, f); glLinkProgram(p->id); glGetProgramiv(p->id, GL_LINK_STATUS, &ok);
        if (!ok) { char log[2000] = ""; glGetProgramInfoLog(p->id, sizeof log, 0, log); fprintf(stderr, "d3d: vertex shader %u and pixel shader %u do not link: %s\n", k->vs, k->ps, log); glDeleteProgram(p->id); p->id = 0; }
    }
    if (p->id) {
        glUseProgram(p->id); on.prog = p->id; p->fresh = 1;
        static const char *dn[9] = {"drv.pixofs", "drv.fogcolor", "drv.fogparams", "drv.alphatest", "drv.clip", "drv.misc", "drv.lodbias", "drv.bumpmat", "drv.ffmisc"};
        for (int i = 0; i < 9; i++) p->dl[i] = glGetUniformLocation(p->id, dn[i]);
        p->vc = glGetUniformLocation(p->id, "VC"); p->pc = glGetUniformLocation(p->id, "PC"); p->vi = glGetUniformLocation(p->id, "VI"); p->pi = glGetUniformLocation(p->id, "PI");
        p->vb = glGetUniformLocation(p->id, "VB"); p->pb = glGetUniformLocation(p->id, "PB"); p->bgra_at = glGetUniformLocation(p->id, "bgra");
        for (int i = 0; i < 16; i++) { char s[8]; snprintf(s, sizeof s, "s%d", i); int l = glGetUniformLocation(p->id, s); if (l >= 0) glUniform1i(l, i); if (i < 4) { snprintf(s, sizeof s, "vs%d", i); l = glGetUniformLocation(p->id, s); if (l >= 0) glUniform1i(l, 16 + i); } }
        p->nv = vs ? vs->info.nconst : 64; p->np = ps ? ps->info.nconst < 224 ? ps->info.nconst : 224 : 64; active_sizes(p); p->vsf = calloc(p->nv, 16); p->psf = calloc(p->np, 16);
        if (vs) for (int i = 0; i < 16; i++) { if (vs->info.vin_used[i]) { int s = attr_slot_for(vs->info.vin_usage[i], vs->info.vin_index[i]); if (s >= 0) { p->loc[s] = i; p->inputs |= 1u << i; } } }
        else {
            p->loc[0] = 0; p->inputs = 1; if (k->ff.attr_diffuse >= 0) { p->loc[5] = 1; p->inputs |= 2; } if (k->ff.attr_specular >= 0) { p->loc[6] = 2; p->inputs |= 4; }
            for (int i = 0; i < 8; i++) if (k->ff.attr_tex[i] >= 0) { p->loc[10 + i] = 3 + i; p->inputs |= 8u << i; }
        }
        gl_check("program");
    }
    double t = secs() - t0; d->t_shader += t; TR("d3d: program vs %u ps %u in %.1f ms\n", k->vs, k->ps, 1e3 * t); return p;
}
static program *find_program(device *d, const pkey *k, res *vs, res *ps) {
    static program *tab[1024]; static device *owner; if (owner != d) { memset(tab, 0, sizeof tab); owner = d; }
    _Static_assert(sizeof(pkey) % 4 == 0, "hashed as words"); uint32_t h = 0; const uint32_t *w = (const uint32_t *)k;
    for (size_t i = 0; i < sizeof *k / 4; i++) h = (h ^ w[i]) * 0x9e3779b1u, h ^= h >> 15;
    for (program *p = tab[h & 1023]; p; p = p->next) if (!memcmp(&p->k, k, sizeof *k)) return p;
    program *p = make_program(d, k, vs, ps); p->next = tab[h & 1023]; return tab[h & 1023] = p;
}
/* send the part of an array of four-component constants that changed */
static void send_vec4(int32_t loc, float (*have)[4], const float (*want)[4], int n, int all, int whole) {
    if (loc < 0) return; if (whole && memcmp(have, want, 16 * n)) all = 1; int lo = 0, hi = n;
    if (!all) { while (lo < hi && !memcmp(have[lo], want[lo], 16)) lo++; while (hi > lo && !memcmp(have[hi - 1], want[hi - 1], 16)) hi--; }
    if (hi > lo) { memcpy(have[lo], want[lo], 16 * (hi - lo)); glUniform4fv(loc + lo, hi - lo, want[lo]); }
}
static void send_ints(int32_t li, int32_t lb, int32_t (*hi)[4], const int32_t (*wi)[4], uint32_t *hb, const uint32_t *wb, int all) {
    if (li >= 0 && (all || memcmp(hi, wi, 256))) { memcpy(hi, wi, 256); glUniform4iv(li, 16, wi[0]); }
    if (lb >= 0 && (all || memcmp(hb, wb, 64))) { memcpy(hb, wb, 64); glUniform1uiv(lb, 16, wb); }
}

/* ---------------- samplers */
static uint32_t wrap(uint32_t a) { return a == 2 ? GL_MIRRORED_REPEAT : a == 3 || a == 4 ? GL_CLAMP_TO_EDGE : a == 5 ? GL_MIRRORED_REPEAT : GL_REPEAT; }   /* no border colours in WebGL */
static uint32_t sampler(const uint32_t *ss, int levels, int compare, int points) {      /* points: the format cannot be filtered */
    static struct { uint32_t k, id; } all[256]; static int n;
    uint32_t maxmip = ss[9] < (uint32_t)levels ? ss[9] : 0, aniso = (ss[6] == 3 || ss[5] == 3) && ss[10] > 1 && (g_has & GL_ANISO) ? ss[10] > 16 ? 16 : ss[10] : 1, mip = levels > 1 ? ss[7] & 3 : 0;
    uint32_t k = (ss[1] & 7) | (ss[2] & 7) << 3 | (ss[3] & 7) << 6 | (ss[5] & 3) << 9 | (ss[6] & 3) << 11 | mip << 13 | aniso << 15 | (maxmip & 15) << 20 | (uint32_t)compare << 24 | (uint32_t)points << 25;
    for (int i = 0; i < n; i++) if (all[i].k == k) return all[i].id;
    uint32_t s; glGenSamplers(1, &s); int linear = !points && (ss[6] >= 2 || compare); if (points && mip == 2) mip = 1;
    glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap(ss[1])); glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap(ss[2])); glSamplerParameteri(s, GL_TEXTURE_WRAP_R, wrap(ss[3]));
    glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, !points && (ss[5] >= 2 || compare) ? GL_LINEAR : GL_NEAREST);
    glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, mip == 0 ? linear ? GL_LINEAR : GL_NEAREST : mip == 1 ? linear ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST : linear ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR);
    glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, maxmip); if (aniso > 1) glSamplerParameterf(s, 0x84FE, aniso);
    if (compare) { glSamplerParameteri(s, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE); glSamplerParameteri(s, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL); }
    if (n < 256) all[n].k = k, all[n++].id = s; return s;
}
static uint32_t dummy(int kind, int white) {                         /* unbound textures read as (0, 0, 0, 1), a fixed stage's as white */
    static uint32_t t[2][5]; uint32_t *p = &t[white][kind]; if (*p) return *p;
    uint32_t px = white ? 0xffffffffu : 0xff000000u; glGenTextures(1, p); bind_tex(20, g_target[kind], *p);
    if (kind == 4) { glTexStorage3D(GL_TEXTURE_3D, 1, GL_RGBA8, 1, 1, 1); glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &px); }
    else if (kind == 1) { glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT16, 1, 1); uint16_t far = 0xffff; glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, &far); }
    else { glTexStorage2D(g_target[kind], 1, GL_RGBA8, 1, 1); for (int f = 0; f < (kind == 3 ? 6 : 1); f++) glTexSubImage2D(kind == 3 ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + f : GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &px); }
    return *p;
}
static void bind_sampled(int i, res *t, int kind, int depth, const uint32_t *ss, int white) {
    int fits = t && kind_of(t) == kind && !!t->fi->depth == depth && made(t);
    bind_tex(i, g_target[kind], fits ? t->tex : dummy(depth ? 1 : kind, white && !t && kind == 2));
    uint32_t s = sampler(ss, fits ? t->levels : 1, depth, fits && t->fi->type == GL_FLOAT && !t->fi->cv && !(g_has & GL_FLOAT_LINEAR)); if (on.u[i].sampler != s) { glBindSampler(i, s); on.u[i].sampler = s; }
}

/* ---------------- draws */
static uint32_t blend_of(uint32_t b, int alpha) {
    static const uint32_t f[] = {GL_ONE, GL_ZERO, GL_ONE, GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA, GL_DST_COLOR, GL_ONE_MINUS_DST_COLOR, GL_SRC_ALPHA_SATURATE};
    return b < 12 ? f[b] : b == 14 ? alpha ? GL_CONSTANT_ALPHA : GL_CONSTANT_COLOR : b == 15 ? alpha ? GL_ONE_MINUS_CONSTANT_ALPHA : GL_ONE_MINUS_CONSTANT_COLOR : GL_ONE;
}
static uint32_t blend_op(uint32_t o) { static const uint32_t f[] = {GL_FUNC_ADD, GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT, GL_MIN, GL_MAX}; return o < 6 ? f[o] : GL_FUNC_ADD; }
static uint32_t cmp_of(uint32_t c) { return GL_NEVER + ((c ? c : 8) - 1 & 7); }
static uint32_t sten_op(uint32_t o) { static const uint32_t f[] = {GL_KEEP, GL_KEEP, GL_ZERO, GL_REPLACE, GL_INCR, GL_DECR, GL_INVERT, GL_INCR_WRAP, GL_DECR_WRAP}; return o < 9 ? f[o] : GL_KEEP; }
#define SET(field, value, call) do { uint32_t v_ = (value); if (first || on.field != v_) { on.field = v_; call; } } while (0)
static void toggle(GLenum what, uint32_t yes) { if (yes) glEnable(what); else glDisable(what); }
static void output_state(device *d, res *ds, uint32_t vx, uint32_t vy, uint32_t vw, uint32_t vh) {
    const uint32_t *rs = d->s.rs; int first = !on.known; on.known = 1;
    SET(blend, rs[27] != 0, toggle(GL_BLEND, rs[27]));
    if (rs[27]) {
        uint32_t s = rs[19], t = rs[20]; if (s == 12) { s = 5; t = 6; } else if (s == 13) { s = 6; t = 5; }
        uint32_t f[4] = {blend_of(s, 0), blend_of(t, 0), blend_of(rs[206] ? rs[207] : s, 1), blend_of(rs[206] ? rs[208] : t, 1)}, o[2] = {blend_op(rs[171]), blend_op(rs[206] ? rs[209] : rs[171])};
        if (first || memcmp(on.bf, f, 16)) { memcpy(on.bf, f, 16); glBlendFuncSeparate(f[0], f[1], f[2], f[3]); }
        if (first || memcmp(on.bo, o, 8)) { memcpy(on.bo, o, 8); glBlendEquationSeparate(o[0], o[1]); }
        float bc[4]; argb(rs[193], bc); if (first || memcmp(on.bc, bc, 16)) { memcpy(on.bc, bc, 16); glBlendColor(bc[0], bc[1], bc[2], bc[3]); }
    }
    static const uint8_t MASKS[4] = {168, 190, 191, 192}; uint32_t m = 0;                    /* each target has its own */
    for (int i = 0; i < 4; i++) { uint32_t q = rs[d->rt[i] ? MASKS[i] : 168] & 15; const res *t = d->rt[i] ? d->rt[i] : d->rt[0]; if (t->fmt == 22 || t->fmt == 33) q &= 7; m |= q << 4 * i; }   /* a format with no alpha reads as 1 */
    if (first || on.mask != m) {
        on.mask = m; glColorMask(m & 1, m >> 1 & 1, m >> 2 & 1, m >> 3 & 1);
#ifndef __EMSCRIPTEN__
        if (m != (m & 15) * 0x1111 && host_gl_mask) for (int i = 1; i < 4; i++) { uint32_t q = m >> 4 * i; host_gl_mask(i, q & 1, q >> 1 & 1, q >> 2 & 1, q >> 3 & 1); }
#endif
    }
    uint32_t zen = ds && rs[7]; SET(zen, zen, toggle(GL_DEPTH_TEST, zen));
    if (zen) SET(zf, cmp_of(rs[23]), glDepthFunc(on.zf));
    SET(zw, zen && rs[14], glDepthMask(on.zw));
    uint32_t sten = ds && ds->fi->stencil && rs[52]; SET(sten, sten, toggle(GL_STENCIL_TEST, sten));
    if (sten) {
        uint32_t two = rs[185], q[12] = {sten_op(rs[53]), sten_op(rs[54]), sten_op(rs[55]), cmp_of(rs[56]), rs[57] & 0xff, rs[58] & 0xff, 0, rs[59] & 0xff,
            two ? sten_op(rs[186]) : 0, two ? sten_op(rs[187]) : 0, two ? sten_op(rs[188]) : 0, two ? cmp_of(rs[189]) : 0};
        if (first || memcmp(on.st, q, sizeof q)) {
            memcpy(on.st, q, sizeof q); glStencilMask(q[7]);
            /* front faces turn clockwise in Direct3D, and are the front here too since the picture is upside down */
            glStencilOpSeparate(GL_FRONT, q[0], q[1], q[2]); glStencilFuncSeparate(GL_FRONT, q[3], q[4], q[5]);
            glStencilOpSeparate(GL_BACK, two ? q[8] : q[0], two ? q[9] : q[1], two ? q[10] : q[2]); glStencilFuncSeparate(GL_BACK, two ? q[11] : q[3], q[4], q[5]);
        }
    }
    if (first || on.cull != rs[22]) { on.cull = rs[22]; toggle(GL_CULL_FACE, rs[22] == 2 || rs[22] == 3); if (rs[22] == 2 || rs[22] == 3) glCullFace(rs[22] == 2 ? GL_FRONT : GL_BACK); }
    float bias = f_of(rs[195]) * (ds && ds->fi->bpp == 2 ? 65535.0f : 16777215.0f), slope = f_of(rs[175]);
    if (first || on.bias != bias || on.slope != slope) { on.bias = bias; on.slope = slope; toggle(GL_POLYGON_OFFSET_FILL, bias != 0 || slope != 0); glPolygonOffset(slope, bias); }
    int32_t vp[4] = {vx, vy, vw, vh}; if (first || memcmp(on.vp, vp, 16)) { memcpy(on.vp, vp, 16); glViewport(vx, vy, vw, vh); }
    if (first || memcmp(on.vpz, d->s.vpz, 8)) { memcpy(on.vpz, d->s.vpz, 8); glDepthRangef(on.vpz[0], on.vpz[1]); }
    SET(scissor, rs[174] != 0, toggle(GL_SCISSOR_TEST, rs[174]));
    if (rs[174]) {
        const int32_t *s = d->s.scissor; int32_t x0 = s[0] < 0 ? 0 : s[0], y0 = s[1] < 0 ? 0 : s[1], b[4] = {x0, y0, s[2] > x0 ? s[2] - x0 : 0, s[3] > y0 ? s[3] - y0 : 0};
        if (first || memcmp(on.sc, b, 16)) { memcpy(on.sc, b, 16); glScissor(b[0], b[1], b[2], b[3]); }
    }
}
/* one vertex input: element e of stream buffer buf */
static void input(int loc, uint32_t buf, uint32_t off, uint32_t stride, uint32_t type, uint32_t rate) {
    static const struct { uint8_t n, norm; uint16_t type; } T[] = {{1, 0, GL_FLOAT}, {2, 0, GL_FLOAT}, {3, 0, GL_FLOAT}, {4, 0, GL_FLOAT}, {4, 1, GL_UNSIGNED_BYTE}, {4, 0, GL_UNSIGNED_BYTE}, {2, 0, GL_SHORT}, {4, 0, GL_SHORT},
        {4, 1, GL_UNSIGNED_BYTE}, {2, 1, GL_SHORT}, {4, 1, GL_SHORT}, {2, 1, GL_UNSIGNED_SHORT}, {4, 1, GL_UNSIGNED_SHORT}, {4, 1, GL_UNSIGNED_INT_2_10_10_10_REV}, {4, 1, GL_INT_2_10_10_10_REV}, {2, 0, GL_HALF_FLOAT}, {4, 0, GL_HALF_FLOAT}};
    if (!on.at[loc].on) { glEnableVertexAttribArray(loc); on.at[loc].on = 1; }
    if (on.at[loc].buf != buf || on.at[loc].off != off || on.at[loc].stride != stride || on.at[loc].type != type) {
        if (on.array != buf) { glBindBuffer(GL_ARRAY_BUFFER, buf); on.array = buf; }
        if (type > 16) type = 3; glVertexAttribPointer(loc, T[type].n, T[type].type, T[type].norm, stride, (void *)(uintptr_t)off);
        on.at[loc].buf = buf; on.at[loc].off = off; on.at[loc].stride = stride; on.at[loc].type = type;
    }
    if (on.at[loc].rate != rate) { glVertexAttribDivisor(loc, rate); on.at[loc].rate = rate; }
}
/* vertices and indices a program passes with the draw: the next free part of a buffer, a new one when it is full */
static uint32_t stream_in(device *d, int index, const void *p, uint32_t n, uint32_t *off) {
    static struct { uint32_t buf, at; } s[2][4]; static int turn[2]; enum { CAP = 1 << 20 };
    if (n > CAP) { static uint32_t big[2]; if (!big[index]) glGenBuffers(1, &big[index]); GLenum t = index ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER; glBindBuffer(t, big[index]); *(index ? &on.element : &on.array) = big[index]; glBufferData(t, n, p, GL_STREAM_DRAW); *off = 0; return big[index]; }
    int k = turn[index]; if (s[index][k].at + n > CAP) { k = turn[index] = (k + 1) & 3; s[index][k].at = 0; }
    GLenum t = index ? GL_ELEMENT_ARRAY_BUFFER : GL_ARRAY_BUFFER; uint32_t *bound = index ? &on.element : &on.array; int fresh = !s[index][k].buf; if (fresh) glGenBuffers(1, &s[index][k].buf);
    if (*bound != s[index][k].buf) { glBindBuffer(t, s[index][k].buf); *bound = s[index][k].buf; }
    if (fresh) glBufferData(t, CAP, 0, GL_DYNAMIC_DRAW);
    *off = s[index][k].at; glBufferSubData(t, *off, n, p); s[index][k].at = (*off + n + 63) & ~63u; d->n_up++; d->up_bytes += n; return s[index][k].buf;
}
static uint32_t draw_one(device *d, uint32_t prim, uint32_t count, int indexed, uint32_t base, uint32_t min_index, uint32_t num_verts,
                         uint32_t start, const void *up_vb, uint32_t up_stride, const void *up_ib, uint32_t up_ifmt) {
    if (!count || prim < 1 || prim > 6) return D3D_OK;
    dstate *s = &d->s; const uint32_t *rs = s->rs; elem el[64]; int nel; res *decl = R(s->decl);
    if (decl) { nel = decl->nelem; memcpy(el, decl->elems, 8 * nel); } else nel = fvf_decl(s->fvf, el);
    if (!nel || !d->rt[0]) return D3D_OK;
    res *vs = R(s->vs), *ps = R(s->ps);
    for (int i = 0; vs && i < nel; ++i) if (el[i].usage == 9 && el[i].index == 0) vs = 0;      /* already in screen space */
    uint32_t inst = !up_vb && (s->stream_freq[0] & 0x40000000u) ? s->stream_freq[0] & 0x3fffffffu : 1; if (!inst) inst = 1;
    pkey k; memset(&k, 0, sizeof k); k.vs = vs ? vs->sh_id : 0; k.ps = ps ? ps->sh_id : 0; k.points = prim == 1;
    uint32_t want = ps ? ps->info.samp_used : 0;
    for (int i = 0; i < 16; i++) if (want >> i & 1) {
        res *t = R(s->tex[i]);
        if (!ps->info.samp_type[i]) k.pk.samp_kind[i] = t ? kind_of(t) : 2;
        if (t && t->fi->depth) k.pk.depth_mask |= 1u << i;
        if (ps->info.major < 2 && i < 8 && (s->tss[i][24] & 0x100)) k.pk.proj_mask |= 1u << i;
    }
    ff_state(&k.ff, s, el, nel, vs, ps, 1, prim == 1); if (!ps) want = (1u << k.ff.nstages) - 1;
    program *p = find_program(d, &k, vs, ps); if (!p->id) return D3D_OK;
    uint32_t rtw = d->rt[0]->w, rth = d->rt[0]->h, vx = s->vp[0], vy = s->vp[1], vw = s->vp[2], vh = s->vp[3];
    if (vx >= rtw) vx = 0; if (vy >= rth) vy = 0; if (vx + vw > rtw) vw = rtw - vx; if (vy + vh > rth) vh = rth - vy; if (!vw || !vh) return D3D_OK;
    res *ds = depth_in_use(d);
    /* textures before the framebuffer: a dummy may have to be made */
    for (int i = 0; i < 16; i++) if (want >> i & 1) {
        int kind = ps ? ps->info.samp_type[i] ? ps->info.samp_type[i] : k.pk.samp_kind[i] : k.ff.st[i].samp_kind; bind_sampled(i, R(s->tex[i]), kind ? kind : 2, k.pk.depth_mask >> i & 1, s->samp[i], !ps);
    }
    if (vs) for (int i = 0; i < 4; i++) if (vs->info.samp_used >> i & 1) bind_sampled(16 + i, R(s->tex[16 + i]), 2, 0, s->samp[16 + i], 0);
    bind_fbo(framebuffer(d->rt, ds));
    output_state(d, ds, vx, vy, vw, vh);
    if (on.prog != p->id) { glUseProgram(p->id); on.prog = p->id; }
    int all = p->fresh; p->fresh = 0; drv_t dv; driver_constants(&dv, s, vs, ps, vw, vh);
    if (all || memcmp(&p->dv, &dv, sizeof dv)) {
        static const struct { uint16_t at, n; } M[9] = {{offsetof(drv_t, pixofs), 1}, {offsetof(drv_t, fogcolor), 1}, {offsetof(drv_t, fogparams), 1}, {offsetof(drv_t, alphatest), 1}, {offsetof(drv_t, clip), 6}, {offsetof(drv_t, misc), 1}, {offsetof(drv_t, lodbias), 4}, {offsetof(drv_t, bumpmat), 16}, {offsetof(drv_t, ffmisc), 1}};
        for (int i = 0; i < 9; i++) { void *q = (char *)&dv + M[i].at; if (p->dl[i] >= 0 && (all || memcmp((char *)&p->dv + M[i].at, q, 16 * M[i].n))) { if (i == 5) glUniform4uiv(p->dl[i], 1, q); else glUniform4fv(p->dl[i], M[i].n, q); } }
        p->dv = dv;
    }
    float C[64][4]; if (!vs || !ps) fixed_constants(C, s);
    send_vec4(p->vc, p->vsf, vs ? s->vsf : C, p->nv, all, p->vwhole); send_vec4(p->pc, p->psf, ps ? s->psf : C, p->np, all, p->pwhole);
    send_ints(p->vi, p->vb, p->vsi, s->vsi, p->vsb, s->vsb, all); send_ints(p->pi, p->pb, p->psi, s->psi, p->psb, s->psb, all);
    /* the vertices. WebGL has no first vertex for indexed draws, so each input starts at it instead. */
    uint32_t nv = vcount(prim, count), up_buf = 0, up_off = 0, got = 0, bgra = 0; int32_t first = indexed && !up_ib ? (int32_t)base : 0;
    if (up_vb) up_buf = stream_in(d, 0, up_vb, (indexed ? min_index + num_verts : nv) * up_stride, &up_off);
    for (int i = 0; i < nel; i++) {
        int sl = attr_slot_for(el[i].usage, el[i].index), loc = sl >= 0 && sl < 31 ? p->loc[sl] : -1; if (loc < 0 || got >> loc & 1) continue;
        uint32_t st = el[i].stream & 15, rate = !up_vb && (s->stream_freq[st] & 0x80000000u) ? s->stream_freq[st] & 0x3fffffffu : 0, stride = up_vb ? up_stride : s->stream_stride[st], buf, off;
        if (up_vb) { if (st) continue; buf = up_buf; off = up_off; }
        else { res *b = R(s->stream[st]); if (!b || !b->bk) continue; bk_send(d, b->bk, 0); buf = b->bk->buf; off = s->stream_off[st] + (rate ? 0 : first * (int32_t)stride); }
        off += el[i].offset; if ((int32_t)off < 0) return D3D_OK;
        input(loc, buf, off, stride, el[i].type, rate); got |= 1u << loc; if (el[i].type == 4) bgra |= 1u << loc;
    }
    for (int i = 0; i < 16; i++) if (on.at[i].on && !(got >> i & 1)) { glDisableVertexAttribArray(i); on.at[i].on = 0; }   /* reads (0, 0, 0, 1) */
    if (p->bgra_at >= 0 && (all || p->bgra != bgra)) { p->bgra = bgra; glUniform1ui(p->bgra_at, bgra); }
    static const uint8_t PRIM[] = {0, GL_POINTS, GL_LINES, GL_LINE_STRIP, GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN}; GLenum mode = PRIM[prim]; d->draws++;
    if (!indexed) { if (inst > 1) glDrawArraysInstanced(mode, up_vb ? 0 : base, nv, inst); else glDrawArrays(mode, up_vb ? 0 : base, nv); }
    else {
        int i16; uint32_t off;
        if (up_ib) { i16 = up_ifmt == 101; uint32_t b = stream_in(d, 1, up_ib, nv * (i16 ? 2 : 4), &off); if (on.element != b) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b); on.element = b; } }
        else {
            res *ib = R(s->indices); if (!ib || !ib->bk) return D3D_OK; i16 = ib->fmt == 101; off = start * (i16 ? 2 : 4);
            if (((uint64_t)start + nv) * (i16 ? 2 : 4) > ib->size) return D3D_OK;
            bk_send(d, ib->bk, 1); if (on.element != ib->bk->buf) { glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib->bk->buf); on.element = ib->bk->buf; }
        }
        GLenum type = i16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        if (inst > 1) glDrawElementsInstanced(mode, nv, type, (void *)(uintptr_t)off, inst); else glDrawElements(mode, nv, type, (void *)(uintptr_t)off);
    }
    static long log = -2; if (log == -2) log = getenv("PE2_DRAWLOG_FRAME") ? atol(getenv("PE2_DRAWLOG_FRAME")) : -1;
    if (log >= 0 && pe2_frame_no() == (uint64_t)log) {
        fprintf(stderr, "draw %llu: vs %u ps %u prim %u n %u idx %d up %d rt %ux%u fmt %#x fvf %#x | blend %u %u/%u z %u/%u/%u cull %u at %u/%u/%u fog %u | c0 %u/%u/%u a0 %u | tex", d->draws, k.vs, k.ps, prim, count, indexed, up_vb != 0, rtw, rth, d->rt[0]->fmt, s->fvf,
                rs[27], rs[19], rs[20], rs[7], rs[14], rs[23], rs[22], rs[15], rs[25], rs[24], rs[28], s->tss[0][1], s->tss[0][2], s->tss[0][3], s->tss[0][4]);
        for (int i = 0; i < 8; i++) { res *t = R(s->tex[i]); if (t) fprintf(stderr, " %d:%ux%u/%#x", i, t->w, t->h, t->fmt); } fprintf(stderr, "\n"); gl_check("this draw");
    }
    for (int i = 0; i < 4; i++) if (d->rt[i]) d->rt[i]->parent->gpu_dirty = 1;
    return D3D_OK;
}
uint32_t draw_common(device *d, uint32_t prim, uint32_t count, int indexed, uint32_t base, uint32_t min_index, uint32_t num_verts,
                     uint32_t start, const void *up_vb, uint32_t up_stride, const void *up_ib, uint32_t up_ifmt) {
    if (!host_gl_take()) return D3D_OK;
    double t0 = secs(), other = d->t_shader + d->t_upload; uint32_t r = draw_one(d, prim, count, indexed, base, min_index, num_verts, start, up_vb, up_stride, up_ib, up_ifmt);
    d->t_draw += secs() - t0 - (d->t_shader + d->t_upload - other);
    static int each = -1; if (each < 0) each = getenv("PE2_GL_CHECK") != 0;      /* PE2_GL_CHECK=1: names the draw that is wrong, slowly */
    if (each && glGetError()) { res *t = R(d->s.tex[0]); fprintf(stderr, "d3d: OpenGL error at draw %llu of frame %llu: prim %u n %u indexed %d up %d, program %u, target %ux%u/%#x, texture %#x %ux%u levels %u stale %u\n", d->draws, pe2_frame_no(), prim, count, indexed, up_vb != 0, on.prog, d->rt[0] ? d->rt[0]->w : 0, d->rt[0] ? d->rt[0]->h : 0, d->rt[0] ? d->rt[0]->fmt : 0, t ? t->fmt : 0, t ? t->w : 0, t ? t->h : 0, t ? t->levels : 0, t ? t->any_stale : 0); }
    if (!(d->draws & 255)) gl_check("draws"); drawn(d); return r;
}
COM(IDirect3DDevice9, DrawPrimitive, 4) { return draw_common(g_dev, a[1], a[3], 0, a[2], 0, 0, 0, 0, 0, 0, 0); }
COM(IDirect3DDevice9, DrawIndexedPrimitive, 7) { return draw_common(g_dev, a[1], a[6], 1, a[2], a[3], a[4], a[5], 0, 0, 0, 0); }
COM(IDirect3DDevice9, DrawPrimitiveUP, 5) { return draw_common(g_dev, a[1], a[2], 0, 0, 0, 0, 0, P(a[3]), a[4], 0, 0); }
COM(IDirect3DDevice9, DrawIndexedPrimitiveUP, 9) { return draw_common(g_dev, a[1], a[4], 1, 0, a[2], a[3], 0, P(a[7]), a[8], P(a[5]), a[6]); }

COM(D3DQuery, Issue, 2) { res *r = R(a[0]); if (a[1] & 1) r->qissued = 1; return 0; }
COM(D3DQuery, GetData, 4) { res *r = R(a[0]); if (a[1] && a[2] >= 4) *(uint32_t *)P(a[1]) = r->qtype == 8 ? 1 : r->qissued ? 100000 : 0; return 0; }
void d3d_harvest_shader(res *sh) { (void)sh; }
