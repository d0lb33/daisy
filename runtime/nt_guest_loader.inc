/* Counted PE32 UNICODE_STRING. Resolve exclusively through the translated
   modules and registered Windows providers, never the host dynamic loader. */
static uint32_t nt_guest_module(uint32_t *a, int load) {
    if (!nt_file_span(a[3],4)) return 0xc0000005;
    char *name=NULL;
    uint32_t status=nt_counted_path(a[2],&name);
    if (status) return status;
    uint32_t h=load ? pe2_load_library(name) : pe2_module_by_name(name);
    if (getenv("PE2_TRACE_MODULES")) fprintf(stderr,"ntdll: %s %s -> %#x\n",load?"load":"find",name,h);
    free(name);
    if (!h) return 0xc0000135;
    memcpy(P(a[3]),&h,4);
    return 0;
}
NATIVE(ntdll, LdrGetDllHandle, 4) { return nt_guest_module(a,0); }
NATIVE(ntdll, LdrLoadDll, 4) { return nt_guest_module(a,1); }
