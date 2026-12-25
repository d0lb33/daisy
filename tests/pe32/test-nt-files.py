"""Exercise PE32 file queries against a temporary C: drive without loading a game."""
from pathlib import Path
import subprocess, tempfile
r=Path(__file__).resolve().parents[2] / 'runtime'
files=(r/'k32_files.c').read_text()
src=r'''
#include <assert.h>
#include <fcntl.h>
#include <unistd.h>
#include "ModFS.h"
#include <sys/stat.h>
#include "support.c"
uint8_t *pe2_mem;
__thread uint8_t *pe2_teb;
const char *pe2_root;
static unsigned loads=0;
uint32_t pe2_module_by_name(const char *name) { return strcasecmp(name,"test.dll") ? 0 : 0x410000; }
uint32_t pe2_load_library(const char *name) { loads++;return pe2_module_by_name(name); }
'''
src+=files[files.index("typedef struct { int fd;"):files.index("static uint32_t g_std")]
src+=files[files.index("static uint64_t ft_of("):files.index("NATIVE(kernel32, GetFileInformationByHandle,")]
src+=r'''
'''
src+=files[files.index('static int wild('):files.index('static int find_next(')]
src+=r'''
static uint32_t args[]={0x10200,0x10400};
static void name(const char *path, uint32_t h) {
    uint32_t oa[]={24,h,0x10301,64,0,0};
    uint16_t *w=P(0x11000);
    uint16_t bytes=u2w(path,w,256)*2;
    w[bytes/2]='X';  /* counted, without trailing nul */
    uint16_t us[]={bytes,bytes,0x1000,1};
    memcpy(P(args[0]),oa,24);
    memcpy(P(oa[2]),us,8);
    memset(P(args[1]),0x55,64);
}
static void release_test_file(uint32_t h) {
    fobj *f=h_get(h,H_FILE);assert(f);
    nt_scan_close(f); close(f->fd);
    free(f->path);free(f->wpath);free(f);assert(h_close(h));
}
static void test_opens(void) {
    uint32_t a[]={0x12000,0x80000000,0x10200,0x12010,0,0,7,1,0x40,0,0};
    uint32_t *out=P(a[0]), *io=P(a[3]);
    name("\\??\\C:\\folder\\demo.txt",0);
    assert(!n_ntdll_NtCreateFile(a) && io[0]==0 && io[1]==1);
    fobj *f=h_get(*out,H_FILE); char bytes[8]={0};
    assert(f && read(f->fd,bytes,7)==7 && !strcmp(bytes,"example"));
    release_test_file(*out);
    a[7]=2;
    assert(n_ntdll_NtCreateFile(a)==0xc0000035 && io[1]==4);
    a[7]=1;
    name("C:\\missing.txt",0);
    assert(n_ntdll_NtCreateFile(a)==0xc0000034 && io[1]==5);
    a[8]=1; name("C:\\folder",0);
    assert(!n_ntdll_NtCreateFile(a) && io[1]==1);
    uint32_t root=*out;
    uint32_t b[]={a[0],a[1],a[2],a[3],7,0x40};
    name("demo.txt",root);
    assert(!n_ntdll_NtOpenFile(b)); release_test_file(*out);
    name("new.bin",root); a[8]=0x40; a[1]=0x40000000; a[7]=2;
    assert(!n_ntdll_NtCreateFile(a) && io[1]==2);
    f=h_get(*out,H_FILE); assert(write(f->fd,"ok",2)==2);
    release_test_file(*out);
    name("*.txt",0);
    uint32_t q[]={root,0,0,0,a[3],0x13000,256,12,1,0x10301,0};
    uint32_t *row=P(q[5]);
    assert(!n_ntdll_NtQueryDirectoryFile(q) && !row[0] && io[1]==12+row[2]);
    assert(!n_ntdll_NtQueryDirectoryFile(q) && !row[0] && io[1]==12+row[2]);
    assert(n_ntdll_NtQueryDirectoryFile(q)==0x80000006 && io[1]==0);
    q[10]=1; q[8]=0;
    for(int i=0;i<6;i++){
        uint32_t cls[]={1,2,3,12,37,38};
        q[7]=cls[i];
        assert(!n_ntdll_NtQueryDirectoryFile(q) && row[0] && !(row[0]&3) && row[0]<io[1]);
        assert(!row[row[0]/4] && io[1]<=q[6]);
    }
    q[6]=4;
    assert(n_ntdll_NtQueryDirectoryFile(q)==0xc0000004);
    release_test_file(root);
    uint32_t ldr[]={0,0,0x10301,a[0]};
    name("test.dll",0);
    assert(!n_ntdll_LdrGetDllHandle(ldr) && *out==0x410000 && loads==0);
    assert(!n_ntdll_LdrLoadDll(ldr) && *out==0x410000 && loads==1);
    name("missing.dll",0);
    assert(n_ntdll_LdrGetDllHandle(ldr)==0xc0000135);
    puts("PASS: open, create, collisions, handle-relative reads, six directory layouts, filters, restart, end of scan, loader forwarding");
}
int main(int argc,char **argv) {
    assert(argc==2); pe2_root=argv[1]; pe2_mem=calloc(1,0x20000);
    uint64_t *o=P(args[1]);
    name("\\??\\C:\\folder\\demo.txt",0);
    assert(!n_ntdll_NtQueryAttributesFile(args));
    assert(o[0]>0 && o[1]>0 && o[2]>0 && o[3]>0 && o[4]==32 && o[5]==0x5555555555555555ull);
    assert(!n_ntdll_NtQueryFullAttributesFile(args));
    assert(o[5]==7 && o[6]==32 && o[7]==0x5555555555555555ull);
    name("\\DosDevices\\C:\\folder",0);
    assert(!n_ntdll_ZwQueryFullAttributesFile(args) && o[5]==0 && o[6]==16);
    fobj directory={.isdir=1,.wpath="C:\\folder"};
    uint32_t h=h_new(H_FILE,&directory);
    name("🗃.txt",h);
    assert(!n_ntdll_ZwQueryAttributesFile(args) && o[4]==32);
    assert(h_close(h));
    assert(n_ntdll_NtQueryAttributesFile(args)==0xc0000008);
    name("\\??\\C:\\folder\\absent.txt",0);
    assert(n_ntdll_NtQueryAttributesFile(args)==0xc0000034 && o[0]==0x5555555555555555ull);
    name("\\??\\C:\\absent\\absent.txt",0);
    assert(n_ntdll_NtQueryAttributesFile(args)==0xc000003a);
    name("C:\\..\\bad",0);
    assert(n_ntdll_NtQueryAttributesFile(args)==0xc0000033);
    name("C:\\folder",0); *(uint8_t*)P(0x10301)=1;
    assert(n_ntdll_NtQueryAttributesFile(args)==0xc0000033);
    name("C:\\folder",0); *(uint16_t*)P(0x11000)=0xd800;
    assert(n_ntdll_NtQueryAttributesFile(args)==0xc0000033);
    args[1]=0xfffffff0;
    assert(n_ntdll_NtQueryFullAttributesFile(args)==0xc0000005);
    args[1]=0x10400;
    test_opens();
    free(pe2_mem);
    puts("PASS: NT queries, sizes, timestamps, directories, relative handles, UTF-16, missing files, invalid inputs, output bounds");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    root=Path(tmp)
    (root/'folder').mkdir()
    (root/'folder/demo.txt').write_bytes(b'example')
    (root/'folder/🗃.txt').touch()
    f=root/'test.c'
    f.write_text(src)
    subprocess.run(['xcrun','clang','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(r),str(f),'-o',tmp+'/fixture'],check=True)
    subprocess.run([tmp+'/fixture',tmp],check=True)
