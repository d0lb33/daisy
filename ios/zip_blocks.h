/* A file inside a game zip, compressed in blocks that can be read on their own. tools/pack_blocks.c writes them and the app
 * reads them (ios/zip_stream.m, ios/game_import.m). The zip entry is a stored one named <file>.daisyz:
 *
 *   daisy_blocks, then count daisy_block, then the blocks' bytes one after another. Little-endian.
 *
 * A block that does not shrink is kept as it is. Any other went through one of the reversible layouts in zip_blocks.c, chosen
 * by trying them all, then through LZFSE, which every Apple device has. Nothing depends on the game or the file's type. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define DAISY_BLOCKS_SUFFIX ".daisyz"
#define DAISY_BLOCKS_MAGIC "DAISYZ1\n"
enum { DAISY_BLOCK = 256 << 10, DAISY_LAYOUTS = 24, DAISY_BLOCK_RAW = 255 };

typedef struct {
    char magic[8];
    uint64_t size;                      /* of the original file */
    uint32_t block, count;              /* DAISY_BLOCK, and how many cover size */
    uint32_t crc, spare;                /* crc32 of the original file */
    uint8_t sha256[32];                 /* of the original file */
} daisy_blocks;
typedef struct { uint32_t packed, crc; uint8_t layout, spare[3]; } daisy_block;   /* crc32 of the unpacked block */

/* Working memory for one thread at a time. NULL without memory. */
typedef struct daisy_block_room daisy_block_room;
daisy_block_room *daisy_block_room_new(void);
void daisy_block_room_free(daisy_block_room *);
void *daisy_block_packed(daisy_block_room *);   /* DAISY_BLOCK bytes to read a packed block into */

/* The packed size of n bytes and what b says about them, with the bytes in out (DAISY_BLOCK). n itself for a raw block. */
size_t daisy_block_pack(daisy_block_room *, const void *in, size_t n, void *out, daisy_block *b);
/* 1 once out holds the block's n bytes, checked. in may be daisy_block_packed(), and out itself for a raw block. */
int daisy_block_unpack(daisy_block_room *, const daisy_block *b, const void *in, void *out, size_t n);
/* 1 if the header and its blocks fit a payload of `bytes`. */
int daisy_blocks_valid(const daisy_blocks *h, const daisy_block *b, uint64_t bytes);
#ifdef __cplusplus
}
#endif
