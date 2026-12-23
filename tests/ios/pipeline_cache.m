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

int main(int argc, char **argv) {
    @autoreleasepool {
        assert(argc == 3);
        pe2_root = argv[1];
        int again = !strcmp(argv[2], "again");
        res *vs = shader(VS, sizeof VS / 4, 1), *tex = shader(PS_TEX, sizeof PS_TEX / 4, 2), *col = shader(PS_COL, sizeof PS_COL / 4, 3);
        elem el = {0, 0, 2, 0, 0, 0};                     /* float3 position */
        pkey k; memset(&k, 0, sizeof k);
        k.vs = 1; k.strides[0] = 12; k.rtfmt[0] = MTLPixelFormatBGRA8Unorm; k.blend[8] = 15;
        char name[48];

        device *d = device_new();
        d3d_warm_start(d);
        if (strcmp(argv[2], "first")) for (int i = 0; i < 500; i++) {        /* the background work ends with every record ready */
            int left = 0; pthread_mutex_lock(&g_warm_lock);
            for (NSData *q in g_warm_pipes) left += g_warm_pipes[q] == (id)[NSNull null];
            pthread_mutex_unlock(&g_warm_lock);
            if (!left) break; usleep(20000);
        }

        /* the vertex shader writes all PS_TEX reads, so that pairing uses the plain function */
        [shader_function(d, vs, &k.vk, tex, name) release]; assert(!strstr(name, "_v"));
        /* it does not write PS_COL's colour: a variant supplies it */
        [shader_function(d, vs, &k.vk, col, name) release]; assert(strstr(name, "_v"));

        k.ps = 2; assert(pipeline(d, &k, &el, 1, vs, tex));
        k.ps = 3; assert(pipeline(d, &k, &el, 1, vs, col));
        k.blend[1] = 5; assert(pipeline(d, &k, &el, 1, vs, col));    /* blending is off: the same pipeline */
        k.blend[0] = 1; k.blend[2] = 6; k.blend[3] = 1; assert(pipeline(d, &k, &el, 1, vs, col));
        pkey f; memset(&f, 0, sizeof f);                  /* fixed function both ends */
        f.strides[0] = 12; f.rtfmt[0] = MTLPixelFormatBGRA8Unorm; f.blend[8] = 15;
        f.ff.attr_diffuse = f.ff.attr_specular = f.ff.attr_normal = -1; memset(f.ff.attr_tex, -1, 8);
        assert(pipeline(d, &f, &el, 1, NULL, NULL));

        if (strcmp(argv[2], "damaged")) assert(d->n_pipe == (again ? 0 : 4));
        struct stat st; assert(!stat(pipe_file(), &st) && st.st_size == 4 * (off_t)sizeof(pipe_rec));
        printf("%s: %u pipelines made while drawing\n", argv[2], d->n_pipe);
    }
    return 0;
}
