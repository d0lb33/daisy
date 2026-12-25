// Pipelines and shaders one run had to make must be ready before the next run draws with them.
// Usage: pipeline_cache <root> <first|again|damaged>. The renderer source is included for its static functions.
#define DAISY_IOS_D3D9 1
#include "../../runtime/d3d9_draw.m"
#undef NDEBUG
#include <assert.h>

const char *pe2_root;
uint8_t *pe2_mem;
device *g_dev;
void begin_pass(device *d) { (void)d; }
uint64_t pe2_frame_no(void) { return 0; }
float f_of(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

#define SRC(r) (0x80E40000u | (r) << 28)
static uint32_t VS[] = {0xFFFE0300, 0x0200001F, 0x80000000, 0x900F0000,   /* dcl_position v0 */
                        0x0200001F, 0x80000000, 0xE00F0000,               /* dcl_position o0 */
                        0x0200001F, 0x80000005, 0xE00F0001,               /* dcl_texcoord o1 */
                        0x02000001, 0xE00F0000, SRC(1), 0x02000001, 0xE00F0001, SRC(1), 0x0000FFFF};
static uint32_t PS_TEX[] = {0xFFFF0300, 0x0200001F, 0x80000005, 0x900F0000, 0x02000001, 0x800F0800, SRC(1), 0x0000FFFF};
static uint32_t PS_COL[] = {0xFFFF0300, 0x0200001F, 0x8000000A, 0x900F0000, 0x02000001, 0x800F0800, SRC(1), 0x0000FFFF};

static res *shader(uint32_t *code, uint32_t n, uint32_t id) {
    res *r = calloc(1, sizeof *r); char err[256] = "";
    r->code = code; r->ncode = n; r->sh_id = id;
    assert(!shader_info(code, n, &r->info, err, sizeof err));
    return r;
}
static device *device_new(void) {
    device *d = calloc(1, sizeof *d);
    d->dev = MTLCreateSystemDefaultDevice(); assert(d->dev);
    d->libs = [NSMutableDictionary new]; d->pipes = [NSMutableDictionary new];
    return d;
}

// Draws that can be left out wait for their shaders on other threads; the game's thread only writes the Metal source.
static void new_shaders(void) {
    device *d = device_new(); d3d_warm_start(d);
    elem el = {0, 0, 2, 0, 0, 0}; char name[48]; pkey k; memset(&k, 0, sizeof k);
    k.strides[0] = 12; k.rtfmt[0] = MTLPixelFormatBGRA8Unorm; k.blend[8] = 15;
    static dispatch_semaphore_t go; go = dispatch_semaphore_create(0);       /* nothing is made until this is let go */
    for (int i = 0; i < 3; i++) dispatch_async(maker(), ^{ dispatch_semaphore_wait(go, DISPATCH_TIME_FOREVER); });
    res *vs = shader(VS, sizeof VS / 4, 1), *tex = shader(PS_TEX, sizeof PS_TEX / 4, 2), *col = shader(PS_COL, sizeof PS_COL / 4, 3);
    k.vs = 1; k.ps = 2;
    for (int i = 0; i < 5; i++) assert(!pipeline(d, &k, &el, 1, vs, tex, 1));
    assert(d->n_skip == 5 && !d->n_pipe && !d->libs.count && g_making.count == 2);     /* both asked for, once */
    pkey c = k; c.ps = 3; assert(pipeline(d, &c, &el, 1, vs, col, 0) && d->n_pipe == 1);   /* a draw that cannot wait has its own at once */
    pkey f; memset(&f, 0, sizeof f); f.strides[0] = 12; f.rtfmt[0] = MTLPixelFormatBGRA8Unorm; f.blend[8] = 15;
    f.ff.attr_diffuse = f.ff.attr_specular = f.ff.attr_normal = -1; memset(f.ff.attr_tex, -1, 8);
    assert(!pipeline(d, &f, &el, 1, NULL, NULL, 1) && g_making.count == 4);
    static uint32_t BAD[] = {0xFFFF0300, 0x02000001, 0x800F0800, 0xA0E40000, 0x0000FFFF}; res *bad = shader(BAD, 5, 4); static uint32_t junk[] = {0x12340300, 0x0000FFFF, 0, 0, 0}; bad->code = junk;
    pkey b = k; b.ps = 4; for (int i = 0; i < 3; i++) assert(!pipeline(d, &b, &el, 1, vs, bad, 1));
    for (int i = 0; i < 3; i++) dispatch_semaphore_signal(go);
    double t0 = CACurrentMediaTime();
    while (!pipeline(d, &k, &el, 1, vs, tex, 1) || !pipeline(d, &f, &el, 1, NULL, NULL, 1)) { assert(CACurrentMediaTime() - t0 < 20); usleep(500); }
    assert(d->n_pipe == 3);
    uint32_t skipped = d->n_skip; for (int i = 0; i < 3; i++) assert(!pipeline(d, &b, &el, 1, vs, bad, 1));
    assert(d->n_skip == skipped);                                   /* one that cannot be made is not waited for */
    puts("new shaders ok");
}

int main(int argc, char **argv) {
    @autoreleasepool {
        assert(argc == 3);
        pe2_root = argv[1];
        if (!strcmp(argv[2], "later-again")) { device *d = device_new(); d3d_warm_start(d); sleep(2); return 0; }
        if (!strcmp(argv[2], "new")) { new_shaders(); return 0; }
        int again = !strcmp(argv[2], "again");
        res *vs = shader(VS, sizeof VS / 4, 1), *tex = shader(PS_TEX, sizeof PS_TEX / 4, 2), *col = shader(PS_COL, sizeof PS_COL / 4, 3);
        elem el = {0, 0, 2, 0, 0, 0};                     /* float3 position */
        pkey k; memset(&k, 0, sizeof k);
        k.vs = 1; k.strides[0] = 12; k.rtfmt[0] = MTLPixelFormatBGRA8Unorm; k.blend[8] = 15;
        char name[48];

        device *d = device_new();
        d3d_warm_start(d);
        if (strcmp(argv[2], "first") && strcmp(argv[2], "later")) for (int i = 0; i < 500; i++) {        /* the background work ends with every record ready */
            int left = 0; pthread_mutex_lock(&g_warm_lock);
            for (NSData *q in g_warm_pipes) left += g_warm_pipes[q] == (id)[NSNull null];
            pthread_mutex_unlock(&g_warm_lock);
            if (!left) break; usleep(20000);
        }

        /* the vertex shader writes all PS_TEX reads, so that pairing uses the plain function */
        [shader_function(d, vs, &k.vk, tex, name, NULL) release]; assert(!strstr(name, "_v"));
        /* it does not write PS_COL's colour: a variant supplies it */
        [shader_function(d, vs, &k.vk, col, name, NULL) release]; assert(strstr(name, "_v"));

        k.ps = 2; assert(pipeline(d, &k, &el, 1, vs, tex, 0));
        k.ps = 3; assert(pipeline(d, &k, &el, 1, vs, col, 0));
        k.blend[1] = 5; assert(pipeline(d, &k, &el, 1, vs, col, 0));    /* blending is off: the same pipeline */
        k.blend[0] = 1; k.blend[2] = 6; k.blend[3] = 1; assert(pipeline(d, &k, &el, 1, vs, col, 0));
        pkey f; memset(&f, 0, sizeof f);                  /* fixed function both ends */
        f.strides[0] = 12; f.rtfmt[0] = MTLPixelFormatBGRA8Unorm; f.blend[8] = 15;
        f.ff.attr_diffuse = f.ff.attr_specular = f.ff.attr_normal = -1; memset(f.ff.attr_tex, -1, 8);
        assert(pipeline(d, &f, &el, 1, NULL, NULL, 0));

        if (!strcmp(argv[2], "later")) {                 /* a new state: the draw is left out until it is ready, and made once */
            k.blend[1] = 2; double t0 = CACurrentMediaTime(); int tries = 0;
            assert(!pipeline(d, &k, &el, 1, vs, col, 1)); assert(d->n_pipe == 5 && d->n_skip == 1);
            while (!pipeline(d, &k, &el, 1, vs, col, 1)) { assert(CACurrentMediaTime() - t0 < 20); tries++; usleep(200); }
            assert(d->n_pipe == 5 && d->n_skip == 1 + (uint32_t)tries);
            k.blend[1] = 3; assert(pipeline(d, &k, &el, 1, vs, col, 0) && d->n_pipe == 6);   /* one that cannot be left out is there at once */
            struct stat st; assert(!stat(pipe_file(), &st) && st.st_size == 6 * (off_t)sizeof(pipe_rec));

            res tex2 = {.kind = K_TEX}, surf = {.parent = &tex2}, once = {.kind = K_TEX}, onces = {.parent = &once}, zt = {.kind = K_TEX}, z = {.parent = &zt};
            uint64_t f0 = 10; d->rt[0] = &surf; d->s.rs[7] = 1;
            for (int i = 0; i < 3; i++) assert(!may_skip(d, &z, f0 + i));      /* not until it has been drawn for some frames */
            assert(may_skip(d, &z, f0 + 3) && may_skip(d, &z, f0 + 3) && may_skip(d, &z, f0 + 5));
            assert(!may_skip(d, 0, f0 + 5));                                    /* no depth: a full-screen step */
            d->s.rs[7] = 0; assert(!may_skip(d, &z, f0 + 5)); d->s.rs[7] = 1;
            d->rt[0] = &onces; assert(!may_skip(d, &z, f0 + 6)); d->rt[0] = &surf;      /* a picture made once */
            assert(!may_skip(d, &onces, f0 + 6));                               /* a depth map made once, beside a target in use */
            assert(!may_skip(d, &z, f0 + 60));                                  /* not used for a while */
            puts("later ok"); return 0;
        }
        if (strcmp(argv[2], "damaged")) assert(d->n_pipe == (again ? 0 : 4));
        struct stat st; assert(!stat(pipe_file(), &st) && st.st_size == 4 * (off_t)sizeof(pipe_rec));
        printf("%s: %u pipelines made while drawing\n", argv[2], d->n_pipe);
    }
    return 0;
}
