// Exercise the real PE32 ABI using a small guest memory buffer.
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <pthread.h>
#define NATIVE(dll,name,n) static uint32_t name(uint32_t *a)
static uint8_t mem[256];
#define P(off) (mem+(off))
typedef struct {uint32_t window,message,lparam; int x,y;} GuestMessage;
static int g_cursor_x=512,g_cursor_y=384,error;
static pthread_mutex_t g_qlock=PTHREAD_MUTEX_INITIALIZER;
static GuestMessage last;
static void postMessage(GuestMessage m){last=m;}
static void requestMouseMode(void){}
static void set_last_error(int e){error=e;}
#include "../../ios/RawMouse32.inc"
static uint32_t word(int off) { uint32_t v;memcpy(&v,P(off),4);return v; }
int main(void){
    uint32_t reg[]={0x20001,0x100,0x10010},a[]={8,1,12};
    memcpy(P(8),reg,12); assert(RegisterRawInputDevices(a)==1);
    mousePacket(99,15,-8,0,0); assert(last.message==255 && last.window==0x10010);
    uint32_t q[]={last.lparam,0x10000003,0,32,16};
    assert(!GetRawInputData(q) && word(32)==40);
    q[2]=40; assert(GetRawInputData(q)==40);
    assert(word(40)==0 && word(44)==40 && word(68)==15 && word(72)==(uint32_t)-8);
    q[1]=0x10000005;assert(GetRawInputData(q)==16);
    q[1]=0x10000003; assert(GetRawInputData(q)==UINT32_MAX && error==122 && word(32)==40);
    for(int j=0;j<1024;j++) mousePacket(99,0,0,4,0);
    assert(GetRawInputData(q)==UINT32_MAX && error==6);
    q[0]=last.lparam;
    assert(GetRawInputData(q)==40 && word(60)==4);
    reg[1]=1;reg[2]=0;memcpy(P(8),reg,12);assert(RegisterRawInputDevices(a)==1);
    mousePacket(99,1,2,0,0);assert(last.lparam==q[0]);
    assert(!cursorHidden(0) && cursorHidden(-1));                    /* an arrow until the game says otherwise */
    cursorShape=0; assert(!raw_enabled && cursorHidden(0)); cursorShape=0x30000+32512; assert(!cursorHidden(0));
    cursorShape=0; raw_enabled=true;                                 /* hidden, with raw input */
    assert(cursorStays(false,0) && !cursorStays(false,4));           /* put back every frame: the game reads the cursor */
    assert(cursorStays(true,4));                                     /* clipped to one point */
    raw_enabled=false; assert(!cursorStays(false,0)); cursorShape=0x30000+32512;
    puts("PASS: PE32 raw mouse target, signed deltas, button, size, header, insufficient buffer, stale handle and unregister.");
}
