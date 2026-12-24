/* The part of Direct3D 11 and DXGI that keeps no picture: method tables, interfaces, state and what a program asks about. See d3d11_com.h. */
static WINAPI64 uint32_t c_release(obj *o); static obj *g_device, *g_ctx;
/* a method may be written under the interface itself or an older version of it (ID3D11Device1 -> ID3D11Device) */
void *w64_native_fn(const char *dll, const char *name);
static void *method(const char *iface, const char *m) {
    char b[64]; snprintf(b, 64, "%s", iface);
    for (;;) { char d[72]; snprintf(d, 72, "%s.dll", b); void *f = w64_native_fn(d, m); if (f) return f; size_t n = strlen(b); if (b[n - 1] < '1' || b[n - 1] > '9' || n < 6) break; if (b[n - 1] > '1') b[n - 1]--; else if (!strncmp(b + n - 2, "11", 2) && n < 7) break; else b[n - 1] = 0; }
    char d[72]; snprintf(d, 72, "%s.dll", iface); if (getenv("W64_MISSING")) fprintf(stderr, "d3d11: no code for %s::%s\n", iface, m); return w64_proc_or_missing(d, m); }
static void **vtfor(const char *iface) {
    static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static struct { const char *n; void **v; } cache[128]; pthread_mutex_lock(&mu);
    int i = 0; for (; cache[i].n; i++) if (!strcmp(cache[i].n, iface)) { void **v = cache[i].v; pthread_mutex_unlock(&mu); return v; }
    for (size_t k = 0; k < sizeof vt_all / sizeof *vt_all; k++) if (!strcmp(vt_all[k].iface, iface)) {
        int n = 0; while (vt_all[k].m[n]) n++; void **v = calloc(n, 8); void *w64_trace_method(const char *, const char *, void *);
        for (int j = 0; j < n; j++) v[j] = w64_trace_method(iface, vt_all[k].m[j], method(iface, vt_all[k].m[j]));
        cache[i].v = v; cache[i].n = iface; pthread_mutex_unlock(&mu); return v; }
    fprintf(stderr, "d3d11: no method table for %s\n", iface); abort(); }
static obj *mk(int kind, const char *iface, const char *also) { obj *o = calloc(1, sizeof *o); o->ref = 1; o->kind = kind; o->iface = iface; o->also = also; o->vt = vtfor(iface); return o; }
static WINAPI64 uint32_t c_addref(obj *o) { return __sync_add_and_fetch(&o->ref, 1); }
static void unbind(obj *o) {                        /* what is gone is bound nowhere */
    for (int s = 0; s < 6; s++) { stage *g = &C.s[s]; if (g->sh == o) g->sh = 0; for (int i = 0; i < 14; i++) if (g->cb[i] == o) g->cb[i] = 0; for (int i = 0; i < 128; i++) if (g->srv[i] == o) g->srv[i] = 0; for (int i = 0; i < 16; i++) if (g->samp[i] == o) g->samp[i] = 0; }
    for (int i = 0; i < 16; i++) if (C.vb[i] == o) C.vb[i] = 0; for (int i = 0; i < 8; i++) { if (C.rtv[i] == o) C.rtv[i] = 0; if (C.uav[i] == o) C.uav[i] = 0; if (C.ouav[i] == o) C.ouav[i] = 0; }
    obj **one[] = {&C.il, &C.ib, &C.dsv, &C.blend, &C.ds, &C.rs}; for (int i = 0; i < 6; i++) if (*one[i] == o) *one[i] = 0; }
/* ID3D10Multithread: every call is already serialised by the runtime's own lock */
static WINAPI64 int mt_lock(void *t) { return 1; }
static WINAPI64 uint32_t mt_qi(void *t, const void *i, void **o) { *o = t; return 0; }
static void *mt_vt[] = {mt_qi, mt_lock, mt_lock, mt_lock, mt_lock, mt_lock, mt_lock}; static void *g_mt = mt_vt;
static WINAPI64 uint32_t c_qi(obj *o, const uint8_t *iid, obj **out) {
    if (*(uint32_t *)iid == 0x9b7e4e00) { *out = (obj *)&g_mt; return 0; }
    for (size_t i = 0; i < sizeof iids / sizeof *iids; i++) if (!memcmp(iids[i].g, iid, 16)) {
        char pad[256]; snprintf(pad, 256, " IUnknown %s %s ", o->iface, o->also ? o->also : ""); char w[80]; snprintf(w, 80, " %s ", iids[i].name);
        if (strstr(pad, w)) { c_addref(o); *out = o; return 0; }
        if (o->kind == K_DEV && strstr(iids[i].name, "IDXGIDevice")) { *out = mk(K_DXGIDEV, "IDXGIDevice1", "IDXGIObject IDXGIDevice"); return 0; }
        if (o->kind == K_DXGIDEV && !strcmp(iids[i].name, "ID3D11Device")) { *out = g_device; c_addref(g_device); return 0; }
    }
    /* a refused interface is often why a program quietly gives up on Direct3D 11: name it once */
    static uint32_t said[64]; static int ns; uint32_t h = *(uint32_t *)iid; int seen = 0; for (int i = 0; i < ns; i++) seen |= said[i] == h;
    if (!seen && ns < 64) { said[ns++] = h; const char *nm = "?"; for (size_t i = 0; i < sizeof iids / sizeof *iids; i++) if (!memcmp(iids[i].g, iid, 16)) nm = iids[i].name;
        fprintf(stderr, "d3d11: %s asked for %s {%08x-%04x-%04x-...}, not offered\n", o->iface, nm, h, *(uint16_t *)(iid + 4), *(uint16_t *)(iid + 6)); }
    *out = 0; return E_NOINTERFACE; }
#define M(I, n, ret, ...) W64(I, n, ret, __VA_ARGS__)
#define UNK(I) W64ADDR(I, QueryInterface, c_qi) W64ADDR(I, AddRef, c_addref) W64ADDR(I, Release, c_release)
static WINAPI64 void c_getdev(obj *o, obj **d) { *d = g_device; c_addref(g_device); }
static WINAPI64 uint32_t c_zero(void) { return 0; }
static WINAPI64 uint32_t c_getpriv(void *o, void *g, uint32_t *n, void *d) { if (n) *n = 0; return 0x887a0002u; }
#define CHILD(I) UNK(I) W64ADDR(I, GetDevice, c_getdev) W64ADDR(I, GetPrivateData, c_getpriv) W64ADDR(I, SetPrivateData, c_zero) W64ADDR(I, SetPrivateDataInterface, c_zero)
/* what a view made without a description describes: the whole resource */
static void defdesc(obj *o, obj *r, uint32_t f, int srv) { o->desc[0] = f; if (r->kind == K_BUF) { o->desc[1] = 1; o->desc[3] = r->size / (r->stride ? r->stride : 4); return; } int ms = r->samples > 1, ar = r->arr > 1; uint32_t ds = r->dim; if (srv) { o->desc[1] = r->dim == 3 ? 8 : r->misc & 4 ? (r->arr > 6 ? 10 : 9) : r->dim == 1 ? 2 + ar : ms ? 6 + ar : 4 + ar; o->desc[2] = 0; o->desc[3] = r->mips; o->desc[5] = r->misc & 4 ? r->arr / 6 : r->arr; } else { o->desc[1] = r->dim == 3 ? 8 : r->dim == 1 ? 2 + ar : ms ? 6 + ar : 4 + ar; o->desc[4] = r->dim == 3 ? r->d : r->arr; } }
static uint32_t mkshader(const char *k, const char *iface, const void *code, uint64_t n, obj **out), fsize(uint32_t f); static void need(obj *o), end_enc(void); static int init(void);
M(ID3D11Device, CreateVertexShader, uint32_t, obj *t, const void *c, uint64_t n, void *l, obj **o) { return mkshader("vs", "ID3D11VertexShader", c, n, o); }
M(ID3D11Device, CreatePixelShader, uint32_t, obj *t, const void *c, uint64_t n, void *l, obj **o) { return mkshader("ps", "ID3D11PixelShader", c, n, o); }
M(ID3D11Device, CreateComputeShader, uint32_t, obj *t, const void *c, uint64_t n, void *l, obj **o) { return mkshader("cs", "ID3D11ComputeShader", c, n, o); }
M(ID3D11Device, CreateGeometryShader, uint32_t, obj *t, const void *c, uint64_t n, void *l, obj **o) { return mkshader("gs", "ID3D11GeometryShader", c, n, o); }
M(ID3D11Device, CreateHullShader, uint32_t, obj *t, const void *c, uint64_t n, void *l, obj **o) { return mkshader("hs", "ID3D11HullShader", c, n, o); }
M(ID3D11Device, CreateDomainShader, uint32_t, obj *t, const void *c, uint64_t n, void *l, obj **o) { return mkshader("ds", "ID3D11DomainShader", c, n, o); }
M(ID3D11Device, CreateInputLayout, uint32_t, obj *t, const uint8_t *d, uint32_t n, const void *c, uint64_t cn, obj **out) { POOL;
    if (!out) return 1; obj *o = mk(K_IL, "ID3D11InputLayout", "ID3D11DeviceChild"); uint32_t off[16] = {0};
    for (uint32_t i = 0; i < n && i < 32; i++, d += 32) { const uint32_t *u = (void *)d; snprintf(o->el[i].sem, 32, "%s", *(char **)d); o->el[i].idx = u[2]; o->el[i].fmt = u[3]; o->el[i].slot = u[4]; uint32_t a = u[5], z = fsize(u[3]); if (a == ~0u) { a = off[u[4]]; uint32_t al = z < 4 ? z : 4; a = (a + al - 1) & ~(al - 1); } o->el[i].off = a; off[u[4] & 15] = a + z; o->el[i].cls = u[6]; o->el[i].step = u[7]; o->nel++; }
    *out = o; return 0; }
static uint32_t mkstate(int k, const char *iface, const void *d, int n, obj **out) { POOL; if (!out) return 1; obj *o = mk(k, iface, "ID3D11DeviceChild"); memcpy(o->st, d, n); *out = o; return 0; }
M(ID3D11Device, CreateBlendState, uint32_t, obj *t, const void *d, obj **o) { POOL; return mkstate(K_BLEND, "ID3D11BlendState", d, 264, o); }
M(ID3D11Device, CreateRasterizerState, uint32_t, obj *t, const void *d, obj **o) { POOL; return mkstate(K_RS, "ID3D11RasterizerState", d, 40, o); }
M(ID3D11Device, CreateQuery, uint32_t, obj *t, const uint32_t *d, obj **o) { if (!o) return 1; *o = mk(K_QUERY, "ID3D11Query", "ID3D11DeviceChild ID3D11Asynchronous"); (*o)->qtype = d[0]; (*o)->polls = -1; return 0; }
/* query results by type (D3D11_QUERY): event 4, occlusion 8, timestamp 8, disjoint 16, pipeline statistics 88, predicates 4, stream-out statistics 16 */
M(ID3D11Query, GetDataSize, uint32_t, obj *q) { uint32_t t = q->qtype; return t == 0 || t == 5 || t == 7 || (t >= 9 && t % 2) ? 4 : t == 1 || t == 2 ? 8 : t == 4 ? 88 : 16; }
M(ID3D11Query, GetDesc, void, obj *q, uint32_t *d) { d[0] = q->qtype; d[1] = 0; }
/* D3D11_DEPTH_STENCIL_VIEW_DESC: format, dimension (2D = 3, 2D array = 4, 2DMS = 5), flags, then mip / first slice / count */
M(ID3D11DepthStencilView, GetDesc, void, obj *v, uint32_t *d) { memset(d, 0, 24); d[0] = v->vfmt; int arr = v->vcount > 1; d[1] = arr ? 4 : 3; d[3] = v->vmip; if (arr) { d[4] = v->vslice; d[5] = v->vcount; } }
M(ID3D11Device, CreatePredicate, uint32_t, obj *t, const uint32_t *d, obj **o) { if (!o) return 1; *o = mk(K_QUERY, "ID3D11Predicate", "ID3D11DeviceChild ID3D11Asynchronous ID3D11Query"); (*o)->qtype = d[0]; (*o)->polls = -1; return 0; }
M(ID3D11Device, CheckFeatureSupport, uint32_t, obj *t, uint32_t f, void *d, uint32_t n) { memset(d, 0, n); if (f == 4) ((uint32_t *)d)[0] = 1;
    /* D3D11_OPTIONS: ConstantBufferOffsetting (field 7; *SetConstantBuffers1 keeps the offsets). Qt Quick's smoke test refuses D3D11 without it */
    if (f == 5 && n >= 32) ((uint32_t *)d)[7] = 1;
    return 0; }
M(ID3D11Device, GetFeatureLevel, uint32_t, obj *t) { return 0xb000; }
M(ID3D11Device, GetCreationFlags, uint32_t, obj *t) { return 0; }
M(ID3D11Device, GetDeviceRemovedReason, uint32_t, obj *t) { return 0; }
M(ID3D11Device, SetExceptionMode, uint32_t, obj *t, uint32_t f) { return 0; }
M(ID3D11Device, GetExceptionMode, uint32_t, obj *t) { return 0; }
M(ID3D11Device, GetImmediateContext, void, obj *t, obj **o) { *o = g_ctx; c_addref(g_ctx); }
M(ID3D11Buffer, GetDesc, void, obj *o, uint32_t *d) { uint32_t v[] = {o->size, o->usage, o->bind, o->cpu, o->misc, o->stride}; memcpy(d, v, 24); }
M(ID3D11Texture2D, GetDesc, void, obj *o, uint32_t *d) { uint32_t v[] = {o->w, o->h, o->mips, o->arr, o->fmt, o->samples, 0, o->usage, o->bind, o->cpu, o->misc}; memcpy(d, v, 44); }
M(ID3D11Texture3D, GetDesc, void, obj *o, uint32_t *d) { uint32_t v[] = {o->w, o->h, o->d, o->mips, o->fmt, o->usage, o->bind, o->cpu, o->misc}; memcpy(d, v, 36); }
static WINAPI64 void r_type(obj *o, uint32_t *t) { *t = o->kind == K_BUF ? 1 : o->dim + 1; }
static WINAPI64 void v_res(obj *o, obj **r) { *r = o->res; c_addref(o->res); }
#define RESO(I) CHILD(I) W64ADDR(I, GetType, r_type) W64ADDR(I, SetEvictionPriority, c_zero) W64ADDR(I, GetEvictionPriority, c_zero)
#define VIEWO(I) CHILD(I) W64ADDR(I, GetResource, v_res)
UNK(ID3D11Device) RESO(ID3D11Buffer) RESO(ID3D11Texture1D) RESO(ID3D11Texture2D) RESO(ID3D11Texture3D) VIEWO(ID3D11ShaderResourceView) VIEWO(ID3D11RenderTargetView) VIEWO(ID3D11DepthStencilView) VIEWO(ID3D11UnorderedAccessView)
CHILD(ID3D11VertexShader) CHILD(ID3D11PixelShader) CHILD(ID3D11ComputeShader) CHILD(ID3D11GeometryShader) CHILD(ID3D11HullShader) CHILD(ID3D11DomainShader) CHILD(ID3D11InputLayout) CHILD(ID3D11BlendState) CHILD(ID3D11DepthStencilState) CHILD(ID3D11RasterizerState) CHILD(ID3D11SamplerState) CHILD(ID3D11Query) CHILD(ID3D11Predicate) CHILD(ID3D11DeviceContext)
W64ADDR(ID3D11Device, GetPrivateData, c_getpriv) W64ADDR(ID3D11Device, SetPrivateData, c_zero)
/* ---- context */
#define X(n, ret, ...) M(ID3D11DeviceContext, n, ret, obj *self, __VA_ARGS__)
#define STAGE(P, S) \
 X(P##SetShader, void, obj *s, void *ci, uint32_t n) { need(s); C.s[S].sh = s; } \
 X(P##SetConstantBuffers, void, uint32_t f, uint32_t n, obj *const *b) { for (uint32_t i = 0; i < n && f + i < 14; i++) { C.s[S].cb[f + i] = b ? b[i] : 0; C.s[S].cbo[f + i] = 0; } } \
 X(P##SetConstantBuffers1, void, uint32_t f, uint32_t n, obj *const *b, const uint32_t *fc, const uint32_t *nc) { for (uint32_t i = 0; i < n && f + i < 14; i++) { C.s[S].cb[f + i] = b ? b[i] : 0; C.s[S].cbo[f + i] = fc ? fc[i] : 0; } } \
 X(P##GetConstantBuffers, void, uint32_t f, uint32_t n, obj **b) { for (uint32_t i = 0; i < n; i++) { b[i] = f + i < 14 ? C.s[S].cb[f + i] : 0; if (b[i]) c_addref(b[i]); } } \
 X(P##GetConstantBuffers1, void, uint32_t f, uint32_t n, obj **b, uint32_t *fc, uint32_t *nc) { for (uint32_t i = 0; i < n; i++) { obj *o = f + i < 14 ? C.s[S].cb[f + i] : 0; if (b) { b[i] = o; if (o) c_addref(o); } if (fc) fc[i] = o ? C.s[S].cbo[f + i] : 0; if (nc) nc[i] = o ? 4096 : 0; } } \
 X(P##GetShaderResources, void, uint32_t f, uint32_t n, obj **b) { for (uint32_t i = 0; i < n; i++) { b[i] = f + i < 128 ? C.s[S].srv[f + i] : 0; if (b[i]) c_addref(b[i]); } } \
 X(P##GetSamplers, void, uint32_t f, uint32_t n, obj **b) { for (uint32_t i = 0; i < n; i++) { b[i] = f + i < 16 ? C.s[S].samp[f + i] : 0; if (b[i]) c_addref(b[i]); } } \
 X(P##SetShaderResources, void, uint32_t f, uint32_t n, obj *const *b) { for (uint32_t i = 0; i < n && f + i < 128; i++) C.s[S].srv[f + i] = b ? b[i] : 0; } \
 X(P##SetSamplers, void, uint32_t f, uint32_t n, obj *const *b) { for (uint32_t i = 0; i < n && f + i < 16; i++) C.s[S].samp[f + i] = b ? b[i] : 0; } \
 X(P##GetShader, void, obj **s, void *ci, uint32_t *n) { *s = C.s[S].sh; if (*s) c_addref(*s); if (n) *n = 0; }
STAGE(VS, VS) STAGE(PS, PS) STAGE(CS, CS) STAGE(GS, GS) STAGE(HS, HS) STAGE(DS, DS)
#define g_gs C.s[GS].sh
#define g_hs C.s[HS].sh
#define g_ds C.s[DS].sh
#define IGN(n) W64ADDR(ID3D11DeviceContext, n, c_zero)
IGN(SOSetTargets) IGN(SetResourceMinLOD)
X(IASetInputLayout, void, obj *l) { C.il = l; }
X(IASetVertexBuffers, void, uint32_t f, uint32_t n, obj *const *b, const uint32_t *s, const uint32_t *o) { for (uint32_t i = 0; i < n && f + i < 16; i++) { C.vb[f + i] = b ? b[i] : 0; C.vbs[f + i] = s ? s[i] : 0; C.vbo[f + i] = o ? o[i] : 0; } }
X(IASetIndexBuffer, void, obj *b, uint32_t f, uint32_t o) { C.ib = b; C.ibf = f; C.ibo = o; }
X(IASetPrimitiveTopology, void, uint32_t t) { C.topo = t; }
/* getters hand back what was set, each with a reference the caller releases (COM rule) */
#define REF(o) ((o) ? (c_addref(o), (o)) : 0)
X(IAGetPrimitiveTopology, void, uint32_t *t) { *t = C.topo; }
X(IAGetInputLayout, void, obj **l) { *l = REF(C.il); }
X(IAGetVertexBuffers, void, uint32_t f, uint32_t n, obj **b, uint32_t *s, uint32_t *o) { for (uint32_t i = 0; i < n; i++) { int k = f + i < 16; if (b) b[i] = k ? REF(C.vb[f + i]) : 0; if (s) s[i] = k ? C.vbs[f + i] : 0; if (o) o[i] = k ? C.vbo[f + i] : 0; } }
X(IAGetIndexBuffer, void, obj **b, uint32_t *f, uint32_t *o) { if (b) *b = REF(C.ib); if (f) *f = C.ibf; if (o) *o = C.ibo; }
X(RSGetState, void, obj **s) { *s = REF(C.rs); }
X(RSGetScissorRects, void, uint32_t *n, int32_t *v) { if (v) { uint32_t k = *n < C.nsc ? *n : C.nsc; memcpy(v, C.sc, k * 16); if (*n > k) memset(v + 4 * k, 0, (*n - k) * 16); } else *n = C.nsc; }
X(OMGetBlendState, void, obj **b, float *f, uint32_t *m) { if (b) *b = REF(C.blend); if (f) memcpy(f, C.bf, 16); if (m) *m = C.smask; }
X(OMGetDepthStencilState, void, obj **d, uint32_t *r) { if (d) *d = REF(C.ds); if (r) *r = C.sref; }
X(OMGetRenderTargetsAndUnorderedAccessViews, void, uint32_t n, obj **r, obj **d, uint32_t us, uint32_t un, obj **u) { for (uint32_t i = 0; r && i < n; i++) r[i] = i < 8 ? REF(C.rtv[i]) : 0; if (d) *d = REF(C.dsv); for (uint32_t i = 0; u && i < un; i++) u[i] = us + i < 8 ? REF(C.ouav[us + i]) : 0; }
X(CSGetUnorderedAccessViews, void, uint32_t f, uint32_t n, obj **u) { for (uint32_t i = 0; i < n; i++) u[i] = f + i < 8 ? REF(C.uav[f + i]) : 0; }
X(RSSetState, void, obj *s) { C.rs = s; }
X(RSSetViewports, void, uint32_t n, const float *v) { C.nvp = n > 16 ? 16 : n; if (v) memcpy(C.vp, v, C.nvp * 24); }
X(RSSetScissorRects, void, uint32_t n, const int32_t *v) { C.nsc = n > 16 ? 16 : n; if (v) memcpy(C.sc, v, C.nsc * 16); }
X(RSGetViewports, void, uint32_t *n, float *v) { uint32_t k = C.nvp; if (v) memcpy(v, C.vp, (k < *n ? k : *n) * 24); *n = k; }
X(OMSetRenderTargets, void, uint32_t n, obj *const *r, obj *d) { end_enc(); for (int i = 0; i < 8; i++) C.rtv[i] = r && i < (int)n ? r[i] : 0; C.dsv = d; memset(C.ouav, 0, sizeof C.ouav); }
X(OMGetRenderTargets, void, uint32_t n, obj **r, obj **d) { for (uint32_t i = 0; r && i < n; i++) { r[i] = i < 8 ? C.rtv[i] : 0; if (r[i]) c_addref(r[i]); } if (d) { *d = C.dsv; if (*d) c_addref(*d); } }
X(OMSetBlendState, void, obj *b, const float *f, uint32_t m) { C.blend = b; for (int i = 0; i < 4; i++) C.bf[i] = f ? f[i] : 1; C.smask = m; }
X(OMSetDepthStencilState, void, obj *d, uint32_t r) { C.ds = d; C.sref = r; }
X(OMSetRenderTargetsAndUnorderedAccessViews, void, uint32_t n, obj *const *r, obj *d, uint32_t us, uint32_t un, obj *const *u, const uint32_t *cnt) { if (n != ~0u) { end_enc(); for (int i = 0; i < 8; i++) C.rtv[i] = r && i < (int)n ? r[i] : 0; C.dsv = d; } if (un != ~0u) { for (int i = 0; i < 8; i++) C.ouav[i] = 0; for (uint32_t i = 0; i < un && us + i < 8; i++) C.ouav[us + i] = u ? u[i] : 0; } }
X(CSSetUnorderedAccessViews, void, uint32_t f, uint32_t n, obj *const *u, const uint32_t *c) { for (uint32_t i = 0; i < n && f + i < 8; i++) C.uav[f + i] = u ? u[i] : 0; }
M(ID3D11DeviceContext, GetType, uint32_t, obj *t) { return 0; }
M(ID3D11DeviceContext, GetContextFlags, uint32_t, obj *t) { return 0; }
/* ---- DXGI */
UNK(IDXGIFactory1) UNK(IDXGIAdapter1) UNK(IDXGIOutput) UNK(IDXGISwapChain) UNK(IDXGIDevice1)
static obj *g_fac, *g_ada, *g_outp;
static obj *fac(void) { if (!g_fac) { init(); g_fac = mk(K_FACTORY, "IDXGIFactory6", "IDXGIObject IDXGIFactory IDXGIFactory1 IDXGIFactory2 IDXGIFactory3 IDXGIFactory4 IDXGIFactory5"); g_ada = mk(K_ADAPTER, "IDXGIAdapter4", "IDXGIObject IDXGIAdapter IDXGIAdapter1 IDXGIAdapter2 IDXGIAdapter3"); g_outp = mk(K_ADAPTER, "IDXGIOutput6", "IDXGIObject IDXGIOutput IDXGIOutput1 IDXGIOutput2 IDXGIOutput3 IDXGIOutput4 IDXGIOutput5"); } c_addref(g_fac); return g_fac; }
W64(dxgi, CreateDXGIFactory, uint32_t, const void *iid, obj **o) { *o = fac(); return 0; }
W64(dxgi, CreateDXGIFactory1, uint32_t, const void *iid, obj **o) { *o = fac(); return 0; }
static WINAPI64 uint32_t f_enum(obj *t, uint32_t i, obj **o) { if (i) { *o = 0; return 0x887a0002u; } *o = g_ada; c_addref(g_ada); return 0; }
W64ADDR(IDXGIFactory1, EnumAdapters, f_enum) W64ADDR(IDXGIFactory1, EnumAdapters1, f_enum) W64ADDR(IDXGIFactory1, MakeWindowAssociation, c_zero)
M(IDXGIAdapter1, EnumOutputs, uint32_t, obj *t, uint32_t i, obj **o) { if (i) { *o = 0; return 0x887a0002u; } *o = g_outp; c_addref(g_outp); return 0; }
static WINAPI64 uint32_t d_adapter(obj *t, obj **o) { obj *f = fac(); c_release(f); *o = g_ada; c_addref(g_ada); return 0; }
static WINAPI64 uint32_t d_parent(obj *t, const void *iid, obj **o) { *o = fac(); return 0; }
W64ADDR(IDXGIDevice1, GetAdapter, d_adapter) W64ADDR(IDXGIAdapter1, GetParent, d_parent) W64ADDR(IDXGIDevice1, SetMaximumFrameLatency, c_zero)
M(IDXGISwapChain, GetDesc, uint32_t, obj *s, uint32_t *d) { memcpy(d, s->st, 72); return 0; }
W64ADDR(IDXGISwapChain, ResizeTarget, c_zero) W64ADDR(IDXGISwapChain, SetFullscreenState, c_zero)
M(IDXGISwapChain, GetFullscreenState, uint32_t, obj *s, int *f, obj **t) { if (f) *f = 0; if (t) *t = 0; return 0; }
/* 11.1 and DXGI 1.2 */
M(IDXGIFactory2, IsWindowedStereoEnabled, int, obj *t) { return 0; }
M(IDXGISwapChain1, GetDesc1, uint32_t, obj *s, uint32_t *d) { uint32_t v[12] = {s->st[0], s->st[1], s->st[4], 0, 1, 0, s->st[9], s->st[10], 0, s->st[15], 0, s->st[16]}; memcpy(d, v, 48); return 0; }
M(IDXGISwapChain1, GetHwnd, uint32_t, obj *s, void **h) { memcpy(h, s->st + 12, 8); return 0; }
W64ADDR(IDXGISwapChain1, SetRotation, c_zero) W64ADDR(IDXGIAdapter1, EnumOutputs_, c_zero)
M(ID3D11DeviceContext1, DiscardView, void, obj *t, obj *v) {}
M(ID3D11DeviceContext1, DiscardResource, void, obj *t, obj *v) {}
M(ID3D11Device1, CreateBlendState1, uint32_t, obj *t, const uint32_t *d, obj **o) { POOL; uint32_t k[66] = {d[0], d[1]}; for (int i = 0; i < 8; i++) { const uint32_t *q = d + 2 + 10 * i; uint32_t v[8] = {q[0], q[2], q[3], q[4], q[5], q[6], q[7], q[9]}; memcpy(k + 2 + 8 * i, v, 32); } return mkstate(K_BLEND, "ID3D11BlendState", k, 264, o); }
M(ID3D11Device1, CreateRasterizerState1, uint32_t, obj *t, const void *d, obj **o) { POOL; return mkstate(K_RS, "ID3D11RasterizerState", d, 40, o); }

/* display modes and the small queries engines make at start */
static const uint32_t g_modes[][2] = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
static int nmodes(void) { CGSize z = w64_screen(); int n = 0; while (n < 5 && g_modes[n][0] <= z.width && g_modes[n][1] <= z.height) n++; return n ? n : 1; }
static void mode1(uint32_t *o, int i, uint32_t f) { uint32_t v[7] = {g_modes[i][0], g_modes[i][1], 60, 1, f ? f : 28, 1, 0}; memcpy(o, v, 28); }
M(IDXGIOutput, GetDisplayModeList, uint32_t, obj *t, uint32_t f, uint32_t fl, uint32_t *n, uint32_t *o) { int k = nmodes(); if (o) { uint32_t m = *n; for (uint32_t i = 0; i < m && i < (uint32_t)k; i++) mode1(o + 7 * i, i, f); if (m < (uint32_t)k) return 0x887a0003u; } *n = k; return 0; }
M(IDXGIOutput, FindClosestMatchingMode, uint32_t, obj *t, const uint32_t *m, uint32_t *o, void *dev) { memcpy(o, m, 28); if (!o[0] || !o[1]) mode1(o, nmodes() - 1, m[4]); if (!o[4]) o[4] = 28; if (!o[2]) { o[2] = 60; o[3] = 1; } o[5] = 1; return 0; }
M(IDXGIOutput, WaitForVBlank, uint32_t, obj *t) { usleep(16000); return 0; }
W64ADDR(IDXGIOutput, TakeOwnership, c_zero) W64ADDR(IDXGIOutput, ReleaseOwnership, c_zero) W64ADDR(IDXGIOutput, SetGammaControl, c_zero) W64ADDR(IDXGIAdapter1, CheckInterfaceSupport_, c_zero)
M(IDXGIOutput, GetGammaControlCapabilities, uint32_t, obj *t, uint8_t *o) { memset(o, 0, 4116); return 0; }
M(IDXGIOutput, GetFrameStatistics, uint32_t, obj *t, void *o) { memset(o, 0, 32); return 0x887a000bu; }
M(IDXGIAdapter1, CheckInterfaceSupport, uint32_t, obj *t, const void *g, uint64_t *v) { if (v) *v = 0x001f000f000d0000ull; return 0; }
M(IDXGIFactory1, IsCurrent, int, obj *t) { return 1; }
M(IDXGIFactory1, GetWindowAssociation, uint32_t, obj *t, void **h) { *h = 0; return 0; }
M(IDXGIFactory1, CreateSoftwareAdapter, uint32_t, obj *t, void *m, obj **o) { *o = 0; return 0x887a0002u; }
M(IDXGIFactory2, RegisterOcclusionStatusWindow, uint32_t, obj *t, void *w, uint32_t m, uint32_t *c) { *c = 1; return 0; }
W64ADDR(IDXGIFactory2, UnregisterOcclusionStatus, c_zero) W64ADDR(IDXGIFactory2, UnregisterStereoStatus, c_zero)
M(IDXGISwapChain, GetContainingOutput, uint32_t, obj *s, obj **o) { obj *f = fac(); c_release(f); *o = g_outp; c_addref(g_outp); return 0; }
M(IDXGISwapChain, GetFrameStatistics, uint32_t, obj *s, void *o) { memset(o, 0, 32); return 0x887a000bu; }
M(IDXGISwapChain, GetLastPresentCount, uint32_t, obj *s, uint32_t *n) { *n = 0; return 0; }
M(IDXGISwapChain1, GetFullscreenDesc, uint32_t, obj *s, uint32_t *d) { uint32_t v[5] = {60, 1, 1, 0, 1}; memcpy(d, v, 20); return 0; }
M(IDXGISwapChain1, IsTemporaryMonoSupported, int, obj *s) { return 0; }
M(IDXGIDevice1, GetMaximumFrameLatency, uint32_t, obj *t, uint32_t *n) { *n = 3; return 0; }
W64ADDR(IDXGIDevice1, SetGPUThreadPriority, c_zero)
M(IDXGIDevice1, GetGPUThreadPriority, uint32_t, obj *t, int *n) { *n = 0; return 0; }
W64(dxgi, CreateDXGIFactory2, uint32_t, uint32_t fl, const void *iid, obj **o) { *o = fac(); return 0; }
W64(dxgi, DXGIGetDebugInterface1, uint32_t, uint32_t fl, const void *iid, void **o) { *o = 0; return E_NOINTERFACE; }
M(ID3D11Device, CreateClassLinkage, uint32_t, obj *t, void **o) { *o = 0; return E_FAIL; }
M(ID3D11Device, CheckCounterInfo, void, obj *t, uint32_t *o) { memset(o, 0, 12); }
M(ID3D11Device, CreateDeferredContext, uint32_t, obj *t, uint32_t f, obj **o) { fprintf(stderr, "d3d11: deferred context refused\n"); *o = 0; return E_INVALIDARG; }
M(ID3D11Device1, GetImmediateContext1, void, obj *t, obj **o) { *o = g_ctx; c_addref(g_ctx); }
M(ID3D11DeviceContext, GetResourceMinLOD, float, obj *t, obj *r) { return 0; }
M(IDXGIOutput, GetDesc, uint32_t, obj *t, uint8_t *d) { memset(d, 0, 96); static const char nm[] = "\\\\.\\DISPLAY1"; for (int i = 0; nm[i]; i++) ((uint16_t *)d)[i] = nm[i]; CGSize z = w64_screen(); int32_t r[4] = {0, 0, z.width, z.height}; memcpy(d + 64, r, 16); uint32_t v[2] = {1, 1}; memcpy(d + 80, v, 8); uint64_t mon = 0x77; memcpy(d + 88, &mon, 8); return 0; }
M(ID3D11ShaderResourceView, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->desc, 24); if (!d[0]) d[0] = v->vfmt; }
M(ID3D11RenderTargetView, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->desc, 20); if (!d[0]) d[0] = v->vfmt; }
M(ID3D11UnorderedAccessView, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->desc, 20); if (!d[0]) d[0] = v->vfmt; }
M(ID3D11SamplerState, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->st, 52); }
M(ID3D11BlendState, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->st, 264); }
M(ID3D11RasterizerState, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->st, 40); }
M(ID3D11DepthStencilState, GetDesc, void, obj *v, uint32_t *d) { memcpy(d, v->st, 52); }
