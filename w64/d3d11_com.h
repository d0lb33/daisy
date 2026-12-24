/* What the Direct3D 11 of 64-bit programs is whatever draws it: its objects, and the state a program sets and asks for. Metal draws it on
   Apple's systems (d3d11.m), Vulkan elsewhere (runtime/portable64/d3d11.c). Each has a struct obj of its own, between this and d3d11_state.h. */
#define E_INVALIDARG 0x80070057u
#define E_NOINTERFACE 0x80004002u
#define E_FAIL 0x80004005u
typedef struct obj obj;
enum { K_DEV = 1, K_CTX, K_BUF, K_TEX, K_SRV, K_RTV, K_DSV, K_UAV, K_SH, K_IL, K_BLEND, K_DS, K_RS, K_SAMP, K_QUERY, K_FACTORY, K_ADAPTER, K_OUTPUT, K_SWAP, K_DXGIDEV };
typedef struct { obj *sh, *cb[14], *srv[128], *samp[16]; uint32_t cbo[14]; } stage;
static struct { stage s[6]; obj *vb[16], *il, *ib, *rtv[8], *dsv, *uav[8], *ouav[8], *blend, *ds, *rs, *q; uint32_t vbs[16], vbo[16], ibf, ibo, topo, sref, nvp, nsc; float bf[4]; float vp[16][6]; int32_t sc[16][4]; uint32_t smask; } C = {.smask = ~0u};
enum { VS, PS, CS, GS, HS, DS };
