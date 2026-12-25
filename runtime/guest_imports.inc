/* Snapshots only expose the guest process' live Windows threads. */
#include <arpa/inet.h>
enum { H_THREAD_SNAPSHOT = H_CHANGE + 1 };
typedef struct { unsigned next, count; uint32_t id[65536]; } thread_snapshot;
NATIVE(kernel32, CreateToolhelp32Snapshot, 2) {
    if ((a[0] & ~0x80000000u) != 4u) { set_last_error(50); return 0xffffffffu; }
    thread_snapshot *s = calloc(1,sizeof(*s));
    if (!s) { set_last_error(8); return 0xffffffffu; }
    s->id[s->count++] = *teb32(TEB_TID);
    for (uint32_t h=0x1004; h<0x1000+65536*4; h+=4) {
        wobj *o = h_get(h,H_THREAD);
        if (!o || !o->teb || o->signaled) continue;
        uint32_t id = ((uint32_t*)o->teb)[TEB_TID/4];
        unsigned i=0;
        while (i<s->count && s->id[i]!=id) ++i;
        if (id && i==s->count) s->id[s->count++]=id;
    }
    uint32_t h=h_new(H_THREAD_SNAPSHOT,s);
    if (!h) { free(s); set_last_error(8); return 0xffffffffu; }
    return h;
}
static uint32_t snapshot_read(uint32_t *a,int first) {
    thread_snapshot *s=h_get(a[0],H_THREAD_SNAPSHOT);
    if (!s) { set_last_error(6); return 0; }
    if (!a[1] || *(uint32_t *)P(a[1])<28) { set_last_error(87); return 0; }
    if (first) s->next=0;
    if (s->next>=s->count) { set_last_error(18); return 0; }
    uint32_t e[]={28,0,s->id[s->next++],(uint32_t)getpid(),8,0,0};
    memcpy(P(a[1]),e,sizeof(e));
    return 1;
}
NATIVE(kernel32,Thread32First,2) { return snapshot_read(a,1); }
NATIVE(kernel32,Thread32Next,2) { return snapshot_read(a,0); }
NATIVE(ws2_32,InetPtonW,3) {
    if (!a[1] || !a[2]) { set_last_error(10014); return 0xffffffffu; }
    if (a[0]!=2 && a[0]!=23) { set_last_error(10047); return 0xffffffffu; }
    char *ip=w2u(P(a[1]));
    if (!ip) { set_last_error(10014); return 0xffffffffu; }
    int result=inet_pton(a[0]==23?AF_INET6:AF_INET,ip,P(a[2]));
    free(ip);
    return result;
}
/* Match the private runtime's GetTimeFormatA numeric default. */
NATIVE(kernel32,GetTimeFormatW,6) {
    if (a[3]) { set_last_error(50); return 0; }
    unsigned h,m,s;
    if (a[2]) {
        const uint16_t *st=P(a[2]); h=st[4]; m=st[5]; s=st[6];
    } else {
        time_t now=time(NULL); struct tm tm; localtime_r(&now,&tm);
        h=tm.tm_hour; m=tm.tm_min; s=tm.tm_sec;
    }
    if (h>23 || m>59 || s>59) { set_last_error(87); return 0; }
    char buf[32];
    int len=1+snprintf(buf,sizeof(buf),a[1]&1?"%02u":a[1]&2?"%02u:%02u":"%02u:%02u:%02u", h,m,s);
    if (!a[5]) return len;
    if (!a[4] || (int)a[5]<len) { set_last_error(122); return 0; }
    u2w(buf,P(a[4]),a[5]); return len;
}
