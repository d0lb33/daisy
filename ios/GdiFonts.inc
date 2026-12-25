// Process-local memory font installation and 32-bit GDI text measurement.
#import <CoreText/CoreText.h>
extern UIFont *pe2_font_for_handle(uint32_t handle);
static CTFontRef panelFont(uint32_t hdc) {
    GdiMemDC *dc = contextFor(hdc);
    return (__bridge CTFontRef)pe2_font_for_handle(dc ? dc->font : 0);
}
NATIVE(gdi32, AddFontMemResourceEx, 4) {
    static uint32_t nextResource = 0x4600;
    if (a[3]) *(uint32_t *)P(a[3]) = 0;
    if (!a[0] || !a[1] || a[1] > (32u<<20)) return 0;
    CFDataRef data = CFDataCreate(NULL,P(a[0]),a[1]);
    if (!data) return 0;
    CGDataProviderRef provider = CGDataProviderCreateWithCFData(data);
    if (!provider) { CFRelease(data); return 0; }
    CGFontRef font = CGFontCreateWithDataProvider(provider);
    CGDataProviderRelease(provider);
    CFRelease(data);
    if (!font) return 0;
    CFErrorRef err = NULL;
    bool ok = CTFontManagerRegisterGraphicsFont(font,&err) ||
              (err && CFErrorGetCode(err) == kCTFontManagerErrorAlreadyRegistered);
    if (err) CFRelease(err);
    CGFontRelease(font);
    if (!ok) return 0;
    if (a[3]) *(uint32_t *)P(a[3]) = 1;
    return nextResource++;
}
// Cached glyphs may continue to reference these fonts until process termination.
NATIVE(gdi32, RemoveFontMemResourceEx, 1) { return a[0] >= 0x4600; }
static int glyphAdvance(CTFontRef f, CGGlyph g) {
    return (int)lround(CTFontGetAdvancesForGlyphs(f,kCTFontOrientationHorizontal,&g,NULL,1));
}
static uint32_t panelWidths(uint32_t *args) {
    if (!args[3] || args[1] > args[2] || args[2] > 65535) return 0;
    CTFontRef f = panelFont(args[0]);
    int32_t *w = P(args[3]);
    for (uint32_t ch=args[1]; ch<=args[2]; ++ch,w+=3) {
        UniChar u=ch; CGGlyph g=0;
        CTFontGetGlyphsForCharacters(f,&u,&g,1);
        CGRect box=CTFontGetBoundingRectsForGlyphs(f,kCTFontOrientationHorizontal,&g,NULL,1);
        w[0]=floor(CGRectGetMinX(box));
        w[1]=ceil(CGRectGetMaxX(box))-w[0];
        w[2]=glyphAdvance(f,g)-w[0]-w[1];
    }
    return 1;
}
NATIVE(gdi32, GetCharABCWidthsW, 4) { return panelWidths(a); }
NATIVE(gdi32, GetCharABCWidthsA, 4) { return panelWidths(a); }
NATIVE(gdi32, GetTextExtentPoint32A, 4) {
    if (!a[3] || !a[1] || a[2]>65536) return 0;
    CTFontRef f=panelFont(a[0]);
    uint8_t *bytes=P(a[1]);
    int32_t *size=P(a[3]); size[0]=0;
    for (uint32_t j=0;j<a[2];++j) {
        UniChar u=bytes[j]; CGGlyph g=0;
        CTFontGetGlyphsForCharacters(f,&u,&g,1);
        size[0]+=glyphAdvance(f,g);
    }
    size[1]=ceil(CTFontGetAscent(f))+ceil(CTFontGetDescent(f));
    return 1;
}
static void fillTextMetrics(uint32_t *args,bool wide) {
    if (!args[1]) return;
    CTFontRef f=panelFont(args[0]);
    int32_t *t=P(args[1]);
    memset(t,0,wide?60:56);
    t[1]=ceil(CTFontGetAscent(f)); t[2]=ceil(CTFontGetDescent(f)); t[0]=t[1]+t[2];
    t[3]=MAX(0,t[0]-(int)round(CTFontGetSize(f))); t[4]=ceil(CTFontGetLeading(f));
    t[5]=MAX(1,(int)round(CTFontGetSize(f)*0.5));
    t[6]=MAX(t[5],(int)ceil(CTFontGetBoundingBox(f).size.width));
    t[7]=(CTFontGetSymbolicTraits(f)&kCTFontBoldTrait)?700:400;
    t[9]=t[10]=96;
    if(wide) { uint16_t v[4]={32,65535,63,32}; memcpy(t+11,v,8); }
    else { uint8_t v[4]={32,255,63,32}; memcpy(t+11,v,4); }
    ((uint8_t*)t)[wide?55:51]=5;
}
NATIVE(gdi32, GetTextMetricsA, 2) { fillTextMetrics(a,false); return 1; }
NATIVE(gdi32, GetTextMetricsW, 2) { fillTextMetrics(a,true); return 1; }
// Rasterize selected text to the bitmap that VGUI reads to populate its atlas.
static uint32_t drawTextBitmap(uint32_t *a,bool wide) {
    GdiMemDC *dc=contextFor(a[0]);
    GdiBitmap *bm=dc?bitmapFor(dc->bitmap):NULL;
    if(!bm || !a[5] || a[6]>8192 || (bm->depth!=32 && bm->depth!=24)) return 0;
    CTFontRef f=panelFont(a[0]);
    int x=(int32_t)a[1],top=(int32_t)a[2];
    int ascent=ceil(CTFontGetAscent(f)),descent=ceil(CTFontGetDescent(f));
    if ((dc->textAlign&24)==24) top-=ascent;
    else if(dc->textAlign&8) top-=ascent+descent;
    size_t n=(size_t)bm->width*bm->height;
    uint8_t *alpha=calloc(n,1);
    if (!alpha) return 0;
    CGContextRef context=CGBitmapContextCreate(alpha,bm->width,bm->height,8,bm->width,NULL,kCGImageAlphaOnly);
    if(!context){free(alpha);return 0;}
    CGContextSetShouldSmoothFonts(context,false);
    for(uint32_t i=0;i<a[6];i++) {
        UniChar c=wide?((uint16_t*)P(a[5]))[i]:((uint8_t*)P(a[5]))[i];
        CGGlyph glyph=c;
        if(!(a[3]&16)) CTFontGetGlyphsForCharacters(f,&c,&glyph,1);
        CGPoint pt=CGPointMake(x,(int)bm->height-top-ascent);
        CTFontDrawGlyphs(f,&glyph,&pt,1,context);
        x+=a[7]?((int32_t*)P(a[7]))[i]:glyphAdvance(f,glyph);
    }
    CGContextRelease(context);
    for(uint32_t row=0;row<bm->height;row++) for(uint32_t col=0;col<bm->width;col++) {
        uint8_t coverage=alpha[row*bm->width+col];
        uint8_t *pixel=pixelAt(bm,col,row);
        for(int k=0;k<3;k++) {
            int shift=(2-k)*8;
            int fg=(dc->textColor>>shift)&255;
            int bg=(dc->bkMode==2 || (a[3]&2))?((dc->bkColor>>shift)&255):pixel[k];
            pixel[k]=(fg*coverage+bg*(255-coverage)+127)/255;
        }
    }
    free(alpha);
    return 1;
}
NATIVE(gdi32, ExtTextOutA, 8) { return drawTextBitmap(a,false); }
NATIVE(gdi32, ExtTextOutW, 8) { return drawTextBitmap(a,true); }
// Reuse DAISY's existing Win64 grayscale glyph rasterizer with a Win32 call frame.
static uint32_t panelOutline(uint32_t *args) {
    if(!args[3]) return ~0u;
    CTFontRef font=panelFont(args[0]);
    uint32_t ch=args[1],fmt=args[2],cap=args[4];
    uint8_t *gm=P(args[3]),*o=args[5]?P(args[5]):NULL;
    CGGlyph g = ch;
    if (!(fmt & 0x80)) {
        UniChar u = ch;
        CTFontGetGlyphsForCharacters(font, &u, &g, 1);
    }
    fmt &= 0x7f;
    CGRect r = CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &g, NULL, 1);
    if (!(r.size.width >= 0 && r.size.width <= 4096 && r.size.height >= 0 && r.size.height <= 4096 &&
          fabs(r.origin.x) <= 65536 && fabs(r.origin.y) <= 65536)) return ~0u;
    int x0 = floor(CGRectGetMinX(r)), x1 = ceil(CGRectGetMaxX(r));
    int y0 = floor(CGRectGetMinY(r)), y1 = ceil(CGRectGetMaxY(r));
    int w = MAX(1, x1-x0), h = MAX(1, y1-y0);
    int32_t v[4] = {w, h, x0, y1};
    int16_t c[2] = {glyphAdvance(font,g), 0};
    memcpy(gm, v, 16);
    memcpy(gm + 16, c, 4);
    if (!fmt) return 0;
    if (fmt != 1 && (fmt < 4 || fmt > 6)) return ~0u;
    if (!r.size.width) return 0;
    int stride = fmt == 1 ? ((w + 31) / 32) * 4 : (w + 3) & ~3;
    uint32_t bytes = stride*h;
    if (!o) return bytes;
    if (cap < bytes) return ~0u;
    uint8_t *b = calloc(w*h, 1);
    if (!b) return ~0u;
    CGContextRef cx = CGBitmapContextCreate(b, w, h, 8, w, NULL, kCGImageAlphaOnly);
    if (!cx) { free(b); return ~0u; }
    CGPoint p = {-x0, -y0};
    CTFontDrawGlyphs(font, &g, &p, 1, cx);
    CGContextRelease(cx);
    int levels = fmt == 4 ? 4 : fmt == 5 ? 16 : 64;
    memset(o, 0, bytes);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint8_t coverage = b[y*w + x];
        if (fmt == 1) {
            if (coverage > 127) o[y*stride + x/8] |= 0x80 >> (x & 7);
        } else o[y*stride + x] = (coverage * levels + 127) / 255;
    }
    free(b);
    return bytes;
}
NATIVE(gdi32, GetGlyphOutlineA, 7) { return panelOutline(a); }
NATIVE(gdi32, GetGlyphOutlineW, 7) { return panelOutline(a); }
