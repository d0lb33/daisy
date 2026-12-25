"""Exercise the private PSAPI implementation with >64 mapped images, NOT the game."""
from pathlib import Path
import subprocess,tempfile
runtime=Path(__file__).resolve().parents[2] / 'runtime'
loader=(runtime/'loader.c').read_text()
api=(runtime/'gap12.c').read_text()
src=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <ctype.h>
#include <strings.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <sys/mman.h>
#define PE2_STUBS 0x1f000000u
#define PE2_DATA 16
static unsigned char *mem;
#define P(i) ((void*)(mem+(uint32_t)(i)))
static int error;
void set_last_error(int e){error=e;}
static void fatal(const char *fmt, const char *n) { fprintf(stderr,fmt,n); abort(); }
static struct {const char *dll,*name;unsigned flags;} g_nat[]={
 {"ntdll.dll","RtlUnwind",0},{"ntdll.dll","RtlAllocateHeap",0}
};
static const unsigned g_nnat=2;
static int dll_cmp(const char *a,const char *b){return strcasecmp(a,b);}
static int native_index_in(const char *d,const char *n,unsigned o){
 for (int i=0;i<2;i++) if (!dll_cmp(d,g_nat[i].dll) && !strcmp(n,g_nat[i].name)) return i;
 return -1;
}
static uint32_t native_stub(uint32_t i) {return PE2_STUBS+i*16;}
static int native_dll_known(const char *s){return !strcasecmp(s,"ntdll.dll")||!strncmp(s,"api-ms-",7);}
typedef struct {uint32_t base,size,refs,is_dll,entry_rva;} module;
static module g_mods[80]; static uint32_t g_nmods=80;
static module *mod_by_base(uint32_t b){return 0;}
static uint32_t code_at(uint32_t t) {return t==0x400100 ? t : 0;}
int pe2_read_guest_record(uint32_t addr, uint8_t buf[10]) {return 0;}
#include "native_images.inc"
'''
src+=loader[loader.index('uint32_t pe2_module_bases(uint32_t *out,'):]+api[api.index('uint32_t pe2_k32_enummods('):api.index('uint32_t pe2_k32_modinfo(')]
src+=r'''
int main(void) {
 mem=mmap(NULL,PE2_STUBS+4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
 assert(mem!=MAP_FAILED); init_guest_slots();
 for(uint32_t i=0;i<80;i++)g_mods[i]=(module){0x400000+i*65536,4096,1,1,0};
 g_mods[50].refs=0;
 uint32_t h=native_hmod("NTDLL.DLL");
 assert(h && native_hmod("ntdll.dll")==h && !native_hmod("missing.dll"));
 assert(native_hmod("api-ms-test.dll"));
 uint32_t args[]={0xffffffff,0,0,512};
 assert(pe2_k32_enummods(args) && *(uint32_t*)P(512)==320);
 uint32_t *out=P(4096);out[1]=0xada;
 args[1]=4096;args[2]=7;
 assert(pe2_k32_enummods(args)&&out[0]==0x400000&&out[1]==0xada&&*(uint32_t*)P(512)==320);
 args[2]=1024; out[80]=77;
 assert(pe2_k32_enummods(args)&&out[79]==h&&out[80]==77&&out[50]==g_mods[51].base);
 args[0]=0;assert(!pe2_k32_enummods(args)&&error==6);
 uint8_t *image=P(h);assert(!memcmp(image,"MZ",2));
 uint8_t *nt=image+*(uint32_t*)(image+60); assert(!memcmp(nt,"PE\0\0",4));
 uint32_t *e=(uint32_t*)(image+*(uint32_t*)(nt+24+96));
 uint32_t *names=P(h+e[8]),*fn=P(h+e[7]); uint16_t *ord=P(h+e[9]);
 assert(e[6]==2&&!strcmp(P(h+names[0]),"RtlAllocateHeap") && h+fn[ord[0]]==native_stub(1));
 uint32_t size,entry;assert(pe2_module_info(h,&size,&entry)&&size==NAT_SIZE&&!entry);
 uint32_t region[7];
 assert(pe2_native_region(h+8192,region));
 assert(region[0]==h+8192 && region[1]==h && region[3]==NAT_SIZE-8192 && region[6]==0x1000000);
 assert(pe2_native_region(native_stub(1),region));
 assert(region[1]==PE2_STUBS && region[3]==4096 && region[4]==0x1000 && region[5]==0x20 && region[6]==0x20000);
 assert(!pe2_native_region(PE2_STUBS+4096,region));
 assert(pe2_dispatch_overlap(PE2_STUBS,5) && pe2_dispatch_overlap(PE2_STUBS-1,2));
 assert(!pe2_dispatch_overlap(PE2_STUBS-1,1) && !pe2_dispatch_overlap(PE2_STUBS+4096,1));
 assert(!pe2_dispatch_overlap(PE2_STUBS,0) && !pe2_dispatch_overlap(h,65536));
 puts("PASS: native image regions, ARM64 call slot permissions and range boundaries");
 puts("PASS: bounded enumeration, sizes, 80 handles, unloaded DLLs, API sets, invalid handles, PE32 headers and named exports");
 return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
 f=Path(tmp)/'fixture.c'
 f.write_text(src)
 subprocess.run(['xcrun','clang','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(runtime),str(f),'-o',tmp+'/fixture'],check=True)
 subprocess.run([tmp+'/fixture'],check=True)
