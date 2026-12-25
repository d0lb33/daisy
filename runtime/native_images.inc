/* PE32 metadata for the runtime's already registered DLLs. An HMODULE must
   be readable as an image, including by callers walking the export table.
   Functions resolve to the same guest addresses used by GetProcAddress. */
#define NAT_SIZE 0x10000u
#define NAT_LIMIT 128u
#define NAT_FIRST (PE2_STUBS - NAT_LIMIT * NAT_SIZE)
static const char *g_natdlls[NAT_LIMIT];
static _Atomic uint32_t g_nnatdlls;
static pthread_mutex_t native_image_lock=PTHREAD_MUTEX_INITIALIZER;
static inline uint32_t native_base(uint32_t i) { return NAT_FIRST + NAT_SIZE*i; }
static int native_slot(uint32_t b) {
    uint32_t i=(b-NAT_FIRST)/NAT_SIZE;
    return i<g_nnatdlls && native_base(i)==b ? (int)i : -1;
}
static int by_api_name(const void *a,const void *b) {
    return strcmp(g_nat[*(const uint32_t*)a].name,g_nat[*(const uint32_t*)b].name);
}
static void populate_image(const char *dll,uint32_t base) {
    uint8_t *m=P(base);
    memset(m,0,NAT_SIZE);
    memcpy(m,"MZ",2);
    *(uint32_t*)(m+60)=0x80;
    uint8_t *nt=m+0x80, *opt=nt+24, *section=opt+224;
    memcpy(nt,"PE\0\0",4);
    *(uint16_t*)(nt+4)=0x14c;
    *(uint16_t*)(nt+6)=1;
    *(uint16_t*)(nt+20)=224;
    *(uint16_t*)(nt+22)=0x2102;
    *(uint16_t*)opt=0x10b;
    *(uint32_t*)(opt+28)=base;
    *(uint32_t*)(opt+32)=4096;
    *(uint32_t*)(opt+36)=512;
    *(uint32_t*)(opt+56)=NAT_SIZE;
    *(uint32_t*)(opt+60)=512;
    *(uint16_t*)(opt+68)=2;
    *(uint32_t*)(opt+92)=16;
    memcpy(section,".edata",6);
    *(uint32_t*)(section+12)=4096;
    *(uint32_t*)(section+36)=0x40000040;
    uint32_t *indices=calloc(g_nnat+1,sizeof *indices);
    if (!indices) fatal("out of memory: %s",dll);
    uint32_t count=0;
    for (uint32_t i=0; i<g_nnat; ++i) {
        if (!g_nat[i].name || !*g_nat[i].name || (g_nat[i].flags&PE2_DATA)) continue;
        if (dll_cmp(g_nat[i].dll,dll)) continue;
        if (native_index_in(dll,g_nat[i].name,0)==(int)i) indices[count++]=i;
    }
    qsort(indices,count,sizeof *indices,by_api_name);
    uint32_t *e=(uint32_t*)(m+4096);
    uint32_t *addr=e+10, *name=addr+count;
    uint16_t *ordinal=(uint16_t*)(name+count);
    uint32_t pos=4096+40+10*count;
    if (pos+strlen(dll)+1>NAT_SIZE) fatal("native image too large: %s",dll);
    e[3]=pos; e[4]=1; e[5]=count; e[6]=count;
    e[7]=4096+40; e[8]=e[7]+4*count; e[9]=e[8]+4*count;
    strcpy((char*)m+pos,dll); pos+=strlen(dll)+1;
    for (uint32_t j=0;j<count;++j) {
        uint32_t i=indices[j]; const char *s=g_nat[i].name;
        if (pos+strlen(s)+1>NAT_SIZE) fatal("native export names too large: %s",dll);
        name[j]=pos; ordinal[j]=j; addr[j]=native_stub(i)-base;
        strcpy((char*)m+pos,s); pos+=strlen(s)+1;
    }
    free(indices);
    *(uint32_t*)(section+8)=pos-4096;
    *(uint32_t*)(opt+96)=4096;
    *(uint32_t*)(opt+100)=pos-4096;
    if (getenv("PE2_TRACE_MODULES")) fprintf(stderr,"psapi: %s image %#x, %u named functions\n",dll,base,count);
}
static uint32_t native_hmod(const char *dll) {
    pthread_mutex_lock(&native_image_lock);
    uint32_t result=0;
    for (uint32_t i=0;i<g_nnatdlls;i++) if (!strcasecmp(g_natdlls[i],dll)) {
        result=native_base(i);
        goto done;
    }
    if (native_dll_known(dll) && g_nnatdlls<NAT_LIMIT) {
        char *canonical=strdup(dll);
        if (!canonical) goto done;
        for (char *s=canonical;*s;s++) *s=(char)tolower((unsigned char)*s);
        result=native_base(g_nnatdlls);
        populate_image(canonical,result);
        g_natdlls[g_nnatdlls]=canonical;
        ++g_nnatdlls;
    }
done:
    pthread_mutex_unlock(&native_image_lock);
    return result;
}

/* VirtualQuery sees the guest address space. On ARM64 every registered
   native has a 16-byte guest call slot in a shared dispatch range. This
   range is not part of any single DLL and holds no host instructions. */
static uint32_t native_slot_bytes(void) { return (g_nnat*16u+4095u)&~4095u; }
int pe2_dispatch_overlap(uint32_t addr, uint32_t len) {
#ifdef __aarch64__
    return len && addr < PE2_STUBS+native_slot_bytes() && (uint64_t)addr+len > PE2_STUBS;
#else
    return 0;
#endif
}
#include "guest_slots.inc"
int pe2_native_region(uint32_t addr, uint32_t *info) {
#ifdef __aarch64__
    uint32_t page = addr & ~4095u, base = addr & ~(NAT_SIZE-1u);
    if (native_slot(base) >= 0) {
        uint32_t image[7] = {page,base,2,base+NAT_SIZE-page,0x1000,2,0x1000000};
        memcpy(info,image,sizeof image);
        return 1;
    }
    uint32_t bytes = native_slot_bytes();
    if (addr-PE2_STUBS < bytes) {
        uint32_t i=(addr-PE2_STUBS)/16u;
        if (i < g_nnat && getenv("PE2_TRACE_MODULES"))
            fprintf(stderr,"pe2: VirtualQuery %#x -> %s!%s (ARM64 dispatch)\n",
                    addr,g_nat[i].dll,g_nat[i].name);
        guest_slot_info(page,info);
        return 1;
    }
#endif
    return 0;
}
