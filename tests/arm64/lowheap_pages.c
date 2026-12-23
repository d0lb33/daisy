/* Run on Apple silicon from the repository root:
   cc -I runtime tests/arm64/lowheap_pages.c runtime/lowheap.c -o /tmp/lowheap_pages && /tmp/lowheap_pages */
#include "pe2.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

uint8_t *pe2_mem;
uint64_t pe2_img_lo, pe2_img_hi;
uint32_t pe2_a32_bad(const void *p) { (void)p; abort(); }

static int check_free(uint32_t left, uint32_t length, uint32_t right) {
    uint32_t before = pages_alloc(left), block = pages_alloc(length), after = pages_alloc(right);
    if (!before || block != before + left || after != block + length) return 1;
    memset(P(before), 0x55, left);
    memset(P(block), 0x77, length);
    memset(P(after), 0x99, right);
    pages_free(block, length);
    if (pages_alloc(length) != block) return 1;
    for (uint32_t i = 0; i < left + length + right; i++) {
        uint8_t expected = i < left ? 0x55 : i < left + length ? 0 : 0x99;
        if (((uint8_t *)P(before))[i] != expected) {
            fprintf(stderr, "incorrect byte at offset %u (freed range [%u, %u))\n", i, left, left + length);
            return 1;
        }
    }
    pages_free(before, left);
    pages_free(block, length);
    pages_free(after, right);
    return 0;
}

int main(void) {
    size_t host = getpagesize(), size = 8 * host;
    /* Only the first few heap pages are needed for this allocator test. */
    void *heap = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (heap == MAP_FAILED) return 1;
    pe2_mem = (uint8_t *)((uintptr_t)heap - PE2_HEAP_LO);
    int failed = check_free(host, 4096, host) || check_free(4096, 4096, host)
              || check_free(4096, 2 * host, host) || check_free(host, host, host);
    munmap(heap, size);
    return failed;
}
