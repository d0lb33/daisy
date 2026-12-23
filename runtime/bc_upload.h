/* Decode DXT1, DXT2/3 and DXT4/5 from the guest's packed shadow into RGBA8.
   Premultiplied DXT2/4 colors stay premultiplied, as on the hardware path. */
#include <stdint.h>
#include <string.h>
static void unpack_bc(const uint8_t *src, uint8_t *dst, uint32_t w, uint32_t h,
                      uint32_t depth, int format) {
    for (unsigned z=0; z<depth; ++z)
    for (unsigned y=0; y<h; y+=4)
    for (unsigned x=0; x<w; x+=4) {
        uint64_t alphaBits=0;
        uint8_t alpha[8]={0};
        if (format!=1) {
            memcpy(&alphaBits,src,8);
            if (format>=4) {
                alpha[0]=src[0]; alpha[1]=src[1]; alphaBits >>= 16;
                unsigned n=alpha[0]>alpha[1]?7:5;
                for (unsigned k=1;k<n;k++) alpha[k+1]=((n-k)*alpha[0]+k*alpha[1])/n;
                if (n==5) { alpha[6]=0; alpha[7]=255; }
            }
            src+=8;
        }
        uint16_t ends[2]; uint32_t bits; uint8_t c[4][4]={0};
        memcpy(ends,src,4); memcpy(&bits,src+4,4); src+=8;
        for (int k=0;k<2;k++) {
            unsigned r=ends[k]>>11, g=(ends[k]>>5)&63, b=ends[k]&31;
            c[k][0]=(r<<3)|(r>>2); c[k][1]=(g<<2)|(g>>4); c[k][2]=(b<<3)|(b>>2); c[k][3]=255;
        }
        for (int k=0;k<4;k++) {
            if (format==1 && ends[0]<=ends[1]) c[2][k]=(c[0][k]+c[1][k])/2;
            else { c[2][k]=(2*c[0][k]+c[1][k])/3; c[3][k]=(c[0][k]+2*c[1][k])/3; }
        }
        for (unsigned j=0;j<4 && y+j<h;j++) for (unsigned i=0;i<4 && x+i<w;i++) {
            unsigned t=4*j+i;
            uint8_t *p=dst+4*(((size_t)z*h+y+j)*w+x+i);
            memcpy(p,c[(bits>>(2*t))&3],4);
            if (format>=4) p[3]=alpha[(alphaBits>>(3*t))&7];
            else if(format>1) p[3]=17*((alphaBits>>(4*t))&15);
        }
    }
}
