/* MD5, SHA-1, SHA-2 and HMAC (include/CommonCrypto/CommonCrypto.h) for systems without Apple's CommonCrypto. */
#include <CommonCrypto/CommonCrypto.h>
static const uint64_t K[80] = {      /* the cube roots of the first primes; SHA-256 uses the upper halves of 64 */
    0x428a2f98d728ae22ull, 0x7137449123ef65cdull, 0xb5c0fbcfec4d3b2full, 0xe9b5dba58189dbbcull,
    0x3956c25bf348b538ull, 0x59f111f1b605d019ull, 0x923f82a4af194f9bull, 0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull, 0x12835b0145706fbeull, 0x243185be4ee4b28cull, 0x550c7dc3d5ffb4e2ull,
    0x72be5d74f27b896full, 0x80deb1fe3b1696b1ull, 0x9bdc06a725c71235ull, 0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull, 0xefbe4786384f25e3ull, 0x0fc19dc68b8cd5b5ull, 0x240ca1cc77ac9c65ull,
    0x2de92c6f592b0275ull, 0x4a7484aa6ea6e483ull, 0x5cb0a9dcbd41fbd4ull, 0x76f988da831153b5ull,
    0x983e5152ee66dfabull, 0xa831c66d2db43210ull, 0xb00327c898fb213full, 0xbf597fc7beef0ee4ull,
    0xc6e00bf33da88fc2ull, 0xd5a79147930aa725ull, 0x06ca6351e003826full, 0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull, 0x2e1b21385c26c926ull, 0x4d2c6dfc5ac42aedull, 0x53380d139d95b3dfull,
    0x650a73548baf63deull, 0x766a0abb3c77b2a8ull, 0x81c2c92e47edaee6ull, 0x92722c851482353bull,
    0xa2bfe8a14cf10364ull, 0xa81a664bbc423001ull, 0xc24b8b70d0f89791ull, 0xc76c51a30654be30ull,
    0xd192e819d6ef5218ull, 0xd69906245565a910ull, 0xf40e35855771202aull, 0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull, 0x1e376c085141ab53ull, 0x2748774cdf8eeb99ull, 0x34b0bcb5e19b48a8ull,
    0x391c0cb3c5c95a63ull, 0x4ed8aa4ae3418acbull, 0x5b9cca4f7763e373ull, 0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull, 0x78a5636f43172f60ull, 0x84c87814a1f0ab72ull, 0x8cc702081a6439ecull,
    0x90befffa23631e28ull, 0xa4506cebde82bde9ull, 0xbef9a3f7b2c67915ull, 0xc67178f2e372532bull,
    0xca273eceea26619cull, 0xd186b8c721c0c207ull, 0xeada7dd6cde0eb1eull, 0xf57d4f7fee6ed178ull,
    0x06f067aa72176fbaull, 0x0a637dc5a2c898a6ull, 0x113f9804bef90daeull, 0x1b710b35131c471bull,
    0x28db77f523047d84ull, 0x32caab7b40c72493ull, 0x3c9ebe0a15c9bebcull, 0x431d67c49c100d4cull,
    0x4cc5d4becb3e42b6ull, 0x597f299cfc657e2aull, 0x5fcb6fab3ad6faecull, 0x6c44198c4a475817ull};
static const uint32_t T[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
    0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
    0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu, 0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
    0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
    0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u};
static const uint64_t I512[8] = {0x6a09e667f3bcc908ull, 0xbb67ae8584caa73bull, 0x3c6ef372fe94f82bull, 0xa54ff53a5f1d36f1ull, 0x510e527fade682d1ull, 0x9b05688c2b3e6c1full, 0x1f83d9abfb41bd6bull, 0x5be0cd19137e2179ull};
static const uint64_t I384[8] = {0xcbbb9d5dc1059ed8ull, 0x629a292a367cd507ull, 0x9159015a3070dd17ull, 0x152fecd8f70e5939ull, 0x67332667ffc00b31ull, 0x8eb44a8768581511ull, 0xdb0c2e0d64f98fa7ull, 0x47b5481dbefa4fa4ull};
#define R32(x, n) ((x) >> (n) | (x) << (32 - (n)))
#define R64(x, n) ((x) >> (n) | (x) << (64 - (n)))
static const int g_len[6] = {0, 16, 20, 32, 48, 64};
void cc_init(cc_ctx *c, int alg) {
    static const uint32_t s1[5] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    c->alg = alg; c->n = 0;
    if (alg <= 2) memcpy(c->h.w, s1, sizeof s1); else for (int i = 0; i < 8; i++) if (alg == 3) c->h.w[i] = (uint32_t)(I512[i] >> 32); else c->h.q[i] = alg == 4 ? I384[i] : I512[i];
}
static void block(cc_ctx *c, const uint8_t *p) {
    if (c->alg == 1) {
        static const uint8_t s[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
        uint32_t w[16], *h = c->h.w, a = h[0], b = h[1], d = h[2], e = h[3]; memcpy(w, p, 64);
        for (int i = 0; i < 64; i++) {
            uint32_t f, t; int g;
            if (i < 16) f = (b & d) | (~b & e), g = i; else if (i < 32) f = (e & b) | (~e & d), g = (5 * i + 1) & 15; else if (i < 48) f = b ^ d ^ e, g = (3 * i + 5) & 15; else f = d ^ (b | ~e), g = (7 * i) & 15;
            t = a + f + T[i] + w[g]; a = e; e = d; d = b; b += R32(t, 32 - s[i >> 4][i & 3]);
        }
        h[0] += a; h[1] += b; h[2] += d; h[3] += e;
    } else if (c->alg == 2) {
        uint32_t w[80], *h = c->h.w, a = h[0], b = h[1], d = h[2], e = h[3], g = h[4]; for (int i = 0; i < 16; i++) { memcpy(&w[i], p + 4 * i, 4); w[i] = __builtin_bswap32(w[i]); }
        for (int i = 16; i < 80; i++) w[i] = R32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 31);
        for (int i = 0; i < 80; i++) {
            uint32_t f = i < 20 ? ((b & d) | (~b & e)) + 0x5a827999 : i < 40 ? (b ^ d ^ e) + 0x6ed9eba1 : i < 60 ? ((b & d) | (b & e) | (d & e)) + 0x8f1bbcdc : (b ^ d ^ e) + 0xca62c1d6;
            uint32_t t = R32(a, 27) + f + g + w[i]; g = e; e = d; d = R32(b, 2); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += d; h[3] += e; h[4] += g;
    } else if (c->alg == 3) {
        uint32_t w[64], v[8]; memcpy(v, c->h.w, 32); for (int i = 0; i < 16; i++) { memcpy(&w[i], p + 4 * i, 4); w[i] = __builtin_bswap32(w[i]); }
        for (int i = 16; i < 64; i++) w[i] = w[i - 16] + w[i - 7] + (R32(w[i - 15], 7) ^ R32(w[i - 15], 18) ^ w[i - 15] >> 3) + (R32(w[i - 2], 17) ^ R32(w[i - 2], 19) ^ w[i - 2] >> 10);
        for (int i = 0; i < 64; i++) {
            uint32_t x = v[7] + (R32(v[4], 6) ^ R32(v[4], 11) ^ R32(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + (uint32_t)(K[i] >> 32) + w[i], y = (R32(v[0], 2) ^ R32(v[0], 13) ^ R32(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 28); v[4] += x; v[0] = x + y;
        }
        for (int i = 0; i < 8; i++) c->h.w[i] += v[i];
    } else {
        uint64_t w[80], v[8]; memcpy(v, c->h.q, 64); for (int i = 0; i < 16; i++) { memcpy(&w[i], p + 8 * i, 8); w[i] = __builtin_bswap64(w[i]); }
        for (int i = 16; i < 80; i++) w[i] = w[i - 16] + w[i - 7] + (R64(w[i - 15], 1) ^ R64(w[i - 15], 8) ^ w[i - 15] >> 7) + (R64(w[i - 2], 19) ^ R64(w[i - 2], 61) ^ w[i - 2] >> 6);
        for (int i = 0; i < 80; i++) {
            uint64_t x = v[7] + (R64(v[4], 14) ^ R64(v[4], 18) ^ R64(v[4], 41)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i], y = (R64(v[0], 28) ^ R64(v[0], 34) ^ R64(v[0], 39)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 56); v[4] += x; v[0] = x + y;
        }
        for (int i = 0; i < 8; i++) c->h.q[i] += v[i];
    }
}
void cc_update(cc_ctx *c, const void *p_, size_t n) {
    const uint8_t *p = p_; size_t z = c->alg < 4 ? 64 : 128, at = (size_t)(c->n % z); c->n += n;
    if (at) { size_t k = z - at < n ? z - at : n; memcpy(c->b + at, p, k); p += k; n -= k; if (at + k < z) return; block(c, c->b); }
    for (; n >= z; p += z, n -= z) block(c, p);
    if (n) memcpy(c->b, p, n);
}
void cc_final(cc_ctx *c, uint8_t *o) {
    size_t z = c->alg < 4 ? 64 : 128, tail = z / 8, at = (size_t)(c->n % z); uint64_t bits = c->n * 8; uint8_t e[256] = {0x80}; size_t k = (at < z - tail ? z : 2 * z) - at;
    if (c->alg != 1) bits = __builtin_bswap64(bits);
    memcpy(e + k - 8, &bits, 8); cc_update(c, e, k);
    for (int i = 0; i < 8; i++) if (c->alg == 2 || c->alg == 3) c->h.w[i] = __builtin_bswap32(c->h.w[i]); else if (c->alg > 3) c->h.q[i] = __builtin_bswap64(c->h.q[i]);
    memcpy(o, &c->h, (size_t)g_len[c->alg]);
}
void CCHmacInit(CCHmacContext *c, CCHmacAlgorithm a, const void *k, size_t n) {
    size_t z = a < 4 ? 64 : 128; uint8_t key[128] = {0}, i[128];
    if (n > z) { cc_init(&c->in, a); cc_update(&c->in, k, n); cc_final(&c->in, key); } else if (n) memcpy(key, k, n);
    for (size_t j = 0; j < z; j++) { i[j] = key[j] ^ 0x36; c->opad[j] = key[j] ^ 0x5c; }
    cc_init(&c->in, a); cc_update(&c->in, i, z);
}
void CCHmacUpdate(CCHmacContext *c, const void *p, size_t n) { cc_update(&c->in, p, n); }
void CCHmacFinal(CCHmacContext *c, void *o) {
    int a = c->in.alg; uint8_t d[64]; cc_final(&c->in, d); cc_init(&c->in, a); cc_update(&c->in, c->opad, a < 4 ? 64 : 128); cc_update(&c->in, d, (size_t)g_len[a]); cc_final(&c->in, o);
}
