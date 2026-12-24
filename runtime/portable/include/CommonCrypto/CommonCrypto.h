/* MD5, SHA-1, SHA-2 and HMAC by the names w64/pro.c calls them. One context serves them all. */
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct { int alg; uint64_t n; union { uint32_t w[8]; uint64_t q[8]; } h; uint8_t b[128]; } cc_ctx;
typedef cc_ctx CC_MD5_CTX, CC_SHA1_CTX, CC_SHA256_CTX, CC_SHA512_CTX; typedef int CCHmacAlgorithm;
typedef struct { cc_ctx in; uint8_t opad[128]; } CCHmacContext;
enum { kCCHmacAlgMD5 = 1, kCCHmacAlgSHA1, kCCHmacAlgSHA256, kCCHmacAlgSHA384, kCCHmacAlgSHA512 };
void cc_init(cc_ctx *c, int alg), cc_update(cc_ctx *c, const void *p, size_t n), cc_final(cc_ctx *c, uint8_t *out);
void CCHmacInit(CCHmacContext *c, CCHmacAlgorithm a, const void *k, size_t n), CCHmacUpdate(CCHmacContext *c, const void *p, size_t n), CCHmacFinal(CCHmacContext *c, void *out);
#define CC_MD5_Init(c) cc_init(c, 1)
#define CC_SHA1_Init(c) cc_init(c, 2)
#define CC_SHA256_Init(c) cc_init(c, 3)
#define CC_SHA384_Init(c) cc_init(c, 4)
#define CC_SHA512_Init(c) cc_init(c, 5)
#define CC_MD5_Update cc_update
#define CC_SHA1_Update cc_update
#define CC_SHA256_Update cc_update
#define CC_SHA384_Update cc_update
#define CC_SHA512_Update cc_update
#define CC_MD5_Final(o, c) cc_final(c, o)
#define CC_SHA1_Final(o, c) cc_final(c, o)
#define CC_SHA256_Final(o, c) cc_final(c, o)
#define CC_SHA384_Final(o, c) cc_final(c, o)
#define CC_SHA512_Final(o, c) cc_final(c, o)
