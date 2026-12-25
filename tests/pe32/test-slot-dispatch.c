/* Native ARM64 test of the dispatcher used by the Catalyst build.
   No game binary, executable memory, external process or JIT. */
#define DAISY_EXTERNAL_GUEST_WINDOW 1
#include "arm64/glue.c"
#include <assert.h>
#define CALLBACK 0x400100u
#define RECORD 0x20010000u
__thread uint8_t *pe2_teb;
uint32_t pe2_argbytes[16384]={4,4};
uint8_t pe2_nomaths[16384];
static uint32_t calls;
uint64_t pe2_dispatch(uint32_t idx,uint32_t *args) {
    assert(idx==0);
    calls++;
    return args[0]+2;
}
uint64_t pe2_missing_c(uint32_t i) { abort(); }
fixres pe2_fix_target(uint32_t a,uint64_t b) { abort(); }
void *lo_alloc(uint32_t n,int z) { abort(); }
static int reserved=1;
int pe2_read_guest_record(uint32_t addr,uint8_t *out){
    if(addr!=RECORD || !reserved) return 0;
    memcpy(out,P(addr),10); return 1;
}
static uint32_t native_stub(uint32_t i){return PE2_STUBS+i*16u;}
static uint32_t g_nnat=2;
static const pe2_native g_nat[2]={{"test.dll","AddTwo"},{"test.dll","Other"}};
static uint32_t native_slot_bytes(void){return 4096;}
int pe2_dispatch_overlap(uint32_t a,uint32_t n){return n && a<PE2_STUBS+4096 && (uint64_t)a+n>PE2_STUBS;}
typedef struct {uint32_t base,size,refs,is_dll;} module;
static module g_mods[]={{0x400000,0x1000,1,1}};
static uint32_t g_nmods=1;
static uint32_t code_at(uint32_t a){return a==CALLBACK?a:0;}
#include "guest_slots.inc"
#ifdef A64_PINNED_REGS
A64_BLOCK void test_block(A64_PARAMS){
    A64_LOCALS
    ST32(M,esp+4,LD32(M,esp+4)+40);
    A64_JUMP(A64_ARGS,RECORD);
}
#else
static void test_block(cpu_t *c){
    uint32_t *arg=P(c->r[ESP]+4);
    *arg+=40;
    c->eip=RECORD;
    MUSTTAIL return a64_go(c);
}
#endif
static const pe2_entry map[]={{CALLBACK,0,(uint64_t)(uintptr_t)test_block}};
static const pe2_moddesc desc={0x400000,1,map};
const pe2_modreg pe2_modules[]={{"test.dll",&desc,4096,"test.dll"},{0}};
static uint64_t invoke(void){
    uint32_t arg=10;
    return pe2_call_game(PE2_STUBS,&arg,1,0x200000,0,(uintptr_t)pe2_teb);
}
int main(void){
#ifdef A64_PINNED_REGS
#if PE2_GUEST_STANDARD_SIGNS
    assert(a64_guest_fpcr(A64_AH | 0x400000) == 0x400000);
    assert(!A64_NANS);
#else
    assert(a64_guest_fpcr(0) == A64_AH);
#endif
#endif
    pe2_mem=mmap(0,RECORD+4096,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    assert(pe2_mem!=MAP_FAILED);
    pe2_teb=P(0x11000);
    init_guest_slots();
    uint32_t old,q[7];
    assert(invoke()==12);
    assert(pe2_slot_protect(PE2_STUBS,5,0x40,&old)==0 && old==0x20);
    guest_slot_info(PE2_STUBS,q); assert(q[5]==0x40);
    uint8_t *s=P(PE2_STUBS),*saved=P(RECORD);
    memcpy(saved,s,5);
    saved[5]=0xe9;
    uint32_t back=PE2_STUBS+5u-(RECORD+10u);
    memcpy(saved+6,&back,4);
    uint32_t rel=CALLBACK-(PE2_STUBS+5u);
    s[0]=0xe9; memcpy(s+1,&rel,4);
    assert(pe2_slot_protect(PE2_STUBS,5,0x20,&old)==0 && old==0x40);
    assert(pe2_slot_flush(PE2_STUBS,5)==0);
    assert(invoke()==52 && invoke()==52 && calls==3);
    assert(pe2_slot_protect(PE2_STUBS,5,0x40,&old)==0 && old==0x20);
    memcpy(s,saved,5);
    assert(!pe2_slot_protect(PE2_STUBS,5,0x20,&old) && old==0x40);
    assert(invoke()==12 && calls==4);
    reserved=0; assert(!pe2_saved_entry(RECORD));
    s[0]=0xe9; memcpy(s+1,&rel,4);
    assert(pe2_slot_flush(PE2_STUBS,5)==5 && !pe2_guest_destination(PE2_STUBS));
    memcpy(s,saved,5);
    assert(pe2_slot_protect(PE2_STUBS+4094,5,0x40,&old)==487);
    assert(!pe2_slot_protect(PE2_STUBS,5,0x40,&old));
    s[0]=0xe9; memcpy(s+1,&rel,4);
    memset(s+16,0,5);
    assert(pe2_slot_flush(PE2_STUBS,21)==50 && !pe2_guest_destination(PE2_STUBS));
    memcpy(s+16,saved,5);
    g_mods[0].refs=0;
    assert(pe2_slot_flush(PE2_STUBS,5)==50);
    g_mods[0].refs=1;
    assert(!pe2_slot_flush(PE2_STUBS,5) && pe2_guest_destination(PE2_STUBS)==CALLBACK);
    memcpy(s,saved,5);
    assert(!pe2_slot_protect(PE2_STUBS,5,0x20,&old));
    assert(invoke()==12);
    puts("PASS: direct call, redirected AOT call, saved service, restored entry, bounds and invalid records");
}
