/* What a frame's time on the graphics chip went on. Now and then, while frames are heavy, the render passes of one frame
   are timed and the longest are logged with the shaders they drew with. Within a pass Metal gives no times on these chips. */
#define HEAVY_MS 8                      /* a frame that leaves less than half of 60 fps */
enum { TIMED_PASSES = 256, TIMED_SHADERS = 24, TIMED_SHOWN = 6 };
typedef struct { uint64_t name; uint32_t draws, prims; uint8_t blend; } timed_shader;
typedef struct {
    uint32_t w, h, fmt, targets, dw, dh, draws, prims, n; timed_shader sh[TIMED_SHADERS];
    double before;                      /* how much of the frame came before it */
} timed_pass;
typedef struct { uint32_t n, missed; uint64_t frame; MTLTimestamp cpu, gpu; id<MTLCounterSampleBuffer> at; timed_pass p[TIMED_PASSES]; } timed_frame;
static timed_frame *g_timed;            /* the frame being timed: only the thread that draws has it */
static int g_time_next;                 /* time the next frame */
uint64_t pe2_frame_no(void);

static void time_draw(uint64_t name, uint32_t prims, int blend);
static void times_start(device *d) {
    if (!g_time_next) return;
    g_time_next = 0;
    static int no; if (no) return;
    if (@available(macOS 11, iOS 14, *)) {
        id<MTLCounterSet> set = nil;
        for (id<MTLCounterSet> c in d->dev.counterSets) if ([c.name isEqual:MTLCommonCounterSetTimestamp]) set = c;
        MTLCounterSampleBufferDescriptor *cd = [[MTLCounterSampleBufferDescriptor new] autorelease];
        cd.counterSet = set; cd.storageMode = MTLStorageModeShared; cd.sampleCount = 4 * TIMED_PASSES;
        id<MTLCounterSampleBuffer> at = set && [d->dev supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary] ? [d->dev newCounterSampleBufferWithDescriptor:cd error:nil] : nil;
        if (at) {
            g_timed = calloc(1, sizeof *g_timed); g_timed->at = at; g_timed->frame = pe2_frame_no() + 1; d3d_time_draw = time_draw;
            [d->dev sampleTimestamps:&g_timed->cpu gpuTimestamp:&g_timed->gpu];
            return;
        }
    }
    no = 1; fprintf(stderr, "d3d: this graphics chip gives no times for passes\n");
}
static void times_pass(device *d, MTLRenderPassDescriptor *rp) {
    timed_frame *f = g_timed; if (!f) return;
    if (f->n == TIMED_PASSES) { f->missed++; return; }
    timed_pass *p = &f->p[f->n]; res *t = d->rt[0];
    if (t) { p->w = t->w; p->h = t->h; p->fmt = t->fmt; }
    for (int i = 0; i < 4; i++) p->targets += d->rt[i] != 0;
    if (rp.depthAttachment.texture) { p->dw = d->ds->w; p->dh = d->ds->h; }
    if (@available(macOS 11, iOS 14, *)) {
        MTLRenderPassSampleBufferAttachmentDescriptor *a = rp.sampleBufferAttachments[0];
        a.sampleBuffer = f->at; a.startOfVertexSampleIndex = 4 * f->n; a.endOfVertexSampleIndex = 4 * f->n + 1;
        a.startOfFragmentSampleIndex = 4 * f->n + 2; a.endOfFragmentSampleIndex = 4 * f->n + 3;
    }
    f->n++;
}
static void time_draw(uint64_t name, uint32_t prims, int blend) {
    timed_frame *f = g_timed; if (!f || !f->n || f->missed) return;
    timed_pass *p = &f->p[f->n - 1]; p->draws++; p->prims += prims;
    uint32_t i = 0; while (i < p->n && (p->sh[i].name != name || p->sh[i].blend != blend)) i++;
    if (i == TIMED_SHADERS) return;
    if (i == p->n) { p->n++; p->sh[i].name = name; p->sh[i].blend = blend; }
    p->sh[i].draws++; p->sh[i].prims += prims;
}
static double times_span(const MTLCounterResultTimestamp *t, uint32_t from) {      /* a pass without a draw has no times */
    uint64_t a = t[from].timestamp, b = t[from + 1].timestamp;
    return a == MTLCounterErrorValue || b == MTLCounterErrorValue || !a || b <= a ? 0 : (double)(b - a);
}
static void times_report(device *d, timed_frame *f) {
    if (@available(macOS 11, iOS 14, *)) {
        NSData *data = f->n ? [f->at resolveCounterRange:NSMakeRange(0, 4 * f->n)] : nil;
        const MTLCounterResultTimestamp *t = data.bytes;
        if (data.length < 4 * f->n * sizeof *t || !f->n) return;
        MTLTimestamp cpu, gpu; [d->dev sampleTimestamps:&cpu gpuTimestamp:&gpu];
        double ms = 1e-6 * (gpu > f->gpu ? (double)(cpu - f->cpu) / (gpu - f->gpu) : 1), all = 0, took[TIMED_PASSES], vert[TIMED_PASSES];
        for (uint32_t i = 0; i < f->n; i++) {
            f->p[i].before = all;
            vert[i] = ms * times_span(t, 4 * i); took[i] = ms * times_span(t, 4 * i + 2); all += took[i];
        }
        char s[4096]; int n = snprintf(s, sizeof s, "d3d: frame %llu: %u passes drew for %.1f ms on the GPU%s; the longest:\n", (unsigned long long)f->frame, f->n, all, f->missed ? " (and more were not timed)" : "");
        for (int k = 0; k < TIMED_SHOWN; k++) {
            uint32_t i = 0; for (uint32_t j = 1; j < f->n; j++) if (took[j] > took[i]) i = j;
            if (took[i] <= 0) break;
            timed_pass *p = &f->p[i];
            n += snprintf(s + n, sizeof s - n, "d3d:   %.2f ms, vertices %.2f: pass %u at %.1f ms, %ux%u format %u, %u targets, depth %ux%u; %u draws of %u primitives:",
                          took[i], vert[i], i + 1, p->before, p->w, p->h, p->fmt, p->targets, p->dw, p->dh, p->draws, p->prims);
            for (int m = 0; m < 6; m++) {
                timed_shader *b = 0; for (uint32_t j = 0; j < p->n; j++) if (p->sh[j].draws && (!b || p->sh[j].draws > b->draws)) b = &p->sh[j];
                if (!b) break;
                n += snprintf(s + n, sizeof s - n, b->name ? " ps_%016llx%s %u/%u" : " fixed%.0llx%s %u/%u", (unsigned long long)b->name, b->blend ? " blended" : "", b->draws, b->prims);
                b->draws = 0;
            }
            n += snprintf(s + n, sizeof s - n, "\n");
            took[i] = 0;
        }
        fputs(s, stderr);
    }
}
/* before the frame's last command buffer goes to the GPU */
static void times_end(device *d) {
    timed_frame *f = g_timed; if (!f) return;
    g_timed = 0; d3d_time_draw = 0;
    [d->cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) { @autoreleasepool { times_report(d, f); [f->at release]; free(f); } }];
}
