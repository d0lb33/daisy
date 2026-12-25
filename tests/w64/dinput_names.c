/* The names a 64-bit program gets for keys, through the A and the W interface, and the codes of the arrow keys.
   clang -O1 -Iruntime/arm64 tests/w64/dinput_names.c -o <out> && <out> */
#include <assert.h>
#include <stdio.h>
#include "../../w64/dinput.c"

static int down;
static H int16_t async_key(int vk) { return vk == down ? (int16_t)0x8000 : 0; }
static H uint32_t map_key(uint32_t vk, uint32_t type) { return vk == 0x26 ? 0x48 : vk == 0x20 ? 0x39 : vk == 0xa3 ? 0x1d : 0; }
void *w64_native_fn(const char *dll, const char *name) { return !strcmp(name, "GetAsyncKeyState") ? (void *)async_key : (void *)map_key; }
#if W64_LIFTED
uint64_t a64_call64(uint64_t f, int n, const uint64_t *a) { return ((int (*)(const void *, void *))f)((const void *)a[0], (void *)a[1]); }
#endif
static H int count(const void *object, void *ref) { assert(((const uint32_t *)object)[8]); return ++*(int *)ref < 100; }

static void check(int wide) {
    uint32_t iid[4] = {0xbf798030u + wide}, keyboard[4] = {0x6F1D2B61}, mouse[4] = {0x6F1D2B60}, name[134], info[144];
    dobj *di, *d, *m;
    assert(!w_DINPUT8_DirectInput8Create(0, 0x800, iid, (void **)&di, 0) && !create_device(di, keyboard, &d, 0) && !create_device(di, mouse, &m, 0));
    H uint32_t (*get)(dobj *, const void *, uint32_t *) = d->vt[5];
    H uint32_t (*describe)(dobj *, uint32_t *, uint32_t, uint32_t) = d->vt[14];
    H uint32_t (*each)(dobj *, void *, void *, uint32_t) = d->vt[4];
#define NAME(object, how) (memset(name, 0xaa, sizeof name), name[0] = 536, name[1] = 16, name[2] = (object), name[3] = (how), get(d, (void *)20, name))
#define IS(text) (!memcmp(name + 4, u"" text, sizeof(u"" text)))
    assert(!NAME(0x39, 1) && IS("Space"));
    assert(!NAME(0xc8, 1) && IS("Up"));
    assert(!NAME(0x3904, 2) && IS("Space"));
    assert(NAME(0xfe, 1) == 0x80070002u && NAME(0x39, 0) == 0x80070002u);
    for (unsigned i = 0; i < sizeof di_keys; i++) assert(!NAME(di_keys[i], 1) && *(uint16_t *)(name + 4));
    assert(get(d, (void *)14, name) == 0x80004001u);
    uint32_t number[5] = {20, 16};
    assert(!get(d, (void *)1, number));                 /* a number is answered as before */
    for (int old = 0; old < 2; old++) {
        memset(info, 0xaa, sizeof info);
        info[0] = (wide ? 576 : 316) - (old ? 24 : 0);
        uint32_t size = info[0];
        assert(!describe(d, info, 0x39, 1) && info[0] == size && info[5] == 0x39 && info[6] == 0x3904);
        assert(wide ? !memcmp(info + 8, u"Space", 12) : !strcmp((char *)(info + 8), "Space"));
        assert(size == 576 || ((uint8_t *)info)[size] == 0xaa);
    }
    info[0] = wide ? 316 : 576;
    assert(describe(d, info, 0x39, 1) == 0x80070057u);
    info[0] = wide ? 576 : 316;
    assert(!describe(m, info, 13, 1) && (wide ? !memcmp(info + 8, u"Button 1", 18) : !strcmp((char *)(info + 8), "Button 1")));
    int n = 0;
    assert(!each(d, (void *)count, &n, 0) && n == (sizeof di_keys < 100 ? sizeof di_keys : 100));
    n = 0;
    assert(!each(m, (void *)count, &n, 3) && n == 3);
    uint8_t keys[256];
    H uint32_t (*read)(dobj *, uint32_t, uint8_t *) = d->vt[9];
    down = 0x26; assert(!read(d, 256, keys) && keys[0xc8] == 0x80 && !keys[0x48]);
    down = 0xa3; assert(!read(d, 256, keys) && keys[0x9d] == 0x80 && !keys[0x1d]);
    down = 0x20; assert(!read(d, 256, keys) && keys[0x39] == 0x80);
    release(d); release(m); release(di);
}
int main(void) { check(0); check(1); puts("PASS: key names, object descriptions and arrow keys in both interfaces"); }
