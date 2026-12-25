/* NT file opens share the Win32 guest handles, drive mapping and ZIP layer. */
static uint32_t nt_open_error(int e) {
    switch (e) {
    case ENOENT: return 0xc0000034;
    case ENOTDIR: return 0xc000003a;
    case EEXIST: return 0xc0000035;
    case EISDIR: return 0xc00000ba;
    case ENAMETOOLONG: return 0xc0000106;
    case EROFS: case EACCES: case EPERM: return 0xc0000022;
    case EMFILE: case ENFILE: return 0xc000011f;
    case ENOSPC: return 0xc000007f;
    case ENOMEM: return 0xc0000017;
    default: return 0xc0000001;
    }
}
static uint32_t nt_open_local(uint32_t *a, uint32_t *info) {
    uint32_t access=a[1], share=a[6], disp=a[7], opt=a[8];
    int want_dir=(opt&1)!=0, want_file=(opt&0x40)!=0;
    if (disp>5 || (share&~7u) || (want_file && want_dir) ||
        (opt&0x30)==0x30 || (want_dir && (disp<1 || disp>3))) return 0xc000000d;
    /* File IDs, delete-on-close, extended attributes and supersede are unsupported. */
    if ((opt & (0x1000u|0x2000u)) || a[10] || disp==0) return 0xc00000bb;
    if (a[4] && !nt_file_span(a[4],8)) return 0xc0000005;
    int write_data=(access & (0x40000000u|0x10000000u|2u))!=0;
    int append_only=!write_data && (access&4u);
    if (disp>=4 && !write_data) return 0xc0000022;
    char *dos=NULL;
    uint32_t status=nt_object_name(a[2],&dos);
    if (status) return status;
    char *host=win2host(dos);
    struct stat st;
    fobj *f=NULL;
    int fd=-1;
    if (!host) { status=0xc0000017; goto done; }
    status=nt_file_stat(host,&st);
    int exists=!status, isdir=exists && S_ISDIR(st.st_mode);
    if (status && status!=0xc0000034) goto done;
    if (!exists && (disp==1 || disp==4)) { *info=5; goto done; }
    if (exists && disp==2) { status=0xc0000035; *info=4; goto done; }
    if (exists && !isdir && want_dir) { status=0xc0000103; goto done; }
    if (isdir && (want_file || disp>=4)) { status=0xc00000ba; goto done; }
    if (exists && !isdir && !S_ISREG(st.st_mode)) { status=0xc00000bb; goto done; }
    f=calloc(1,sizeof *f);
    if (!f) { status=0xc0000017; goto done; }
    if (!exists && want_dir) {
        if (mkdir(host,0755)) { status=nt_open_error(errno); goto done; }
        isdir=1;
    }
    int mode=O_RDONLY;
    if (isdir) mode|=O_DIRECTORY;
    else {
        if (write_data || append_only) mode=(access & 0x90000001u) ? O_RDWR : O_WRONLY;
        if (append_only) mode|=O_APPEND;
        if (!exists) mode|=O_CREAT|O_EXCL;
        if (disp>=4) mode|=O_TRUNC;
    }
    fd=open(host,mode,0644);
    if (fd<0) { status=nt_open_error(errno); goto done; }
    f->fd=fd; f->path=host; f->wpath=dos; f->isdir=isdir;
    uint32_t h=h_new(H_FILE,f);
    if (!h) { status=0xc000011f; goto done; }
    memcpy(P(a[0]),&h,4);
    *info=!exists ? 2 : disp>=4 ? 3 : 1;
    return 0;
done:
    if (fd>=0) close(fd);
    free(host); free(dos); free(f);
    return status;
}
static uint32_t nt_create_file(uint32_t *a) {
    if (!nt_file_span(a[0],4) || !nt_file_span(a[3],8)) return 0xc0000005;
    uint32_t io[2]={0,0};
    io[0]=nt_open_local(a,io+1);
    memcpy(P(a[3]),io,sizeof io);
    return io[0];
}
static uint32_t nt_open_file(uint32_t *a) {
    uint32_t args[]={a[0],a[1],a[2],a[3],0,0,a[4],1,a[5],0,0};
    return nt_create_file(args);
}
NATIVE(ntdll, NtCreateFile, 11) { return nt_create_file(a); }
NATIVE(ntdll, ZwCreateFile, 11) { return nt_create_file(a); }
NATIVE(ntdll, NtOpenFile, 6) { return nt_open_file(a); }
NATIVE(ntdll, ZwOpenFile, 6) { return nt_open_file(a); }
