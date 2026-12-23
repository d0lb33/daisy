#include <assert.h>
#include <stdio.h>
#include "../../runtime/bc_upload.h"
int main(void) {
 uint8_t bc1[]={0x00,0xf8,0x1f,0,0xe4,0,0,0};
 uint8_t a[64];
 unpack_bc(bc1,a,4,4,1,1);
 assert(!memcmp(a,(uint8_t[]){255,0,0,255,0,0,255,255,170,0,85,255,85,0,170,255},16));
 uint8_t cut[8]={0,0,0,0,3};
 unpack_bc(cut,a,1,1,1,1); assert(a[3]==0);
 uint8_t bc2[16]={0xf5,0,0,0,0,0,0,0,0xe0,7};
 unpack_bc(bc2,a,2,1,1,3);assert(a[3]==85 && a[7]==255 && a[1]==255);
 uint8_t bc3[16]={255,0,0x88,0x06};
 unpack_bc(bc3,a,4,1,1,5);assert(a[3]==255 && a[7]==0 && a[11]==218 && a[15]==182);
 uint8_t edge[32]={0};edge[25]=0xf8;
 uint8_t b[5*3*2*4];
 unpack_bc(edge,b,5,3,2,1);assert(b[116]==255 && b[119]==255);
 puts("BC1/2/3 texture tests passed");
}
