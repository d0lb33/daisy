/* The parts of the Direct3D 9 device that are the same over any graphics system: the objects a program holds, what is
 * bound, every state call, state blocks, declarations and shader objects. Included once by each device: d3d9_device.m
 * (Metal) and portable/d3d9_gl.c (OpenGL ES, WebGL), which define what a texture and a buffer are made of. */
#pragma once
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
static res *tex_create(device *d, int kind, uint32_t w, uint32_t h, uint32_t dep, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool);
static void res_free(device *d, res *t);
static void bk_trim(device *d);

/* ---------------- objects ---------------- */
static const char *RES_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "SetPrivateData", "GetPrivateData",
                              "FreePrivateData", "SetPriority", "GetPriority", "PreLoad", "GetType"};
static const char *SURF_M[] = {"GetContainer", "GetDesc", "LockRect", "UnlockRect", "GetDC", "ReleaseDC"};
static const char *BASETEX_M[] = {"SetLOD", "GetLOD", "GetLevelCount", "SetAutoGenFilterType", "GetAutoGenFilterType", "GenerateMipSubLevels"};
static const char *TEX_M[] = {"GetLevelDesc", "GetSurfaceLevel", "LockRect", "UnlockRect", "AddDirtyRect"};
static const char *CUBE_M[] = {"GetLevelDesc", "GetCubeMapSurface", "LockRect", "UnlockRect", "AddDirtyRect"};
static const char *VOLTEX_M[] = {"GetLevelDesc", "GetVolumeLevel", "LockBox", "UnlockBox", "AddDirtyBox"};
static const char *VOLUME_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "SetPrivateData", "GetPrivateData", "FreePrivateData", "GetContainer", "GetDesc", "LockBox", "UnlockBox"};
static const char *BUF_M[] = {"Lock", "Unlock", "GetDesc"};
static const char *DECL_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "GetDeclaration"};
static const char *SHADER_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "GetFunction"};
static const char *QUERY_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "GetType", "GetDataSize", "Issue", "GetData"};
static const char *SB_M[] = {"QueryInterface", "AddRef", "Release", "GetDevice", "Capture", "Apply"};
static const char *SWAP_M[] = {"QueryInterface", "AddRef", "Release", "Present", "GetFrontBufferData", "GetBackBuffer", "GetRasterStatus", "GetDisplayMode", "GetDevice", "GetPresentParameters"};
static uint32_t vt_make(const char *iface, const char **a, int na, const char **b, int nb, const char **c, int nc) {
    const char *all[64]; int n = 0;
    for (int i = 0; i < na; i++) all[n++] = a[i];
    for (int i = 0; i < nb; i++) all[n++] = b[i];
    for (int i = 0; i < nc; i++) all[n++] = c[i];
    return com_vtable(iface, all, n);
}
static uint32_t g_vt[16];
static void vtables(void) {
    if (g_vt[1]) return;
    g_vt[K_SURF] = vt_make("D3DSurface", RES_M, 11, SURF_M, 6, 0, 0);
    g_vt[K_TEX] = vt_make("D3DTexture", RES_M, 11, BASETEX_M, 6, TEX_M, 5);
    g_vt[K_CUBE] = vt_make("D3DCube", RES_M, 11, BASETEX_M, 6, CUBE_M, 5);
    g_vt[K_VOL] = vt_make("D3DVolTex", RES_M, 11, BASETEX_M, 6, VOLTEX_M, 5);
    g_vt[K_VOLUME] = vt_make("D3DVolume", VOLUME_M, 11, 0, 0, 0, 0);
    g_vt[K_VB] = vt_make("D3DVB", RES_M, 11, BUF_M, 3, 0, 0);
    g_vt[K_IB] = vt_make("D3DIB", RES_M, 11, BUF_M, 3, 0, 0);
    g_vt[K_DECL] = vt_make("D3DDecl", DECL_M, 5, 0, 0, 0, 0);
    g_vt[K_VS] = vt_make("D3DShader", SHADER_M, 5, 0, 0, 0, 0);
    g_vt[K_PS] = g_vt[K_VS];
    g_vt[K_QUERY] = vt_make("D3DQuery", QUERY_M, 8, 0, 0, 0, 0);
    g_vt[K_SB] = vt_make("D3DStateBlock", SB_M, 6, 0, 0, 0, 0);
    g_vt[K_SWAP] = vt_make("D3DSwap", SWAP_M, 10, 0, 0, 0, 0);
}
/* A program's last Release destroys an object, but the device keeps what is bound to it alive, and state blocks what
   they recorded. So a released object waits in g_dying, and the frame's end frees those nothing holds any more. What
   is left of a freed object, its few hundred bytes, serves again only after SPARES others: a program that still
   touches one it just released finds an empty object rather than somebody else's. */
enum { SPARES = 1024 };
static pthread_mutex_t g_dying_lock = PTHREAD_MUTEX_INITIALIZER;   /* guards the lists below: programs release on any thread */
static res *g_dying, *g_blocks;                                    /* released; the state blocks alive */
static struct { res *first, *last; uint32_t n; } g_spare[K_VOLUME + 1];
static _Atomic int64_t g_mem_tex, g_mem_shadow, g_mem_buf, g_mem_idle; static uint32_t g_freed;
static res *root_of(res *r) { return r->parent ? r->parent : r; }
static uint32_t res_addref(res *r) { return atomic_fetch_add(&r->ref, 1) + 1; }
static void res_unref(res *r) {                                    /* one reference went: queue what it may have ended */
    res *t = root_of(r);
    pthread_mutex_lock(&g_dying_lock);
    if (!t->dying) { t->dying = 1; t->next = g_dying; g_dying = t; }
    pthread_mutex_unlock(&g_dying_lock);
}
static uint32_t res_release(res *r) {
    uint32_t n = atomic_load(&r->ref);
    while (n && !atomic_compare_exchange_weak(&r->ref, &n, n - 1)) {}
    if (n == 1) res_unref(r);
    return n ? n - 1 : 0;
}
res *res_new(int kind) {
    vtables();
    pthread_mutex_lock(&g_dying_lock);
    res *old = g_spare[kind].n > SPARES ? g_spare[kind].first : 0;
    if (old) { g_spare[kind].first = old->next; g_spare[kind].n--; }
    pthread_mutex_unlock(&g_dying_lock);
    if (old) { uint32_t obj = old->obj; memset(old, 0, sizeof *old); old->kind = kind; old->ref = 1; old->obj = obj; return old; }
    res *r = calloc(1, sizeof *r); r->kind = kind; r->ref = 1;
    uint32_t *o = com_new(g_vt[kind], 32);   /* com_new writes the whole vtable pointer (64 bits in the 64-bit build) */
    uint64_t p = (uint64_t)(uintptr_t)r; memcpy(o + CO_RES, &p, 8); o[CO_KIND] = kind;
    r->obj = LO32(o);
    return r;
}
float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
uint32_t u_of(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static uint32_t mipcount(uint32_t w, uint32_t h, uint32_t dd) { uint32_t m = w > h ? w : h; if (dd > m) m = dd; uint32_t n = 1; while (m > 1) { m >>= 1; n++; } return n; }
static void level_dims(res *t, uint32_t l, uint32_t *w, uint32_t *h, uint32_t *dd) {
    *w = t->w >> l; *h = t->h >> l; *dd = t->kind == K_VOL ? t->d >> l : 1; if (!*w) *w = 1; if (!*h) *h = 1; if (!*dd) *dd = 1;
}
static void level_pitch(res *t, uint32_t l, uint32_t *pitch, uint32_t *rows) {
    uint32_t w, h, dd; level_dims(t, l, &w, &h, &dd);
    if (t->fi->block == 4) { *pitch = ((w + 3) / 4) * t->fi->bpp; *rows = (h + 3) / 4; }
    else { *pitch = w * t->fi->bpp; *rows = h; }
}
static res *surface_for(res *t, uint32_t level, uint32_t face) {
    uint32_t i = face * t->levels + level;
    if (!t->sub_obj[i]) {
        res *s = res_new(t->kind == K_VOL ? K_VOLUME : K_SURF);
        s->parent = t; s->level = level; s->face = face; s->fmt = t->fmt; s->fi = t->fi; s->usage = t->usage; s->pool = t->pool;
        uint32_t dd; level_dims(t, level, &s->w, &s->h, &dd); s->d = dd;
        s->ref = 0;
        t->sub_obj[i] = s->obj;
    }
    return R(t->sub_obj[i]);
}
static res *surf_create(device *d, uint32_t w, uint32_t h, uint32_t fmt, uint32_t usage) {
    res *t = tex_create(d, K_TEX, w, h, 1, 1, usage, fmt, 0);
    if (!t) return 0;
    res *s = surface_for(t, 0, 0); s->ref = 1; t->ref = 0;   /* the program only ever sees the surface */
    return s;
}
static void convert_row(const fmtinfo *fi, const uint8_t *src, uint8_t *dst, uint32_t w) {
    const uint16_t *s = (const uint16_t *)src;
    if (fi->cv == CV_888) { for (uint32_t x = 0; x < w; x++) { dst[4 * x] = src[3 * x]; dst[4 * x + 1] = src[3 * x + 1]; dst[4 * x + 2] = src[3 * x + 2]; dst[4 * x + 3] = 255; } return; }
    for (uint32_t x = 0; x < w; x++) {
        uint16_t v = s[x]; uint8_t r, g, b, a;
        switch (fi->cv) {
        case CV_565: r = (v >> 11) * 255 / 31; g = ((v >> 5) & 63) * 255 / 63; b = (v & 31) * 255 / 31; a = 255; break;
        case CV_1555: a = v & 0x8000 ? 255 : 0; r = ((v >> 10) & 31) * 255 / 31; g = ((v >> 5) & 31) * 255 / 31; b = (v & 31) * 255 / 31; break;
        case CV_X1555: a = 255; r = ((v >> 10) & 31) * 255 / 31; g = ((v >> 5) & 31) * 255 / 31; b = (v & 31) * 255 / 31; break;
        default: a = (v >> 12) * 17; r = ((v >> 8) & 15) * 17; g = ((v >> 4) & 15) * 17; b = (v & 15) * 17;
        }
        dst[4 * x] = b; dst[4 * x + 1] = g; dst[4 * x + 2] = r; dst[4 * x + 3] = a;
    }
}
/* ---------------- released objects ---------------- */
static void spare(res *r) {                                        /* the caller holds g_dying_lock */
    r->next = 0; r->dying = 2;                                     /* a stray Release must not queue it again */
    if (g_spare[r->kind].n++) g_spare[r->kind].last->next = r; else g_spare[r->kind].first = r;
    g_spare[r->kind].last = r;
}
static uint64_t g_sweep;
static void hold(res *r) { if (r) root_of(r)->held = g_sweep; }
static void hold_state(const dstate *s) {
    for (int i = 0; i < 20; i++) hold(R(s->tex[i]));
    for (int i = 0; i < 16; i++) hold(R(s->stream[i]));
    hold(R(s->indices));
}
static void res_sweep(device *d) {
    static int keep = -1; if (keep < 0) keep = getenv("PE2_NOFREE") != 0;   /* diagnosis, as in the heap */
    g_sweep++;
    if (keep) return;
    pthread_mutex_lock(&g_dying_lock);
    if (g_dying) {
        hold_state(&d->s); if (d->rec) hold_state(&d->rec->s);
        for (res *b = g_blocks; b; b = b->next) hold_state(&((sblock *)b->sb)->s);
        for (int i = 0; i < 4; i++) hold(d->rt[i]);
        hold(d->ds); hold(d->bb); hold(d->ds_auto);
        for (res **pp = &g_dying; *pp;) {
            res *t = *pp; uint32_t refs = t->ref;
            for (uint32_t i = 0; t->sub_obj && i < t->levels * t->faces; i++) if (t->sub_obj[i]) refs += R(t->sub_obj[i])->ref;
            if (!refs && t->held == g_sweep) { pp = &t->next; continue; }
            *pp = t->next; t->dying = 0;                           /* taken up again (GetTexture), or gone */
            if (!refs) res_free(d, t);
        }
    }
    pthread_mutex_unlock(&g_dying_lock);
    bk_trim(d);
}

/* ---------------- device ---------------- */
static const char *DEV_M[] = {"QueryInterface","AddRef","Release","TestCooperativeLevel","GetAvailableTextureMem",
 "EvictManagedResources","GetDirect3D","GetDeviceCaps","GetDisplayMode","GetCreationParameters","SetCursorProperties",
 "SetCursorPosition","ShowCursor","CreateAdditionalSwapChain","GetSwapChain","GetNumberOfSwapChains","Reset","Present",
 "GetBackBuffer","GetRasterStatus","SetDialogBoxMode","SetGammaRamp","GetGammaRamp","CreateTexture","CreateVolumeTexture",
 "CreateCubeTexture","CreateVertexBuffer","CreateIndexBuffer","CreateRenderTarget","CreateDepthStencilSurface",
 "UpdateSurface","UpdateTexture","GetRenderTargetData","GetFrontBufferData","StretchRect","ColorFill",
 "CreateOffscreenPlainSurface","SetRenderTarget","GetRenderTarget","SetDepthStencilSurface","GetDepthStencilSurface",
 "BeginScene","EndScene","Clear","SetTransform","GetTransform","MultiplyTransform","SetViewport","GetViewport",
 "SetMaterial","GetMaterial","SetLight","GetLight","LightEnable","GetLightEnable","SetClipPlane","GetClipPlane",
 "SetRenderState","GetRenderState","CreateStateBlock","BeginStateBlock","EndStateBlock","SetClipStatus","GetClipStatus",
 "GetTexture","SetTexture","GetTextureStageState","SetTextureStageState","GetSamplerState","SetSamplerState",
 "ValidateDevice","SetPaletteEntries","GetPaletteEntries","SetCurrentTexturePalette","GetCurrentTexturePalette",
 "SetScissorRect","GetScissorRect","SetSoftwareVertexProcessing","GetSoftwareVertexProcessing","SetNPatchMode",
 "GetNPatchMode","DrawPrimitive","DrawIndexedPrimitive","DrawPrimitiveUP","DrawIndexedPrimitiveUP","ProcessVertices",
 "CreateVertexDeclaration","SetVertexDeclaration","GetVertexDeclaration","SetFVF","GetFVF","CreateVertexShader",
 "SetVertexShader","GetVertexShader","SetVertexShaderConstantF","GetVertexShaderConstantF","SetVertexShaderConstantI",
 "GetVertexShaderConstantI","SetVertexShaderConstantB","GetVertexShaderConstantB","SetStreamSource","GetStreamSource",
 "SetStreamSourceFreq","GetStreamSourceFreq","SetIndices","GetIndices","CreatePixelShader","SetPixelShader",
 "GetPixelShader","SetPixelShaderConstantF","GetPixelShaderConstantF","SetPixelShaderConstantI","GetPixelShaderConstantI",
 "SetPixelShaderConstantB","GetPixelShaderConstantB","DrawRectPatch","DrawTriPatch","DeletePatch","CreateQuery"};
static uint32_t g_dev_vt;

static void free_lights(d9_light_entry **head) {
    while (*head) {
        d9_light_entry *l = *head;
        *head = l->next;
        free(l);
    }
}
static void state_defaults(device *d) {
    free_lights(&d->lights);
    dstate *s = &d->s; memset(s, 0, sizeof *s);
    uint32_t *rs = s->rs;
    rs[7] = d->pp[9] ? 1 : 0; rs[8] = 3; rs[9] = 2; rs[14] = 1; rs[16] = 1; rs[19] = 2; rs[20] = 1; rs[22] = 3; rs[23] = 4;
    rs[25] = 8; rs[37] = u_of(1.0f); rs[38] = u_of(1.0f); rs[53] = rs[54] = rs[55] = 1; rs[56] = 8;
    rs[58] = rs[59] = 0xffffffff; rs[60] = 0xffffffff; rs[136] = 1; rs[137] = 1; rs[141] = 1; rs[142] = 1; rs[145] = 1; rs[146] = 2;
    rs[154] = u_of(1.0f); rs[155] = u_of(1.0f); rs[158] = u_of(1.0f); rs[161] = 1; rs[162] = 0xffffffff; rs[166] = u_of(64.0f);
    rs[168] = 0xf; rs[171] = 1; rs[172] = 3; rs[173] = 1; rs[178] = u_of(1.0f); rs[179] = u_of(1.0f); rs[182] = u_of(1.0f);
    rs[186] = rs[187] = rs[188] = 1; rs[189] = 8; rs[190] = rs[191] = rs[192] = 0xf; rs[193] = 0xffffffff; rs[207] = 2; rs[208] = 1; rs[209] = 1;
    for (int i = 0; i < 8; i++) {
        uint32_t *t = s->tss[i];
        t[1] = i == 0 ? 4 : 1; t[2] = 2; t[3] = 1; t[4] = i == 0 ? 2 : 1; t[5] = 2; t[6] = 1; t[11] = i; t[26] = t[27] = t[28] = 1;
    }
    for (int i = 0; i < 20; i++) { uint32_t *m = s->samp[i]; m[1] = m[2] = m[3] = 1; m[5] = m[6] = 1; m[10] = 1; }
    for (int i = 0; i < 512; i++) for (int k = 0; k < 4; k++) s->xf[i][k * 5] = 1.0f;
    for (int i = 0; i < 16; i++) s->stream_freq[i] = 1;
}
static void set_default_viewport(device *d) {
    res *t = d->rt[0];
    d->s.vp[0] = d->s.vp[1] = 0; d->s.vp[2] = t ? t->w : 640; d->s.vp[3] = t ? t->h : 480; d->s.vpz[0] = 0; d->s.vpz[1] = 1;
    d->s.scissor[0] = d->s.scissor[1] = 0; d->s.scissor[2] = d->s.vp[2]; d->s.scissor[3] = d->s.vp[3];
}
#define DEV device *d = g_dev; (void)d
COM(IDirect3DDevice9, QueryInterface, 3) { PUTOBJ(a[2], a[0]); return 0; }
COM(IDirect3DDevice9, AddRef, 1) { return ++((uint32_t *)P(a[0]))[CO_REF]; }
COM(IDirect3DDevice9, Release, 1) { uint32_t *o = P(a[0]); return o[CO_REF] ? --o[CO_REF] : 0; }
COM(IDirect3DDevice9, TestCooperativeLevel, 1) { return D3D_OK; }
COM(IDirect3DDevice9, GetAvailableTextureMem, 1) { return 256u << 20; }
COM(IDirect3DDevice9, EvictManagedResources, 1) { return D3D_OK; }
extern uint32_t pe2_d3d9_obj;
COM(IDirect3DDevice9, GetDirect3D, 2) { PUTOBJ(a[1], pe2_d3d9_obj); if (pe2_d3d9_obj) ((uint32_t *)P(pe2_d3d9_obj))[CO_REF]++; return pe2_d3d9_obj ? D3D_OK : D3DERR_INVALIDCALL; }
COM(IDirect3DDevice9, GetDeviceCaps, 2) { pe2_d3d_caps(P(a[1])); return D3D_OK; }
COM(IDirect3DDevice9, GetDisplayMode, 3) { DEV; uint32_t *m = P(a[2]); m[0] = d->pp[0]; m[1] = d->pp[1]; m[2] = 60; m[3] = 22; return D3D_OK; }
COM(IDirect3DDevice9, GetCreationParameters, 2) { DEV; uint32_t *c = P(a[1]); c[0] = 0; c[1] = 1; memcpy(c + 2, &d->hwnd, sizeof(gp)); c[2 + sizeof(gp) / 4] = 0x40; return D3D_OK; }
COM(IDirect3DDevice9, SetCursorProperties, 4) { return D3D_OK; }
COM(IDirect3DDevice9, SetCursorPosition, 4) { return 0; }
COM(IDirect3DDevice9, ShowCursor, 2) { return 0; }
COM(IDirect3DDevice9, GetNumberOfSwapChains, 1) { return 1; }
COM(IDirect3DDevice9, SetDialogBoxMode, 2) { return D3D_OK; }
COM(IDirect3DDevice9, SetGammaRamp, 4) { return 0; }
COM(IDirect3DDevice9, GetGammaRamp, 3) { uint16_t *r = P(a[2]); for (int i = 0; i < 256; i++) r[i] = r[256 + i] = r[512 + i] = i * 257; return 0; }
COM(IDirect3DDevice9, GetRasterStatus, 3) { memset(P(a[2]), 0, 8); return D3D_OK; }
COM(IDirect3DDevice9, SetSoftwareVertexProcessing, 2) { return D3D_OK; }
COM(IDirect3DDevice9, GetSoftwareVertexProcessing, 1) { return 0; }
COM(IDirect3DDevice9, SetNPatchMode, 2) { return D3D_OK; }
COM(IDirect3DDevice9, GetNPatchMode, 1) { return 0; }
COM(IDirect3DDevice9, ValidateDevice, 2) { if (a[1]) *(uint32_t *)P(a[1]) = 1; return D3D_OK; }
COM(IDirect3DDevice9, SetPaletteEntries, 3) { return D3D_OK; }
COM(IDirect3DDevice9, GetPaletteEntries, 3) { return D3DERR_INVALIDCALL; }
COM(IDirect3DDevice9, SetCurrentTexturePalette, 2) { return D3D_OK; }
COM(IDirect3DDevice9, GetCurrentTexturePalette, 2) { *(uint32_t *)P(a[1]) = 0; return D3D_OK; }
COM(IDirect3DDevice9, SetClipStatus, 2) { return D3D_OK; }
COM(IDirect3DDevice9, GetClipStatus, 2) { memset(P(a[1]), 0, 8); return D3D_OK; }
COM(IDirect3DDevice9, BeginScene, 1) {
    DEV; d->in_scene = 1;
#ifdef DAISY_NOT_MAC
    t_scene = 1;
#endif
    return D3D_OK;
}
COM(IDirect3DDevice9, EndScene, 1) {
    DEV; d->in_scene = 0;
#ifdef DAISY_NOT_MAC
    t_scene = 0; drawn(d);
#endif
    return D3D_OK;
}
COM(IDirect3DDevice9, CreateAdditionalSwapChain, 3) { return D3DERR_NOTAVAILABLE; }
COM(IDirect3DDevice9, ProcessVertices, 7) { return D3DERR_INVALIDCALL; }
COM(IDirect3DDevice9, DrawRectPatch, 4) { return D3DERR_INVALIDCALL; }
COM(IDirect3DDevice9, DrawTriPatch, 4) { return D3DERR_INVALIDCALL; }
COM(IDirect3DDevice9, DeletePatch, 2) { return D3D_OK; }

/* ---------------- swap chain / present ---------------- */
static uint32_t swapchain(device *d) { if (!d->swap) { res *r = res_new(K_SWAP); d->swap = r->obj; } return d->swap; }
COM(IDirect3DDevice9, GetSwapChain, 3) { DEV; uint32_t s = swapchain(d); ((uint32_t *)P(s))[CO_REF]++; PUTOBJ(a[2], s); return D3D_OK; }
COM(D3DSwap, QueryInterface, 3) { PUTOBJ(a[2], a[0]); return 0; }
COM(D3DSwap, AddRef, 1) { return ++((uint32_t *)P(a[0]))[CO_REF]; }
COM(D3DSwap, Release, 1) { uint32_t *o = P(a[0]); return o[CO_REF] ? --o[CO_REF] : 0; }
COM(D3DSwap, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); ((uint32_t *)P(g_dev->obj))[CO_REF]++; return D3D_OK; }
COM(D3DSwap, GetPresentParameters, 2) { pp_out(P(a[1]), g_dev->pp, g_dev->hwnd); return D3D_OK; }
COM(D3DSwap, GetDisplayMode, 2) { DEV; uint32_t *m = P(a[1]); m[0] = d->pp[0]; m[1] = d->pp[1]; m[2] = 60; m[3] = 22; return D3D_OK; }
COM(D3DSwap, GetRasterStatus, 2) { memset(P(a[1]), 0, 8); return D3D_OK; }
COM(D3DSwap, GetBackBuffer, 4) { DEV; d->bb->ref++; PUTOBJ(a[3], d->bb->obj); return D3D_OK; }
COM(D3DSwap, GetFrontBufferData, 2) { return D3D_OK; }
#define RESCOMMON(I) \
    COM(I, QueryInterface, 3) { PUTOBJ(a[2], a[0]); res_addref(R(a[0])); return 0; } \
    COM(I, AddRef, 1) { return res_addref(R(a[0])); } \
    COM(I, Release, 1) { return res_release(R(a[0])); } \
    COM(I, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); return D3D_OK; } \
    COM(I, SetPrivateData, 5) { return D3D_OK; } \
    COM(I, GetPrivateData, 4) { return 0x88760866u; } \
    COM(I, FreePrivateData, 2) { return D3D_OK; } \
    COM(I, SetPriority, 2) { return 0; } \
    COM(I, GetPriority, 1) { return 0; } \
    COM(I, PreLoad, 1) { return 0; }
RESCOMMON(D3DSurface) RESCOMMON(D3DTexture) RESCOMMON(D3DCube) RESCOMMON(D3DVolTex) RESCOMMON(D3DVB) RESCOMMON(D3DIB)
COM(D3DSurface, GetType, 1) { return 1; }
COM(D3DTexture, GetType, 1) { return 3; }
COM(D3DCube, GetType, 1) { return 5; }
COM(D3DVolTex, GetType, 1) { return 4; }
COM(D3DVB, GetType, 1) { return 6; }
COM(D3DIB, GetType, 1) { return 7; }
static void level_desc(res *t, uint32_t l, uint32_t *o) {
    uint32_t w, h, dd; level_dims(t, l, &w, &h, &dd);
    o[0] = t->fmt; o[1] = 1; o[2] = t->usage; o[3] = t->pool; o[4] = 0; o[5] = 0; o[6] = w; o[7] = h;
}
COM(D3DTexture, GetLevelDesc, 3) { res *t = R(a[0]); if (a[1] >= t->levels) return D3DERR_INVALIDCALL; level_desc(t, a[1], P(a[2])); return D3D_OK; }
COM(D3DCube, GetLevelDesc, 3) { res *t = R(a[0]); if (a[1] >= t->levels) return D3DERR_INVALIDCALL; level_desc(t, a[1], P(a[2])); return D3D_OK; }
COM(D3DVolTex, GetLevelDesc, 3) { res *t = R(a[0]); uint32_t w, h, dd; level_dims(t, a[1], &w, &h, &dd); uint32_t *o = P(a[2]); o[0] = t->fmt; o[1] = 2; o[2] = t->usage; o[3] = t->pool; o[4] = w; o[5] = h; o[6] = dd; return D3D_OK; }
COM(D3DTexture, GetSurfaceLevel, 3) { res *t = R(a[0]); if (a[1] >= t->levels) return D3DERR_INVALIDCALL; res *s = surface_for(t, a[1], 0); s->ref++; PUTOBJ(a[2], s->obj); return D3D_OK; }
COM(D3DCube, GetCubeMapSurface, 4) { res *t = R(a[0]); res *s = surface_for(t, a[2], a[1]); s->ref++; PUTOBJ(a[3], s->obj); return D3D_OK; }
COM(D3DVolTex, GetVolumeLevel, 3) { res *t = R(a[0]); res *s = surface_for(t, a[1], 0); s->ref++; PUTOBJ(a[2], s->obj); return D3D_OK; }
COM(D3DVolume, QueryInterface, 3) { return E_NOINTERFACE; }
COM(D3DVolume, AddRef, 1) { return res_addref(R(a[0])); }
COM(D3DVolume, Release, 1) { return res_release(R(a[0])); }
COM(D3DVolume, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); return 0; }
COM(D3DVolume, SetPrivateData, 5) { return 0; }
COM(D3DVolume, GetPrivateData, 4) { return 0x88760866u; }
COM(D3DVolume, FreePrivateData, 2) { return 0; }
COM(D3DVolume, GetContainer, 3) { res *s = R(a[0]); res_addref(s->parent); PUTOBJ(a[2], s->parent->obj); return 0; }
COM(D3DVolume, GetDesc, 2) { res *s = R(a[0]); uint32_t *o = P(a[1]); o[0] = s->fmt; o[1] = 3; o[2] = s->usage; o[3] = s->pool; o[4] = s->w; o[5] = s->h; o[6] = s->d; return 0; }
COM(D3DSurface, GetContainer, 3) {
    res *s = R(a[0]);
    if (s->parent && s->parent->sub_obj[0] != s->obj) { res_addref(s->parent); PUTOBJ(a[2], s->parent->obj); return 0; }
    if (s->parent && s->parent->levels > 1) { res_addref(s->parent); PUTOBJ(a[2], s->parent->obj); return 0; }
    PUTOBJ(a[2], g_dev->obj); ((uint32_t *)P(g_dev->obj))[CO_REF]++; return 0;
}
COM(D3DSurface, GetDesc, 2) { res *s = R(a[0]); uint32_t *o = P(a[1]); o[0] = s->fmt; o[1] = 1; o[2] = s->usage; o[3] = s->pool; o[4] = 0; o[5] = 0; o[6] = s->w; o[7] = s->h; return 0; }
COM(D3DSurface, GetDC, 2) { *(uint32_t *)P(a[1]) = 0x00060001; return 0; }
COM(D3DSurface, ReleaseDC, 2) { return 0; }

/* ---------------- state ---------------- */
static dstate *ST(device *d) { return d->rec ? &d->rec->s : &d->s; }
static smask *MK(device *d) { return d->rec ? &d->rec->m : 0; }
COM(IDirect3DDevice9, SetRenderState, 3) { DEV; if (a[1] < 256) { ST(d)->rs[a[1]] = a[2]; if (MK(d)) MK(d)->rs[a[1]] = 1; } return 0; }
COM(IDirect3DDevice9, GetRenderState, 3) { DEV; *(uint32_t *)P(a[2]) = a[1] < 256 ? d->s.rs[a[1]] : 0; return 0; }
COM(IDirect3DDevice9, SetTextureStageState, 4) { DEV; if (a[1] < 8 && a[2] < 33) { ST(d)->tss[a[1]][a[2]] = a[3]; if (MK(d)) MK(d)->tss[a[1]][a[2]] = 1; } return 0; }
COM(IDirect3DDevice9, GetTextureStageState, 4) { DEV; *(uint32_t *)P(a[3]) = a[1] < 8 && a[2] < 33 ? d->s.tss[a[1]][a[2]] : 0; return 0; }
static int samp_idx(uint32_t s) { return s < 16 ? (int)s : s >= 257 && s <= 260 ? (int)(16 + s - 257) : -1; }
COM(IDirect3DDevice9, SetSamplerState, 4) { DEV; int i = samp_idx(a[1]); if (i >= 0 && a[2] < 14) { ST(d)->samp[i][a[2]] = a[3]; if (MK(d)) MK(d)->samp[i][a[2]] = 1; } return 0; }
COM(IDirect3DDevice9, GetSamplerState, 4) { DEV; int i = samp_idx(a[1]); *(uint32_t *)P(a[3]) = i >= 0 && a[2] < 14 ? d->s.samp[i][a[2]] : 0; return 0; }
COM(IDirect3DDevice9, SetTexture, 3) { DEV; int i = samp_idx(a[1]); if (i >= 0) { ST(d)->tex[i] = a[2]; if (MK(d)) MK(d)->tex[i] = 1; } return 0; }
COM(IDirect3DDevice9, GetTexture, 3) { DEV; int i = samp_idx(a[1]); uint32_t t = i >= 0 ? d->s.tex[i] : 0; if (t) R(t)->ref++; PUTOBJ(a[2], t); return 0; }
COM(IDirect3DDevice9, SetTransform, 3) { DEV; if (a[1] < 512) { memcpy(ST(d)->xf[a[1]], P(a[2]), 64); if (MK(d)) MK(d)->xf[a[1]] = 1; } return 0; }
COM(IDirect3DDevice9, GetTransform, 3) { DEV; if (a[1] < 512) memcpy(P(a[2]), d->s.xf[a[1]], 64); return 0; }
COM(IDirect3DDevice9, MultiplyTransform, 3) {
    DEV; if (a[1] >= 512) return 0; float *m = d->s.xf[a[1]], *n = P(a[2]), r[16];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { r[i * 4 + j] = 0; for (int k = 0; k < 4; k++) r[i * 4 + j] += m[i * 4 + k] * n[k * 4 + j]; }
    memcpy(m, r, 64); return 0;
}
COM(IDirect3DDevice9, SetViewport, 2) { DEV; uint32_t *v = P(a[1]); memcpy(ST(d)->vp, v, 16); ST(d)->vpz[0] = f_of(v[4]); ST(d)->vpz[1] = f_of(v[5]); if (MK(d)) MK(d)->vp = 1; return 0; }
COM(IDirect3DDevice9, GetViewport, 2) { DEV; uint32_t *v = P(a[1]); memcpy(v, d->s.vp, 16); v[4] = u_of(d->s.vpz[0]); v[5] = u_of(d->s.vpz[1]); return 0; }
COM(IDirect3DDevice9, SetScissorRect, 2) { DEV; memcpy(ST(d)->scissor, P(a[1]), 16); if (MK(d)) MK(d)->scissor = 1; return 0; }
COM(IDirect3DDevice9, GetScissorRect, 2) { DEV; memcpy(P(a[1]), d->s.scissor, 16); return 0; }
COM(IDirect3DDevice9, SetMaterial, 2) { DEV; memcpy(ST(d)->material, P(a[1]), 68); if (MK(d)) MK(d)->material = 1; return 0; }
COM(IDirect3DDevice9, GetMaterial, 2) { DEV; memcpy(P(a[1]), d->s.material, 68); return 0; }
/* Engines can read back fixed-function lights to build programmable vertex
   shader constants, including when fixed-function lighting itself is off. */
static d9_light_entry *light_entry(d9_light_entry **head, uint32_t index, int create) {
    for (d9_light_entry *l = *head; l; l = l->next)
        if (l->index == index) return l;
    if (!create) return NULL;
    d9_light_entry *l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->index = index;
    /* LightEnable on an unassigned index defines a white directional light. */
    l->light.type = 3;
    l->light.diffuse[0] = l->light.diffuse[1] = l->light.diffuse[2] = 1;
    l->light.direction[2] = 1;
    l->next = *head;
    *head = l;
    return l;
}
COM(IDirect3DDevice9, SetLight, 3) {
    DEV;
    if (!a[2]) return D3DERR_INVALIDCALL;
    d9_light light;
    memcpy(&light, P(a[2]), sizeof light);
    if (light.type < 1 || light.type > 3) return D3DERR_INVALIDCALL;
    d9_light_entry *l = light_entry(d->rec ? &d->rec->lights : &d->lights, a[1], 1);
    if (!l) return 0x8007000e;
    l->light = light;
    if (d->rec) l->record_light = 1;
    return D3D_OK;
}
COM(IDirect3DDevice9, GetLight, 3) {
    DEV;
    d9_light_entry *l = light_entry(&d->lights, a[1], 0);
    if (!a[2] || !l) return D3DERR_INVALIDCALL;
    memcpy(P(a[2]), &l->light, sizeof l->light);
    return D3D_OK;
}
COM(IDirect3DDevice9, LightEnable, 3) {
    DEV;
    d9_light_entry *l = light_entry(d->rec ? &d->rec->lights : &d->lights, a[1], 1);
    if (!l) return 0x8007000e;
    l->enabled = a[2] != 0;
    if (d->rec) l->record_enable = 1;
    return D3D_OK;
}
COM(IDirect3DDevice9, GetLightEnable, 3) {
    DEV;
    d9_light_entry *l = light_entry(&d->lights, a[1], 0);
    if (!a[2] || !l) return D3DERR_INVALIDCALL;
    *(uint32_t *)P(a[2]) = l->enabled ? 128 : 0;
    return D3D_OK;
}
COM(IDirect3DDevice9, SetClipPlane, 3) { DEV; if (a[1] < 6) { memcpy(ST(d)->clip[a[1]], P(a[2]), 16); if (MK(d)) MK(d)->clip[a[1]] = 1; } return 0; }
COM(IDirect3DDevice9, GetClipPlane, 3) { DEV; if (a[1] < 6) memcpy(P(a[2]), d->s.clip[a[1]], 16); return 0; }
COM(IDirect3DDevice9, SetStreamSource, 5) {
    DEV; if (a[1] >= 16) return D3DERR_INVALIDCALL;
    dstate *s = ST(d); s->stream[a[1]] = a[2]; s->stream_off[a[1]] = a[3]; s->stream_stride[a[1]] = a[4]; if (MK(d)) MK(d)->stream[a[1]] = 1; return 0;
}
COM(IDirect3DDevice9, GetStreamSource, 5) { DEV; uint32_t i = a[1] & 15; PUTOBJ(a[2], d->s.stream[i]); if (d->s.stream[i]) R(d->s.stream[i])->ref++; *(uint32_t *)P(a[3]) = d->s.stream_off[i]; *(uint32_t *)P(a[4]) = d->s.stream_stride[i]; return 0; }
COM(IDirect3DDevice9, SetStreamSourceFreq, 3) { DEV; if (a[1] < 16) { ST(d)->stream_freq[a[1]] = a[2]; if (MK(d)) MK(d)->streamfreq[a[1]] = 1; } return 0; }
COM(IDirect3DDevice9, GetStreamSourceFreq, 3) { DEV; *(uint32_t *)P(a[2]) = d->s.stream_freq[a[1] & 15]; return 0; }
COM(IDirect3DDevice9, SetIndices, 2) { DEV; ST(d)->indices = a[1]; if (MK(d)) MK(d)->indices = 1; return 0; }
COM(IDirect3DDevice9, GetIndices, 2) { DEV; if (d->s.indices) R(d->s.indices)->ref++; PUTOBJ(a[1], d->s.indices); return 0; }
COM(IDirect3DDevice9, SetVertexDeclaration, 2) { DEV; ST(d)->decl = a[1]; ST(d)->fvf = 0; if (MK(d)) MK(d)->decl = 1; return 0; }
COM(IDirect3DDevice9, GetVertexDeclaration, 2) { DEV; PUTOBJ(a[1], d->s.decl); return 0; }
COM(IDirect3DDevice9, SetFVF, 2) { DEV; ST(d)->fvf = a[1]; ST(d)->decl = 0; if (MK(d)) MK(d)->fvf = 1; return 0; }
COM(IDirect3DDevice9, GetFVF, 2) { DEV; *(uint32_t *)P(a[1]) = d->s.fvf; return 0; }
COM(IDirect3DDevice9, SetVertexShader, 2) { DEV; ST(d)->vs = a[1]; if (MK(d)) MK(d)->vs = 1; return 0; }
COM(IDirect3DDevice9, GetVertexShader, 2) { DEV; PUTOBJ(a[1], d->s.vs); if (d->s.vs) R(d->s.vs)->ref++; return 0; }
COM(IDirect3DDevice9, SetPixelShader, 2) { DEV; ST(d)->ps = a[1]; if (MK(d)) MK(d)->ps = 1; return 0; }
COM(IDirect3DDevice9, GetPixelShader, 2) { DEV; PUTOBJ(a[1], d->s.ps); if (d->s.ps) R(d->s.ps)->ref++; return 0; }
#define CONSTS(NAME, field, lim, width) \
    COM(IDirect3DDevice9, Set##NAME, 4) { DEV; if (a[1] + a[3] > lim) return D3DERR_INVALIDCALL; memcpy(ST(d)->field[a[1]], P(a[2]), a[3] * width); if (MK(d)) memset(MK(d)->field + a[1], 1, a[3]); return 0; } \
    COM(IDirect3DDevice9, Get##NAME, 4) { DEV; if (a[1] + a[3] > lim) return D3DERR_INVALIDCALL; memcpy(P(a[2]), d->s.field[a[1]], a[3] * width); return 0; }
CONSTS(VertexShaderConstantF, vsf, 256, 16)
CONSTS(PixelShaderConstantF, psf, 224, 16)
CONSTS(VertexShaderConstantI, vsi, 16, 16)
CONSTS(PixelShaderConstantI, psi, 16, 16)
COM(IDirect3DDevice9, SetVertexShaderConstantB, 4) { DEV; if (a[1] + a[3] > 16) return D3DERR_INVALIDCALL; memcpy(&ST(d)->vsb[a[1]], P(a[2]), a[3] * 4); if (MK(d)) memset(MK(d)->vsb + a[1], 1, a[3]); return 0; }
COM(IDirect3DDevice9, GetVertexShaderConstantB, 4) { DEV; memcpy(P(a[2]), &d->s.vsb[a[1] & 15], a[3] * 4); return 0; }
COM(IDirect3DDevice9, SetPixelShaderConstantB, 4) { DEV; if (a[1] + a[3] > 16) return D3DERR_INVALIDCALL; memcpy(&ST(d)->psb[a[1]], P(a[2]), a[3] * 4); if (MK(d)) memset(MK(d)->psb + a[1], 1, a[3]); return 0; }
COM(IDirect3DDevice9, GetPixelShaderConstantB, 4) { DEV; memcpy(P(a[2]), &d->s.psb[a[1] & 15], a[3] * 4); return 0; }

/* ---------------- state blocks ---------------- */
static void sb_apply(device *d, sblock *b, int capture) {
    dstate *src = capture ? &d->s : &b->s, *dst = capture ? &b->s : &d->s; smask *m = &b->m;
    for (int i = 0; i < 256; i++) if (m->rs[i]) dst->rs[i] = src->rs[i];
    for (int i = 0; i < 8; i++) for (int k = 0; k < 33; k++) if (m->tss[i][k]) dst->tss[i][k] = src->tss[i][k];
    for (int i = 0; i < 20; i++) { for (int k = 0; k < 14; k++) if (m->samp[i][k]) dst->samp[i][k] = src->samp[i][k]; if (m->tex[i]) dst->tex[i] = src->tex[i]; }
    for (int i = 0; i < 16; i++) {
        if (m->stream[i]) { dst->stream[i] = src->stream[i]; dst->stream_off[i] = src->stream_off[i]; dst->stream_stride[i] = src->stream_stride[i]; }
        if (m->streamfreq[i]) dst->stream_freq[i] = src->stream_freq[i];
        if (m->vsi[i]) memcpy(dst->vsi[i], src->vsi[i], 16);
        if (m->psi[i]) memcpy(dst->psi[i], src->psi[i], 16);
        if (m->vsb[i]) dst->vsb[i] = src->vsb[i];
        if (m->psb[i]) dst->psb[i] = src->psb[i];
    }
    for (int i = 0; i < 256; i++) if (m->vsf[i]) memcpy(dst->vsf[i], src->vsf[i], 16);
    for (int i = 0; i < 224; i++) if (m->psf[i]) memcpy(dst->psf[i], src->psf[i], 16);
    for (int i = 0; i < 512; i++) if (m->xf[i]) memcpy(dst->xf[i], src->xf[i], 64);
    for (int i = 0; i < 6; i++) if (m->clip[i]) memcpy(dst->clip[i], src->clip[i], 16);
    if (m->indices) dst->indices = src->indices;
    if (m->decl) dst->decl = src->decl;
    if (m->fvf) dst->fvf = src->fvf;
    if (m->vs) dst->vs = src->vs;
    if (m->ps) dst->ps = src->ps;
    if (m->vp) { memcpy(dst->vp, src->vp, sizeof dst->vp); memcpy(dst->vpz, src->vpz, 8); }
    if (m->scissor) memcpy(dst->scissor, src->scissor, 16);
    if (m->material) memcpy(dst->material, src->material, 68);
    for (d9_light_entry *saved = b->lights; saved; saved = saved->next) {
        d9_light_entry *live = light_entry(&d->lights, saved->index, !capture);
        if (!live) continue;
        d9_light_entry *to = capture ? saved : live, *from = capture ? live : saved;
        if (saved->record_light) to->light = from->light;
        if (saved->record_enable) to->enabled = from->enabled;
    }
}
static void sb_alive(res *r) { pthread_mutex_lock(&g_dying_lock); r->next = g_blocks; g_blocks = r; pthread_mutex_unlock(&g_dying_lock); }
COM(IDirect3DDevice9, CreateStateBlock, 3) {
    DEV;
    sblock *b = calloc(1, sizeof *b);
    if (!b) return 0x8007000e;
    memset(&b->m, 1, sizeof b->m);
    if (a[1] == 1 || a[1] == 3) { /* D3DSBT_ALL or D3DSBT_VERTEXSTATE */
        for (d9_light_entry *l = d->lights; l; l = l->next) {
            d9_light_entry *saved = light_entry(&b->lights, l->index, 1);
            if (!saved) { free_lights(&b->lights); free(b); return 0x8007000e; }
            saved->record_light = saved->record_enable = 1;
        }
    }
    sb_apply(d, b, 1);
    res *r = res_new(K_SB); r->sb = b;
    sb_alive(r);
    PUTOBJ(a[2], r->obj); return 0;
}
/* As in D3D9: a BeginStateBlock while already recording is refused and the outer recording continues (replacing
   it lost the outer block, so its End restored nothing and an effect pass's COLORWRITEENABLE 0 stuck) */
COM(IDirect3DDevice9, BeginStateBlock, 1) { DEV; if (d->rec) return D3DERR_INVALIDCALL; sblock *b = calloc(1, sizeof *b); b->s = d->s; d->rec = b; return 0; }
COM(IDirect3DDevice9, EndStateBlock, 2) { DEV; if (!d->rec) return D3DERR_INVALIDCALL; res *r = res_new(K_SB); r->sb = d->rec; d->rec = 0; sb_alive(r); PUTOBJ(a[1], r->obj); return 0; }
COM(D3DStateBlock, QueryInterface, 3) { return E_NOINTERFACE; }
COM(D3DStateBlock, AddRef, 1) { return res_addref(R(a[0])); }
COM(D3DStateBlock, Release, 1) {
    res *r = R(a[0]); uint32_t n = atomic_load(&r->ref);
    while (n && !atomic_compare_exchange_weak(&r->ref, &n, n - 1)) {}
    if (n == 1) {
        pthread_mutex_lock(&g_dying_lock);
        for (res **pp = &g_blocks; *pp; pp = &(*pp)->next) if (*pp == r) {
            *pp = r->next;
            free_lights(&((sblock *)r->sb)->lights);
            free(r->sb); r->sb = 0; spare(r); break;
        }
        pthread_mutex_unlock(&g_dying_lock);
    }
    return n ? n - 1 : 0;
}
COM(D3DStateBlock, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); return 0; }
COM(D3DStateBlock, Capture, 1) { if (R(a[0])->sb) sb_apply(g_dev, R(a[0])->sb, 1); return 0; }
COM(D3DStateBlock, Apply, 1) { if (R(a[0])->sb) sb_apply(g_dev, R(a[0])->sb, 0); return 0; }

/* ---------------- declarations and shaders ---------------- */
COM(IDirect3DDevice9, CreateVertexDeclaration, 3) {
    DEV; uint8_t *e = P(a[1]); uint32_t n = 0;
    while (*(uint16_t *)(e + 8 * n) != 0xff && n < 64) n++;
    res *r = res_new(K_DECL); r->nelem = n; r->elems = malloc(8 * (n + 1)); memcpy(r->elems, e, 8 * (n + 1));
    r->decl_id = ++d->next_id;
    PUTOBJ(a[2], r->obj); return 0;
}
COM(D3DDecl, QueryInterface, 3) { return E_NOINTERFACE; }
COM(D3DDecl, AddRef, 1) { return ++R(a[0])->ref; }
COM(D3DDecl, Release, 1) { res *r = R(a[0]); if (r->ref) r->ref--; return r->ref; }
COM(D3DDecl, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); return 0; }
COM(D3DDecl, GetDeclaration, 3) { res *r = R(a[0]); if (a[1]) memcpy(P(a[1]), r->elems, 8 * (r->nelem + 1)); *(uint32_t *)P(a[2]) = r->nelem + 1; return 0; }
static uint32_t create_shader(device *d, int kind, gp code, gp pp) {
    const uint32_t *t = P(code); uint32_t n = 1;
    while (t[n] != 0x0000FFFF && n < 1u << 20) { uint32_t op = t[n] & 0xffff; if (op == 0xFFFE) n += 1 + ((t[n] >> 16) & 0x7fff); else n++; }
    n++;
    res *r = res_new(kind); r->code = malloc(4 * n); memcpy(r->code, t, 4 * n); r->ncode = n; r->sh_id = ++d->next_id;
    char err[256];
    if (shader_info(r->code, n, &r->info, err, sizeof err)) fprintf(stderr, "d3d: shader parse: %s\n", err);
    extern void d3d_harvest_shader(res *sh); d3d_harvest_shader(r);
    TR("d3d: Create%sShader %d.%d id %u (%u tokens)\n", kind == K_VS ? "Vertex" : "Pixel", r->info.major, r->info.minor, r->sh_id, n);
    PUTOBJ(pp, r->obj); return 0;
}
COM(IDirect3DDevice9, CreateVertexShader, 3) { DEV; return create_shader(d, K_VS, a[1], a[2]); }
COM(IDirect3DDevice9, CreatePixelShader, 3) { DEV; return create_shader(d, K_PS, a[1], a[2]); }
COM(D3DShader, QueryInterface, 3) { return E_NOINTERFACE; }
COM(D3DShader, AddRef, 1) { return ++R(a[0])->ref; }
COM(D3DShader, Release, 1) { res *r = R(a[0]); if (r->ref) r->ref--; return r->ref; }
COM(D3DShader, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); return 0; }
COM(D3DShader, GetFunction, 3) { res *r = R(a[0]); if (a[1]) memcpy(P(a[1]), r->code, 4 * r->ncode); *(uint32_t *)P(a[2]) = 4 * r->ncode; return 0; }

/* ---------------- queries ---------------- */
COM(IDirect3DDevice9, CreateQuery, 3) {
    if (a[1] != 8 && a[1] != 9) return D3DERR_NOTAVAILABLE;
    if (!a[2]) return D3D_OK;
    res *r = res_new(K_QUERY); r->qtype = a[1]; PUTOBJ(a[2], r->obj); return 0;
}
COM(D3DQuery, QueryInterface, 3) { return E_NOINTERFACE; }
COM(D3DQuery, AddRef, 1) { return ++R(a[0])->ref; }
COM(D3DQuery, Release, 1) { res *r = R(a[0]); if (r->ref) r->ref--; return r->ref; }
COM(D3DQuery, GetDevice, 2) { PUTOBJ(a[1], g_dev->obj); return 0; }
COM(D3DQuery, GetType, 1) { return R(a[0])->qtype; }
COM(D3DQuery, GetDataSize, 1) { return 4; }
