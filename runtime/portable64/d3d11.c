/* Direct3D 11 and DXGI for 64-bit programs on Vulkan 1.1. What keeps no picture is in w64/d3d11_state.h, shared with Metal (w64/d3d11.m).
   Shaders come from shaders.spk (tools/build_vulkan_lib.py), found by the hash of their bytecode.

   Direct3D calls run in order on one thread, except those that create things. A lock is held in each call that touches Vulkan. */
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <CoreGraphics/CoreGraphics.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#include "w64.h"
#include "w64/d3d11_vtbl.h"
int host_width(void), host_height(void); void *host_window_take(int *turn, double *waited); void host_window_done(void);
static CGSize w64_screen(void) { return (CGSize){host_width(), host_height()}; }
void *w64_proc_or_missing(const char *dll, const char *name); uint64_t w64_memory_limit(void);
#define SAY(...) fprintf(stderr, "d3d11: " __VA_ARGS__)
#define ONCE(...) do { static int said_; if (!said_++) SAY(__VA_ARGS__); } while (0)
#include "w64/d3d11_com.h"

typedef struct block block;
typedef struct { block *b; uint64_t at, n; } mem;
typedef struct { VkBuffer b; mem m; uint8_t *map; uint32_t len; } vbuf;
typedef struct { VkImage im; mem m; VkFormat f; uint32_t mips, layers, aspect, usage, seen; uint8_t all, *lay; int linear; } vimg;
typedef struct { uint32_t what, slot, at, dim, T, more; } bd;
typedef struct { uint32_t reg, idx, T; char name[32]; } attr;
struct obj { void **vt; int ref, kind; const char *iface, *also; obj *res; void *priv; uint64_t uid;
    /* buffer */ vbuf *buf; uint32_t size, usage, bind, cpu, misc, stride; void *shadow; uint64_t wser, userr;      /* wser, userr: the last work that wrote a staging resource, and that read it */
    /* texture */ vimg *tex; uint32_t w, h, d, mips, arr, fmt, samples, dim; vbuf *stg; uint32_t stgoff[512], stgpitch[16];
    /* view */ uint32_t vfmt, first, num, vmip, vslice, vcount, vdim, desc[8], sm, snm, ss, sns; VkImageView iv, alt; VkImageViewType ivt; VkFormat ivf; VkBufferView bv; VkBuffer bvof;
    /* shader */ const void *code; uint64_t ncode; const struct ent *e; const bd *b; const attr *a; const uint32_t *more; int nb, na; VkShaderModule mod; VkDescriptorSetLayout dsl; VkPipeline cps; VkPipelineLayout cpl; char name[64]; int lazy; struct obj *var[8], *vgs[8]; struct sets *sets;
    /* layout */ struct { char sem[32]; uint32_t idx, fmt, slot, off, cls, step; } el[32]; int nel;
    /* state */ uint32_t st[72]; VkSampler ss_;
    /* query */ uint32_t qtype; uint64_t qser; int polls; uint32_t qoff[64]; int nq; uint64_t qval;
    /* swap chain */ obj *back; };

/* ---- one lock for everything here: a thread may take it again */
static pthread_mutex_t g_l; static pthread_once_t g_lo = PTHREAD_ONCE_INIT;
static void lock_init(void) { pthread_mutexattr_t a; pthread_mutexattr_init(&a); pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE); pthread_mutex_init(&g_l, &a); }
static inline int lock_(void) { pthread_once(&g_lo, lock_init); pthread_mutex_lock(&g_l); return 1; }
static inline void unlock_(int *x) { (void)x; pthread_mutex_unlock(&g_l); }
#define POOL __attribute__((cleanup(unlock_), unused)) int lock__ = lock_()
#include "w64/d3d11_state.h"
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec; }
static uint64_t mix(uint64_t h, const void *p, size_t n) { const uint8_t *b = p; for (; n >= 8; n -= 8, b += 8) { uint64_t v; memcpy(&v, b, 8); h = (h ^ v) * 0x9fb21c651e98df25ull; h ^= h >> 32; } while (n--) h = (h ^ *b++) * 0x100000001b3ull; return h ^ h >> 29; }

/* ---- the device */
static VkInstance g_inst; static VkPhysicalDevice g_phys; static VkDevice g_dev; static VkQueue g_q; static uint32_t g_fam; static VkPhysicalDeviceProperties g_prop; static VkPhysicalDeviceMemoryProperties g_mp; static VkPipelineCache g_pc; static VkPhysicalDeviceFeatures g_feat;
static int g_lost; static VkSampler g_defsamp; static vbuf *g_zero;
static int bad(VkResult r, const char *what) { if (r >= 0) return 0; static int n; if (n++ < 40) SAY("%s: error %d\n", what, r); if (r == VK_ERROR_DEVICE_LOST) g_lost = 1; return 1; }

/* ---- memory: pieces of large blocks. Images and buffers have blocks of their own, as the space between them may have rules */
struct block { VkDeviceMemory m; uint8_t *map; uint32_t type, img; uint64_t size, used; struct hole { uint64_t at, n; } *h; int nh, cap; block *next; };
static block *g_blocks; static uint64_t g_vram;
static int memtype(uint32_t bits, uint32_t want) { for (uint32_t i = 0; i < g_mp.memoryTypeCount; i++) if (bits >> i & 1 && (g_mp.memoryTypes[i].propertyFlags & want) == want) return (int)i; return -1; }
static int piece(block *b, uint64_t n, uint64_t al, mem *o) {
    for (int i = 0; i < b->nh; i++) { struct hole *h = &b->h[i]; uint64_t at = (h->at + al - 1) & ~(al - 1), end = h->at + h->n; if (at + n > end) continue;
        uint64_t before = at - h->at, after = end - at - n;
        if (before && after) { if (b->nh == b->cap) b->h = realloc(b->h, (size_t)(b->cap = b->cap * 2 + 8) * sizeof *b->h); h = &b->h[i]; memmove(h + 1, h, (size_t)(b->nh - i) * sizeof *h); b->nh++; h[0].n = before; h[1] = (struct hole){at + n, after}; }
        else if (before) h->n = before; else if (after) *h = (struct hole){at + n, after}; else { memmove(h, h + 1, (size_t)(b->nh - i - 1) * sizeof *h); b->nh--; }
        b->used += n; *o = (mem){b, at, n}; return 1; }
    return 0; }
static int getmem(const VkMemoryRequirements *r, uint32_t want, int img, mem *o) {
    int t = memtype(r->memoryTypeBits, want); if (t < 0) t = memtype(r->memoryTypeBits, want & ~(uint32_t)VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT); if (t < 0) { SAY("no memory of the kind %#x\n", want); return 0; }
    uint64_t al = r->alignment < 256 ? 256 : r->alignment, n = (r->size + 255) & ~255ull;
    for (block *b = g_blocks; b; b = b->next) if (b->type == (uint32_t)t && b->img == (uint32_t)img && b->size - b->used >= n && piece(b, n, al, o)) return 1;
    block *b = calloc(1, sizeof *b); b->type = (uint32_t)t; b->img = (uint32_t)img; b->size = n > 16u << 20 ? n : 32u << 20; VkMemoryAllocateInfo a = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, 0, b->size, (uint32_t)t};
    if (vkAllocateMemory(g_dev, &a, 0, &b->m)) { a.allocationSize = b->size = n; if (bad(vkAllocateMemory(g_dev, &a, 0, &b->m), "memory")) { SAY("%llu MB in use, %llu KB more asked for\n", (unsigned long long)(g_vram >> 20), (unsigned long long)(n >> 10)); free(b); return 0; } }
    if (g_mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT && !img) bad(vkMapMemory(g_dev, b->m, 0, VK_WHOLE_SIZE, 0, (void **)&b->map), "map");
    g_vram += b->size; b->h = malloc(8 * sizeof *b->h); b->cap = 8; b->nh = 1; b->h[0] = (struct hole){0, b->size}; b->next = g_blocks; g_blocks = b; return piece(b, n, al, o); }
static void putmem(mem *m) {
    block *b = m->b; if (!b) return; int i = 0; while (i < b->nh && b->h[i].at < m->at) i++;
    int l = i && b->h[i - 1].at + b->h[i - 1].n == m->at, r = i < b->nh && m->at + m->n == b->h[i].at; b->used -= m->n;
    if (l && r) { b->h[i - 1].n += m->n + b->h[i].n; memmove(b->h + i, b->h + i + 1, (size_t)(b->nh - i - 1) * sizeof *b->h); b->nh--; }
    else if (l) b->h[i - 1].n += m->n; else if (r) { b->h[i].at = m->at; b->h[i].n += m->n; }
    else { if (b->nh == b->cap) b->h = realloc(b->h, (size_t)(b->cap = b->cap * 2 + 8) * sizeof *b->h); memmove(b->h + i + 1, b->h + i, (size_t)(b->nh - i) * sizeof *b->h); b->h[i] = (struct hole){m->at, m->n}; b->nh++; }
    if (!b->used && b->size != 32u << 20) { for (block **p = &g_blocks; *p; p = &(*p)->next) if (*p == b) { *p = b->next; break; } vkFreeMemory(g_dev, b->m, 0); g_vram -= b->size; free(b->h); free(b); }
    m->b = 0; }

/* ---- commands. Work is numbered as it is sent: g_ser is the number of what is being recorded, g_done the last that finished. What is thrown
   away while the GPU may use it waits in the bin for its number. */
#define NCMD 8
#define NQ 512
typedef struct { VkCommandPool pool; VkCommandBuffer up, c; VkFence f; uint64_t ser; int upon; VkQueryPool q; uint32_t nq, qslot[NQ]; } cmd;
static cmd g_cmd[NCMD]; static cmd *g_c; static uint64_t g_ser = 1, g_done; static int g_ci; static uint64_t g_upbytes; static uint64_t g_vis[8192]; static uint32_t g_visn;
enum { G_BUF, G_IMG, G_VIEW, G_BVIEW, G_FB, G_MOD, G_SAMP, G_DSL, G_DPOOL, G_PIPE, G_PL };
static struct bin { uint64_t ser; int what; void *p; } *g_bin; static uint32_t g_bat, g_bn, g_bcap;
static void bin_(int what, void *p) {
    if (!p) return; if (g_bn == g_bcap) { uint32_t c = g_bcap ? g_bcap * 2 : 1024; struct bin *q = malloc(c * sizeof *q); for (uint32_t i = 0; i < g_bn; i++) q[i] = g_bin[(g_bat + i) % g_bcap]; free(g_bin); g_bin = q; g_bcap = c; g_bat = 0; }
    g_bin[(g_bat + g_bn++) % g_bcap] = (struct bin){g_ser, what, p}; }
static void unbuf(vbuf *b) { vkDestroyBuffer(g_dev, b->b, 0); putmem(&b->m); free(b); }
static void empty_bin(void) {
    while (g_bn && g_bin[g_bat].ser <= g_done) { struct bin e = g_bin[g_bat]; g_bat = (g_bat + 1) % g_bcap; g_bn--;
        switch (e.what) { case G_BUF: unbuf(e.p); break; case G_IMG: { vimg *i = e.p; vkDestroyImage(g_dev, i->im, 0); putmem(&i->m); free(i->lay); free(i); break; }
            case G_VIEW: vkDestroyImageView(g_dev, (VkImageView)e.p, 0); break; case G_BVIEW: vkDestroyBufferView(g_dev, (VkBufferView)e.p, 0); break; case G_FB: vkDestroyFramebuffer(g_dev, (VkFramebuffer)e.p, 0); break;
            case G_MOD: vkDestroyShaderModule(g_dev, (VkShaderModule)e.p, 0); break; case G_SAMP: vkDestroySampler(g_dev, (VkSampler)e.p, 0); break; case G_DSL: vkDestroyDescriptorSetLayout(g_dev, (VkDescriptorSetLayout)e.p, 0); break; case G_DPOOL: vkDestroyDescriptorPool(g_dev, (VkDescriptorPool)e.p, 0); break; case G_PIPE: vkDestroyPipeline(g_dev, (VkPipeline)e.p, 0); break; case G_PL: vkDestroyPipelineLayout(g_dev, (VkPipelineLayout)e.p, 0); break; } } }
static void finished(cmd *c) {
    if (c->nq) { static uint64_t r[NQ][2]; if (vkGetQueryPoolResults(g_dev, c->q, 0, c->nq, sizeof r, r, 16, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) >= 0) for (uint32_t i = 0; i < c->nq; i++) g_vis[c->qslot[i]] = r[i][1] ? r[i][0] : 0; }
    g_done = c->ser; c->ser = 0; }
static void poll_done(void) { for (;;) { cmd *o = 0; for (int i = 0; i < NCMD; i++) if (g_cmd[i].ser && (!o || g_cmd[i].ser < o->ser)) o = &g_cmd[i]; if (!o || vkGetFenceStatus(g_dev, o->f) == VK_NOT_READY) break; finished(o); } empty_bin(); }
static void wait_for(uint64_t ser) {                                       /* until everything up to that number is finished */
    for (;;) { cmd *o = 0; for (int i = 0; i < NCMD; i++) if (g_cmd[i].ser && (!o || g_cmd[i].ser < o->ser)) o = &g_cmd[i]; if (!o || g_done >= ser) break;
        VkResult r = vkWaitForFences(g_dev, 1, &o->f, 1, 5000000000ull); if (r == VK_TIMEOUT) { ONCE("the GPU has not answered for 5 s\n"); continue; } if (bad(r, "waiting for the GPU")) { finished(o); break; } finished(o); }
    empty_bin(); }
static cmd *cur(void) {
    if (g_c) return g_c; cmd *c = &g_cmd[g_ci]; g_ci = (g_ci + 1) % NCMD; if (c->ser) wait_for(c->ser);
    if (!c->pool) { VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, 0, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, g_fam}; bad(vkCreateCommandPool(g_dev, &pi, 0, &c->pool), "command pool"); VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, 0, c->pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 2}; VkCommandBuffer b[2]; bad(vkAllocateCommandBuffers(g_dev, &ai, b), "command buffers"); c->up = b[0]; c->c = b[1];
        VkFenceCreateInfo fi_ = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; vkCreateFence(g_dev, &fi_, 0, &c->f); VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, 0, 0, VK_QUERY_TYPE_OCCLUSION, NQ}; bad(vkCreateQueryPool(g_dev, &qi, 0, &c->q), "query pool"); }
    else { vkResetFences(g_dev, 1, &c->f); vkResetCommandPool(g_dev, c->pool, 0); }
    c->nq = 0; c->upon = 0; VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT}; vkBeginCommandBuffer(c->c, &bi); vkCmdResetQueryPool(c->c, c->q, 0, NQ); return g_c = c; }
static VkCommandBuffer cb(void) { return cur()->c; }
static VkCommandBuffer upcb(void) { cmd *c = cur(); if (!c->upon) { c->upon = 1; VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, 0, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT}; vkBeginCommandBuffer(c->up, &bi); } return c->up; }
static void clears(void), end_pass(void); static int nclr;
/* What was written by copies and by shaders and not made visible yet, and which stages have read or run since: the next work that needs an order gets one barrier. */
static VkPipelineStageFlags g_wst, g_ran; static VkAccessFlags g_wac;
static void order(int writes) {
    if (!g_wst && !(writes && g_ran)) return; end_pass();
    VkMemoryBarrier b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, g_wac, VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT};
    vkCmdPipelineBarrier(cb(), g_wst | (writes ? g_ran : 0), VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0, 0, 0, 0); g_wst = 0; g_wac = 0; if (writes) g_ran = 0; }
static void wrote(VkPipelineStageFlags s, VkAccessFlags a) { g_wst |= s; g_wac |= a; }
static void end_enc(void) { if (g_c) end_pass(); }
static void send_work(int wait, VkSemaphore acq, VkSemaphore rel) {
    if (nclr) clears(); if (g_c) { end_pass(); cmd *c = g_c;
        VkMemoryBarrier b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, 0, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT}; vkCmdPipelineBarrier(c->c, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, 0, 0, 0);
        bad(vkEndCommandBuffer(c->c), "recording"); VkCommandBuffer v[2]; uint32_t n = 0; if (c->upon) { vkEndCommandBuffer(c->up); v[n++] = c->up; } v[n++] = c->c; VkPipelineStageFlags ws = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo s = {VK_STRUCTURE_TYPE_SUBMIT_INFO, 0, acq ? 1 : 0, &acq, &ws, n, v, rel ? 1 : 0, &rel}; bad(vkQueueSubmit(g_q, 1, &s, c->f), "submit"); c->ser = g_ser++; g_c = 0; g_upbytes = 0; }
    if (wait) wait_for(g_ser - 1); else poll_done(); }
static void flush(int wait) { send_work(wait, 0, 0); }

/* ---- buffers: all where the program can write */
static vbuf *newbuf(uint32_t n) {
    static uint32_t bits; vbuf *b = calloc(1, sizeof *b); b->len = n = (n + 255) & ~255u; if (!n) b->len = n = 256;
    VkBufferCreateInfo i = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, 0, 0, n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT};
    if (bad(vkCreateBuffer(g_dev, &i, 0, &b->b), "buffer")) { free(b); return 0; } VkMemoryRequirements r; vkGetBufferMemoryRequirements(g_dev, b->b, &r); if (!bits) bits = r.memoryTypeBits;
    if (!getmem(&r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &b->m)) { vkDestroyBuffer(g_dev, b->b, 0); free(b); return 0; }
    vkBindBufferMemory(g_dev, b->b, b->m.b->m, b->m.at); b->map = b->m.b->map + b->m.at; return b; }
/* one the program discards comes back once the GPU is past it (as in w64/d3d11.m) */
static struct { uint32_t len; struct { vbuf *b; uint64_t ser; } *q; uint32_t at, n, cap; } g_pool[256]; static uint64_t g_pooled;
static vbuf *renewed(vbuf *old, uint32_t bind) {
    uint32_t len = old->len, h = (len >> 8) * 2654435761u >> 24, k = 0; while (k < 256 && g_pool[(h + k) & 255].len && g_pool[(h + k) & 255].len != len) k++;
    if (k == 256 || bind & ~7u) { bin_(G_BUF, old); return newbuf(len); }
    typeof(&g_pool[0]) p = &g_pool[(h + k) & 255]; p->len = len; vbuf *b = 0; if (p->n && p->q[p->at].ser <= g_done) { b = p->q[p->at].b; p->at = (p->at + 1) % p->cap; p->n--; g_pooled -= len; }
    if (g_pooled + len > 64u << 20) bin_(G_BUF, old); else {
        if (p->n == p->cap) { uint32_t c = p->cap ? 2 * p->cap : 8; typeof(p->q) q = malloc(c * sizeof *q); for (uint32_t i = 0; i < p->n; i++) q[i] = p->q[(p->at + i) % p->cap]; free(p->q); p->q = q; p->cap = c; p->at = 0; }
        uint32_t e = (p->at + p->n++) % p->cap; p->q[e].b = old; p->q[e].ser = g_ser; g_pooled += len; }
    return b ? b : newbuf(len); }

/* ---- formats */
typedef struct { VkFormat f; uint32_t bpp, blk, aspect; } fmtinfo;
#define DS8 VK_FORMAT_D32_SFLOAT_S8_UINT
static fmtinfo fi(uint32_t f, int depth) {
#define F(n, p, b, k) case n: return (fmtinfo){VK_FORMAT_##p, b, k, 1};
#define D(n, p, b, a) case n: return (fmtinfo){VK_FORMAT_##p, b, 1, a};
    if (depth) switch (f) { case 39: case 40: case 41: return (fmtinfo){VK_FORMAT_D32_SFLOAT, 4, 1, 2}; case 53: case 54: case 55: case 56: return (fmtinfo){VK_FORMAT_D16_UNORM, 2, 1, 2}; }
    switch (f) {
    F(1, R32G32B32A32_SFLOAT, 16, 1) F(2, R32G32B32A32_SFLOAT, 16, 1) F(3, R32G32B32A32_UINT, 16, 1) F(4, R32G32B32A32_SINT, 16, 1) F(9, R16G16B16A16_SFLOAT, 8, 1) F(10, R16G16B16A16_SFLOAT, 8, 1) F(11, R16G16B16A16_UNORM, 8, 1) F(12, R16G16B16A16_UINT, 8, 1) F(13, R16G16B16A16_SNORM, 8, 1) F(14, R16G16B16A16_SINT, 8, 1)
    F(15, R32G32_SFLOAT, 8, 1) F(16, R32G32_SFLOAT, 8, 1) F(17, R32G32_UINT, 8, 1) F(18, R32G32_SINT, 8, 1) D(19, D32_SFLOAT_S8_UINT, 8, 6) D(20, D32_SFLOAT_S8_UINT, 8, 6) D(21, D32_SFLOAT_S8_UINT, 8, 6) D(22, D32_SFLOAT_S8_UINT, 8, 6)
    F(23, A2B10G10R10_UNORM_PACK32, 4, 1) F(24, A2B10G10R10_UNORM_PACK32, 4, 1) F(25, A2B10G10R10_UINT_PACK32, 4, 1) F(26, B10G11R11_UFLOAT_PACK32, 4, 1)
    F(27, R8G8B8A8_UNORM, 4, 1) F(28, R8G8B8A8_UNORM, 4, 1) F(29, R8G8B8A8_SRGB, 4, 1) F(30, R8G8B8A8_UINT, 4, 1) F(31, R8G8B8A8_SNORM, 4, 1) F(32, R8G8B8A8_SINT, 4, 1) F(33, R16G16_SFLOAT, 4, 1) F(34, R16G16_SFLOAT, 4, 1) F(35, R16G16_UNORM, 4, 1) F(36, R16G16_UINT, 4, 1) F(37, R16G16_SNORM, 4, 1) F(38, R16G16_SINT, 4, 1)
    F(39, R32_SFLOAT, 4, 1) D(40, D32_SFLOAT, 4, 2) F(41, R32_SFLOAT, 4, 1) F(42, R32_UINT, 4, 1) F(43, R32_SINT, 4, 1) D(44, D32_SFLOAT_S8_UINT, 8, 6) D(45, D32_SFLOAT_S8_UINT, 8, 6) D(46, D32_SFLOAT_S8_UINT, 8, 6) D(47, D32_SFLOAT_S8_UINT, 8, 6)
    F(48, R8G8_UNORM, 2, 1) F(49, R8G8_UNORM, 2, 1) F(50, R8G8_UINT, 2, 1) F(51, R8G8_SNORM, 2, 1) F(52, R8G8_SINT, 2, 1) F(53, R16_SFLOAT, 2, 1) F(54, R16_SFLOAT, 2, 1) D(55, D16_UNORM, 2, 2) F(56, R16_UNORM, 2, 1) F(57, R16_UINT, 2, 1) F(58, R16_SNORM, 2, 1) F(59, R16_SINT, 2, 1)
    F(60, R8_UNORM, 1, 1) F(61, R8_UNORM, 1, 1) F(62, R8_UINT, 1, 1) F(63, R8_SNORM, 1, 1) F(64, R8_SINT, 1, 1) F(65, R8_UNORM, 1, 1) F(67, E5B9G9R9_UFLOAT_PACK32, 4, 1) F(85, R5G6B5_UNORM_PACK16, 2, 1) F(86, A1R5G5B5_UNORM_PACK16, 2, 1)
    F(70, BC1_RGBA_UNORM_BLOCK, 8, 4) F(71, BC1_RGBA_UNORM_BLOCK, 8, 4) F(72, BC1_RGBA_SRGB_BLOCK, 8, 4) F(73, BC2_UNORM_BLOCK, 16, 4) F(74, BC2_UNORM_BLOCK, 16, 4) F(75, BC2_SRGB_BLOCK, 16, 4) F(76, BC3_UNORM_BLOCK, 16, 4) F(77, BC3_UNORM_BLOCK, 16, 4) F(78, BC3_SRGB_BLOCK, 16, 4)
    F(79, BC4_UNORM_BLOCK, 8, 4) F(80, BC4_UNORM_BLOCK, 8, 4) F(81, BC4_SNORM_BLOCK, 8, 4) F(82, BC5_UNORM_BLOCK, 16, 4) F(83, BC5_UNORM_BLOCK, 16, 4) F(84, BC5_SNORM_BLOCK, 16, 4) F(94, BC6H_UFLOAT_BLOCK, 16, 4) F(95, BC6H_UFLOAT_BLOCK, 16, 4) F(96, BC6H_SFLOAT_BLOCK, 16, 4) F(97, BC7_UNORM_BLOCK, 16, 4) F(98, BC7_UNORM_BLOCK, 16, 4) F(99, BC7_SRGB_BLOCK, 16, 4)
    F(87, B8G8R8A8_UNORM, 4, 1) F(88, B8G8R8A8_UNORM, 4, 1) F(90, B8G8R8A8_UNORM, 4, 1) F(91, B8G8R8A8_SRGB, 4, 1) F(92, B8G8R8A8_UNORM, 4, 1) F(93, B8G8R8A8_SRGB, 4, 1)
    }
    return (fmtinfo){0, 0, 1, 1}; }
static VkFormat vf(uint32_t f) { switch (f) { case 6: return VK_FORMAT_R32G32B32_SFLOAT; case 7: return VK_FORMAT_R32G32B32_UINT; case 8: return VK_FORMAT_R32G32B32_SINT; case 1: case 9: case 15: case 23: case 27: case 33: case 39: case 48: case 53: case 60: return 0; } fmtinfo q = fi(f, 0); return q.aspect == 1 && q.blk == 1 ? q.f : 0; }
/* what a format can be used for, asked once: Unity wants to know in every frame */
static uint32_t usable(VkFormat f) { static struct { uint32_t k, known; } s[256]; if (f >= 256) return 0; if (!s[f].known) { VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(g_phys, f, &p); s[f].k = p.optimalTilingFeatures; s[f].known = 1; } return s[f].k; }
static uint32_t fsize(uint32_t f) { if (f >= 5 && f <= 8) return 12; return fi(f, 0).bpp; }
static uint32_t mipd(uint32_t v, uint32_t m) { v >>= m; return v ? v : 1; }
static void pitch(const obj *t, uint32_t m, uint32_t *row, uint32_t *rows) { fmtinfo f = fi(t->fmt, t->bind & 0x40); *row = (mipd(t->w, m) + f.blk - 1) / f.blk * f.bpp; *rows = (mipd(t->h, m) + f.blk - 1) / f.blk; }
/* made without a type, or written as an image: may be looked at in another format */
static int recast(uint32_t fmt, uint32_t bind) { switch (fmt) { case 1: case 9: case 15: case 23: case 27: case 33: case 39: case 48: case 53: case 60: case 70: case 73: case 76: case 79: case 82: case 90: case 92: case 94: case 97: return 1; } return bind & 0x80 && fi(fmt, 0).aspect == 1; }

/* ---- the state an image is in, for each of its levels and slices */
enum { L_NONE, L_READ, L_COLOR, L_DEPTH, L_GEN, L_SRC, L_DST, L_MIXED = 255 };
static const VkImageLayout LAY[] = {VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
#define SHADERS (VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)
#define FRAGTESTS (VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT)
static const struct { VkPipelineStageFlags s; VkAccessFlags w, r; } ST[] = {{VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, 0}, {SHADERS, 0, VK_ACCESS_SHADER_READ_BIT}, {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT},
    {FRAGTESTS, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT}, {SHADERS | FRAGTESTS | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT},
    {VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_READ_BIT}, {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, 0}};
static void barrier(VkCommandBuffer c, vimg *i, uint32_t m, uint32_t nm, uint32_t s, uint32_t ns, int from, int to, VkPipelineStageFlags at) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, ST[from].w, ST[to].r | ST[to].w, LAY[from], LAY[to], VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, i->im, {i->aspect, m, nm, s, ns}};
    vkCmdPipelineBarrier(c, ST[from].s, to == L_READ && at ? at : ST[to].s, 0, 0, 0, 0, 0, 1, &b); }
/* puts part of an image in a state; ends the pass when there is something to do. at: the shader stages that will read it */
static void want(vimg *i, uint32_t m, uint32_t nm, uint32_t s, uint32_t ns, int to, VkPipelineStageFlags at) {
    if (i->all == to && !(to == L_READ && at & ~i->seen)) return; uint32_t M = i->mips; int again = 0;
    if (i->all != L_MIXED) { int from = i->all; if (from == to) again = 1; end_pass(); if (nm == M && ns == i->layers) { barrier(cb(), i, 0, M, 0, ns, from, to, at); i->all = (uint8_t)to; i->seen = again ? i->seen | at : at; return; } if (again) { barrier(cb(), i, 0, M, 0, i->layers, from, to, at); i->seen |= at; return; } memset(i->lay, from, (size_t)M * i->layers); i->all = L_MIXED; }
    int same = 1; for (uint32_t k = s; k < s + ns; k++) for (uint32_t j = m; j < m + nm; j++) same &= i->lay[k * M + j] == to; if (same && !(to == L_READ && at & ~i->seen)) return;
    end_pass(); for (uint32_t j = m; j < m + nm; j++) for (uint32_t k = s; k < s + ns; ) { int from = i->lay[k * M + j]; uint32_t e = k; while (e < s + ns && i->lay[e * M + j] == from) i->lay[e++ * M + j] = (uint8_t)to; barrier(cb(), i, j, 1, k, e - k, from, to, to == L_READ ? SHADERS : 0); k = e; }
    if (to == L_READ) i->seen = SHADERS; for (uint32_t k = 0; k < M * i->layers; k++) if (i->lay[k] != to) return; i->all = (uint8_t)to; }

/* ---- creation */
static uint32_t mkbuffer(const uint32_t *d, void **init_, obj **out) { POOL;
    if (!out) return 1; obj *o = mk(K_BUF, "ID3D11Buffer", "ID3D11DeviceChild ID3D11Resource"); o->size = d[0]; o->usage = d[1]; o->bind = d[2]; o->cpu = d[3]; o->misc = d[4]; o->stride = d[5];
    o->buf = newbuf(d[0]); if (!o->buf) { free(o); return 0x8007000eu; } if (init_ && init_[0]) memcpy(o->buf->map, init_[0], d[0]); else memset(o->buf->map, 0, o->buf->len);
    *out = o; return 0; }
M(ID3D11Device, CreateBuffer, uint32_t, obj *t, const uint32_t *d, void **init, obj **out) { return mkbuffer(d, init, out); }
static uint32_t layer_of(const obj *o, uint32_t a) { return o->dim == 3 ? 0 : a; }
static void copy_in(VkCommandBuffer c, obj *o, uint32_t m, uint32_t a, vbuf *b, uint64_t off, uint32_t rowlen, const uint32_t box[6]) {
    VkBufferImageCopy r = {off, rowlen, 0, {o->tex->aspect == 6 ? 2 : o->tex->aspect, m, layer_of(o, a), 1}, {(int32_t)box[0], (int32_t)box[1], (int32_t)box[2]}, {box[3] - box[0], box[4] - box[1], box[5] - box[2]}}; vkCmdCopyBufferToImage(c, b->b, o->tex->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r); }
static int g_nobc;
static void upload(obj *o, uint32_t sub, const uint8_t *p, uint32_t rowp, uint32_t slp, const uint32_t *box, int creating) {
    uint32_t m = sub % o->mips, a = sub / o->mips; fmtinfo f = fi(o->fmt, o->bind & 0x40); uint32_t W = mipd(o->w, m), H = mipd(o->h, m), D_ = o->dim == 3 ? mipd(o->d, m) : 1, bx[6] = {0, 0, 0, W, H, D_}; if (box) memcpy(bx, box, 24); if (bx[3] > W) bx[3] = W; if (bx[4] > H) bx[4] = H; if (bx[3] <= bx[0] || bx[4] <= bx[1] || bx[5] <= bx[2]) return;
    uint32_t w = bx[3] - bx[0], h = bx[4] - bx[1], d = bx[5] - bx[2], row = (w + f.blk - 1) / f.blk * f.bpp, rows = (h + f.blk - 1) / f.blk; int ds = f.aspect == 6, d24 = ds && o->fmt >= 44; if (ds) row = w * 4;
    vbuf *b; { POOL; b = newbuf(row * rows * d); } if (!b) { SAY("upload skipped: format %u, %ux%ux%u\n", o->fmt, w, h, d); return; }
    for (uint32_t k = 0; k < d; k++) for (uint32_t r = 0; r < rows; r++) { const uint8_t *s = p + (size_t)k * slp + (size_t)r * rowp; uint8_t *t = b->map + (size_t)(k * rows + r) * row;
        if (!ds) memcpy(t, s, row); else for (uint32_t c = 0; c < w; c++) ((float *)t)[c] = d24 ? (float)(((const uint32_t *)s)[c] & 0xffffff) / 16777215.f : ((const float *)s)[2 * c]; }
    POOL; if (creating) copy_in(upcb(), o, m, a, b, 0, 0, bx); else { if (nclr) clears(); want(o->tex, m, 1, layer_of(o, a), 1, L_DST, 0); order(1); copy_in(cb(), o, m, a, b, 0, 0, bx); wrote(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT); }
    bin_(G_BUF, b); g_upbytes += b->len; if (creating && g_upbytes > 96u << 20) { end_pass(); flush(0); } }
static uint32_t mktex(int dim, uint32_t w, uint32_t h, uint32_t dep, uint32_t mips, uint32_t arr, uint32_t fmt, uint32_t samp, uint32_t usage, uint32_t bind, uint32_t cpu, uint32_t misc, uint64_t *init_, obj **out) {
    fmtinfo f = fi(fmt, bind & 0x40); if (!f.f) { SAY("texture format %u not handled\n", fmt); return E_INVALIDARG; }
    uint32_t mx = w > h ? w : h; if (dim == 3 && dep > mx) mx = dep; if (!mx) return E_INVALIDARG; uint32_t full = 32 - (uint32_t)__builtin_clz(mx); if (!mips) mips = full; if (!out) return 1; if (!arr) arr = 1; if (!samp) samp = 1;
    static const char *const nm[] = {0, "ID3D11Texture1D", "ID3D11Texture2D", "ID3D11Texture3D"}; obj *o = mk(K_TEX, nm[dim], "ID3D11DeviceChild ID3D11Resource");
    o->w = w; o->h = h; o->d = dep; o->mips = mips; o->arr = arr; o->fmt = fmt; o->samples = samp; o->dim = (uint32_t)dim; o->usage = usage; o->bind = bind; o->cpu = cpu; o->misc = misc;
    if (usage == 3 || usage == 2) { uint32_t n = 0; for (uint32_t a = 0; a < arr; a++) for (uint32_t m = 0; m < mips; m++) { uint32_t r, rs; pitch(o, m, &r, &rs); r = (r + 255) & ~255u; o->stgpitch[m] = r; if (a * mips + m < 512) o->stgoff[a * mips + m] = n; n += r * rs * (dim == 3 ? mipd(dep, m) : 1); } POOL; o->stg = newbuf(n); if (!o->stg) return 0x8007000eu; }
    if (usage == 3) { if (init_) for (uint32_t s = 0; s < arr * mips; s++) { uint32_t r, rs; pitch(o, s % mips, &r, &rs); for (uint32_t y = 0; y < rs; y++) memcpy(o->stg->map + o->stgoff[s] + y * o->stgpitch[s % mips], (uint8_t *)init_[2 * s] + y * (uint32_t)init_[2 * s + 1], r); } *out = o; return 0; }
    int att = bind & 0x60 || (misc & 1 && f.blk == 1); uint32_t us = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (bind & 0x40 || f.aspect != 1 ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : att ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0) | (bind & 0x80 ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    VkFormat vfm = f.f; if (vfm == VK_FORMAT_R8G8B8A8_SRGB && bind & 0x80) vfm = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageCreateInfo i = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, 0, (recast(fmt, bind) ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | (bind & 0x80 ? VK_IMAGE_CREATE_EXTENDED_USAGE_BIT : 0) : 0) | (misc & 4 && arr % 6 == 0 ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0) | (dim == 3 && att ? VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT : 0), dim == 3 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D, vfm, {w, h, dim == 3 ? dep : 1}, mips, arr, (VkSampleCountFlagBits)samp, VK_IMAGE_TILING_OPTIMAL, us, VK_SHARING_MODE_EXCLUSIVE, 0, 0, VK_IMAGE_LAYOUT_UNDEFINED};
    VkImageFormatProperties ip; if (vkGetPhysicalDeviceImageFormatProperties(g_phys, i.format, i.imageType, i.tiling, i.usage, i.flags, &ip)) { i.usage &= ~(uint32_t)VK_IMAGE_USAGE_STORAGE_BIT; if (vkGetPhysicalDeviceImageFormatProperties(g_phys, i.format, i.imageType, i.tiling, i.usage, i.flags, &ip)) { i.usage &= ~(uint32_t)(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT); i.flags &= ~(uint32_t)VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT; if (vkGetPhysicalDeviceImageFormatProperties(g_phys, i.format, i.imageType, i.tiling, i.usage, i.flags, &ip)) { SAY("this GPU has no textures of format %u (bind %#x)\n", fmt, bind); return E_INVALIDARG; } } ONCE("format %u: not everything the program asked for (bind %#x)\n", fmt, bind); }
    vimg *g = calloc(1, sizeof *g); g->f = i.format; g->mips = mips; g->layers = arr; g->aspect = f.aspect; g->usage = i.usage; g->lay = calloc(mips * arr, 1);
    { POOL; if (bad(vkCreateImage(g_dev, &i, 0, &g->im), "image")) return E_FAIL; VkMemoryRequirements r; vkGetImageMemoryRequirements(g_dev, g->im, &r); if (!getmem(&r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1, &g->m)) return 0x8007000eu; bad(vkBindImageMemory(g_dev, g->im, g->m.b->m, g->m.at), "image memory"); o->tex = g;
      if (init_) barrier(upcb(), g, 0, mips, 0, arr, L_NONE, L_DST, 0); }
    if (init_) { for (uint32_t s = 0; s < arr * mips; s++) if (init_[2 * s]) upload(o, s, (void *)init_[2 * s], (uint32_t)init_[2 * s + 1], (uint32_t)(init_[2 * s + 1] >> 32), 0, 1); POOL; barrier(upcb(), g, 0, mips, 0, arr, L_DST, L_READ, 0); g->all = L_READ; g->seen = SHADERS; }
    *out = o; return 0; }
M(ID3D11Device, CreateTexture2D, uint32_t, obj *t, const uint32_t *d, uint64_t *i, obj **o) { return mktex(2, d[0], d[1], 1, d[2], d[3], d[4], d[5], d[7], d[8], d[9], d[10], i, o); }
M(ID3D11Device, CreateTexture1D, uint32_t, obj *t, const uint32_t *d, uint64_t *i, obj **o) { return mktex(1, d[0], 1, 1, d[1], d[2], d[3], 1, d[4], d[5], d[6], d[7], i, o); }
M(ID3D11Device, CreateTexture3D, uint32_t, obj *t, const uint32_t *d, uint64_t *i, obj **o) { return mktex(3, d[0], d[1], d[2], d[3], 1, d[4], 1, d[5], d[6], d[7], d[8], i, o); }
static obj *view(int kind, const char *iface, obj *r) { obj *o = mk(kind, iface, "ID3D11DeviceChild ID3D11View"); o->res = r; c_addref(r); return o; }
static VkImageView iview(obj *r, uint32_t fmt, VkImageViewType ty, uint32_t m, uint32_t nm, uint32_t s, uint32_t ns, uint32_t usage, VkFormat *got) {
    vimg *g = r->tex; if (!g) return 0; VkFormat f = fi(fmt, 0).f; uint32_t as = g->aspect; if (as != 1) { f = g->f; if (!(usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) as = fmt == 47 || fmt == 22 ? 4 : 2; } else if (!f || (!recast(r->fmt, r->bind) && f != g->f)) f = g->f; if (got) *got = f;
    VkImageViewUsageCreateInfo u = {VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, 0, usage & g->usage}; if (!u.usage) return 0; VkImageViewCreateInfo i = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &u, 0, g->im, ty, f, {0}, {as, m, nm, s, ns}};
    if (usage == VK_IMAGE_USAGE_SAMPLED_BIT) { if (fmt == 65) i.components = (VkComponentMapping){VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_R}; if (fmt == 88 || fmt == 93) i.components.a = VK_COMPONENT_SWIZZLE_ONE; if (as == 4) i.components = (VkComponentMapping){VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_R}; }
    VkImageView v = 0; POOL; bad(vkCreateImageView(g_dev, &i, 0, &v), "image view"); return v; }
/* the levels and slices of a view, with "all the rest" worked out; 0 if there are none such */
static int range(obj *r, uint32_t *m, uint32_t *nm, uint32_t *s, uint32_t *ns) { if (*m >= r->mips || *s >= r->arr) return 0; if (*nm == ~0u || *nm > r->mips - *m) *nm = r->mips - *m; if (*ns == ~0u || *ns > r->arr - *s) *ns = r->arr - *s; return *nm && *ns; }
static VkImageViewType whole(const obj *r) { return r->dim == 3 ? VK_IMAGE_VIEW_TYPE_3D : r->misc & 4 ? (r->arr > 6 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : VK_IMAGE_VIEW_TYPE_CUBE) : r->arr > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; }
M(ID3D11Device, CreateShaderResourceView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) {
    if (!out) return 1; obj *o = view(K_SRV, "ID3D11ShaderResourceView", r); uint32_t dim = d ? d[1] : 0, f = d && d[0] ? d[0] : r->fmt; o->vfmt = f; if (d) memcpy(o->desc, d, 24); else defdesc(o, r, f, 1);
    if (r->kind == K_BUF) { o->first = d ? d[2] : 0; o->num = d ? d[3] : r->size / (r->stride ? r->stride : 4); o->vdim = 1; *out = o; return 0; }
    uint32_t m = 0, nm = r->mips, s = 0, ns = r->arr; VkImageViewType ty = whole(r);
    if (d) { m = d[2]; nm = d[3]; switch (dim) { case 2: case 4: ty = VK_IMAGE_VIEW_TYPE_2D; ns = 1; break; case 3: case 5: ty = VK_IMAGE_VIEW_TYPE_2D_ARRAY; s = d[4]; ns = d[5]; break; case 6: ty = VK_IMAGE_VIEW_TYPE_2D; m = 0; nm = 1; ns = 1; break; case 7: ty = VK_IMAGE_VIEW_TYPE_2D_ARRAY; m = 0; nm = 1; s = d[2]; ns = d[3]; break; case 8: ty = VK_IMAGE_VIEW_TYPE_3D; ns = 1; break; case 9: ty = VK_IMAGE_VIEW_TYPE_CUBE; ns = 6; break; case 10: ty = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; s = d[4]; ns = d[5] == ~0u ? ~0u : d[5] * 6; break; } }
    if (!range(r, &m, &nm, &s, &ns)) { c_release(o); return E_INVALIDARG; } o->vmip = m; o->vdim = dim; o->sm = m; o->snm = nm; o->ss = s; o->sns = ns; o->ivt = ty; o->iv = iview(r, f, ty, m, nm, s, ns, VK_IMAGE_USAGE_SAMPLED_BIT, 0); if (!o->iv) { c_release(o); return E_FAIL; } *out = o; return 0; }
M(ID3D11Device, CreateUnorderedAccessView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) {
    if (!out) return 1; obj *o = view(K_UAV, "ID3D11UnorderedAccessView", r); uint32_t f = d && d[0] ? d[0] : r->fmt; o->vfmt = f; if (d) memcpy(o->desc, d, 20); else defdesc(o, r, f, 0);
    if (r->kind == K_BUF) { o->first = d ? d[2] : 0; o->num = d ? d[3] : r->size / (r->stride ? r->stride : 4); *out = o; return 0; }
    uint32_t m = d ? d[2] : 0, nm = 1, s = 0, ns = r->arr; VkImageViewType ty = r->dim == 3 ? VK_IMAGE_VIEW_TYPE_3D : r->arr > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; if (d && (d[1] == 4 || d[1] == 2)) { ty = VK_IMAGE_VIEW_TYPE_2D; ns = 1; } if (d && (d[1] == 5 || d[1] == 3)) { ty = VK_IMAGE_VIEW_TYPE_2D_ARRAY; s = d[3]; ns = d[4]; }
    if (!range(r, &m, &nm, &s, &ns)) { c_release(o); return E_INVALIDARG; } o->vmip = m; o->vslice = s; o->vcount = ns; o->sm = m; o->snm = 1; o->ss = s; o->sns = ns; o->ivt = ty; o->iv = iview(r, f, ty, m, 1, s, ns, VK_IMAGE_USAGE_STORAGE_BIT, &o->ivf); *out = o; return o->iv ? 0 : E_FAIL; }
static VkImageView attview(obj *o, obj *r, int depth) { uint32_t n = o->vcount; return iview(r, o->vfmt, n > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, o->vmip, 1, o->vslice, n, depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, &o->ivf); }
M(ID3D11Device, CreateRenderTargetView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) {
    if (!out) return 1; if (!r || !r->tex) return E_INVALIDARG; obj *o = view(K_RTV, "ID3D11RenderTargetView", r); o->vfmt = d && d[0] ? d[0] : r->fmt; o->vcount = r->arr; if (d) memcpy(o->desc, d, 20); else defdesc(o, r, o->vfmt, 0);
    if (d) { uint32_t dim = d[1]; if (dim == 4 || dim == 2) { o->vmip = d[2]; o->vcount = 1; } if (dim == 5 || dim == 3) { o->vmip = d[2]; o->vslice = d[3]; o->vcount = d[4]; } if (dim == 6) o->vcount = 1; if (dim == 7) { o->vslice = d[2]; o->vcount = d[3]; } if (dim == 8) { o->vmip = d[2]; o->vslice = d[3]; o->vcount = d[4]; } }
    uint32_t most = r->dim == 3 ? mipd(r->d, o->vmip) : r->arr; if (o->vmip >= r->mips || o->vslice >= most) { c_release(o); return E_INVALIDARG; } if ((r->dim == 3 && !d) || o->vcount > most - o->vslice) o->vcount = most - o->vslice; o->iv = attview(o, r, 0); *out = o; return o->iv ? 0 : E_FAIL; }
M(ID3D11Device, CreateDepthStencilView, uint32_t, obj *t, obj *r, const uint32_t *d, obj **out) {
    if (!out) return 1; if (!r || !r->tex) return E_INVALIDARG; obj *o = view(K_DSV, "ID3D11DepthStencilView", r); o->vfmt = d && d[0] ? d[0] : r->fmt; o->vcount = d ? 1 : r->arr; if (d) { if (d[1] == 3 || d[1] == 1) o->vmip = d[3]; if (d[1] == 4 || d[1] == 2) { o->vmip = d[3]; o->vslice = d[4]; o->vcount = d[5]; } if (d[1] == 6) { o->vslice = d[3]; o->vcount = d[4]; } }
    if (o->vmip >= r->mips || o->vslice >= r->arr) { c_release(o); return E_INVALIDARG; } if (o->vcount > r->arr - o->vslice) o->vcount = r->arr - o->vslice; o->iv = attview(o, r, 1); *out = o; return o->iv ? 0 : E_FAIL; }
static void drop_fbs(VkImageView v);
static void drop_sets(obj *o);
static WINAPI64 uint32_t c_release(obj *o) {
    uint32_t r = (uint32_t)__sync_sub_and_fetch(&o->ref, 1); if (r || o->kind == K_DEV || o->kind == K_CTX || o->kind == K_FACTORY || o->kind == K_ADAPTER) return r; obj *res = o->res;
    { POOL; if (o->iv && (o->kind == K_RTV || o->kind == K_DSV)) drop_fbs(o->iv); bin_(G_BUF, o->buf); bin_(G_BUF, o->stg); bin_(G_IMG, o->tex); bin_(G_VIEW, o->iv); bin_(G_VIEW, o->alt); bin_(G_BVIEW, o->bv); bin_(G_MOD, o->mod); bin_(G_SAMP, o->ss_); drop_sets(o); bin_(G_DSL, o->dsl); bin_(G_PIPE, o->cps); bin_(G_PL, o->cpl); unbind(o); }
    free(o->shadow); if (o->kind == K_SH) free((void *)o->code); free(o); if (res) c_release(res); return 0; }

/* ---- shaders */
static uint64_t fnv(const uint8_t *p, uint64_t n) { uint64_t h = 0xcbf29ce484222325ull; while (n--) { h ^= *p++; h *= 0x100000001b3ull; } return h; }
struct ent { uint64_t h, gh; uint32_t kind, nw; uint64_t at; uint32_t z, n; uint64_t code; };
static const uint8_t *g_spk; static const struct ent *g_ents; static uint32_t g_nents;
/* A library beside the game's files comes first. The app has its own inside it: a stored member of the package, which is a zip. */
static int spk_in_zip(int d, uint64_t size, uint64_t *at, uint64_t *n) {
    static uint8_t tail[65557]; uint64_t k = size < sizeof tail ? size : sizeof tail; if (pread(d, tail, k, (off_t)(size - k)) != (ssize_t)k) return 0; int64_t i = (int64_t)k - 22; while (i >= 0 && memcmp(tail + i, "PK\5\6", 4)) i--; if (i < 0) return 0;
    uint32_t len, off; memcpy(&len, tail + i + 12, 4); memcpy(&off, tail + i + 16, 4); uint8_t *c = malloc(len); int ok = 0; if (pread(d, c, len, off) == (ssize_t)len) for (uint32_t p = 0; p + 46 <= len; ) { uint16_t m, nl, xl, cl; uint32_t z, h; memcpy(&m, c + p + 10, 2); memcpy(&z, c + p + 20, 4); memcpy(&nl, c + p + 28, 2); memcpy(&xl, c + p + 30, 2); memcpy(&cl, c + p + 32, 2); memcpy(&h, c + p + 42, 4);
        if (!m && nl == 18 && !memcmp(c + p + 46, "assets/shaders.spk", 18)) { uint8_t l[30]; if (pread(d, l, 30, h) == 30) { uint16_t a, b; memcpy(&a, l + 26, 2); memcpy(&b, l + 28, 2); *at = (uint64_t)h + 30 + a + b; *n = z; ok = 1; } break; } p += 46u + nl + xl + cl; }
    free(c); return ok; }
static void open_shaders(void) {
    char p[600]; const char *dir = getenv("W64_SHADERS"), *root = getenv("W64_ROOT"); snprintf(p, sizeof p, "%s/shaders.spk", root ? root : "."); int d = open(p, O_RDONLY | O_CLOEXEC); if (d < 0 && dir) { snprintf(p, sizeof p, "%s", dir); d = open(p, O_RDONLY | O_CLOEXEC); }
    struct stat s; if (d < 0 || fstat(d, &s) || s.st_size < 32) { SAY("no shaders: %s: %s\n", p, strerror(errno)); if (d >= 0) close(d); return; } uint64_t at = 0, n = (uint64_t)s.st_size; char m4[4]; if (pread(d, m4, 4, 0) == 4 && !memcmp(m4, "PK\3\4", 4) && !spk_in_zip(d, n, &at, &n)) { SAY("%s has no shaders in it\n", p); close(d); return; }
    uint64_t pg = at & 65535; uint8_t *m = mmap(0, n + pg, PROT_READ, MAP_PRIVATE, d, (off_t)(at - pg)); close(d); if (m == MAP_FAILED || memcmp(m + pg, "SPK1", 4)) { SAY("%s is not a shader library\n", p); return; } g_spk = m + pg; g_nents = ((const uint32_t *)g_spk)[1]; g_ents = (const struct ent *)(g_spk + 8); }
static const struct ent *find_shader(uint64_t h, uint64_t gh) { uint32_t a = 0, b = g_nents; while (a < b) { uint32_t m = (a + b) / 2; const struct ent *e = &g_ents[m]; if (e->h < h || (e->h == h && e->gh < gh)) a = m + 1; else b = m; } return a < g_nents && g_ents[a].h == h && g_ents[a].gh == gh ? &g_ents[a] : 0; }
static void set_ent(obj *o, const struct ent *e) { o->e = e; if (!e->nw) return; const uint32_t *w = (const uint32_t *)(g_spk + e->at); o->nb = (int)*w++; o->b = (const bd *)w; w += 6 * o->nb; o->na = (int)*w++; o->a = (const attr *)w; o->more = w + 11 * o->na; }
static uint32_t mkshader(const char *k, const char *iface, const void *code, uint64_t n, obj **out) {
    if (!out) return 1; uint64_t h = fnv(code, n); obj *o = mk(K_SH, iface, "ID3D11DeviceChild"); snprintf(o->name, 40, "%s_%016llx", k, (unsigned long long)h); o->code = memcpy(malloc(n), code, n); o->ncode = n; static _Atomic uint64_t uid; o->uid = ++uid;
    const struct ent *e = find_shader(h, 0); if (e) set_ent(o, e); else o->lazy = 1; *out = o; return 0; }
static void need(obj *o) {                                             /* one the library lacks is reported when it is first used, and kept for the next library */
    if (!o || !o->lazy) return; o->lazy = 0; SAY("MISSING SHADER %s\n", o->name); const char *root = getenv("W64_ROOT"); char p[600]; snprintf(p, sizeof p, "%s/learned", root ? root : "."); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/learned/%s.dxbc", root ? root : ".", o->name); FILE *f = fopen(p, "wb"); if (f) { fwrite(o->code, 1, o->ncode, f); fclose(f); } }
static VkShaderModule module(obj *o) {
    if (o->mod || !o->e || !o->e->n) return o->mod; uLongf n = o->e->n; uint32_t *w = malloc(n); if (uncompress((Bytef *)w, &n, g_spk + o->e->code, o->e->z) != Z_OK) SAY("%s is damaged\n", o->name);
    VkShaderModuleCreateInfo i = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, 0, 0, n, w}; bad(vkCreateShaderModule(g_dev, &i, 0, &o->mod), o->name); free(w); return o->mod; }
static const VkDescriptorType DT[] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_SAMPLER};
static VkDescriptorType dtype(const bd *b) { return b->dim == 1 && b->what == 1 ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : b->dim == 1 && b->what == 3 ? VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER : DT[b->what]; }
static VkDescriptorSetLayout dsl(obj *o) {
    static VkDescriptorSetLayout none; VkDescriptorSetLayout *l = o ? &o->dsl : &none; if (*l) return *l; VkDescriptorSetLayoutBinding b[256]; int n = o ? o->nb : 0;
    for (int i = 0; i < n; i++) b[i] = (VkDescriptorSetLayoutBinding){o->b[i].at, dtype(&o->b[i]), 1, o->name[0] == 'v' ? VK_SHADER_STAGE_VERTEX_BIT : o->name[0] == 'p' ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_COMPUTE_BIT, 0};
    VkDescriptorSetLayoutCreateInfo i = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, 0, 0, (uint32_t)n, b}; bad(vkCreateDescriptorSetLayout(g_dev, &i, 0, l), "descriptor layout"); return *l; }
static VkCompareOp cmpf(uint32_t f) { return f ? (VkCompareOp)(f - 1) : VK_COMPARE_OP_ALWAYS; }
M(ID3D11Device, CreateDepthStencilState, uint32_t, obj *t, const uint32_t *d, obj **o) { return mkstate(K_DS, "ID3D11DepthStencilState", d, 52, o); }
M(ID3D11Device, CreateSamplerState, uint32_t, obj *t, const uint32_t *d, obj **out) {
    uint32_t r = mkstate(K_SAMP, "ID3D11SamplerState", d, 52, out); if (r) return r; const float *f = (const void *)d; static const VkSamplerAddressMode a[] = {0, VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, 0, 0}; int an = d[0] & 0x40 && g_feat.samplerAnisotropy && d[5] > 1; float lo = f[11] > 0 ? f[11] : 0;
    VkSamplerCreateInfo s = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, 0, 0, d[0] & 4 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, d[0] & 0x10 ? VK_FILTER_LINEAR : VK_FILTER_NEAREST, d[0] & 1 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST, a[d[1] & 7], a[d[2] & 7], a[d[3] & 7], f[4] < -g_prop.limits.maxSamplerLodBias ? -g_prop.limits.maxSamplerLodBias : f[4] > g_prop.limits.maxSamplerLodBias ? g_prop.limits.maxSamplerLodBias : f[4], (VkBool32)an, an ? (float)d[5] : 1, (d[0] & 0x80) != 0, d[0] & 0x80 ? cmpf(d[6]) : VK_COMPARE_OP_NEVER, lo, f[12] > lo ? f[12] : lo, f[10] > .5f ? (f[7] > .5f ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK) : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, 0};
    POOL; bad(vkCreateSampler(g_dev, &s, 0, &(*out)->ss_), "sampler"); return 0; }
M(ID3D11Device, CheckFormatSupport, uint32_t, obj *t, uint32_t f, uint32_t *o) { fmtinfo q = fi(f, 0); int vx = vf(f) != 0; if (!q.f && !vx) { *o = 0; return E_FAIL; }  int dep = f == 20 || f == 40 || f == 45 || f == 55; uint32_t k = q.f ? usable(q.f) : 0;
    if (!k && !vx) { *o = 0; return E_FAIL; } *o = (vx ? 2 : 0) | (k & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT ? 0x70 | 0x100 | 0x200 | 0x400 | 0x800 : 0) | (dep ? 0x10000 : k & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT ? 0x4000 | 0x8000 | 0x200000 | 0x400000 | 0x1000 : 0) | (f == 57 || f == 42 ? 4 : 0) | 0x800000; switch (f) { case 10: case 28: case 41: case 42: case 43: case 54: case 61: if (k & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) *o |= 0x02000000u; } return 0; }
M(ID3D11Device, CheckMultisampleQualityLevels, uint32_t, obj *t, uint32_t f, uint32_t n, uint32_t *o) { *o = n && !(n & (n - 1)) && g_prop.limits.framebufferColorSampleCounts & g_prop.limits.framebufferDepthSampleCounts & n && fi(f, 0).f ? 1 : 0; return 0; }

/* ---- passes */
typedef struct { uint32_t f[9], samples, load; } rpkey;      /* load: for each attachment 1 clear; bits 9 the stencil is cleared; from 16: seen by a shader at the same time */
static VkRenderPass rpass(const rpkey *k) {
    static struct { rpkey k; VkRenderPass p; } T[512]; static int n; uint64_t h = mix(1, k, sizeof *k); for (uint32_t i = h % 512, c = 0; c < 512; i = (i + 1) % 512, c++) { if (T[i].p) { if (!memcmp(&T[i].k, k, sizeof *k)) return T[i].p; continue; }
        VkAttachmentDescription a[9]; VkAttachmentReference cr[8], dr; uint32_t na = 0, top = 0; for (int j = 0; j < 9; j++) { if (j < 8) cr[j] = (VkAttachmentReference){VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED}; if (!k->f[j]) continue; int d = j == 8; VkImageLayout l = k->load >> 16 >> j & 1 ? VK_IMAGE_LAYOUT_GENERAL : d ? LAY[L_DEPTH] : LAY[L_COLOR]; int s8 = k->f[j] == DS8;
            a[na] = (VkAttachmentDescription){0, (VkFormat)k->f[j], (VkSampleCountFlagBits)k->samples, k->load >> j & 1 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, s8 ? (k->load >> 9 & 1 ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD) : VK_ATTACHMENT_LOAD_OP_DONT_CARE, s8 ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE, l, l}; if (d) dr = (VkAttachmentReference){na, l}; else { cr[j] = (VkAttachmentReference){na, l}; top = (uint32_t)j + 1; } na++; }
        VkSubpassDescription s = {0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, 0, top, cr, 0, k->f[8] ? &dr : 0, 0, 0}; VkPipelineStageFlags at = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | FRAGTESTS; VkAccessFlags w = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkSubpassDependency e[1] = {{VK_SUBPASS_EXTERNAL, 0, at, at, w, w | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, 0}}; VkRenderPassCreateInfo i = {VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, 0, 0, na, a, 1, &s, 1, e}; VkRenderPass p; if (bad(vkCreateRenderPass(g_dev, &i, 0, &p), "render pass")) return 0; T[(h + c) % 512].p = p; T[(h + c) % 512].k = *k; n++; return p; }
    ONCE("too many kinds of pass\n"); return 0; }
typedef struct { VkRenderPass p; VkImageView v[9]; uint32_t w, h, n; } fbkey; static struct { fbkey k; VkFramebuffer f; } g_fb[1024];
static void drop_fbs(VkImageView v) { for (int i = 0; i < 1024; i++) if (g_fb[i].f) for (int j = 0; j < 9; j++) if (g_fb[i].k.v[j] == v) { bin_(G_FB, g_fb[i].f); g_fb[i].f = 0; break; } }
static VkFramebuffer fbuf(const fbkey *k) {
    uint64_t h = mix(2, k, sizeof *k) % 1024; int room = -1; for (int c = 0; c < 16; c++) { int i = (int)((h + (uint64_t)c) % 1024); if (!g_fb[i].f) { if (room < 0) room = i; continue; } if (!memcmp(&g_fb[i].k, k, sizeof *k)) return g_fb[i].f; }
    if (room < 0) { room = (int)h; bin_(G_FB, g_fb[room].f); g_fb[room].f = 0; } VkImageView v[9]; uint32_t n = 0; for (int j = 0; j < 9; j++) if (k->v[j]) v[n++] = k->v[j];
    VkFramebufferCreateInfo i = {VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, 0, 0, k->p, n, v, k->w, k->h, k->n}; if (bad(vkCreateFramebuffer(g_dev, &i, 0, &g_fb[room].f), "framebuffer")) { g_fb[room].f = 0; return 0; } g_fb[room].k = *k; return g_fb[room].f; }
/* a clear waits for the pass that draws next and becomes the way it starts (as in w64/d3d11.m) */
static struct { obj *res; VkImageView iv; VkFormat f; uint32_t mip, slice, count, w, h, samples, what; VkClearValue v; int depth; } clr[16];
static int g_in; static uint32_t g_fbk, g_pw, g_ph; static rpkey g_rk; static uint32_t g_qon; static int g_qi;
/* what the open pass was last given */
static struct { VkPipeline p; VkPipelineLayout pl; VkBuffer vb[17], ib; uint64_t vo[17], io; uint32_t it, sref; float bf[4], bias[3], vp[16][6]; uint32_t nvp; VkRect2D sc; int state; uint64_t sh[2]; VkDescriptorSet set[2]; } E;
static void end_pass(void) { if (!g_in) return; if (g_qon) { vkCmdEndQuery(g_c->c, g_c->q, (uint32_t)g_qi); g_qon = 0; } vkCmdEndRenderPass(g_c->c); g_in = 0; g_fbk = 0; }
static void qmark(void) { obj *q = C.q; if (!q || !g_in || g_qon) return; cmd *c = g_c; if (c->nq >= NQ || q->nq >= 64) { ONCE("more occlusion queries than there is room for\n"); return; } uint32_t o = g_visn++ % 8192; g_vis[o] = 0; c->qslot[c->nq] = o; q->qoff[q->nq++] = o; g_qi = (int)c->nq++; vkCmdBeginQuery(c->c, c->q, (uint32_t)g_qi, g_feat.occlusionQueryPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0); g_qon = 1; }
static void clears(void) {
    int n = nclr; nclr = 0; end_pass(); for (int i = 0; i < n; i++) { typeof(clr[0]) *c = &clr[i]; obj *r = c->res; want(r->tex, c->mip, 1, r->dim == 3 ? 0 : c->slice, r->dim == 3 ? 1 : c->count, c->depth ? L_DEPTH : L_COLOR, 0); int at = c->depth ? 8 : 0;
        rpkey k = {.samples = c->samples, .load = c->depth ? (c->what & 1 ? 1u << 8 : 0) | (c->what & 2 ? 1u << 9 : 0) : 1}; k.f[at] = c->f; fbkey f = {.p = rpass(&k), .w = c->w, .h = c->h, .n = c->count}; f.v[at] = c->iv; VkFramebuffer fb = f.p ? fbuf(&f) : 0;
        if (fb) { VkRenderPassBeginInfo b = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, f.p, fb, {{0, 0}, {c->w, c->h}}, 1, &c->v}; vkCmdBeginRenderPass(cb(), &b, VK_SUBPASS_CONTENTS_INLINE); vkCmdEndRenderPass(cb()); }
        c_release(r); } }
static void clear_later(obj *v, int depth, uint32_t what, VkClearValue val) {
    if (!v || !v->iv) return; end_pass(); obj *r = v->res; for (int i = 0; i < nclr; i++) if (clr[i].res == r && clr[i].iv == v->iv) { if (depth) { if (what & 1) clr[i].v.depthStencil.depth = val.depthStencil.depth; if (what & 2) clr[i].v.depthStencil.stencil = val.depthStencil.stencil; clr[i].what |= what; } else clr[i].v = val; return; }
    if (nclr == 16) clears(); c_addref(r); clr[nclr].res = r; clr[nclr].iv = v->iv; clr[nclr].f = v->ivf; clr[nclr].mip = v->vmip; clr[nclr].slice = v->vslice; clr[nclr].count = v->vcount; clr[nclr].w = mipd(r->w, v->vmip); clr[nclr].h = mipd(r->h, v->vmip); clr[nclr].samples = r->samples; clr[nclr].what = what; clr[nclr].v = val; clr[nclr++].depth = depth; }
X(ClearRenderTargetView, void, obj *v, const float *c) { POOL; VkClearValue k; if (v) { switch (v->ivf) { case VK_FORMAT_R32_UINT: case VK_FORMAT_R16_UINT: case VK_FORMAT_R8_UINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R16G16B16A16_UINT: case VK_FORMAT_R32G32B32A32_UINT: for (int i = 0; i < 4; i++) k.color.uint32[i] = (uint32_t)c[i]; break; case VK_FORMAT_R32_SINT: case VK_FORMAT_R16_SINT: case VK_FORMAT_R8_SINT: case VK_FORMAT_R16G16_SINT: case VK_FORMAT_R32G32_SINT: case VK_FORMAT_R16G16B16A16_SINT: case VK_FORMAT_R32G32B32A32_SINT: for (int i = 0; i < 4; i++) k.color.int32[i] = (int32_t)c[i]; break; default: memcpy(k.color.float32, c, 16); } clear_later(v, 0, 1, k); } }
X(ClearDepthStencilView, void, obj *v, uint32_t f, float d, uint8_t s) { POOL; VkClearValue k = {.depthStencil = {d, s}}; if (v && f & 3) clear_later(v, 1, f & 3 & (v->res->tex->aspect == 6 ? 3 : 1), k); }
static int begin_pass(uint32_t fbk) {
    if (g_in && !(fbk & ~g_fbk)) return 1; if (g_in) { fbk |= g_fbk; end_pass(); }
    rpkey k = {.samples = 1}; fbkey f = {.w = ~0u, .h = ~0u, .n = ~0u}; int any = 0; for (int i = 0; i < 9; i++) { obj *v = i < 8 ? C.rtv[i] : C.dsv; if (!v || !v->iv) continue; any = 1; k.f[i] = v->ivf; k.samples = v->res->samples; f.v[i] = v->iv; uint32_t w = mipd(v->res->w, v->vmip), h = mipd(v->res->h, v->vmip); if (w < f.w) f.w = w; if (h < f.h) f.h = h; if (v->vcount < f.n) f.n = v->vcount; }
    if (!any) return 0; VkClearValue cv[9]; uint32_t load = 0; int left = 0;
    /* the clears that this pass can start with; if one touches a target in another way they all go first */
    for (int i = 0; i < nclr && load != ~0u; i++) { int hit = -1; for (int j = 0; j < 9; j++) { obj *v = j < 8 ? C.rtv[j] : C.dsv; if (!v || v->res != clr[i].res) continue; if (v->iv == clr[i].iv || (v->vmip == clr[i].mip && v->vslice == clr[i].slice && v->vcount == clr[i].count && v->ivf == clr[i].f)) hit = j; else hit = -2; } if (hit == -2 || (hit >= 0 && (clr[i].w != f.w || clr[i].h != f.h || clr[i].count != f.n))) load = ~0u; }
    if (load == ~0u) { clears(); load = 0; } else { for (int i = 0; i < nclr; i++) { int hit = -1; for (int j = 0; j < 9; j++) { obj *v = j < 8 ? C.rtv[j] : C.dsv; if (v && v->res == clr[i].res && v->vmip == clr[i].mip) hit = j; } if (hit < 0) { clr[left++] = clr[i]; continue; } if (hit == 8) load |= (clr[i].what & 1 ? 1u << 8 : 0) | (clr[i].what & 2 ? 1u << 9 : 0); else load |= 1u << hit; cv[hit] = clr[i].v; c_release(clr[i].res); } nclr = left; }
    for (int i = 0; i < 9; i++) if (f.v[i]) { obj *v = i < 8 ? C.rtv[i] : C.dsv; want(v->res->tex, v->vmip, 1, v->res->dim == 3 ? 0 : v->vslice, v->res->dim == 3 ? 1 : v->vcount, fbk >> i & 1 ? L_GEN : i == 8 ? L_DEPTH : L_COLOR, 0); }
    k.load = load | fbk << 16; f.p = rpass(&k); if (!f.p) return 0; VkFramebuffer fb = fbuf(&f); if (!fb) return 0; VkClearValue cc[9]; uint32_t n = 0; for (int i = 0; i < 9; i++) if (f.v[i]) cc[n++] = cv[i];
    VkRenderPassBeginInfo b = {VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, 0, f.p, fb, {{0, 0}, {f.w, f.h}}, n, cc}; vkCmdBeginRenderPass(cb(), &b, VK_SUBPASS_CONTENTS_INLINE); g_in = 1; g_fbk = fbk; g_pw = f.w; g_ph = f.h; g_rk = k; memset(&E, 0, sizeof E); qmark(); return 1; }

/* ---- pipelines */
static VkBlendFactor bfac(uint32_t b, int al) { switch (b) { case 1: return VK_BLEND_FACTOR_ZERO; case 2: return VK_BLEND_FACTOR_ONE; case 3: return VK_BLEND_FACTOR_SRC_COLOR; case 4: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR; case 5: return VK_BLEND_FACTOR_SRC_ALPHA; case 6: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; case 7: return VK_BLEND_FACTOR_DST_ALPHA; case 8: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA; case 9: return VK_BLEND_FACTOR_DST_COLOR; case 10: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR; case 11: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE; case 14: return al ? VK_BLEND_FACTOR_CONSTANT_ALPHA : VK_BLEND_FACTOR_CONSTANT_COLOR; case 15: return al ? VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR; case 16: return VK_BLEND_FACTOR_SRC1_COLOR; case 17: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR; case 18: return VK_BLEND_FACTOR_SRC1_ALPHA; case 19: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA; } return VK_BLEND_FACTOR_ONE; }
typedef struct { uint64_t vs, ps, il; uint32_t f[9], samples, topo, strides[16], blend[66], rs[4], ds[13], mask; } pkey; typedef struct pipe { struct pipe *next; uint64_t h; pkey k; VkPipeline p; VkPipelineLayout pl; uint32_t vbs; } pipe_;
static const uint32_t DS_DEF[13] = {1, 1, 2, 0, 0xffff, 1, 1, 1, 8, 1, 1, 1, 8}, DS_NONE[13] = {0, 0, 8, 0, 0xffff, 1, 1, 1, 8, 1, 1, 1, 8}, RS_DEF[10] = {3, 3, 0, 0, 0, 0, 1, 0, 0, 0};
static int g_newpipes;
static int g_points;                                                    /* a draw of points a geometry shader makes strips from: each point is an instance */
static pipe_ *make_pipe(const pkey *k, uint64_t h) {
    obj *vs = C.s[VS].sh, *ps = C.s[PS].sh; pipe_ *p = calloc(1, sizeof *p); p->k = *k; p->h = h; VkDescriptorSetLayout l[2] = {dsl(vs), dsl(ps)}; VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 2, l}; bad(vkCreatePipelineLayout(g_dev, &li, 0, &p->pl), "pipeline layout");
    VkPipelineShaderStageCreateInfo s[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_VERTEX_BIT, module(vs), "main"}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_FRAGMENT_BIT, ps ? module(ps) : 0, "main"}}; if (!s[0].module || (ps && !s[1].module)) return p;
    VkVertexInputAttributeDescription at[32]; VkVertexInputBindingDescription bn[17]; uint32_t na = 0, nb = 0, ub = 0;
    for (int i = 0; i < vs->na && na < 32; i++) { const attr *a = &vs->a[i]; int ok = 0; for (int j = 0; C.il && j < C.il->nel; j++) if (!strcasecmp(C.il->el[j].sem, a->name) && C.il->el[j].idx == a->idx) { uint32_t sl = C.il->el[j].slot & 15, st = k->strides[sl], cls = C.il->el[j].cls; at[na++] = (VkVertexInputAttributeDescription){a->reg, sl, vf(C.il->el[j].fmt), C.il->el[j].off}; ok = 1; if (!(ub >> sl & 1)) { ub |= 1u << sl; if (cls && C.il->el[j].step > 1) ONCE("a vertex buffer that moves on every %u instances is not handled\n", C.il->el[j].step); bn[nb++] = (VkVertexInputBindingDescription){sl, cls && (g_points || !C.il->el[j].step) ? 0 : st, cls || g_points ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX}; } break; }
        if (!ok) { at[na++] = (VkVertexInputAttributeDescription){a->reg, 16, a->T == 1 ? VK_FORMAT_R32G32B32A32_SINT : a->T == 2 ? VK_FORMAT_R32G32B32A32_UINT : VK_FORMAT_R32G32B32A32_SFLOAT, 0}; if (!(ub >> 16 & 1)) { ub |= 1u << 16; bn[nb++] = (VkVertexInputBindingDescription){16, 0, VK_VERTEX_INPUT_RATE_VERTEX}; } } }
    p->vbs = ub; VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, 0, 0, nb, bn, na, at};
    static const VkPrimitiveTopology T[] = {0, VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP}; VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, 0, 0, T[k->topo], k->topo == 3 || k->topo == 5};
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, 0, 0, 1, 0, 1, 0}; int d32 = k->rs[3] == 0;
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, 0, 0, d32 && g_feat.depthClamp, 0, k->rs[0] == 2 && g_feat.fillModeNonSolid ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL, k->rs[1] == 2 ? VK_CULL_MODE_FRONT_BIT : k->rs[1] == 3 ? VK_CULL_MODE_BACK_BIT : 0, k->rs[2] ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE, 1, 0, 0, 0, 1};
    VkSampleMask sm = k->mask; VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, 0, 0, (VkSampleCountFlagBits)k->samples, 0, 0, &sm, k->blend[0] != 0, 0};
    static const VkStencilOp so[] = {0, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT, VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP, 0, 0, 0, 0, 0, 0, 0};
    const uint32_t *d = k->ds; VkStencilOpState f[2]; for (int i = 0; i < 2; i++) { const uint32_t *q = d + 5 + 4 * i; f[i] = (VkStencilOpState){so[q[0] & 15], so[q[2] & 15], so[q[1] & 15], cmpf(q[3]), d[4] & 255, d[4] >> 8 & 255, 0}; } VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO, 0, 0, d[0] != 0, d[0] && d[1], cmpf(d[2]), 0, d[3] && k->f[8] == DS8, f[0], f[1], 0, 1};
    VkPipelineColorBlendAttachmentState ca[8]; uint32_t top = 0; for (int i = 0; i < 8; i++) { ca[i] = (VkPipelineColorBlendAttachmentState){.colorWriteMask = 15}; if (k->f[i]) top = (uint32_t)i + 1; if (!k->mask) continue; const uint32_t *b = k->blend + 2 + 8 * (k->blend[1] ? i : 0); if (!C.blend) continue; ca[i].colorWriteMask = b[7] & 15; if (!b[0]) continue; ca[i] = (VkPipelineColorBlendAttachmentState){1, bfac(b[1], 0), bfac(b[2], 0), (VkBlendOp)(b[3] - 1), bfac(b[4], 1), bfac(b[5], 1), (VkBlendOp)(b[6] - 1), b[7] & 15}; }
    VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, 0, 0, 0, 0, top, ca, {0}};
    static const VkDynamicState dy[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_STENCIL_REFERENCE}; VkPipelineDynamicStateCreateInfo ys = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, 0, 0, 5, dy};
    rpkey rk = {.samples = k->samples}; memcpy(rk.f, k->f, sizeof rk.f); VkGraphicsPipelineCreateInfo i = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, 0, 0, ps ? 2 : 1, s, &vi, &ia, 0, &vp, &rs, &ms, &ds, &bs, &ys, p->pl, rpass(&rk), 0, 0, -1};
    uint64_t t0 = now_ns(); if (bad(vkCreateGraphicsPipelines(g_dev, g_pc, 1, &i, 0, &p->p), "pipeline")) { p->p = 0; SAY("  %s + %s, targets %u %u %u %u depth %u, writes %#x, reads %#x\n", vs->name, ps ? ps->name : "-", k->f[0], k->f[1], k->f[2], k->f[3], k->f[8], vs->more[4], ps ? ps->more[3] : 0); }
    uint64_t t = now_ns() - t0; if (t > 100000000ull) SAY("pipeline %s + %s took %.0f ms\n", vs->name, ps ? ps->name : "-", (double)t * 1e-6); g_newpipes++; return p; }
static pipe_ *g_pipes[4096];
static pipe_ *pso(void) {
    static pkey k, was; static pipe_ *wasp; memset(&k, 0, sizeof k); k.vs = C.s[VS].sh->uid; k.ps = C.s[PS].sh ? C.s[PS].sh->uid : 0; k.topo = C.topo; k.samples = 1; if (C.il) { if (!C.il->uid) C.il->uid = mix(5, C.il->el, sizeof C.il->el) | 1; k.il = C.il->uid; } for (int i = 0; i < 16; i++) k.strides[i] = C.vb[i] ? C.vbs[i] : 0;
    for (int i = 0; i < 9; i++) { obj *v = i < 8 ? C.rtv[i] : C.dsv; if (v && v->iv) { k.f[i] = v->ivf; k.samples = v->res->samples; } } if (C.blend) memcpy(k.blend, C.blend->st, 264); else k.blend[1] = 0; const uint32_t *r = C.rs ? C.rs->st : RS_DEF; k.rs[0] = r[0]; k.rs[1] = r[1]; k.rs[2] = r[2]; k.rs[3] = r[6]; memcpy(k.ds, !C.dsv ? DS_NONE : C.ds ? C.ds->st : DS_DEF, 52); k.mask = C.smask; if (!C.blend) k.blend[2 + 7] = 15;
    if (wasp && !memcmp(&was, &k, sizeof k)) return wasp; uint64_t h = mix(3, &k, sizeof k); pipe_ **b = &g_pipes[h % 4096], *p = *b; while (p && (p->h != h || memcmp(&p->k, &k, sizeof k))) p = p->next; if (!p) { p = make_pipe(&k, h); p->next = *b; *b = p; } was = k; wasp = p; return p; }

/* ---- what shaders read. An empty place gets a picture of one dark dot, of the kind the shader expects. */
static struct { obj *t; VkImageView v[11]; } g_dark[4];           /* by type: float, int, uint, depth */
static VkImageView dark(uint32_t dim, uint32_t T, int cmp_, int storage) {
    static VkImageView sv[3][11]; static obj *st[3][2]; if (storage) { obj **o = &st[T][dim == 5]; if (!*o) { static const uint32_t f[] = {28, 43, 42}; mktex(dim == 5 ? 3 : 2, 1, 1, 1, 1, dim == 5 ? 1 : 6, f[T], 1, 0, 0x88, 0, 0, 0, o); } if (!sv[T][dim] && *o) sv[T][dim] = iview(*o, (*o)->fmt, dim == 5 ? VK_IMAGE_VIEW_TYPE_3D : dim >= 7 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1, VK_IMAGE_USAGE_STORAGE_BIT, 0); if (*o) want((*o)->tex, 0, 1, 0, (*o)->arr, L_GEN, 0); return sv[T][dim]; }
    static obj *t3[4], *tms; int k = cmp_ ? 3 : (int)T; static const uint32_t f[] = {28, 32, 30, 39}; static const uint32_t zero[4]; uint64_t in[12]; for (int i = 0; i < 6; i++) { in[2 * i] = (uint64_t)zero; in[2 * i + 1] = 16ull | 16ull << 32; }
    if (dim == 4 || dim == 9) { if (!tms) { mktex(2, 1, 1, 1, 1, 1, 28, 4, 0, 0x28, 0, 0, 0, &tms); } if (tms && !g_dark[k].v[dim]) g_dark[k].v[dim] = iview(tms, 28, dim == 9 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D, 0, 1, 0, 1, VK_IMAGE_USAGE_SAMPLED_BIT, 0); if (tms) want(tms->tex, 0, 1, 0, 1, L_READ, SHADERS); return g_dark[k].v[dim]; }
    obj **o = dim == 5 ? &t3[k] : &g_dark[k].t; if (!*o) mktex(dim == 5 ? 3 : 2, 1, 1, 1, 1, dim == 5 ? 1 : 6, f[k], 1, 0, k == 3 && dim != 5 ? 0x48 : 8, 0, dim == 5 ? 0 : 4, in, o); if (!*o) return 0;
    if (!g_dark[k].v[dim]) { static const VkImageViewType ty[] = {0, 0, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, 0, VK_IMAGE_VIEW_TYPE_3D, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 0, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY}; g_dark[k].v[dim] = iview(*o, (*o)->fmt, ty[dim], 0, 1, 0, dim == 6 || dim == 10 ? 6 : 1, VK_IMAGE_USAGE_SAMPLED_BIT, 0); } return g_dark[k].v[dim]; }
static VkImageViewType vtype(uint32_t dim) { switch (dim) { case 5: return VK_IMAGE_VIEW_TYPE_3D; case 6: return VK_IMAGE_VIEW_TYPE_CUBE; case 7: case 8: case 9: return VK_IMAGE_VIEW_TYPE_2D_ARRAY; case 10: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; } return VK_IMAGE_VIEW_TYPE_2D; }
/* the view of a resource that has the shape the shader declares, which may not be the one the program gave it */
static VkImageView shaped(obj *o, uint32_t dim) { VkImageViewType t = vtype(dim); if (o->ivt == t || !o->iv) return o->iv; if ((o->ivt != VK_IMAGE_VIEW_TYPE_2D && o->ivt != VK_IMAGE_VIEW_TYPE_2D_ARRAY) || (t != VK_IMAGE_VIEW_TYPE_2D && t != VK_IMAGE_VIEW_TYPE_2D_ARRAY)) return 0; if (!o->alt) o->alt = iview(o->res, o->vfmt, t, o->sm, o->snm, o->ss, t == VK_IMAGE_VIEW_TYPE_2D ? 1 : o->sns, o->kind == K_UAV ? VK_IMAGE_USAGE_STORAGE_BIT : VK_IMAGE_USAGE_SAMPLED_BIT, 0); return o->alt; }
/* where a binding's resource is set: a vertex shader with a geometry shader in it reads the places of both */
static stage *placed(stage *g, const bd *b) { return b->slot & 256 ? &C.s[GS] : g; }
static int overlaps(const obj *v, const obj *a) { return v->res == a->res && a->vmip >= v->sm && a->vmip < v->sm + v->snm && (v->res->dim == 3 || (a->vslice < v->ss + v->sns && v->ss < a->vslice + a->vcount)); }
/* puts what a stage reads and writes in the right state, before the pass. Returns the targets it reads at the same time */
static uint32_t ready(int s) {
    stage *g = &C.s[s]; if (!g->sh) return 0; for (int i = 0; nclr && i < g->sh->nb; i++) if (g->sh->b[i].what == 1) { obj *o = placed(g, &g->sh->b[i])->srv[g->sh->b[i].slot & 127]; for (int j = 0; o && j < nclr; j++) if (clr[j].res == o->res) { clears(); break; } }      /* a clear of what is read now cannot wait */
    uint32_t fbk = 0; VkPipelineStageFlags at = s == VS ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : s == PS ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    for (int i = 0; i < g->sh->nb; i++) { const bd *b = &g->sh->b[i]; if ((b->what != 1 && b->what != 3) || b->dim == 1) continue; obj *o = b->what == 1 ? placed(g, b)->srv[b->slot & 127] : (s == CS ? C.uav : C.ouav)[b->slot & 7];
        if (!o || !o->iv || !o->res->tex || !shaped(o, b->dim)) { dark(b->dim, b->T, b->what == 1 && b->more, b->what == 3); continue; } int to = b->what == 1 ? L_READ : L_GEN;
        if (s != CS && b->what == 1) for (int j = 0; j < 9; j++) { obj *a = j < 8 ? C.rtv[j] : C.dsv; if (a && a->iv && a->res == o->res && overlaps(o, a)) { fbk |= 1u << j; to = L_GEN; } }
        if (s == CS && b->what == 1) for (int j = 0; j < g->sh->nb; j++) if (g->sh->b[j].what == 3) { obj *u = C.uav[g->sh->b[j].slot & 7]; if (u && u->res == o->res && overlaps(o, u)) to = L_GEN; }
        want(o->res->tex, o->sm, o->snm, o->res->dim == 3 ? 0 : o->ss, o->res->dim == 3 ? 1 : o->sns, to, at); }
    return fbk; }
static VkBufferView texels(obj *o) {                                    /* made again when the buffer behind it is another */
    if (o->bv && o->bvof == o->res->buf->b) return o->bv; bin_(G_BVIEW, o->bv); o->bv = 0; fmtinfo q = fi(o->vfmt, 0); if (!q.f) return 0; uint64_t at = (uint64_t)o->first * q.bpp, n = (uint64_t)o->num * q.bpp; if (at >= o->res->size) return 0; if (n > o->res->size - at) n = o->res->size - at; uint64_t most = (uint64_t)g_prop.limits.maxTexelBufferElements * q.bpp; if (n > most) n = most; n -= n % q.bpp;
    VkBufferViewCreateInfo i = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, 0, 0, o->res->buf->b, q.f, at, n}; if (!n || bad(vkCreateBufferView(g_dev, &i, 0, &o->bv), "buffer view")) return o->bv = 0; o->bvof = o->res->buf->b; return o->bv; }
/* each shader keeps the sets made for it and takes the oldest again once the GPU is past it */
struct sets { VkDescriptorPool p[24]; int np; struct { VkDescriptorSet s; uint64_t ser; } *q; uint32_t at, n; };
static void drop_sets(obj *o) { struct sets *k = o->sets; if (!k) return; for (int i = 0; i < k->np; i++) bin_(G_DPOOL, k->p[i]); free(k->q); free(k); o->sets = 0; }
static VkDescriptorSet newset(obj *sh) {
    struct sets *k = sh->sets; if (!k) k = sh->sets = calloc(1, sizeof *k);
    if (!k->n || k->q[k->at].ser > g_done) { uint32_t m = k->n < 4 ? 4 : k->n, nz = 0; VkDescriptorPoolSize z[8]; if (k->np == 24) { ONCE("out of descriptors\n"); return 0; }
        for (int i = 0; i < sh->nb; i++) { VkDescriptorType ty = dtype(&sh->b[i]); uint32_t j = 0; while (j < nz && z[j].type != ty) j++; if (j == nz) z[nz++] = (VkDescriptorPoolSize){ty, 0}; z[j].descriptorCount += m; }
        VkDescriptorPoolCreateInfo i = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, 0, 0, m, nz, z}; VkDescriptorSetLayout *l = malloc(m * sizeof *l); VkDescriptorSet *s = malloc(m * sizeof *s); for (uint32_t j = 0; j < m; j++) l[j] = dsl(sh);
        int ok = !bad(vkCreateDescriptorPool(g_dev, &i, 0, &k->p[k->np]), "descriptor pool"); VkDescriptorSetAllocateInfo a = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, 0, ok ? k->p[k->np++] : 0, m, l}; ok = ok && !bad(vkAllocateDescriptorSets(g_dev, &a, s), "descriptor sets");
        if (ok) { typeof(k->q) q = malloc((k->n + m) * sizeof *q); for (uint32_t j = 0; j < m; j++) { q[j].s = s[j]; q[j].ser = 0; } for (uint32_t j = 0; j < k->n; j++) q[m + j] = k->q[(k->at + j) % k->n]; free(k->q); k->q = q; k->n += m; k->at = 0; }
        free(l); free(s); if (!ok) return 0; }
    VkDescriptorSet s = k->q[k->at].s; k->q[k->at].ser = g_ser; k->at = (k->at + 1) % k->n; return s; }
typedef union { VkDescriptorBufferInfo b; VkDescriptorImageInfo i; VkBufferView t; } dinfo;
static void bindstage(int s, VkPipelineLayout pl) {
    stage *g = &C.s[s]; obj *sh = g->sh; if (!sh || !sh->nb) return; static dinfo d[256]; int n = sh->nb < 256 ? sh->nb : 256; memset(d, 0, (size_t)n * sizeof *d); int e = s == PS;
    for (int i = 0; i < n; i++) { const bd *b = &sh->b[i]; switch (b->what) {
        case 0: { stage *q = placed(g, b); obj *o = q->cb[b->slot & 15]; uint64_t off = o ? (uint64_t)q->cbo[b->slot & 15] * 16 : 0, want_ = (uint64_t)b->more * 16, max = g_prop.limits.maxUniformBufferRange; if (want_ > max) want_ = max; vbuf *v = o ? o->buf : g_zero; if (off >= v->len) { v = g_zero; off = 0; } d[i].b = (VkDescriptorBufferInfo){v->b, off, want_ < v->len - off ? want_ : v->len - off}; break; }
        case 1: case 3: { obj *o = b->what == 1 ? placed(g, b)->srv[b->slot & 127] : (s == CS ? C.uav : C.ouav)[b->slot & 7]; if (b->dim == 1) { d[i].t = o && o->res->buf ? texels(o) : 0; if (!d[i].t) { static VkBufferView none[3]; VkBufferView *z = &none[b->T]; if (!*z) { VkBufferViewCreateInfo q = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO, 0, 0, g_zero->b, b->T == 0 ? VK_FORMAT_R32_SFLOAT : b->T == 1 ? VK_FORMAT_R32_SINT : VK_FORMAT_R32_UINT, 0, 256}; vkCreateBufferView(g_dev, &q, 0, z); } d[i].t = *z; } break; }
            VkImageView v = o && o->res->tex ? shaped(o, b->dim) : 0; int gen = b->what == 3; if (v && b->what == 1) { vimg *t = o->res->tex; gen = (t->all == L_MIXED ? t->lay[(o->res->dim == 3 ? 0 : o->ss) * t->mips + o->sm] : t->all) == L_GEN; } if (!v) v = dark(b->dim, b->T, b->what == 1 && b->more, gen); d[i].i = (VkDescriptorImageInfo){0, v, gen ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}; break; }
        case 2: case 4: { obj *o = b->what == 2 ? placed(g, b)->srv[b->slot & 127] : (s == CS ? C.uav : C.ouav)[b->slot & 7]; if (!o || !o->res->buf) { d[i].b = (VkDescriptorBufferInfo){g_zero->b, 0, 256}; break; } uint32_t unit = b->more ? b->more : 4; uint64_t off = (uint64_t)o->first * unit, len = (uint64_t)o->num * unit, al = g_prop.limits.minStorageBufferOffsetAlignment; if (off % al) { ONCE("a view of a buffer starts where this GPU cannot read (%llu)\n", (unsigned long long)off); off -= off % al; } vbuf *v = o->res->buf; if (off >= v->len) off = 0; if (len > v->len - off) len = v->len - off; d[i].b = (VkDescriptorBufferInfo){v->b, off, len ? len : 4}; break; }
        case 5: { obj *o = placed(g, b)->samp[b->slot & 15]; d[i].i.sampler = o && o->ss_ ? o->ss_ : g_defsamp; break; } } }
    uint64_t h = mix(sh->uid, d, (size_t)n * sizeof *d); if (E.sh[e] == h && E.pl == pl && E.set[e]) return; VkDescriptorSet set = E.sh[e] == h ? E.set[e] : 0;
    if (!set) { set = newset(sh); if (!set) return; static VkWriteDescriptorSet w[256]; for (int i = 0; i < n; i++) w[i] = (VkWriteDescriptorSet){VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, 0, set, sh->b[i].at, 0, 1, dtype(&sh->b[i]), &d[i].i, &d[i].b, &d[i].t}; vkUpdateDescriptorSets(g_dev, (uint32_t)n, w, 0, 0); }
    vkCmdBindDescriptorSets(g_c->c, s == CS ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS, pl, (uint32_t)e, 1, &set, 0, 0); E.sh[e] = h; E.set[e] = set; }

/* ---- draws */
static unsigned g_draws, g_strips; static uint64_t g_tdraw;
/* a geometry shader is built into a second form of each vertex shader it fits: one that only passes vertices on and picks the slice (kind 3), or makes a strip from a point (4) */
static obj *slice_vs(obj *vs, obj *gs) { for (int i = 0; i < 8; i++) if (vs->vgs[i] == gs) return vs->var[i]; const struct ent *e = vs->e && gs->e ? find_shader(vs->e->h, gs->e->h) : 0; obj *o = 0; if (e) { o = mk(K_SH, "ID3D11VertexShader", "ID3D11DeviceChild"); snprintf(o->name, 64, "%s__%s", vs->name, gs->name); o->uid = vs->uid ^ gs->uid << 32 ^ 1ull << 63; set_ent(o, e); } else SAY("no form of %s for %s\n", vs->name, gs->name); for (int i = 0; i < 8; i++) if (!vs->vgs[i]) { vs->vgs[i] = gs; vs->var[i] = o; break; } return o; }
static int predraw_(int indexed) {
    obj *vs = C.s[VS].sh, *ps = C.s[PS].sh; if (!vs || !vs->e || (ps && !ps->e) || C.topo < 1 || C.topo > 5 || g_lost) return 0; pipe_ *p = pso(); if (!p->p) return 0;
    const uint32_t *r = C.rs ? C.rs->st : RS_DEF; cur(); uint32_t fbk = ready(VS) | ready(PS); order(0); if (!begin_pass(fbk)) return 0; VkCommandBuffer c = g_c->c;
    VkRect2D sc = {{0, 0}, {g_pw, g_ph}}; if (r[7] && C.nsc) { int32_t *q = C.sc[0]; int32_t x0 = q[0] < 0 ? 0 : q[0], y0 = q[1] < 0 ? 0 : q[1], x1 = q[2] > (int32_t)g_pw ? (int32_t)g_pw : q[2], y1 = q[3] > (int32_t)g_ph ? (int32_t)g_ph : q[3]; if (x1 <= x0 || y1 <= y0) return 0; sc = (VkRect2D){{x0, y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}}; }
    int all = !E.state; E.state = 1; if (E.p != p->p) { vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, p->p); E.p = p->p; }
    if (all || memcmp(E.vp, C.vp, 24)) { memcpy(E.vp, C.vp, 24); const float *v = C.vp[0]; VkViewport q = C.nvp && v[2] > 0 && v[3] != 0 ? (VkViewport){v[0], v[1] + v[3], v[2], -v[3], v[4] < 0 ? 0 : v[4] > 1 ? 1 : v[4], v[5] < 0 ? 0 : v[5] > 1 ? 1 : v[5]} : (VkViewport){0, (float)g_ph, (float)g_pw, -(float)g_ph, 0, 1}; vkCmdSetViewport(c, 0, 1, &q); }
    if (all || memcmp(&sc, &E.sc, sizeof sc)) { E.sc = sc; vkCmdSetScissor(c, 0, 1, &sc); } float bias[3] = {(float)(int32_t)r[3], 0, 0}; memcpy(bias + 1, r + 4, 4); memcpy(bias + 2, r + 5, 4); if (all || memcmp(bias, E.bias, 12)) { memcpy(E.bias, bias, 12); vkCmdSetDepthBias(c, bias[0], g_feat.depthBiasClamp ? bias[1] : 0, bias[2]); }
    if (all || memcmp(E.bf, C.bf, 16)) { memcpy(E.bf, C.bf, 16); vkCmdSetBlendConstants(c, C.bf); } if (all || E.sref != C.sref) vkCmdSetStencilReference(c, VK_STENCIL_FACE_FRONT_AND_BACK, E.sref = C.sref & 255);
    for (uint32_t m = p->vbs; m; m &= m - 1) { int i = __builtin_ctz(m); obj *o = i < 16 ? C.vb[i] : 0; VkBuffer b = o ? o->buf->b : g_zero->b; VkDeviceSize off = o ? C.vbo[i] : 0; if (o && off >= o->buf->len) { b = g_zero->b; off = 0; } if (E.vb[i] != b || E.vo[i] != off) { E.vb[i] = b; E.vo[i] = off; vkCmdBindVertexBuffers(c, (uint32_t)i, 1, &b, &off); } }
    if (indexed) { VkBuffer b = C.ib->buf->b; uint32_t t = C.ibf == 57 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32; if (E.ib != b || E.io != C.ibo || E.it != t) { E.ib = b; E.io = C.ibo; E.it = t; vkCmdBindIndexBuffer(c, b, C.ibo, (VkIndexType)t); } }
    bindstage(VS, p->pl); bindstage(PS, p->pl); E.pl = p->pl; g_ran |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT; for (int i = 0; ps && i < ps->nb; i++) if (ps->b[i].what == 3 || ps->b[i].what == 4) { wrote(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT); break; }
    g_draws++; return 1; }
static int predraw(int indexed) {
    if (g_hs || g_ds || (g_gs && !(g_gs->e && g_gs->e->kind == 3 + g_points))) { need(g_gs); ONCE("a draw with a geometry or tessellation shader (%s) is left out\n", g_gs ? g_gs->name : g_hs ? g_hs->name : g_ds->name); return 0; } if (!g_gs) return predraw_(indexed);
    obj *vs = C.s[VS].sh, *gs = g_gs, *v = vs ? slice_vs(vs, gs) : 0; if (!v) return 0; C.s[VS].sh = v; g_gs = 0; int r = predraw_(indexed); g_gs = gs; C.s[VS].sh = vs; return r; }
/* points with a strip made from each. The vertex shader gets the vertex of the strip and, as the instance, the point, so points
   that are not in the order of their buffer are drawn in runs that are */
static void strips(uint32_t n, uint32_t inst, uint32_t first, int32_t bv, int indexed) {
    static vbuf *ib; if (!ib) { ib = newbuf(6 * 1022); uint16_t *q = (void *)ib->map; for (int k = 0; k < 1022; k++) { *q++ = (uint16_t)k; *q++ = (uint16_t)(k + 1 + (k & 1)); *q++ = (uint16_t)(k + 2 - (k & 1)); } }
    uint32_t nv = (uint32_t)g_gs->e->n, was = C.topo; if (inst > 1) ONCE("points drawn %u times over, with a geometry shader: only the first is\n", inst); if (was != 1 || nv > 1024) return;
    C.topo = 4; g_points = 1; int ok = predraw(0); g_points = 0; C.topo = was; if (!ok) return; vkCmdBindIndexBuffer(g_c->c, ib->b, 0, VK_INDEX_TYPE_UINT16); E.ib = 0; uint32_t m = 3 * (nv - 2);
    if (!indexed) { vkCmdDrawIndexed(g_c->c, m, n, 0, 0, first); g_strips++; return; }
    int w = C.ibf == 57 ? 2 : 4; uint64_t at = C.ibo + (uint64_t)first * (uint64_t)w, len = C.ib->buf->len; if (at >= len) return; if (n > (len - at) / (uint64_t)w) n = (uint32_t)((len - at) / (uint64_t)w); const uint8_t *q = C.ib->buf->map + at;
#define IX(i) (w == 2 ? ((const uint16_t *)(const void *)q)[i] : ((const uint32_t *)(const void *)q)[i])
    for (uint32_t i = 0, j; i < n; i = j) { uint32_t a = IX(i); for (j = i + 1; j < n && IX(j) == a + j - i; j++) { } vkCmdDrawIndexed(g_c->c, m, j - i, 0, (int32_t)a, (uint32_t)((int64_t)a + bv)); g_strips++; }
#undef IX
}
#define STRIPS (g_gs && g_gs->e && g_gs->e->kind == 4)
static void drw(uint32_t n, uint32_t inst, uint32_t first, uint32_t fi_) { POOL; if (STRIPS && n && inst) { strips(n, inst, first, 0, 0); return; } if (n && inst && predraw(0)) vkCmdDraw(g_c->c, n, inst, first, fi_); }
static void dri(uint32_t n, uint32_t inst, uint32_t first, int32_t bv, uint32_t fi_) { POOL; if (STRIPS && n && inst && C.ib) { strips(n, inst, first, bv, 1); return; } if (n && inst && C.ib && predraw(1)) vkCmdDrawIndexed(g_c->c, n, inst, first, bv, fi_); }
X(Draw, void, uint32_t n, uint32_t f) { drw(n, 1, f, 0); }
X(DrawIndexed, void, uint32_t n, uint32_t f, int32_t b) { dri(n, 1, f, b, 0); }
X(DrawInstanced, void, uint32_t n, uint32_t i, uint32_t f, uint32_t fi_) { drw(n, i, f, fi_); }
X(DrawIndexedInstanced, void, uint32_t n, uint32_t i, uint32_t f, int32_t b, uint32_t fi_) { dri(n, i, f, b, fi_); }
X(DrawInstancedIndirect, void, obj *b, uint32_t o) { POOL; if (b && predraw(0)) vkCmdDrawIndirect(g_c->c, b->buf->b, o, 1, 16); }
X(DrawIndexedInstancedIndirect, void, obj *b, uint32_t o) { POOL; if (b && C.ib && predraw(1)) vkCmdDrawIndexedIndirect(g_c->c, b->buf->b, o, 1, 20); }
static void disp(uint32_t x, uint32_t y, uint32_t z, obj *ib, uint32_t io) { POOL; obj *s = C.s[CS].sh; if (!s || !s->e || !s->e->n || g_lost) return; if (nclr) clears(); end_enc();
    if (!s->cps) { if (s->cpl) return; VkDescriptorSetLayout l = dsl(s); VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, 0, 0, 1, &l}; vkCreatePipelineLayout(g_dev, &li, 0, &s->cpl); VkComputePipelineCreateInfo i = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, 0, 0, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, 0, 0, VK_SHADER_STAGE_COMPUTE_BIT, module(s), "main"}, s->cpl, 0, -1}; if (!i.stage.module || bad(vkCreateComputePipelines(g_dev, g_pc, 1, &i, 0, &s->cps), s->name)) { s->cps = 0; return; } g_newpipes++; }
    cur(); ready(CS); order(1); memset(&E, 0, sizeof E); vkCmdBindPipeline(g_c->c, VK_PIPELINE_BIND_POINT_COMPUTE, s->cps); bindstage(CS, s->cpl); if (ib) vkCmdDispatchIndirect(g_c->c, ib->buf->b, io); else vkCmdDispatch(g_c->c, x, y, z); wrote(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT); g_ran |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT; }
X(Dispatch, void, uint32_t x, uint32_t y, uint32_t z) { if (x && y && z) disp(x, y, z, 0, 0); }
X(DispatchIndirect, void, obj *b, uint32_t o) { if (b) disp(0, 0, 0, b, o); }

/* ---- memory the program sees (the reasons are with the same functions in w64/d3d11.m) */
static uint32_t readwait(obj *r, uint32_t type, uint32_t fl) { if (r->usage != 3) { flush(1); return 0; }
    if (r->wser) { if (r->wser == g_ser) flush(0); poll_done(); if (g_done < r->wser) { if (fl & 0x100000) return 0x887a000au; wait_for(r->wser); } r->wser = 0; }
    if (type != 1 && r->userr) { poll_done(); if (g_done < r->userr) { vbuf **b = r->kind == K_BUF ? &r->buf : &r->stg, *n = newbuf((*b)->len); if (n) { memcpy(n->map, (*b)->map, n->len); bin_(G_BUF, *b); *b = n; } } r->userr = 0; } return 0; }
X(Map, uint32_t, obj *r, uint32_t sub, uint32_t type, uint32_t fl, uint64_t *m) { POOL;
    if (r->kind == K_BUF) { if (type == 4) { vbuf *b = renewed(r->buf, r->bind); if (!b) return 0x8007000eu; r->buf = b; } else if (type != 5) { uint32_t w = readwait(r, type, fl); if (w) return w; } m[0] = (uint64_t)r->buf->map; m[1] = (uint64_t)r->size << 32 | r->size; return 0; }
    if (!r->stg) return E_INVALIDARG; if (type == 4) { vbuf *n = newbuf(r->stg->len); if (!n) return 0x8007000eu; bin_(G_BUF, r->stg); r->stg = n; } else if (type != 5) { uint32_t w = readwait(r, type, fl); if (w) return w; }
    uint32_t row, rows; pitch(r, sub % r->mips, &row, &rows); m[0] = (uint64_t)r->stg->map + r->stgoff[sub]; m[1] = (uint64_t)(r->stgpitch[sub % r->mips] * rows) << 32 | r->stgpitch[sub % r->mips]; return 0; }
X(Unmap, void, obj *r, uint32_t sub) { if (r->kind == K_TEX && r->usage == 2) { uint32_t m = sub % r->mips, row, rows; pitch(r, m, &row, &rows); upload(r, sub, r->stg->map + r->stgoff[sub], r->stgpitch[m], r->stgpitch[m] * rows, 0, 0); } }
static void before_copy(void) { if (nclr) clears(); end_enc(); order(1); }
static void copybuf(vbuf *s, uint64_t so, vbuf *d, uint64_t to, uint64_t n) { if (so >= s->len || to >= d->len) return; if (n > s->len - so) n = s->len - so; if (n > d->len - to) n = d->len - to; if (!n) return; before_copy(); VkBufferCopy c = {so, to, n}; vkCmdCopyBuffer(cb(), s->b, d->b, 1, &c); wrote(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT); }
X(UpdateSubresource, void, obj *r, uint32_t sub, const uint32_t *box, const void *p, uint32_t rp, uint32_t dp) {
    if (r->kind == K_BUF) { POOL; uint32_t o = box ? box[0] : 0, n = box ? box[3] - box[0] : r->size; if (o > r->size || n > r->size - o) return; if (!o && n == r->size && !(r->bind & ~7u)) { vbuf *b = renewed(r->buf, r->bind); if (b) { r->buf = b; memcpy(b->map, p, n); } return; } vbuf *s = newbuf(n); if (!s) return; memcpy(s->map, p, n); copybuf(s, 0, r->buf, o, n); bin_(G_BUF, s); return; }
    if (r->tex) upload(r, sub, p, rp, dp, box, 0); }
static void copysub(obj *d, uint32_t ds, uint32_t x, uint32_t y, uint32_t z, obj *s, uint32_t ss, const uint32_t *box) {
    if (d->kind == K_BUF) { copybuf(s->buf, box ? box[0] : 0, d->buf, x, box ? box[3] - box[0] : s->size); return; }
    uint32_t sm = ss % s->mips, dm = ds % d->mips, sa = ss / s->mips, da = ds / d->mips; if (sa >= s->arr || da >= d->arr) return; fmtinfo f = fi(s->fmt, s->bind & 0x40); uint32_t W = mipd(s->w, sm), H = mipd(s->h, sm), D_ = s->dim == 3 ? mipd(s->d, sm) : 1, b[6] = {0, 0, 0, W, H, D_}; if (box) memcpy(b, box, 24); if (b[3] > W) b[3] = W; if (b[4] > H) b[4] = H; if (b[5] > D_) b[5] = D_; if (b[0] >= b[3] || b[1] >= b[4] || b[2] >= b[5]) return;
    uint32_t w = b[3] - b[0], h = b[4] - b[1], dd = b[5] - b[2], dW = mipd(d->w, dm), dH = mipd(d->h, dm); if (x >= dW || y >= dH) return; if (w > dW - x) w = dW - x; if (h > dH - y) h = dH - y; before_copy(); uint32_t as = s->tex ? s->tex->aspect : d->tex ? d->tex->aspect : 1, one = as == 6 ? 2 : as;
    if (s->tex && d->tex) { int self = s == d; want(s->tex, sm, 1, layer_of(s, sa), 1, self ? L_GEN : L_SRC, 0); want(d->tex, dm, 1, layer_of(d, da), 1, self ? L_GEN : L_DST, 0); VkImageCopy c = {{as, sm, layer_of(s, sa), 1}, {(int32_t)b[0], (int32_t)b[1], (int32_t)b[2]}, {d->tex->aspect, dm, layer_of(d, da), 1}, {(int32_t)x, (int32_t)y, (int32_t)z}, {w, h, dd}}; vkCmdCopyImage(cb(), s->tex->im, self ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->tex->im, self ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c); }
    else if (s->tex) { want(s->tex, sm, 1, layer_of(s, sa), 1, L_SRC, 0); uint32_t bp = as == 1 ? f.bpp : one == 2 && s->tex->f == VK_FORMAT_D16_UNORM ? 2 : 4; VkBufferImageCopy c = {d->stgoff[ds] + y / f.blk * d->stgpitch[dm] + x / f.blk * bp, d->stgpitch[dm] / bp * f.blk, 0, {one, sm, layer_of(s, sa), 1}, {(int32_t)b[0], (int32_t)b[1], (int32_t)b[2]}, {w, h, dd}}; vkCmdCopyImageToBuffer(cb(), s->tex->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->stg->b, 1, &c); }
    else if (d->tex) { want(d->tex, dm, 1, layer_of(d, da), 1, L_DST, 0); uint32_t bx[6] = {x, y, z, x + w, y + h, z + dd}; copy_in(cb(), d, dm, da, s->stg, s->stgoff[ss] + b[1] / f.blk * s->stgpitch[sm] + b[0] / f.blk * f.bpp, s->stgpitch[sm] / f.bpp * f.blk, bx); }
    else { uint32_t rows = (h + f.blk - 1) / f.blk, n = (w + f.blk - 1) / f.blk * f.bpp; for (uint32_t r = 0; r < rows; r++) { VkBufferCopy c = {s->stgoff[ss] + (b[1] / f.blk + r) * s->stgpitch[sm] + b[0] / f.blk * f.bpp, d->stgoff[ds] + (y / f.blk + r) * d->stgpitch[dm] + x / f.blk * f.bpp, n}; vkCmdCopyBuffer(cb(), s->stg->b, d->stg->b, 1, &c); } }
    wrote(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT); g_ran |= VK_PIPELINE_STAGE_TRANSFER_BIT; }
static void copied(obj *d, obj *s) { cur(); if (d->usage == 3) d->wser = g_ser; if (s->usage == 3) s->userr = g_ser; }
X(UpdateSubresource1, void, obj *r, uint32_t sub, const uint32_t *box, const void *p, uint32_t rp, uint32_t dp, uint32_t fl) { w_ID3D11DeviceContext_UpdateSubresource(self, r, sub, box, p, rp, dp); }
X(CopySubresourceRegion, void, obj *d, uint32_t ds, uint32_t x, uint32_t y, uint32_t z, obj *s, uint32_t ss, const uint32_t *box) { POOL; copysub(d, ds, x, y, z, s, ss, box); copied(d, s); }
X(CopySubresourceRegion1, void, obj *d, uint32_t ds, uint32_t x, uint32_t y, uint32_t z, obj *s, uint32_t ss, const uint32_t *box, uint32_t fl) { POOL; copysub(d, ds, x, y, z, s, ss, box); copied(d, s); }
X(CopyResource, void, obj *d, obj *s) { POOL; uint32_t n = d->kind == K_BUF ? 1 : d->mips * d->arr; for (uint32_t i = 0; i < n; i++) copysub(d, i, 0, 0, 0, s, i, 0); copied(d, s); }
static VkFilter filter_of(VkFormat f) { return usable(f) & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST; }
X(GenerateMips, void, obj *v) { POOL; if (!v || !v->res->tex || v->snm < 2 || v->res->tex->aspect != 1) return; obj *r = v->res; before_copy(); uint32_t s = r->dim == 3 ? 0 : v->ss, ns = r->dim == 3 ? 1 : v->sns;
    for (uint32_t m = v->sm; m + 1 < v->sm + v->snm; m++) { want(r->tex, m, 1, s, ns, L_SRC, 0); want(r->tex, m + 1, 1, s, ns, L_DST, 0); VkImageBlit b = {{1, m, s, ns}, {{0, 0, 0}, {(int32_t)mipd(r->w, m), (int32_t)mipd(r->h, m), r->dim == 3 ? (int32_t)mipd(r->d, m) : 1}}, {1, m + 1, s, ns}, {{0, 0, 0}, {(int32_t)mipd(r->w, m + 1), (int32_t)mipd(r->h, m + 1), r->dim == 3 ? (int32_t)mipd(r->d, m + 1) : 1}}}; vkCmdBlitImage(cb(), r->tex->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r->tex->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, filter_of(r->tex->f)); }
    want(r->tex, v->sm, v->snm, s, ns, L_READ, SHADERS); }
X(ResolveSubresource, void, obj *d, uint32_t ds, obj *s, uint32_t ss, uint32_t f) { POOL; if (!d->tex || !s->tex) return; if (s->samples == 1) { copysub(d, ds, 0, 0, 0, s, ss, 0); return; } before_copy(); want(s->tex, ss % s->mips, 1, ss / s->mips, 1, L_SRC, 0); want(d->tex, ds % d->mips, 1, ds / d->mips, 1, L_DST, 0); VkImageResolve c = {{s->tex->aspect, ss % s->mips, ss / s->mips, 1}, {0}, {d->tex->aspect, ds % d->mips, ds / d->mips, 1}, {0}, {mipd(s->w, ss % s->mips), mipd(s->h, ss % s->mips), 1}}; vkCmdResolveImage(cb(), s->tex->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->tex->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c); wrote(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT); }
static void clear_uav(obj *v, VkClearColorValue c, uint32_t word) { if (!v) return; before_copy(); if (v->res->kind == K_BUF) vkCmdFillBuffer(cb(), v->res->buf->b, 0, v->res->buf->len & ~3u, word); else { obj *r = v->res; want(r->tex, v->sm, 1, r->dim == 3 ? 0 : v->ss, r->dim == 3 ? 1 : v->sns, L_DST, 0); VkImageSubresourceRange g = {1, v->sm, 1, r->dim == 3 ? 0 : v->ss, r->dim == 3 ? 1 : v->sns}; vkCmdClearColorImage(cb(), r->tex->im, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &g); } wrote(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT); }
X(ClearUnorderedAccessViewUint, void, obj *v, const uint32_t *c) { POOL; VkClearColorValue k; if (v && v->res->tex && v->ivf != v->res->tex->f) ONCE("an image is cleared through a view of another format\n"); memcpy(&k, c, 16); if (v && v->res->tex) switch (v->ivf) { case VK_FORMAT_R32_UINT: case VK_FORMAT_R32_SINT: case VK_FORMAT_R8_UINT: case VK_FORMAT_R16_UINT: case VK_FORMAT_R8G8B8A8_UINT: case VK_FORMAT_R32G32_UINT: case VK_FORMAT_R32G32B32A32_UINT: case VK_FORMAT_R16G16_UINT: case VK_FORMAT_R16G16B16A16_UINT: break; default: for (int i = 0; i < 4; i++) k.float32[i] = (float)c[i]; } clear_uav(v, k, c[0]); }
X(ClearUnorderedAccessViewFloat, void, obj *v, const float *c) { POOL; VkClearColorValue k; uint32_t w; memcpy(&k, c, 16); memcpy(&w, c, 4); clear_uav(v, k, w); }
X(Flush, void, int x) { POOL; flush(0); }
/* ---- queries */
X(Begin, void, obj *q) { POOL; q->nq = 0; if (q->qtype == 1 || q->qtype == 5) { if (g_qon) { vkCmdEndQuery(g_c->c, g_c->q, (uint32_t)g_qi); g_qon = 0; } C.q = q; qmark(); } }
X(End, void, obj *q) { POOL; if (q->qtype == 1 || q->qtype == 5) { if (g_qon) { vkCmdEndQuery(g_c->c, g_c->q, (uint32_t)g_qi); g_qon = 0; } C.q = 0; } q->qser = g_c || nclr ? g_ser : g_ser - 1; q->polls = 0; q->qval = now_ns(); }
X(GetData, uint32_t, obj *q, void *d, uint32_t n, uint32_t fl) {
    { POOL; if (q->polls < 0) return 0x887a0001u; if (q->qser == g_ser && !(fl & 1)) { if (!g_c && nclr) clears(); flush(0); } static uint64_t asked; if (g_done < q->qser) { uint64_t now = now_ns(); if (now - asked > 1000000) { poll_done(); asked = now_ns(); } } }
    if (g_done < q->qser) { if (++q->polls >= 2 && q->qser != g_ser) for (int i = 0; i < NCMD; i++) if (g_cmd[i].ser == q->qser) { vkWaitForFences(g_dev, 1, &g_cmd[i].f, 1, 500000); break; } return 1; }    /* asked again and again: a short wait is cheaper than the asking */
    q->polls = 0; if (!d || !n) return 0; uint64_t v = 0; if (q->qtype == 0) { *(uint32_t *)d = 1; return 0; } if (q->qtype == 1 || q->qtype == 5) { for (int i = 0; i < q->nq; i++) v += g_vis[q->qoff[i]]; if (q->qtype == 5) { *(uint32_t *)d = v != 0; return 0; } } if (q->qtype == 2) v = q->qval; memset(d, 0, n); if (q->qtype == 3) v = 1000000000; memcpy(d, &v, n < 8 ? n : 8); return 0; }
X(SetPredication, void, obj *p, int v) { if (p) ONCE("predication ignored\n"); }

/* ---- the device */
static void cache_file(char *p, size_t n) { const char *r = getenv("W64_ROOT"); snprintf(p, n, "%s/pipelines-%08x-%08x.bin", r ? r : ".", g_prop.deviceID, g_prop.driverVersion); }
static int init(void) { POOL;
    if (g_dev) return 1; const char *ie[] = {"VK_KHR_surface", "VK_KHR_android_surface"}; VkApplicationInfo ai = {VK_STRUCTURE_TYPE_APPLICATION_INFO, 0, "DAISY", 1, "DAISY", 1, VK_API_VERSION_1_2}; VkInstanceCreateInfo ii = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, 0, 0, &ai, 0, 0, 2, ie}; if (bad(vkCreateInstance(&ii, 0, &g_inst), "Vulkan")) return 0;
    uint32_t n = 1; vkEnumeratePhysicalDevices(g_inst, &n, &g_phys); if (!n) { SAY("no Vulkan device\n"); return 0; } vkGetPhysicalDeviceProperties(g_phys, &g_prop); vkGetPhysicalDeviceMemoryProperties(g_phys, &g_mp); VkQueueFamilyProperties qf[16]; n = 16; vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &n, qf); for (g_fam = 0; g_fam < n && (qf[g_fam].queueFlags & 3) != 3; g_fam++) { }
    int v12 = g_prop.apiVersion >= VK_API_VERSION_1_2; VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES}; VkPhysicalDeviceShaderDrawParametersFeatures dp = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES, v12 ? &f12 : 0}; VkPhysicalDeviceFeatures2 f2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &dp}; vkGetPhysicalDeviceFeatures2(g_phys, &f2); g_feat = f2.features;
    VkPhysicalDeviceVulkan12Features e12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .shaderOutputLayer = f12.shaderOutputLayer, .shaderOutputViewportIndex = f12.shaderOutputViewportIndex}; dp.pNext = v12 ? &e12 : 0; const VkPhysicalDeviceFeatures *q = &g_feat; VkPhysicalDeviceFeatures *o = &f2.features; VkPhysicalDeviceFeatures on = {0};
#define ON(x) on.x = q->x;
    ON(robustBufferAccess) ON(fullDrawIndexUint32) ON(imageCubeArray) ON(independentBlend) ON(geometryShader) ON(tessellationShader) ON(sampleRateShading) ON(dualSrcBlend) ON(drawIndirectFirstInstance) ON(depthClamp) ON(depthBiasClamp) ON(fillModeNonSolid) ON(samplerAnisotropy) ON(textureCompressionBC) ON(occlusionQueryPrecise) ON(vertexPipelineStoresAndAtomics) ON(fragmentStoresAndAtomics) ON(shaderImageGatherExtended) ON(shaderStorageImageReadWithoutFormat) ON(shaderStorageImageWriteWithoutFormat) ON(shaderStorageImageMultisample) ON(shaderClipDistance) ON(shaderCullDistance)
    ON(shaderUniformBufferArrayDynamicIndexing) ON(shaderSampledImageArrayDynamicIndexing) ON(shaderStorageBufferArrayDynamicIndexing)
    *o = on; float pr = 1; VkDeviceQueueCreateInfo qi = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, 0, 0, g_fam, 1, &pr}; const char *de[4] = {"VK_KHR_swapchain"}; uint32_t nde = 1; static VkExtensionProperties xp[400]; n = 400; vkEnumerateDeviceExtensionProperties(g_phys, 0, &n, xp); for (uint32_t i = 0; i < n; i++) if (!v12 && !strcmp(xp[i].extensionName, "VK_EXT_shader_viewport_index_layer")) de[nde++] = "VK_EXT_shader_viewport_index_layer";
    VkDeviceCreateInfo di = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2, 0, 1, &qi, 0, 0, nde, de, 0}; if (bad(vkCreateDevice(g_phys, &di, 0, &g_dev), "device")) return 0; vkGetDeviceQueue(g_dev, g_fam, 0, &g_q); g_nobc = !g_feat.textureCompressionBC;
    char p[600]; cache_file(p, sizeof p); void *c = 0; size_t cn = 0; FILE *f = fopen(p, "rb"); if (f) { fseek(f, 0, SEEK_END); cn = (size_t)ftell(f); rewind(f); c = malloc(cn); cn = fread(c, 1, cn, f); fclose(f); } VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO, 0, 0, cn, c}; if (vkCreatePipelineCache(g_dev, &ci, 0, &g_pc)) { ci.initialDataSize = 0; vkCreatePipelineCache(g_dev, &ci, 0, &g_pc); } free(c);
    VkSamplerCreateInfo s = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = 1, .minFilter = 1, .mipmapMode = 1, .maxLod = 1000, .maxAnisotropy = 1}; vkCreateSampler(g_dev, &s, 0, &g_defsamp); g_zero = newbuf(65536); memset(g_zero->map, 0, 65536); open_shaders();
    SAY("%s, Vulkan %u.%u, %u shaders%s%s%s\n", g_prop.deviceName, VK_VERSION_MAJOR(g_prop.apiVersion), VK_VERSION_MINOR(g_prop.apiVersion), g_nents, g_nobc ? ", no BC textures" : "", dp.shaderDrawParameters ? "" : ", no base vertex in shaders", !v12 || !f12.shaderOutputLayer ? ", no slice from a vertex shader" : "");
    g_device = mk(K_DEV, "ID3D11Device1", "ID3D11Device"); g_ctx = mk(K_CTX, "ID3D11DeviceContext1", "ID3D11DeviceChild ID3D11DeviceContext"); return 1; }
/* the finished pipelines go to a file now and then, so that the next start has them */
static void *keep_main(void *x) { size_t n = 0; char p[600], t[620]; cache_file(p, sizeof p); snprintf(t, sizeof t, "%s.new", p); if (!vkGetPipelineCacheData(g_dev, g_pc, &n, 0) && n) { void *b = malloc(n); if (b && !vkGetPipelineCacheData(g_dev, g_pc, &n, b)) { FILE *f = fopen(t, "wb"); if (f) { int ok = fwrite(b, 1, n, f) == n; fclose(f); if (ok) rename(t, p); } } free(b); } *(_Atomic int *)x = 0; return 0; }
static void keep_pipes(void) { static _Atomic int busy; static int kept; static uint64_t t; uint64_t n = now_ns(); if (g_newpipes == kept || busy || n - t < 10000000000ull) return; t = n; kept = g_newpipes; busy = 1; pthread_t h; if (!pthread_create(&h, 0, keep_main, &busy)) pthread_detach(h); else busy = 0; }
W64(d3d11, D3D11CreateDevice, uint32_t, void *ad, uint32_t ty, void *sw, uint32_t fl, const uint32_t *lv, uint32_t nl, uint32_t sdk, obj **dev, uint32_t *fl_out, obj **ctx) { if (!init()) return 0x887a0004u; uint32_t L = 0xb000; if (lv && nl) { L = 0; for (uint32_t i = 0; i < nl && !L; i++) if (lv[i] <= 0xb000) L = lv[i]; if (!L) return E_INVALIDARG; } if (fl_out) *fl_out = L; if (dev) { *dev = g_device; c_addref(g_device); } if (ctx) { *ctx = g_ctx; c_addref(g_ctx); } return 0; }
static WINAPI64 uint32_t a_desc(obj *t, uint8_t *d) { memset(d, 0, 304); for (int i = 0; g_prop.deviceName[i] && i < 127; i++) ((uint16_t *)d)[i] = (uint8_t)g_prop.deviceName[i]; uint32_t v[2] = {0x10de, 0x2d05}; memcpy(d + 256, v, 8); uint64_t m = 0; for (uint32_t i = 0; i < g_mp.memoryHeapCount; i++) if (g_mp.memoryHeaps[i].flags & 1 && g_mp.memoryHeaps[i].size > m) m = g_mp.memoryHeaps[i].size; m /= 2; memcpy(d + 272, &m, 8); return 0; }
static WINAPI64 uint32_t a_desc1(obj *t, uint8_t *d) { memset(d + 304, 0, 8); return a_desc(t, d); }
W64ADDR(IDXGIAdapter1, GetDesc, a_desc) W64ADDR(IDXGIAdapter1, GetDesc1, a_desc1)

/* ---- the window: the back buffer is an ordinary picture, which Present copies to the system's */
static struct { VkSurfaceKHR s; VkSwapchainKHR c; VkImage im[8]; VkSemaphore acq[NCMD + 1], rel[8]; uint32_t n, w, h; int turn, ai; } W = {.turn = -1};
static void window_gone(void) { if (!W.s) return; flush(1); vkQueueWaitIdle(g_q); if (W.c) vkDestroySwapchainKHR(g_dev, W.c, 0); vkDestroySurfaceKHR(g_inst, W.s, 0); W.c = 0; W.s = 0; }
static int window_new(void *win) {
    if (!W.s) { VkAndroidSurfaceCreateInfoKHR i = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, 0, 0, win}; if (bad(vkCreateAndroidSurfaceKHR(g_inst, &i, 0, &W.s), "window")) return 0; }
    VkSurfaceCapabilitiesKHR c; if (bad(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, W.s, &c), "window")) return 0; VkBool32 ok; vkGetPhysicalDeviceSurfaceSupportKHR(g_phys, g_fam, W.s, &ok); VkSurfaceFormatKHR sf[64]; uint32_t n = 64, k = 0; vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, W.s, &n, sf); for (uint32_t i = 0; i < n; i++) if (sf[i].format == VK_FORMAT_R8G8B8A8_UNORM && !sf[i].colorSpace) k = i;
    W.w = c.currentExtent.width == ~0u ? 1280 : c.currentExtent.width; W.h = c.currentExtent.height == ~0u ? 720 : c.currentExtent.height; if (!W.w || !W.h) return 0; if (c.currentTransform & (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR | VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR) && !(c.supportedTransforms & 1)) ONCE("the system does not turn the picture\n"); uint32_t mn = c.minImageCount < 3 ? 3 : c.minImageCount; if (c.maxImageCount && mn > c.maxImageCount) mn = c.maxImageCount;
    VkSwapchainKHR old = W.c; VkSwapchainCreateInfoKHR i = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, 0, 0, W.s, mn, sf[k].format, sf[k].colorSpace, {W.w, W.h}, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT | (c.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT), VK_SHARING_MODE_EXCLUSIVE, 0, 0, c.supportedTransforms & 1 ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : c.currentTransform, c.supportedCompositeAlpha & 1 ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_PRESENT_MODE_FIFO_KHR, 1, old};
    if (old) { flush(1); vkQueueWaitIdle(g_q); } VkResult r = vkCreateSwapchainKHR(g_dev, &i, 0, &W.c); if (old) vkDestroySwapchainKHR(g_dev, old, 0); if (bad(r, "swap chain")) { W.c = 0; return 0; } W.n = 8; vkGetSwapchainImagesKHR(g_dev, W.c, &W.n, W.im); VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; for (int j = 0; j < NCMD + 1; j++) if (!W.acq[j]) vkCreateSemaphore(g_dev, &si, 0, &W.acq[j]); for (int j = 0; j < 8; j++) if (!W.rel[j]) vkCreateSemaphore(g_dev, &si, 0, &W.rel[j]);
    SAY("window %ux%u, format %d, %u pictures\n", W.w, W.h, sf[k].format, W.n); return 1; }
static void to_window(obj *b) {
    int turn = 0; double waited = 0; void *w = host_window_take(&turn, &waited); if (!w) { flush(0); return; } if (turn != W.turn || !W.c) { if (turn != W.turn) window_gone(); W.turn = turn; if (!window_new(w)) { flush(0); host_window_done(); return; } }
    uint32_t ix = 0; VkSemaphore a = W.acq[W.ai]; VkResult r = vkAcquireNextImageKHR(g_dev, W.c, 2000000000ull, a, 0, &ix); if (r == VK_ERROR_OUT_OF_DATE_KHR) { if (window_new(w)) r = vkAcquireNextImageKHR(g_dev, W.c, 2000000000ull, a, 0, &ix); } if (r < 0 || r == VK_TIMEOUT || r == VK_NOT_READY) { bad(r, "next picture"); flush(0); host_window_done(); return; } W.ai = (W.ai + 1) % (NCMD + 1);
    before_copy(); want(b->tex, 0, 1, 0, 1, L_SRC, 0); VkImageMemoryBarrier m = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, 0, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, W.im[ix], {1, 0, 1, 0, 1}}; vkCmdPipelineBarrier(cb(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &m);
    VkImageBlit t = {{1, 0, 0, 1}, {{0, 0, 0}, {(int32_t)b->w, (int32_t)b->h, 1}}, {1, 0, 0, 1}, {{0, 0, 0}, {(int32_t)W.w, (int32_t)W.h, 1}}}; vkCmdBlitImage(cb(), b->tex->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, W.im[ix], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &t, VK_FILTER_LINEAR);
    m.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; m.dstAccessMask = 0; m.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; m.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR; vkCmdPipelineBarrier(cb(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1, &m);
    send_work(0, a, W.rel[ix]); VkPresentInfoKHR p = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, 0, 1, &W.rel[ix], 1, &W.c, &ix, 0}; r = vkQueuePresentKHR(g_q, &p); if (r == VK_ERROR_OUT_OF_DATE_KHR) { vkQueueWaitIdle(g_q); window_new(w); } else bad(r, "present"); host_window_done(); }
static void swsize(void *hwnd, uint32_t *w, uint32_t *h) { if (!*w || !*h) { void *w64_native_fn(const char *, const char *); WINAPI64 int (*g)(void *, int32_t *) = w64_native_fn("USER32.dll", "GetClientRect"); int32_t r[4] = {0}; if (g && g(hwnd, r)) { if (!*w) *w = (uint32_t)(r[2] - r[0]); if (!*h) *h = (uint32_t)(r[3] - r[1]); } } if (!*w) *w = 1; if (!*h) *h = 1; }
/* the picture is made without sRGB, so that copying it to the window changes nothing; views of it may have it */
static uint32_t backbuf(obj *s) { uint32_t f = s->st[4] == 28 || s->st[4] == 29 ? 27 : s->st[4] == 87 || s->st[4] == 91 ? 90 : s->st[4]; uint32_t r = mktex(2, s->st[0], s->st[1], 1, 1, 1, f, 1, 0, 0x28, 0, 0, 0, &s->back); if (!r) s->back->fmt = s->st[4]; return r; }
static obj *mkswap(const uint32_t *d) { obj *s = mk(K_SWAP, "IDXGISwapChain1", "IDXGIObject IDXGIDeviceSubObject IDXGISwapChain"); memcpy(s->st, d, 72); swsize(*(void **)(d + 12), &s->st[0], &s->st[1]); SAY("swap chain %ux%u (asked %ux%u), format %u\n", s->st[0], s->st[1], d[0], d[1], s->st[4]); backbuf(s); return s; }
M(IDXGIFactory1, CreateSwapChain, uint32_t, obj *t, void *dev, const uint32_t *d, obj **o) { init(); *o = mkswap(d); return 0; }
W64(d3d11, D3D11CreateDeviceAndSwapChain, uint32_t, void *ad, uint32_t ty, void *sw, uint32_t fl, const uint32_t *lv, uint32_t nl, uint32_t sdk, const uint32_t *sd, obj **sc, obj **dev, uint32_t *flo, obj **ctx) { uint32_t r = w_d3d11_D3D11CreateDevice(ad, ty, sw, fl, lv, nl, sdk, dev, flo, ctx); if (!r && sd && sc) *sc = mkswap(sd); return r; }
M(IDXGISwapChain, GetBuffer, uint32_t, obj *s, uint32_t i, const void *iid, obj **o) { *o = s->back; c_addref(s->back); return 0; }
M(IDXGISwapChain, ResizeBuffers, uint32_t, obj *s, uint32_t n, uint32_t w, uint32_t h, uint32_t f, uint32_t fl) { POOL; end_enc(); swsize(*(void **)(s->st + 12), &w, &h); s->st[0] = w; s->st[1] = h; if (f) s->st[4] = f; if (s->back) c_release(s->back); SAY("swap chain is now %ux%u\n", w, h); return backbuf(s); }
static void shot(obj *b, const char *file) {                              /* the picture as raw pixels, for tests */
    uint32_t n = b->w * b->h * 4; vbuf *v = newbuf(n); if (!v) return; before_copy(); want(b->tex, 0, 1, 0, 1, L_SRC, 0); VkBufferImageCopy c = {0, 0, 0, {1, 0, 0, 1}, {0}, {b->w, b->h, 1}}; vkCmdCopyImageToBuffer(cb(), b->tex->im, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, v->b, 1, &c); flush(1); FILE *f = fopen(file, "wb"); if (f) { fwrite(v->map, 1, n, f); fclose(f); } bin_(G_BUF, v); }
M(IDXGISwapChain, Present, uint32_t, obj *s, uint32_t sync, uint32_t fl) { POOL; if (fl & 1) return 0; if (nclr) clears(); end_enc(); static uint64_t n, t0; n++; if (n == 1 || n == 60) SAY("%llu frame%s presented\n", (unsigned long long)n, n > 1 ? "s" : "");
    static unsigned was, from; uint64_t t = now_ns(); if (n == 1 || t - t0 > 5000000000ull) { if (n > 1) SAY("%.1f fps, %.0f draws a frame, %u strips from points, %d pipelines, %llu MB\n", (n - from) * 1e9 / (double)(t - t0), (double)(g_draws - was) / (n - from), g_strips / (n - from), g_newpipes, (unsigned long long)(g_vram >> 20)); was = g_draws; from = n; t0 = t; g_strips = 0; }
    const char *sd = getenv("W64_SHOT"); static uint64_t at; if (!at) at = getenv("W64_SHOT_AT") ? strtoull(getenv("W64_SHOT_AT"), 0, 0) : 30; if (sd && s->back->tex && n % at == 0) shot(s->back, sd); if (s->back->tex) to_window(s->back); keep_pipes(); return 0; }
M(IDXGIFactory2, CreateSwapChainForHwnd, uint32_t, obj *t, void *dev, void *hwnd, const uint32_t *d, void *fs, void *out, obj **o) { init(); uint32_t k[18] = {d[0], d[1], 0, 1, d[2], 0, 0, d[4] ? d[4] : 1, d[5], d[6], d[7]}; memcpy(k + 12, &hwnd, 8); k[14] = 1; k[15] = d[9]; k[16] = d[11]; *o = mkswap(k); return 0; }
M(IDXGISwapChain1, Present1, uint32_t, obj *s, uint32_t sync, uint32_t fl, void *p) { return w_IDXGISwapChain_Present(s, sync, fl); }
W64(d3d12, D3D12CreateDevice, uint32_t, void *a, uint32_t lv, const void *iid, void **o) { if (o) *o = 0; return 0x887a0004u; }      /* this program gets Direct3D 11 */
