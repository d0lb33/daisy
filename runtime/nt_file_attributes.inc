/* NT file metadata and path decoding for PE32. Use the same Windows drive mapping,
   file times and attributes as the kernel32 file API. */
static int nt_file_span(uint32_t p, size_t n) {
    return p >= 0x10000 && p < PE2_HEAP_HI && n <= PE2_HEAP_HI-p;
}
static uint32_t nt_dos_name(uint32_t root, const char *name, char **dos) {
    /* Raw NT names are already canonical. Reject parent traversal before
       passing a path to the shared drive mapper. */
    for (const char *part=name; *part;) {
        size_t n=strcspn(part,"\\/");
        if (n==2 && part[0]=='.' && part[1]=='.') return 0xc0000033;
        part+=n;
        if (*part) ++part;
    }
    if (root) {
        fobj *f = h_get(root, H_FILE);
        if (!f || !f->isdir || !f->wpath) return 0xc0000008;
        if (*name == '\\' || *name == '/' || strchr(name, ':')) return 0xc0000033;
        char *full = NULL;
        if (asprintf(&full, "%s\\%s", f->wpath, name) < 0) return 0xc0000017;
        *dos=full;
    } else {
        if (!strncmp(name, "\\??\\", 4) || !strncmp(name, "\\\\?\\", 4)) name += 4;
        else if (!strncasecmp(name, "\\DosDevices\\", 12)) name += 12;
        if (!isalpha((unsigned char)name[0]) || name[1] != ':' ||
            (name[2] != '\\' && name[2] != '/')) return 0xc000003b;
        *dos=strdup(name);
    }
    return *dos ? 0 : 0xc0000017;
}
static uint32_t nt_file_stat(char *host, struct stat *s) {
    uint32_t status = 0;
    if (stat(host,s)) {
        switch (errno) {
        case ENOENT: {
            status = 0xc0000034; /* STATUS_OBJECT_NAME_NOT_FOUND */
            char *last = strrchr(host, '/');
            struct stat parent;
            if (last && last != host) {
                *last = 0;
                if (stat(host,&parent) || !S_ISDIR(parent.st_mode)) status = 0xc000003a;
                *last = '/';
            }
            break;
        }
        case ENOTDIR: status = 0xc000003a; break;
        case EACCES: case EPERM: status = 0xc0000022; break;
        case ENAMETOOLONG: status = 0xc0000106; break;
        default: status = 0xc0000001; break;
        }
    }
    return status;
}
static uint32_t nt_counted_path(uint32_t address, char **result) {
    uint32_t buf;
    uint16_t us[4];
    if (!nt_file_span(address,sizeof us)) return 0xc0000005;
    memcpy(us,P(address),sizeof us);
    memcpy(&buf,us+2,4);
    size_t len = us[0];
    if (!len || (len & 1) || len > us[1]) return 0xc0000033;
    if (!nt_file_span(buf,len)) return 0xc0000005;
    uint16_t *w = malloc(len+2);
    if (!w) return 0xc0000017;
    memcpy(w,P(buf),len);
    w[len/2] = 0;
    for (size_t i=0; i<len/2; ++i) {
        if (!w[i] || (w[i]>=0xd800 && w[i]<=0xdfff &&
            (w[i]>=0xdc00 || w[i+1]<0xdc00 || w[i+1]>0xdfff))) {
            free(w);
            return 0xc0000033;
        }
        if (w[i]>=0xd800 && w[i]<0xdc00) ++i;
    }
    char *path = w2u(w);
    free(w);
    if (!path) return 0xc0000017;
    *result=path;
    return 0;
}
static uint32_t nt_object_name(uint32_t address, char **dos) {
    uint32_t oa[6];
    if (!nt_file_span(address,sizeof oa)) return 0xc0000005;
    memcpy(oa,P(address),sizeof oa);
    if (oa[0] != sizeof oa || !oa[2]) return 0xc000000d;
    char *path=NULL;
    uint32_t err=nt_counted_path(oa[2],&path);
    if (err) return err;
    uint32_t status = nt_dos_name(oa[1],path,dos);
    free(path);
    return status;
}
static uint32_t nt_query_file_attrs(uint32_t *a, int full) {
    if (!nt_file_span(a[1],full ? 56 : 40)) return 0xc0000005;
    char *dos=NULL;
    uint32_t status=nt_object_name(a[0],&dos);
    if (status) return status;
    char *host=win2host(dos);
    free(dos);
    if (!host) return 0xc0000017;
    struct stat s;
    status=nt_file_stat(host,&s);
    free(host);
    if (status) return status;
    uint64_t fields[7] = {ft_of(s.st_birthtimespec),ft_of(s.st_atimespec),
        ft_of(s.st_mtimespec),ft_of(s.st_ctimespec),0,0,0};
    if (full && !S_ISDIR(s.st_mode)) {
        fields[4] = (uint64_t)s.st_blocks * 512;
        fields[5] = s.st_size;
    }
    fields[full ? 6 : 4] = attrs_of(&s,0);
    memcpy(P(a[1]),fields,full ? 56 : 40);
    return 0;
}
NATIVE(ntdll, NtQueryAttributesFile, 2) { return nt_query_file_attrs(a,0); }
NATIVE(ntdll, NtQueryFullAttributesFile, 2) { return nt_query_file_attrs(a,1); }
NATIVE(ntdll, ZwQueryAttributesFile, 2) { return nt_query_file_attrs(a,0); }
NATIVE(ntdll, ZwQueryFullAttributesFile, 2) { return nt_query_file_attrs(a,1); }
