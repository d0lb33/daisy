/* Directory enumeration state follows the file handle. Keep a record that
   didn't fit for the next call, and capture the filter only on first use. */
#include <pthread.h>
typedef struct nt_scan {
    DaisyModDir *dir;
    char *filter;
    struct dirent *pending;
} nt_scan;
static pthread_mutex_t scan_lock=PTHREAD_MUTEX_INITIALIZER;
static void nt_scan_close(fobj *f) {
    pthread_mutex_lock(&scan_lock);
    if (f->scan) {
        daisy_mod_close(f->scan->dir);
        free(f->scan->filter);
        free(f->scan);
        f->scan=NULL;
    }
    pthread_mutex_unlock(&scan_lock);
}
static uint32_t nt_scan_read(uint32_t *a, uint32_t *used) {
    fobj *f=h_get(a[0],H_FILE);
    if (!f) return 0xc0000008;
    if (!f->isdir || !f->path) return 0xc0000103;
    if (a[1] || a[2]) return 0xc00000bb; /* synchronous requests only */
    uint32_t head;
    switch(a[7]) {
        case 1: head=64; break;  /* FileDirectoryInformation */
        case 2: head=68; break;
        case 3: head=94; break;
        case 12: head=12; break; /* FileNamesInformation */
        case 37: head=104; break;
        case 38: head=80; break;
        default: return 0xc0000003;
    }
    if (a[6]<head) return 0xc0000004;
    if (!nt_file_span(a[5],a[6])) return 0xc0000005;
    int first=!f->scan;
    if (first) {
        char *filter=NULL;
        if (a[9]) {
            uint32_t status=nt_counted_path(a[9],&filter);
            if (status) return status;
            if (strlen(filter)>1024 || strpbrk(filter,"/\\")) {free(filter);return 0xc0000033;}
        }
        nt_scan *scan=calloc(1,sizeof *scan);
        if (!scan) { free(filter); return 0xc0000017; }
        scan->dir=daisy_mod_open(f->path);
        if (!scan->dir) { uint32_t err=nt_open_error(errno); free(filter); free(scan); return err; }
        scan->filter=filter;
        f->scan=scan;
    } else if (a[10]&255u) {
        DaisyModDir *d=daisy_mod_open(f->path);
        if (!d) return nt_open_error(errno);
        daisy_mod_close(f->scan->dir);
        f->scan->dir=d;
        f->scan->pending=NULL;
    }
    nt_scan *scan=f->scan;
    uint8_t *out=P(a[5]);
    uint32_t last=0;
    for (;;) {
        if (!scan->pending) scan->pending=daisy_mod_next(scan->dir);
        if (!scan->pending) return *used ? 0 : first ? 0xc000000f : 0x80000006;
        const char *name=scan->pending->d_name;
        if (scan->filter && !wild(scan->filter,name)) { scan->pending=NULL; continue; }
        char path[4096];
        struct stat st;
        if (snprintf(path,sizeof path,"%s/%s",f->path,name)>=(int)sizeof path || daisy_mod_stat(path,&st)) {
            scan->pending=NULL; continue;
        }
        uint16_t w[1024];
        uint32_t bytes=2*u2w(name,w,1024);
        uint32_t mask=a[7]==12 ? 3 : 7, off=(*used+mask)&~mask;
        int partial=off>a[6] || head+bytes>a[6]-off;
        if (partial && (*used || !first)) return 0;
        uint8_t *row=out+off;
        memset(row,0,head);
        if (a[7]!=12) {
            uint64_t fields[]={ft_of(st.st_birthtimespec),ft_of(st.st_atimespec),
                ft_of(st.st_mtimespec),ft_of(st.st_ctimespec),
                S_ISDIR(st.st_mode)?0:(uint64_t)st.st_size,
                S_ISDIR(st.st_mode)?0:(uint64_t)st.st_blocks*512};
            memcpy(row+8,fields,sizeof fields);
            uint32_t attr=attrs_of(&st,name);
            memcpy(row+56,&attr,4);
            uint64_t id=st.st_ino;
            if (a[7]==37 || a[7]==38) memcpy(row+head-8,&id,8);
        }
        memcpy(row+(a[7]==12?8:60),&bytes,4);
        uint32_t copied=partial ? (a[6]-head)&~1u : bytes;
        memcpy(row+head,w,copied);
        if (*used) { uint32_t step=off-last; memcpy(out+last,&step,4); }
        *used=off+head+copied;
        if (partial) return 0x80000005;
        scan->pending=NULL;
        last=off;
        if (a[8]&255u) return 0;
    }
}
static uint32_t nt_query_dir(uint32_t *a) {
    if (!nt_file_span(a[4],8)) return 0xc0000005;
    uint32_t io[2]={0};
    pthread_mutex_lock(&scan_lock);
    io[0]=nt_scan_read(a,io+1);
    pthread_mutex_unlock(&scan_lock);
    memcpy(P(a[4]),io,8);
    return io[0];
}
NATIVE(ntdll,NtQueryDirectoryFile,11) { return nt_query_dir(a); }
NATIVE(ntdll,ZwQueryDirectoryFile,11) { return nt_query_dir(a); }
