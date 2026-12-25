/* PE32 view of the Catalyst dispatch table. These are bytes in the guest
   data window. No ARM64 instruction or executable mapping is modified.
   A slot has a five-byte inert entry followed by the native service at +5.
   Changes can only select a loaded, statically translated guest block. */
#include <stdatomic.h>
static uint8_t slot_access[64];
/* Validated guest addresses, protected by slot_lock until published. */
static uint32_t pending_slot[16384];
static _Atomic uint32_t slot_dest[16384];
static pthread_mutex_t slot_lock=PTHREAD_MUTEX_INITIALIZER;
static const unsigned char slot_prefix[5]={0x90,0x90,0x90,0x90,0x90};

static void init_guest_slots(void) {
    memset(slot_access,0x20,sizeof slot_access);
    for (uint32_t i=0;i<g_nnat;i++) {
        unsigned char *p=P(native_stub(i));
        memset(p,0xcc,16);
        memcpy(p,slot_prefix,sizeof slot_prefix);
        atomic_store_explicit(&slot_dest[i],0,memory_order_relaxed);
    }
}
static int live_guest_code(uint32_t address) {
    for (uint32_t j=0;j<g_nmods;j++) {
        const module *m=&g_mods[j];
        if ((!m->is_dll || m->refs) && address-m->base<m->size)
            return address && code_at(address)==address;
    }
    return 0;
}
uint32_t pe2_guest_destination(uint32_t t) {
    uint32_t i=(t-PE2_STUBS)/16u;
    if (i>=g_nnat || (t&15u)) return 0;
    uint32_t d=atomic_load_explicit(&slot_dest[i],memory_order_acquire);
    if (d && !live_guest_code(d)) {
        fprintf(stderr,"pe2: destination of %s!%s is no longer mapped\n",g_nat[i].dll,g_nat[i].name);
        return UINT32_MAX;
    }
    return d;
}
static uint32_t decode_slot(uint32_t i) {
    uint32_t addr=native_stub(i), delta;
    const unsigned char *p=P(addr);
    if (!memcmp(p,slot_prefix,5)) return 0;
    if ((g_nat[i].flags&PE2_DATA) || p[0]!=0xe9) return UINT32_MAX;
    memcpy(&delta,p+1,4);
    uint32_t d=addr+5u+delta;
    return live_guest_code(d) ? d : UINT32_MAX;
}
/* Publish only complete guest writes, on restoring protection or flushing
   the guest instruction cache. Readers never inspect a partial write. */
static int publish_slots(uint32_t first,uint32_t end) {
    if (end>g_nnat) end=g_nnat;
    for (uint32_t i=first;i<end;i++) {
        uint32_t d=decode_slot(i);
        uint32_t previous=atomic_load_explicit(&slot_dest[i],memory_order_relaxed);
        uint8_t rights=slot_access[i/256];
        if (d!=previous && rights!=0x40 && rights!=0x04) return 5;
        if (d==UINT32_MAX) {
            fprintf(stderr,"pe2: unsupported guest entry change for %s!%s (no translated destination)\n",
                    g_nat[i].dll,g_nat[i].name);
            return 50;
        }
        pending_slot[i]=d;
    }
    for (uint32_t i=first;i<end;i++) {
        uint32_t d=pending_slot[i];
        uint32_t old=atomic_exchange_explicit(&slot_dest[i],d,memory_order_release);
        if (old!=d && getenv("PE2_TRACE_MODULES"))
            fprintf(stderr,"pe2: guest entry %s!%s -> %s\n",g_nat[i].dll,g_nat[i].name,d?"translated block":"native service");
    }
    return 0;
}
static int slot_bounds(uint32_t addr,uint32_t len) {
    return len && addr>=PE2_STUBS && (uint64_t)addr+len<=PE2_STUBS+native_slot_bytes();
}
int pe2_slot_flush(uint32_t addr,uint32_t len) {
    if (!addr) { addr=PE2_STUBS; len=native_slot_bytes(); }
    if (!pe2_dispatch_overlap(addr,len)) return 0;
    if (!slot_bounds(addr,len)) return 487;
    uint32_t off=addr-PE2_STUBS;
    pthread_mutex_lock(&slot_lock);
    int e=publish_slots(off/16,(off+len+15)/16);
    pthread_mutex_unlock(&slot_lock);
    return e;
}
int pe2_slot_protect(uint32_t addr,uint32_t len,uint32_t rights,uint32_t *prev) {
    if (!slot_bounds(addr,len)) return 487;
    if (!prev || (rights!=0x20 && rights!=0x40 && rights!=0x04 && rights!=0x02)) return 87;
    uint32_t lo=(addr-PE2_STUBS)/4096,hi=(addr-PE2_STUBS+len-1)/4096;
    pthread_mutex_lock(&slot_lock);
    int e=0;
    if (rights==0x20 || rights==0x02) e=publish_slots(lo*256,(hi+1)*256);
    if (!e) {
        *prev=slot_access[lo];
        memset(slot_access+lo,rights,hi-lo+1);
    }
    pthread_mutex_unlock(&slot_lock);
    return e;
}
static void guest_slot_info(uint32_t page,uint32_t *info) {
    uint32_t i=(page-PE2_STUBS)/4096, end=i+1;
    pthread_mutex_lock(&slot_lock);
    uint32_t rights=slot_access[i];
    while (end<native_slot_bytes()/4096 && slot_access[end]==rights) ++end;
    pthread_mutex_unlock(&slot_lock);
    uint32_t slots[7]={page,PE2_STUBS,0x20,(end-i)*4096,0x1000,rights,0x20000};
    memcpy(info,slots,sizeof slots);
}

/* A guest can retain the original service after changing an entry. Match
   just the saved prefix and its return into that service, never execute
   memory allocated by the guest or cache its (reusable) address. */
uint32_t pe2_saved_entry(uint32_t t) {
    extern int pe2_read_guest_record(uint32_t,uint8_t *);
    uint8_t record[10];
    if (!pe2_read_guest_record(t,record) || memcmp(record,slot_prefix,5) || record[5]!=0xe9)
        return 0;
    uint32_t delta;
    memcpy(&delta,record+6,4);
    uint32_t resume=t+10u+delta, i=(resume-PE2_STUBS)/16u;
    if (i>=g_nnat || (resume&15u)!=5 || (g_nat[i].flags&PE2_DATA)) return 0;
    return resume;
}
