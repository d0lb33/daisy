/* Windows Imaging Component on ImageIO: the imaging factory, decoders (PNG, BMP, JPEG, GIF, TIFF, ICO through
   CGImageSource), format converters, scalers, clippers, and memory bitmaps with locks. Every image is kept as
   32-bit premultiplied BGRA; a source of another format is converted when its pixels are copied out. */
#include "pe2.h"
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define DAISY_ZIP_PLAIN
#include "ZipFS.h"

enum { K_FACTORY = 1, K_DECODER, K_FRAME, K_CONVERTER, K_SCALER, K_CLIPPER, K_BITMAP, K_LOCK, K_FLIP };
typedef struct { uint32_t vtbl, refs, kind, fmt; int w, h; uint8_t *px; uint32_t parent; } wic;   /* fmt: 0 PBGRA, 1 BGRA, 2 BGR (32-bit), 3 24-bit BGR */
static const uint8_t g_fmt_base[15] = {0x24, 0xc3, 0xdd, 0x6f, 0x03, 0x4e, 0xfe, 0x4b, 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9};
static int fmt_of(const uint8_t *g) { if (memcmp(g, g_fmt_base, 15)) return -1; switch (g[15]) { case 0x10: return 0; case 0x0f: return 1; case 0x0e: return 2; case 0x0c: return 3; } return -1; }
static void fmt_put(uint8_t *g, int f) { memcpy(g, g_fmt_base, 15); g[15] = f == 0 ? 0x10 : f == 1 ? 0x0f : f == 2 ? 0x0e : 0x0c; }
#define E_NOTIMPL 0x80004001u
#define E_INVALIDARG 0x80070057u
#define WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT 0x88982f80u
#define WINCODEC_ERR_COMPONENTNOTFOUND 0x88982f50u

static uint32_t g_vt[16];
static wic *wnew(int kind) { wic *o = lo_alloc(sizeof *o, 1); o->vtbl = g_vt[kind]; o->refs = 1; o->kind = kind; return o; }
static wic *W_(uint32_t p) { return (wic *)P(p); }
static void wfree(wic *o) { if (o->kind == K_BITMAP) lo_free(o->px); else free(o->px); lo_free(o); }

/* ---- IUnknown and IWICBitmapSource, shared by every object ---- */
#define M(n, k) COM(WIC, n, k)
M(QueryInterface, 3) { W_(a[0])->refs++; *(uint32_t *)P(a[2]) = a[0]; return 0; }   /* one object answers for each of its interfaces */
M(AddRef, 1) { return ++W_(a[0])->refs; }
M(Release, 1) { wic *o = W_(a[0]); uint32_t r = --o->refs; if (!r && o->kind != K_FACTORY) wfree(o); return r; }
M(GetSize, 3) { wic *o = W_(a[0]); if (a[1]) *(uint32_t *)P(a[1]) = (uint32_t)o->w; if (a[2]) *(uint32_t *)P(a[2]) = (uint32_t)o->h; return 0; }
M(GetPixelFormat, 2) { fmt_put(P(a[1]), W_(a[0])->fmt); return 0; }
M(GetResolution, 3) { double d = 96; if (a[1]) memcpy(P(a[1]), &d, 8); if (a[2]) memcpy(P(a[2]), &d, 8); return 0; }
M(CopyPalette, 2) { return 0x88982f45u; }   /* WINCODEC_ERR_PALETTEUNAVAILABLE */
static void put_px(const wic *o, int x, int y, uint8_t *d, int fmt) {
    const uint8_t *s = o->px + 4 * ((size_t)y * o->w + x); uint8_t b = s[0], g = s[1], r = s[2], al = s[3];
    if (fmt == 1 || fmt == 2 || fmt == 3) { if (al && al != 255) { b = (uint8_t)(b * 255 / al); g = (uint8_t)(g * 255 / al); r = (uint8_t)(r * 255 / al); } }
    d[0] = b; d[1] = g; d[2] = r; if (fmt != 3) d[3] = fmt == 2 ? 255 : al;
}
M(CopyPixels, 5) {
    wic *o = W_(a[0]); int32_t r[4] = {0, 0, o->w, o->h}; if (a[1]) memcpy(r, P(a[1]), 16);
    if (r[0] < 0 || r[1] < 0 || r[2] < 0 || r[3] < 0 || r[0] + r[2] > o->w || r[1] + r[3] > o->h) return E_INVALIDARG;
    int bpp = o->fmt == 3 ? 3 : 4; uint32_t stride = a[2], size = a[3]; uint8_t *buf = P(a[4]);
    if (stride < (uint32_t)(r[2] * bpp) || (r[3] && (uint64_t)stride * (r[3] - 1) + r[2] * bpp > size)) return E_INVALIDARG;
    for (int y = 0; y < r[3]; y++) for (int x = 0; x < r[2]; x++) put_px(o, r[0] + x, r[1] + y, buf + (size_t)y * stride + x * bpp, o->fmt);
    return 0;
}
/* the pixels of any source of ours, as premultiplied BGRA */
static uint8_t *pixels_of(uint32_t src, int *w, int *h) {
    wic *s = W_(src); if (!src || s->kind < K_DECODER || s->kind == K_LOCK || !s->px) return 0;
    *w = s->w; *h = s->h; uint8_t *p = malloc(4 * (size_t)s->w * s->h + 4); memcpy(p, s->px, 4 * (size_t)s->w * s->h); return p;
}
/* the methods with nothing here, by argument count (stdcall: each must pop its own arguments) */
M(Fail2, 2) { if (a[1]) *(uint32_t *)P(a[1]) = 0; return WINCODEC_ERR_COMPONENTNOTFOUND; }
M(Fail3, 3) { return WINCODEC_ERR_COMPONENTNOTFOUND; }
M(Fail4, 4) { return WINCODEC_ERR_COMPONENTNOTFOUND; }
M(Fail5, 5) { return WINCODEC_ERR_COMPONENTNOTFOUND; }
M(Fail7, 7) { return WINCODEC_ERR_COMPONENTNOTFOUND; }
/* frame decode: 8 GetMetadataQueryReader, 9 GetColorContexts, 10 GetThumbnail */
M(GetColorContexts, 4) { if (a[3]) *(uint32_t *)P(a[3]) = 0; return 0; }
M(NoThumbnail, 2) { return 0x88982f44u; }   /* WINCODEC_ERR_CODECNOTHUMBNAIL */
M(NoMetadata, 2) { return 0x88982f90u; }    /* WINCODEC_ERR_UNSUPPORTEDOPERATION */
/* decoder */
M(DecQueryCapability, 3) { if (a[2]) *(uint32_t *)P(a[2]) = 2; return 0; }
M(DecInitialize, 3) { return 0; }
M(DecGetContainerFormat, 2) { memset(P(a[1]), 0, 16); return 0; }
M(DecGetFrameCount, 2) { *(uint32_t *)P(a[1]) = 1; return 0; }
M(DecGetFrame, 3) {
    wic *d = W_(a[0]); if (a[1] != 0) return E_INVALIDARG;
    wic *f = wnew(K_FRAME); f->w = d->w; f->h = d->h; f->fmt = 0; f->px = malloc(4 * (size_t)d->w * d->h + 4); memcpy(f->px, d->px, 4 * (size_t)d->w * d->h);
    *(uint32_t *)P(a[2]) = A32(f); return 0;
}
/* format converter: 8 Initialize(src, fmt*, dither, palette, double alpha threshold (two slots), palette type), 9 CanConvert */
M(ConvInitialize, 8) {
    wic *o = W_(a[0]); int f = fmt_of(P(a[2])); if (f < 0) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    free(o->px); o->px = pixels_of(a[1], &o->w, &o->h); if (!o->px) return E_INVALIDARG; o->fmt = (uint32_t)f; return 0;
}
M(ConvCanConvert, 4) { *(uint32_t *)P(a[3]) = fmt_of(P(a[1])) >= 0 && fmt_of(P(a[2])) >= 0; return 0; }
/* scaler: 8 Initialize(src, w, h, mode) - resampled through CoreGraphics */
M(ScaleInitialize, 5) {
    wic *o = W_(a[0]); int sw, sh; uint8_t *s = pixels_of(a[1], &sw, &sh); if (!s || !a[2] || !a[3]) { free(s); return E_INVALIDARG; }
    int w = (int)a[2], h = (int)a[3]; uint8_t *d = calloc(4 * (size_t)w * h + 4, 1);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB(); uint32_t bi = kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little;
    CGContextRef sc = CGBitmapContextCreate(s, sw, sh, 8, 4 * sw, cs, bi), dc = CGBitmapContextCreate(d, w, h, 8, 4 * w, cs, bi);
    CGImageRef im = CGBitmapContextCreateImage(sc);
    CGContextSetInterpolationQuality(dc, a[4] == 0 ? kCGInterpolationNone : kCGInterpolationHigh);
    CGContextDrawImage(dc, CGRectMake(0, 0, w, h), im);
    CGImageRelease(im); CGContextRelease(sc); CGContextRelease(dc); CGColorSpaceRelease(cs); free(s);
    free(o->px); o->px = d; o->w = w; o->h = h; o->fmt = 0; return 0;
}
/* clipper: 8 Initialize(src, rect*) */
M(ClipInitialize, 3) {
    wic *o = W_(a[0]); int sw, sh; uint8_t *s = pixels_of(a[1], &sw, &sh); if (!s) return E_INVALIDARG;
    int32_t r[4]; memcpy(r, P(a[2]), 16); if (r[0] < 0 || r[1] < 0 || r[2] <= 0 || r[3] <= 0 || r[0] + r[2] > sw || r[1] + r[3] > sh) { free(s); return E_INVALIDARG; }
    uint8_t *d = malloc(4 * (size_t)r[2] * r[3]); for (int y = 0; y < r[3]; y++) memcpy(d + 4 * (size_t)y * r[2], s + 4 * ((size_t)(r[1] + y) * sw + r[0]), 4 * (size_t)r[2]);
    free(s); free(o->px); o->px = d; o->w = r[2]; o->h = r[3]; o->fmt = 0; return 0;
}
/* flip/rotate: 8 Initialize(src, options): 0 none, 1 90, 2 180, 3 270 degrees, 8 flip horizontally, 16 vertically */
M(FlipInitialize, 3) {
    wic *o = W_(a[0]); int sw, sh; uint8_t *s = pixels_of(a[1], &sw, &sh); if (!s) return E_INVALIDARG;
    uint32_t op = a[2]; int rot = op & 3, w = rot & 1 ? sh : sw, h = rot & 1 ? sw : sh; uint32_t *d = malloc(4 * (size_t)w * h), *src = (uint32_t *)s;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int X = op & 8 ? w - 1 - x : x, Y = op & 16 ? h - 1 - y : y, sx, sy;
        switch (rot) { case 1: sx = Y; sy = sh - 1 - X; break; case 2: sx = sw - 1 - X; sy = sh - 1 - Y; break; case 3: sx = sw - 1 - Y; sy = X; break; default: sx = X; sy = Y; }
        d[(size_t)y * w + x] = src[(size_t)sy * sw + sx]; }
    free(s); free(o->px); o->px = (uint8_t *)d; o->w = w; o->h = h; o->fmt = 0; return 0;
}
/* memory bitmap: 8 Lock(rect*, flags, lock**), 9 SetPalette, 10 SetResolution(double, double) */
M(BmpLock, 4) {
    wic *o = W_(a[0]); wic *l = wnew(K_LOCK); l->w = o->w; l->h = o->h; l->fmt = o->fmt; l->parent = a[0]; o->refs++;
    *(uint32_t *)P(a[3]) = A32(l); return 0;
}
M(BmpSetPalette, 2) { return 0; }
M(BmpSetResolution, 5) { return 0; }
/* lock: 3 GetSize, 4 GetStride, 5 GetDataPointer(size*, ptr*), 6 GetPixelFormat; its data is the parent's (kept below 4 GB) */
M(LockRelease, 1) { wic *o = W_(a[0]); uint32_t r = --o->refs; if (!r) { wic *p = W_(o->parent); if (--p->refs == 0) wfree(p); lo_free(o); } return r; }
M(LockGetStride, 2) { *(uint32_t *)P(a[1]) = 4 * (uint32_t)W_(a[0])->w; return 0; }
M(LockGetData, 3) { wic *o = W_(a[0]), *p = W_(o->parent); *(uint32_t *)P(a[1]) = 4 * (uint32_t)p->w * (uint32_t)p->h; *(uint32_t *)P(a[2]) = A32(p->px); return 0; }

/* a bitmap whose pixels the program may write through a lock: below 4 GB */
static wic *bitmap_new(int w, int h, int fmt) {
    wic *b = wnew(K_BITMAP); b->w = w; b->h = h; b->fmt = (uint32_t)fmt; b->px = 0;
    uint8_t *low = lo_alloc(4 * (uint32_t)w * (uint32_t)h + 4, 1); b->px = low; return b;
}
/* ---- factory ---- */
static int read_stream(uint32_t st, uint8_t **out, size_t *n) {
    size_t cap = 1 << 16, len = 0; uint8_t *buf = malloc(cap), *chunk = lo_alloc(65536, 0); uint32_t *got = lo_alloc(4, 1);
    uint32_t vt = *(uint32_t *)P(st), rd = ((uint32_t *)P(vt))[3];
    for (;;) {
        uint32_t args[4] = {st, A32(chunk), 65536, A32(got)}; *got = 0;
        uint32_t hr = (uint32_t)pe2_callback(rd, args, 4);
        if (*got) { if (len + *got > cap) { cap = (len + *got) * 2; buf = realloc(buf, cap); } memcpy(buf + len, chunk, *got); len += *got; }
        if (hr != 0 || *got < 65536 || len > (256u << 20)) break;
    }
    lo_free(chunk); lo_free(got); *out = buf; *n = len; return len > 0;
}
static uint32_t decode(const uint8_t *data, size_t n, uint32_t *out) {
    CFDataRef d = CFDataCreate(0, data, (CFIndex)n); CGImageSourceRef src = CGImageSourceCreateWithData(d, 0); CFRelease(d);
    CGImageRef im = src ? CGImageSourceCreateImageAtIndex(src, 0, 0) : 0; if (src) CFRelease(src);
    if (!im) return 0x88982f61u;   /* WINCODEC_ERR_BADHEADER */
    int w = (int)CGImageGetWidth(im), h = (int)CGImageGetHeight(im);
    wic *o = wnew(K_DECODER); o->w = w; o->h = h; o->px = calloc(4 * (size_t)w * h + 4, 1);
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef c = CGBitmapContextCreate(o->px, w, h, 8, 4 * w, cs, kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGContextDrawImage(c, CGRectMake(0, 0, w, h), im); CGContextRelease(c); CGColorSpaceRelease(cs); CGImageRelease(im);
    *out = A32(o); return 0;
}
M(FacDecoderFromStream, 5) {
    uint8_t *b; size_t n; if (!a[1] || !read_stream(a[1], &b, &n)) return E_INVALIDARG;
    uint32_t r = decode(b, n, P(a[4])); free(b); return r;
}
M(FacDecoderFromFilename, 6) {
    char *u = w2u(P(a[1])); if (!u) return E_INVALIDARG; char *h = win2host(u); free(u);
    (void)daisy_zip_unpack(h);
    NSData *d = [NSData dataWithContentsOfFile:[NSString stringWithUTF8String:h]]; free(h);
    if (!d) return 0x80070002u;
    return decode(d.bytes, d.length, P(a[5]));
}
M(FacFormatConverter, 2) { *(uint32_t *)P(a[1]) = A32(wnew(K_CONVERTER)); return 0; }
M(FacScaler, 2) { *(uint32_t *)P(a[1]) = A32(wnew(K_SCALER)); return 0; }
M(FacClipper, 2) { *(uint32_t *)P(a[1]) = A32(wnew(K_CLIPPER)); return 0; }
M(FacFlip, 2) { *(uint32_t *)P(a[1]) = A32(wnew(K_FLIP)); return 0; }
M(FacCreateBitmap, 6) {
    int f = fmt_of(P(a[3])); if (f < 0 || f == 3) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    *(uint32_t *)P(a[5]) = A32(bitmap_new((int)a[1], (int)a[2], f)); return 0;
}
M(FacBitmapFromSource, 4) {
    int w, h; uint8_t *p = pixels_of(a[1], &w, &h); if (!p) return E_INVALIDARG;
    wic *b = bitmap_new(w, h, 0); memcpy(b->px, p, 4 * (size_t)w * h); free(p); *(uint32_t *)P(a[3]) = A32(b); return 0;
}
M(FacBitmapFromMemory, 8) {
    int f = fmt_of(P(a[3])), w = (int)a[1], h = (int)a[2]; if (f < 0) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    wic *b = bitmap_new(w, h, 0); const uint8_t *s = P(a[6]); int bpp = f == 3 ? 3 : 4;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const uint8_t *q = s + (size_t)y * a[4] + x * bpp; uint8_t *d = b->px + 4 * ((size_t)y * w + x); uint8_t al = f == 0 || f == 1 ? q[3] : 255;
        if (f == 1) { d[0] = (uint8_t)(q[0] * al / 255); d[1] = (uint8_t)(q[1] * al / 255); d[2] = (uint8_t)(q[2] * al / 255); } else { d[0] = q[0]; d[1] = q[1]; d[2] = q[2]; }
        d[3] = al; }
    *(uint32_t *)P(a[7]) = A32(b); return 0;
}

static uint32_t vt_make(const char *const *m, uint32_t n) { return com_vtable("WIC", m, n); }
uint32_t pe2_wic_create(void) {
    static uint32_t fac; if (fac) { W_(fac)->refs++; return fac; }
    static const char *const src[] = {"QueryInterface", "AddRef", "Release", "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels"};
    #define VT(kind, ...) do { static const char *const m[] = {"QueryInterface", "AddRef", "Release", __VA_ARGS__}; g_vt[kind] = vt_make(m, sizeof m / sizeof *m); } while (0)
    (void)src;
    VT(K_FACTORY, "FacDecoderFromFilename", "FacDecoderFromStream", "Fail5", "Fail3", "Fail4", "Fail4", "Fail2",
       "FacFormatConverter", "FacScaler", "FacClipper", "FacFlip", "Fail2", "Fail2", "Fail2", "FacCreateBitmap", "FacBitmapFromSource",
       "Fail7", "FacBitmapFromMemory", "Fail5", "Fail3", "Fail4", "Fail3", "Fail3", "Fail4", "Fail4");
    VT(K_DECODER, "DecQueryCapability", "DecInitialize", "DecGetContainerFormat", "Fail2", "CopyPalette", "NoMetadata", "NoThumbnail", "GetColorContexts", "NoThumbnail", "DecGetFrameCount", "DecGetFrame");
    VT(K_FRAME, "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels", "NoMetadata", "GetColorContexts", "NoThumbnail");
    VT(K_CONVERTER, "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels", "ConvInitialize", "ConvCanConvert");
    VT(K_SCALER, "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels", "ScaleInitialize");
    VT(K_CLIPPER, "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels", "ClipInitialize");
    VT(K_FLIP, "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels", "FlipInitialize");
    VT(K_BITMAP, "GetSize", "GetPixelFormat", "GetResolution", "CopyPalette", "CopyPixels", "BmpLock", "BmpSetPalette", "BmpSetResolution");
    { static const char *const m[] = {"QueryInterface", "AddRef", "LockRelease", "GetSize", "LockGetStride", "LockGetData", "GetPixelFormat"}; g_vt[K_LOCK] = vt_make(m, 7); }
    fac = A32(wnew(K_FACTORY)); return fac;
}
/* WICConvertBitmapSource(format*, source, result**): a converted copy of the source */
NATIVE(windowscodecs, WICConvertBitmapSource, 3) {
    if (!g_vt[K_CONVERTER]) pe2_wic_create();
    int f = fmt_of(P(a[0])); if (f < 0) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    wic *o = wnew(K_CONVERTER); o->px = pixels_of(a[1], &o->w, &o->h); if (!o->px) { lo_free(o); return E_INVALIDARG; }
    o->fmt = (uint32_t)f; *(uint32_t *)P(a[2]) = A32(o); return 0;
}
