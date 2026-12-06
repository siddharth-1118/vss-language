#include "pqc.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#if defined(_WIN32) && !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
#include <windows.h>
#else
#include <errno.h>
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 * 1. OS CSPRNG, Secure Zeroization & Constant-Time Utilities
 * ═══════════════════════════════════════════════════════════════════════════ */

void vss_secure_zero(void *ptr, size_t len) {
    if (!ptr || len == 0) return;
#if defined(_WIN32) && !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
    SecureZeroMemory(ptr, len);
#else
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (len--) {
        *p++ = 0;
    }
#endif
}

#if defined(_WIN32) && !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
/* BCryptGenRandom(BCRYPT_ALG_HANDLE hAlgorithm, PUCHAR pbBuffer, ULONG cbBuffer, ULONG dwFlags) */
#ifndef BCRYPT_USE_SYSTEM_PREFERRED_RNG
#define BCRYPT_USE_SYSTEM_PREFERRED_RNG 0x00000002UL
#endif
typedef LONG (WINAPI *vss_fn_BCryptGenRandom)(PVOID, PUCHAR, ULONG, ULONG);
static volatile PVOID g_bcrypt_gen_random = NULL;
#endif

bool vss_csprng(uint8_t *out, size_t len) {
    if (len == 0) return true;
    if (!out) return false;
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    return false;
#elif defined(_WIN32)
    vss_fn_BCryptGenRandom fn = NULL;
    PVOID cur = InterlockedCompareExchangePointer(&g_bcrypt_gen_random, NULL, NULL);
    if (!cur) {
        HMODULE bcrypt_mod = LoadLibraryA("bcrypt.dll");
        if (!bcrypt_mod) return false;
        FARPROC fp = GetProcAddress(bcrypt_mod, "BCryptGenRandom");
        if (!fp) return false;
        PVOID fp_ptr = NULL;
        memcpy(&fp_ptr, &fp, sizeof(fp_ptr));
        PVOID prev = InterlockedCompareExchangePointer(&g_bcrypt_gen_random, fp_ptr, NULL);
        cur = prev ? prev : fp_ptr;
    }
    memcpy(&fn, &cur, sizeof(fn));
    while (len > 0) {
        ULONG chunk = (len > 0x7FFFFFFFUL) ? 0x7FFFFFFFUL : (ULONG)len;
        LONG status = fn(NULL, (PUCHAR)out, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        if (status < 0) return false;
        out += chunk;
        len -= chunk;
    }
    return true;
#else
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f) return false;
    size_t got = 0;
    while (got < len) {
        size_t n = fread(out + got, 1, len - got, f);
        if (n == 0) {
            if (ferror(f) && errno == EINTR) {
                clearerr(f);
                continue;
            }
            fclose(f);
            return false;
        }
        got += n;
    }
    fclose(f);
    return true;
#endif
}

bool vss_ct_memeq(const uint8_t *a, const uint8_t *b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    volatile uint8_t vdiff = diff;
    return vdiff == 0;
}

void vss_hex_encode(const uint8_t *in, size_t len, char *out_hex) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out_hex[i * 2]     = hex[(in[i] >> 4) & 0x0F];
        out_hex[i * 2 + 1] = hex[in[i] & 0x0F];
    }
    out_hex[len * 2] = '\0';
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool vss_hex_decode(const char *hex, uint8_t *out, size_t out_len) {
    if (!hex || strlen(hex) != out_len * 2) return false;
    for (size_t i = 0; i < out_len; i++) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 2. FIPS 202: Keccak-f[1600], SHA3-256, SHA3-512, SHAKE128, SHAKE256
 * ═══════════════════════════════════════════════════════════════════════════ */

#define ROL64(x, n) (((x) << (n)) | ((x) >> (64 - (n))))

static const uint64_t keccak_rc[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808aULL,
    0x8000000080008000ULL, 0x000000000000808bULL, 0x0000000080000001ULL,
    0x8000000080008081ULL, 0x8000000000008009ULL, 0x000000000000008aULL,
    0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000aULL,
    0x000000008000808bULL, 0x800000000000008bULL, 0x8000000000008089ULL,
    0x8000000000008003ULL, 0x8000000000008002ULL, 0x8000000000000080ULL,
    0x000000000000800aULL, 0x800000008000000aULL, 0x8000000080008081ULL,
    0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL
};

static const int keccak_rot[24] = {
     1,  3,  6, 10, 15, 21, 28, 36, 45, 55,  2, 14,
    27, 41, 56,  8, 25, 43, 62, 18, 39, 61, 20, 44
};

static const int keccak_piln[24] = {
    10,  7, 11, 17, 18,  3,  5, 16,  8, 21, 24,  4,
    15, 23, 19, 13, 12,  2, 20, 14, 22,  9,  6,  1
};

static void keccak_f1600(uint64_t st[25]) {
    uint64_t bc[5];
    for (int r = 0; r < 24; r++) {
        for (int i = 0; i < 5; i++) {
            bc[i] = st[i] ^ st[i + 5] ^ st[i + 10] ^ st[i + 15] ^ st[i + 20];
        }
        for (int i = 0; i < 5; i++) {
            uint64_t t = bc[(i + 4) % 5] ^ ROL64(bc[(i + 1) % 5], 1);
            for (int j = 0; j < 25; j += 5) st[j + i] ^= t;
        }
        uint64_t t = st[1];
        for (int i = 0; i < 24; i++) {
            int j = keccak_piln[i];
            bc[0] = st[j];
            st[j] = ROL64(t, keccak_rot[i]);
            t = bc[0];
        }
        for (int j = 0; j < 25; j += 5) {
            for (int i = 0; i < 5; i++) bc[i] = st[j + i];
            for (int i = 0; i < 5; i++) st[j + i] ^= (~bc[(i + 1) % 5]) & bc[(i + 2) % 5];
        }
        st[0] ^= keccak_rc[r];
    }
}

static uint64_t load64_le(const uint8_t *p) {
    uint64_t r = 0;
    for (int i = 0; i < 8; i++) r |= ((uint64_t)p[i]) << (8 * i);
    return r;
}

static void store64_le(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void keccak_absorb_squeeze(const uint8_t *in, size_t in_len,
                                  uint8_t *out, size_t out_len,
                                  size_t rate, uint8_t domain) {
    uint64_t st[25];
    memset(st, 0, sizeof(st));
    uint8_t block[200];

    while (in_len >= rate) {
        for (size_t i = 0; i < rate / 8; i++) {
            st[i] ^= load64_le(in + i * 8);
        }
        keccak_f1600(st);
        in += rate;
        in_len -= rate;
    }

    memset(block, 0, rate);
    if (in_len > 0) memcpy(block, in, in_len);
    block[in_len] ^= domain;
    block[rate - 1] ^= 0x80;
    for (size_t i = 0; i < rate / 8; i++) {
        st[i] ^= load64_le(block + i * 8);
    }
    keccak_f1600(st);

    while (out_len > 0) {
        size_t take = (out_len < rate) ? out_len : rate;
        for (size_t i = 0; i < rate / 8; i++) {
            store64_le(block + i * 8, st[i]);
        }
        memcpy(out, block, take);
        out += take;
        out_len -= take;
        if (out_len > 0) keccak_f1600(st);
    }
}

void vss_sha3_256(const uint8_t *in, size_t in_len, uint8_t out[32]) {
    keccak_absorb_squeeze(in, in_len, out, 32, 136, 0x06);
}

void vss_sha3_512(const uint8_t *in, size_t in_len, uint8_t out[64]) {
    keccak_absorb_squeeze(in, in_len, out, 64, 72, 0x06);
}

void vss_shake128(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
    keccak_absorb_squeeze(in, in_len, out, out_len, 168, 0x1F);
}

void vss_shake256(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len) {
    keccak_absorb_squeeze(in, in_len, out, out_len, 136, 0x1F);
}

void vss_hmac_sha3_256(const uint8_t *key, size_t key_len,
                       const uint8_t *msg, size_t msg_len, uint8_t out[32]) {
    uint8_t k_pad[136];
    memset(k_pad, 0, sizeof(k_pad));
    if (key_len > 136) {
        vss_sha3_256(key, key_len, k_pad);
    } else if (key_len > 0) {
        memcpy(k_pad, key, key_len);
    }

    uint8_t *inner = (uint8_t *)malloc(136 + msg_len);
    if (!inner) return;
    for (size_t i = 0; i < 136; i++) inner[i] = (uint8_t)(k_pad[i] ^ 0x36);
    if (msg_len > 0) memcpy(inner + 136, msg, msg_len);
    uint8_t inner_hash[32];
    vss_sha3_256(inner, 136 + msg_len, inner_hash);
    free(inner);

    uint8_t outer[136 + 32];
    for (size_t i = 0; i < 136; i++) outer[i] = (uint8_t)(k_pad[i] ^ 0x5C);
    memcpy(outer + 136, inner_hash, 32);
    vss_sha3_256(outer, sizeof(outer), out);
    vss_secure_zero(k_pad, sizeof(k_pad));
    vss_secure_zero(inner_hash, sizeof(inner_hash));
    vss_secure_zero(outer, sizeof(outer));
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 2b. FIPS 180-4: SHA-256, SHA-384, SHA-512, HMAC-SHA256, HKDF-SHA256
 * ═══════════════════════════════════════════════════════════════════════════ */

#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static const uint32_t sha256_k_tbl[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
};

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR32(w[i - 15], 7) ^ ROR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR32(w[i - 2], 17) ^ ROR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + sha256_k_tbl[i] + w[i];
        uint32_t S0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void vss_sha256(const uint8_t *in, size_t in_len, uint8_t out[32]) {
    uint32_t state[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    uint64_t total_bits = (uint64_t)in_len * 8ULL;
    size_t offset = 0;
    while (in_len - offset >= 64) {
        sha256_transform(state, in + offset);
        offset += 64;
    }
    uint8_t block[64];
    memset(block, 0, sizeof(block));
    size_t rem = in_len - offset;
    if (rem > 0) memcpy(block, in + offset, rem);
    block[rem] = 0x80;
    if (rem >= 56) {
        sha256_transform(state, block);
        memset(block, 0, sizeof(block));
    }
    for (int i = 0; i < 8; i++) {
        block[56 + i] = (uint8_t)(total_bits >> (56 - 8 * i));
    }
    sha256_transform(state, block);
    for (int i = 0; i < 8; i++) {
        out[i * 4 + 0] = (uint8_t)(state[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(state[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(state[i] >> 8);
        out[i * 4 + 3] = (uint8_t)(state[i]);
    }
}

static const uint64_t sha512_k_tbl[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL
};

static void sha512_transform(uint64_t state[8], const uint8_t block[128]) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int j = 0; j < 8; j++) v = (v << 8) | block[i * 8 + j];
        w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint64_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41);
        uint64_t ch = (e & f) ^ ((~e) & g);
        uint64_t temp1 = h + S1 + ch + sha512_k_tbl[i] + w[i];
        uint64_t S0 = ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39);
        uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static void sha512_core(uint64_t state[8], const uint8_t *in, size_t in_len, uint8_t *out, size_t out_words) {
    uint64_t total_bits = (uint64_t)in_len * 8ULL;
    size_t offset = 0;
    while (in_len - offset >= 128) {
        sha512_transform(state, in + offset);
        offset += 128;
    }
    uint8_t block[128];
    memset(block, 0, sizeof(block));
    size_t rem = in_len - offset;
    if (rem > 0) memcpy(block, in + offset, rem);
    block[rem] = 0x80;
    if (rem >= 112) {
        sha512_transform(state, block);
        memset(block, 0, sizeof(block));
    }
    for (int i = 0; i < 8; i++) {
        block[120 + i] = (uint8_t)(total_bits >> (56 - 8 * i));
    }
    sha512_transform(state, block);
    for (size_t i = 0; i < out_words; i++) {
        for (int j = 0; j < 8; j++) {
            out[i * 8 + j] = (uint8_t)(state[i] >> (56 - 8 * j));
        }
    }
}

void vss_sha384(const uint8_t *in, size_t in_len, uint8_t out[48]) {
    uint64_t state[8] = {
        0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
        0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL
    };
    sha512_core(state, in, in_len, out, 6);
}

void vss_sha512(const uint8_t *in, size_t in_len, uint8_t out[64]) {
    uint64_t state[8] = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
    };
    sha512_core(state, in, in_len, out, 8);
}

void vss_hmac_sha256(const uint8_t *key, size_t key_len,
                     const uint8_t *msg, size_t msg_len, uint8_t out[32]) {
    uint8_t k_pad[64];
    memset(k_pad, 0, sizeof(k_pad));
    if (key_len > 64) {
        vss_sha256(key, key_len, k_pad);
    } else if (key_len > 0) {
        memcpy(k_pad, key, key_len);
    }
    uint8_t *inner = (uint8_t *)malloc(64 + msg_len);
    if (!inner) return;
    for (size_t i = 0; i < 64; i++) inner[i] = (uint8_t)(k_pad[i] ^ 0x36);
    if (msg_len > 0) memcpy(inner + 64, msg, msg_len);
    uint8_t inner_hash[32];
    vss_sha256(inner, 64 + msg_len, inner_hash);
    vss_secure_zero(inner, 64 + msg_len);
    free(inner);

    uint8_t outer[64 + 32];
    for (size_t i = 0; i < 64; i++) outer[i] = (uint8_t)(k_pad[i] ^ 0x5C);
    memcpy(outer + 64, inner_hash, 32);
    vss_sha256(outer, sizeof(outer), out);
    vss_secure_zero(k_pad, sizeof(k_pad));
    vss_secure_zero(inner_hash, sizeof(inner_hash));
    vss_secure_zero(outer, sizeof(outer));
}

bool vss_hkdf_sha256(const uint8_t *salt, size_t salt_len,
                     const uint8_t *ikm, size_t ikm_len,
                     const uint8_t *info, size_t info_len,
                     uint8_t *okm, size_t okm_len) {
    if (!okm || okm_len == 0 || okm_len > 255 * 32) return false;
    uint8_t zero_salt[32];
    if (!salt || salt_len == 0) {
        memset(zero_salt, 0, sizeof(zero_salt));
        salt = zero_salt;
        salt_len = sizeof(zero_salt);
    }
    uint8_t prk[32];
    vss_hmac_sha256(salt, salt_len, ikm, ikm_len, prk);

    uint8_t t[32];
    size_t t_len = 0, pos = 0;
    uint8_t counter = 1;
    uint8_t *buf = (uint8_t *)malloc(32 + info_len + 1);
    if (!buf) {
        vss_secure_zero(prk, sizeof(prk));
        return false;
    }
    while (pos < okm_len) {
        size_t blen = 0;
        if (t_len > 0) {
            memcpy(buf, t, t_len);
            blen += t_len;
        }
        if (info && info_len > 0) {
            memcpy(buf + blen, info, info_len);
            blen += info_len;
        }
        buf[blen++] = counter++;
        vss_hmac_sha256(prk, 32, buf, blen, t);
        t_len = 32;
        size_t take = (okm_len - pos < 32) ? (okm_len - pos) : 32;
        memcpy(okm + pos, t, take);
        pos += take;
    }
    vss_secure_zero(buf, 32 + info_len + 1);
    free(buf);
    vss_secure_zero(prk, sizeof(prk));
    vss_secure_zero(t, sizeof(t));
    return true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 3. FIPS 203: ML-KEM (512, 768, 1024)
 * ═══════════════════════════════════════════════════════════════════════════ */

#define MLKEM_N 256
#define MLKEM_Q 3329
#define MLKEM_MAX_K 4
#define MLKEM_QINV (-3327) /* q^-1 mod 2^16 */

typedef struct { int16_t coeffs[MLKEM_N]; } MLPoly;
typedef struct { MLPoly vec[MLKEM_MAX_K]; } MLPolyVec;

typedef struct {
    int level;
    int k;
    int eta1;
    int eta2;
    int du;
    int dv;
    size_t pk_bytes;
    size_t sk_bytes;
    size_t ct_bytes;
} MLKemParams;

static bool mlkem_get_params(int level, MLKemParams *p) {
    if (!p) return false;
    if (level == 512) {
        p->level = 512; p->k = 2; p->eta1 = 3; p->eta2 = 2; p->du = 10; p->dv = 4;
        p->pk_bytes = 800; p->sk_bytes = 1632; p->ct_bytes = 768;
        return true;
    } else if (level == 768) {
        p->level = 768; p->k = 3; p->eta1 = 2; p->eta2 = 2; p->du = 10; p->dv = 4;
        p->pk_bytes = 1184; p->sk_bytes = 2400; p->ct_bytes = 1088;
        return true;
    } else if (level == 1024) {
        p->level = 1024; p->k = 4; p->eta1 = 2; p->eta2 = 2; p->du = 11; p->dv = 5;
        p->pk_bytes = 1568; p->sk_bytes = 3168; p->ct_bytes = 1568;
        return true;
    }
    return false;
}

static const int16_t ml_zetas[128] = {
    -1044,  -758,  -359, -1517,  1493,  1422,   287,   202,
     -171,   622,  1577,   182,   962, -1202, -1474,  1468,
      573, -1325,   264,   383,  -829,  1458, -1602,  -130,
     -681,  1017,   732,   608, -1542,   411,  -205, -1571,
     1223,   652,  -552,  1015, -1293,  1491,  -282, -1544,
      516,    -8,  -320,  -666, -1618, -1162,   126,  1469,
     -853,   -90,  -271,   830,   107, -1421,  -247,  -951,
     -398,   961, -1508,  -725,   448, -1065,   677, -1275,
    -1103,   430,   555,   843, -1251,   871,  1550,   105,
      422,   587,   177,  -235,  -291,  -460,  1574,  1653,
     -246,   778,  1159,  -147,  -777,  1483,  -602,  1119,
    -1590,   644,  -872,   349,   418,   329,  -156,   -75,
      817,  1097,   603,   610,  1322, -1285, -1465,   384,
    -1215,  -136,  1218, -1335,  -874,   220, -1187, -1659,
    -1185, -1530, -1278,   794, -1510,  -854,  -870,   478,
     -108,  -308,   996,   991,   958, -1460,  1522,  1628
};

static int16_t mont_reduce(int32_t a) {
    int16_t t = (int16_t)((int16_t)a * MLKEM_QINV);
    t = (int16_t)((a - (int32_t)t * MLKEM_Q) >> 16);
    return t;
}

static int16_t barrett_reduce(int16_t a) {
    const int16_t v = ((1 << 26) + MLKEM_Q / 2) / MLKEM_Q;
    int16_t t = (int16_t)(((int32_t)v * a + (1 << 25)) >> 26);
    t *= MLKEM_Q;
    return (int16_t)(a - t);
}

static int16_t fqmul(int16_t a, int16_t b) {
    return mont_reduce((int32_t)a * b);
}

static void poly_ntt(int16_t r[MLKEM_N]) {
    unsigned int k = 1;
    for (unsigned int len = 128; len >= 2; len >>= 1) {
        for (unsigned int start = 0; start < MLKEM_N; start += 2 * len) {
            int16_t zeta = ml_zetas[k++];
            for (unsigned int j = start; j < start + len; j++) {
                int16_t t = fqmul(zeta, r[j + len]);
                r[j + len] = (int16_t)(r[j] - t);
                r[j] = (int16_t)(r[j] + t);
            }
        }
    }
    for (int i = 0; i < MLKEM_N; i++) r[i] = barrett_reduce(r[i]);
}

static void poly_invntt(int16_t r[MLKEM_N]) {
    const int16_t f = 1441; /* mont^2/128 */
    unsigned int k = 127;
    for (unsigned int len = 2; len <= 128; len <<= 1) {
        for (unsigned int start = 0; start < MLKEM_N; start += 2 * len) {
            int16_t zeta = ml_zetas[k--];
            for (unsigned int j = start; j < start + len; j++) {
                int16_t t = r[j];
                r[j] = barrett_reduce((int16_t)(t + r[j + len]));
                r[j + len] = (int16_t)(r[j + len] - t);
                r[j + len] = fqmul(zeta, r[j + len]);
            }
        }
    }
    for (int i = 0; i < MLKEM_N; i++) r[i] = fqmul(r[i], f);
}

static void basemul(int16_t r[2], const int16_t a[2], const int16_t b[2], int16_t zeta) {
    r[0]  = fqmul(a[1], b[1]);
    r[0]  = fqmul(r[0], zeta);
    r[0] += fqmul(a[0], b[0]);
    r[1]  = fqmul(a[0], b[1]);
    r[1] += fqmul(a[1], b[0]);
}

static void poly_basemul_mont(MLPoly *r, const MLPoly *a, const MLPoly *b) {
    for (int i = 0; i < MLKEM_N / 4; i++) {
        basemul(&r->coeffs[4 * i],     &a->coeffs[4 * i],     &b->coeffs[4 * i],      ml_zetas[64 + i]);
        basemul(&r->coeffs[4 * i + 2], &a->coeffs[4 * i + 2], &b->coeffs[4 * i + 2], (int16_t)(-ml_zetas[64 + i]));
    }
}

static void poly_tomont(MLPoly *r) {
    const int16_t f = (int16_t)((1ULL << 32) % MLKEM_Q); /* 1353 */
    for (int i = 0; i < MLKEM_N; i++) r->coeffs[i] = mont_reduce((int32_t)r->coeffs[i] * f);
}

static void poly_reduce(MLPoly *r) {
    for (int i = 0; i < MLKEM_N; i++) r->coeffs[i] = barrett_reduce(r->coeffs[i]);
}

static void poly_add(MLPoly *r, const MLPoly *a, const MLPoly *b) {
    for (int i = 0; i < MLKEM_N; i++) r->coeffs[i] = (int16_t)(a->coeffs[i] + b->coeffs[i]);
}

static void poly_sub(MLPoly *r, const MLPoly *a, const MLPoly *b) {
    for (int i = 0; i < MLKEM_N; i++) r->coeffs[i] = (int16_t)(a->coeffs[i] - b->coeffs[i]);
}

static void poly_csubq(MLPoly *r) {
    for (int i = 0; i < MLKEM_N; i++) {
        int16_t t = barrett_reduce(r->coeffs[i]);
        t += (t >> 15) & MLKEM_Q;
        r->coeffs[i] = t;
    }
}

static void poly_cbd2(MLPoly *r, const uint8_t buf[128]) {
    for (int i = 0; i < MLKEM_N / 8; i++) {
        uint32_t t = (uint32_t)buf[4 * i] | ((uint32_t)buf[4 * i + 1] << 8) |
                     ((uint32_t)buf[4 * i + 2] << 16) | ((uint32_t)buf[4 * i + 3] << 24);
        uint32_t d = t & 0x55555555U;
        d += (t >> 1) & 0x55555555U;
        for (int j = 0; j < 8; j++) {
            int16_t a = (int16_t)((d >> (4 * j)) & 0x3);
            int16_t b = (int16_t)((d >> (4 * j + 2)) & 0x3);
            r->coeffs[8 * i + j] = (int16_t)(a - b);
        }
    }
}

static void poly_cbd3(MLPoly *r, const uint8_t buf[192]) {
    for (int i = 0; i < MLKEM_N / 4; i++) {
        uint32_t t = (uint32_t)buf[3 * i] | ((uint32_t)buf[3 * i + 1] << 8) |
                     ((uint32_t)buf[3 * i + 2] << 16);
        uint32_t d = t & 0x00249249U;
        d += (t >> 1) & 0x00249249U;
        d += (t >> 2) & 0x00249249U;
        for (int j = 0; j < 4; j++) {
            int16_t a = (int16_t)((d >> (6 * j)) & 0x7);
            int16_t b = (int16_t)((d >> (6 * j + 3)) & 0x7);
            r->coeffs[4 * i + j] = (int16_t)(a - b);
        }
    }
}

static void poly_getnoise(MLPoly *r, const uint8_t seed[32], uint8_t nonce, int eta) {
    uint8_t ext[33], buf[192];
    memcpy(ext, seed, 32);
    ext[32] = nonce;
    if (eta == 3) {
        vss_shake256(ext, 33, buf, 192);
        poly_cbd3(r, buf);
    } else {
        vss_shake256(ext, 33, buf, 128);
        poly_cbd2(r, buf);
    }
    vss_secure_zero(ext, sizeof(ext));
    vss_secure_zero(buf, sizeof(buf));
}

static void gen_matrix_elem(MLPoly *a, const uint8_t seed[32], uint8_t i, uint8_t j) {
    uint8_t ext[34], xof_buf[840]; /* 5 * 168 bytes */
    memcpy(ext, seed, 32);
    ext[32] = j;
    ext[33] = i;
    vss_shake128(ext, 34, xof_buf, sizeof(xof_buf));
    int ctr = 0, pos = 0;
    while (ctr < MLKEM_N && pos + 3 <= (int)sizeof(xof_buf)) {
        uint16_t d1 = (uint16_t)(((xof_buf[pos + 0] >> 0) | ((uint16_t)xof_buf[pos + 1] << 8)) & 0xFFF);
        uint16_t d2 = (uint16_t)(((xof_buf[pos + 1] >> 4) | ((uint16_t)xof_buf[pos + 2] << 4)) & 0xFFF);
        pos += 3;
        if (d1 < MLKEM_Q) a->coeffs[ctr++] = (int16_t)d1;
        if (ctr < MLKEM_N && d2 < MLKEM_Q) a->coeffs[ctr++] = (int16_t)d2;
    }
}

static void poly_tobytes(uint8_t r[384], const MLPoly *a_in) {
    MLPoly a = *a_in;
    poly_csubq(&a);
    for (int i = 0; i < MLKEM_N / 2; i++) {
        uint16_t t0 = (uint16_t)a.coeffs[2 * i];
        uint16_t t1 = (uint16_t)a.coeffs[2 * i + 1];
        r[3 * i + 0] = (uint8_t)(t0 >> 0);
        r[3 * i + 1] = (uint8_t)((t0 >> 8) | (t1 << 4));
        r[3 * i + 2] = (uint8_t)(t1 >> 4);
    }
}

static void poly_frombytes(MLPoly *r, const uint8_t a[384]) {
    for (int i = 0; i < MLKEM_N / 2; i++) {
        r->coeffs[2 * i]     = (int16_t)(((a[3 * i + 0] >> 0) | ((uint16_t)a[3 * i + 1] << 8)) & 0xFFF);
        r->coeffs[2 * i + 1] = (int16_t)(((a[3 * i + 1] >> 4) | ((uint16_t)a[3 * i + 2] << 4)) & 0xFFF);
    }
}

/* FIPS 203 §7.2 encapsulation key modulus check: all 12-bit coeffs must be < 3329 */
static bool poly_frombytes_checked(MLPoly *r, const uint8_t a[384]) {
    uint16_t bad = 0;
    for (int i = 0; i < MLKEM_N / 2; i++) {
        uint16_t c0 = (uint16_t)(((a[3 * i + 0] >> 0) | ((uint16_t)a[3 * i + 1] << 8)) & 0xFFF);
        uint16_t c1 = (uint16_t)(((a[3 * i + 1] >> 4) | ((uint16_t)a[3 * i + 2] << 4)) & 0xFFF);
        bad |= (uint16_t)(c0 >= MLKEM_Q);
        bad |= (uint16_t)(c1 >= MLKEM_Q);
        r->coeffs[2 * i] = (int16_t)c0;
        r->coeffs[2 * i + 1] = (int16_t)c1;
    }
    return bad == 0;
}

static void poly_frommsg(MLPoly *r, const uint8_t msg[32]) {
    for (int i = 0; i < 32; i++) {
        for (int j = 0; j < 8; j++) {
            int16_t mask = (int16_t)(-((msg[i] >> j) & 1));
            r->coeffs[8 * i + j] = mask & ((MLKEM_Q + 1) / 2);
        }
    }
}

static void poly_tomsg(uint8_t msg[32], const MLPoly *a_in) {
    MLPoly a = *a_in;
    poly_csubq(&a);
    for (int i = 0; i < 32; i++) {
        msg[i] = 0;
        for (int j = 0; j < 8; j++) {
            uint32_t t = (uint32_t)a.coeffs[8 * i + j];
            t = ((t << 1) + MLKEM_Q / 2) / MLKEM_Q;
            msg[i] |= (uint8_t)((t & 1) << j);
        }
    }
}



static void polyvec_compress(uint8_t *r, const MLPolyVec *a_in, int K, int du) {
    MLPolyVec a = *a_in;
    for (int k = 0; k < K; k++) poly_csubq(&a.vec[k]);
    if (du == 11) {
        for (int k = 0; k < K; k++) {
            uint8_t *rk = r + k * 352;
            for (int i = 0; i < MLKEM_N / 8; i++) {
                uint16_t t[8];
                for (int j = 0; j < 8; j++) {
                    uint32_t u = (uint32_t)a.vec[k].coeffs[8 * i + j];
                    u = ((u << 11) + MLKEM_Q / 2) / MLKEM_Q;
                    t[j] = (uint16_t)(u & 0x7FF);
                }
                rk[11 * i + 0]  = (uint8_t)(t[0] >> 0);
                rk[11 * i + 1]  = (uint8_t)((t[0] >> 8) | (t[1] << 3));
                rk[11 * i + 2]  = (uint8_t)((t[1] >> 5) | (t[2] << 6));
                rk[11 * i + 3]  = (uint8_t)(t[2] >> 2);
                rk[11 * i + 4]  = (uint8_t)((t[2] >> 10) | (t[3] << 1));
                rk[11 * i + 5]  = (uint8_t)((t[3] >> 7) | (t[4] << 4));
                rk[11 * i + 6]  = (uint8_t)((t[4] >> 4) | (t[5] << 7));
                rk[11 * i + 7]  = (uint8_t)(t[5] >> 1);
                rk[11 * i + 8]  = (uint8_t)((t[5] >> 9) | (t[6] << 2));
                rk[11 * i + 9]  = (uint8_t)((t[6] >> 6) | (t[7] << 5));
                rk[11 * i + 10] = (uint8_t)(t[7] >> 3);
            }
        }
    } else {
        for (int k = 0; k < K; k++) {
            uint8_t *rk = r + k * 320;
            for (int i = 0; i < MLKEM_N / 4; i++) {
                uint16_t t[4];
                for (int j = 0; j < 4; j++) {
                    uint32_t u = (uint32_t)a.vec[k].coeffs[4 * i + j];
                    u = ((u << 10) + MLKEM_Q / 2) / MLKEM_Q;
                    t[j] = (uint16_t)(u & 0x3FF);
                }
                rk[5 * i + 0] = (uint8_t)(t[0] >> 0);
                rk[5 * i + 1] = (uint8_t)((t[0] >> 8) | (t[1] << 2));
                rk[5 * i + 2] = (uint8_t)((t[1] >> 6) | (t[2] << 4));
                rk[5 * i + 3] = (uint8_t)((t[2] >> 4) | (t[3] << 6));
                rk[5 * i + 4] = (uint8_t)(t[3] >> 2);
            }
        }
    }
}

static void polyvec_decompress(MLPolyVec *r, const uint8_t *a, int K, int du) {
    if (du == 11) {
        for (int k = 0; k < K; k++) {
            const uint8_t *ak = a + k * 352;
            for (int i = 0; i < MLKEM_N / 8; i++) {
                uint16_t t[8];
                t[0] = (uint16_t)(((ak[11 * i + 0] >> 0) | ((uint16_t)ak[11 * i + 1] << 8)) & 0x7FF);
                t[1] = (uint16_t)(((ak[11 * i + 1] >> 3) | ((uint16_t)ak[11 * i + 2] << 5)) & 0x7FF);
                t[2] = (uint16_t)(((ak[11 * i + 2] >> 6) | ((uint16_t)ak[11 * i + 3] << 2) | ((uint16_t)ak[11 * i + 4] << 10)) & 0x7FF);
                t[3] = (uint16_t)(((ak[11 * i + 4] >> 1) | ((uint16_t)ak[11 * i + 5] << 7)) & 0x7FF);
                t[4] = (uint16_t)(((ak[11 * i + 5] >> 4) | ((uint16_t)ak[11 * i + 6] << 4)) & 0x7FF);
                t[5] = (uint16_t)(((ak[11 * i + 6] >> 7) | ((uint16_t)ak[11 * i + 7] << 1) | ((uint16_t)ak[11 * i + 8] << 9)) & 0x7FF);
                t[6] = (uint16_t)(((ak[11 * i + 8] >> 2) | ((uint16_t)ak[11 * i + 9] << 6)) & 0x7FF);
                t[7] = (uint16_t)(((ak[11 * i + 9] >> 5) | ((uint16_t)ak[11 * i + 10] << 3)) & 0x7FF);
                for (int j = 0; j < 8; j++) {
                    r->vec[k].coeffs[8 * i + j] = (int16_t)(((uint32_t)t[j] * MLKEM_Q + 1024) >> 11);
                }
            }
        }
    } else {
        for (int k = 0; k < K; k++) {
            const uint8_t *ak = a + k * 320;
            for (int i = 0; i < MLKEM_N / 4; i++) {
                uint16_t t[4];
                t[0] = (uint16_t)(((ak[5 * i + 0] >> 0) | ((uint16_t)ak[5 * i + 1] << 8)) & 0x3FF);
                t[1] = (uint16_t)(((ak[5 * i + 1] >> 2) | ((uint16_t)ak[5 * i + 2] << 6)) & 0x3FF);
                t[2] = (uint16_t)(((ak[5 * i + 2] >> 4) | ((uint16_t)ak[5 * i + 3] << 4)) & 0x3FF);
                t[3] = (uint16_t)(((ak[5 * i + 3] >> 6) | ((uint16_t)ak[5 * i + 4] << 2)) & 0x3FF);
                for (int j = 0; j < 4; j++) {
                    r->vec[k].coeffs[4 * i + j] = (int16_t)(((uint32_t)t[j] * MLKEM_Q + 512) >> 10);
                }
            }
        }
    }
}

static void poly_compress(uint8_t *r, const MLPoly *a_in, int dv) {
    MLPoly a = *a_in;
    poly_csubq(&a);
    if (dv == 5) {
        for (int i = 0; i < MLKEM_N / 8; i++) {
            uint8_t t[8];
            for (int j = 0; j < 8; j++) {
                uint32_t u = (((uint32_t)a.coeffs[8 * i + j] << 5) + MLKEM_Q / 2) / MLKEM_Q;
                t[j] = (uint8_t)(u & 0x1F);
            }
            r[5 * i + 0] = (uint8_t)((t[0] >> 0) | (t[1] << 5));
            r[5 * i + 1] = (uint8_t)((t[1] >> 3) | (t[2] << 2) | (t[3] << 7));
            r[5 * i + 2] = (uint8_t)((t[3] >> 1) | (t[4] << 4));
            r[5 * i + 3] = (uint8_t)((t[4] >> 4) | (t[5] << 1) | (t[6] << 6));
            r[5 * i + 4] = (uint8_t)((t[6] >> 2) | (t[7] << 3));
        }
    } else {
        for (int i = 0; i < MLKEM_N / 2; i++) {
            uint32_t u0 = (((uint32_t)a.coeffs[2 * i + 0] << 4) + MLKEM_Q / 2) / MLKEM_Q;
            uint32_t u1 = (((uint32_t)a.coeffs[2 * i + 1] << 4) + MLKEM_Q / 2) / MLKEM_Q;
            r[i] = (uint8_t)((u0 & 0xF) | ((u1 & 0xF) << 4));
        }
    }
}

static void poly_decompress(MLPoly *r, const uint8_t *a, int dv) {
    if (dv == 5) {
        for (int i = 0; i < MLKEM_N / 8; i++) {
            uint8_t t[8];
            t[0] = (uint8_t)(a[5 * i + 0] & 0x1F);
            t[1] = (uint8_t)(((a[5 * i + 0] >> 5) | (a[5 * i + 1] << 3)) & 0x1F);
            t[2] = (uint8_t)((a[5 * i + 1] >> 2) & 0x1F);
            t[3] = (uint8_t)(((a[5 * i + 1] >> 7) | (a[5 * i + 2] << 1)) & 0x1F);
            t[4] = (uint8_t)(((a[5 * i + 2] >> 4) | (a[5 * i + 3] << 4)) & 0x1F);
            t[5] = (uint8_t)((a[5 * i + 3] >> 1) & 0x1F);
            t[6] = (uint8_t)(((a[5 * i + 3] >> 6) | (a[5 * i + 4] << 2)) & 0x1F);
            t[7] = (uint8_t)((a[5 * i + 4] >> 3) & 0x1F);
            for (int j = 0; j < 8; j++) {
                r->coeffs[8 * i + j] = (int16_t)(((uint32_t)t[j] * MLKEM_Q + 16) >> 5);
            }
        }
    } else {
        for (int i = 0; i < MLKEM_N / 2; i++) {
            r->coeffs[2 * i + 0] = (int16_t)(((uint32_t)(a[i] & 0xF) * MLKEM_Q + 8) >> 4);
            r->coeffs[2 * i + 1] = (int16_t)(((uint32_t)(a[i] >> 4)  * MLKEM_Q + 8) >> 4);
        }
    }
}

static void polyvec_pointwise_acc(MLPoly *r, const MLPolyVec *a, const MLPolyVec *b, int K) {
    MLPoly t;
    poly_basemul_mont(r, &a->vec[0], &b->vec[0]);
    for (int i = 1; i < K; i++) {
        poly_basemul_mont(&t, &a->vec[i], &b->vec[i]);
        poly_add(r, r, &t);
    }
    poly_reduce(r);
}

static void indcpa_keypair(const MLKemParams *p, uint8_t *pk, uint8_t *sk, const uint8_t d[32]) {
    uint8_t buf[64], d_ext[33];
    memcpy(d_ext, d, 32);
    d_ext[32] = (uint8_t)p->k;
    vss_sha3_512(d_ext, 33, buf);
    const uint8_t *pub_seed = buf;
    const uint8_t *noise_seed = buf + 32;

    MLPolyVec a[MLKEM_MAX_K], s, e, pkpv;
    for (int i = 0; i < p->k; i++) {
        for (int j = 0; j < p->k; j++) {
            gen_matrix_elem(&a[i].vec[j], pub_seed, (uint8_t)i, (uint8_t)j);
        }
    }
    uint8_t nonce = 0;
    for (int i = 0; i < p->k; i++) { poly_getnoise(&s.vec[i], noise_seed, nonce++, p->eta1); poly_ntt(s.vec[i].coeffs); }
    for (int i = 0; i < p->k; i++) { poly_getnoise(&e.vec[i], noise_seed, nonce++, p->eta1); poly_ntt(e.vec[i].coeffs); }

    for (int i = 0; i < p->k; i++) {
        polyvec_pointwise_acc(&pkpv.vec[i], &a[i], &s, p->k);
        poly_tomont(&pkpv.vec[i]);
        poly_add(&pkpv.vec[i], &pkpv.vec[i], &e.vec[i]);
        poly_reduce(&pkpv.vec[i]);
    }
    for (int i = 0; i < p->k; i++) poly_tobytes(sk + i * 384, &s.vec[i]);
    for (int i = 0; i < p->k; i++) poly_tobytes(pk + i * 384, &pkpv.vec[i]);
    memcpy(pk + (size_t)p->k * 384, pub_seed, 32);

    vss_secure_zero(buf, sizeof(buf));
    vss_secure_zero(d_ext, sizeof(d_ext));
    vss_secure_zero(&s, sizeof(s));
    vss_secure_zero(&e, sizeof(e));
}

static bool indcpa_enc(const MLKemParams *p, uint8_t *ct, const uint8_t m[32],
                       const uint8_t *pk, const uint8_t coins[32], bool check_pk) {
    MLPolyVec pkpv, sp, ep, at[MLKEM_MAX_K], b;
    MLPoly v, k, epp;
    for (int i = 0; i < p->k; i++) {
        if (check_pk) {
            if (!poly_frombytes_checked(&pkpv.vec[i], pk + i * 384)) return false;
        } else {
            poly_frombytes(&pkpv.vec[i], pk + i * 384);
        }
    }
    const uint8_t *pub_seed = pk + (size_t)p->k * 384;
    poly_frommsg(&k, m);

    for (int i = 0; i < p->k; i++) {
        for (int j = 0; j < p->k; j++) {
            gen_matrix_elem(&at[i].vec[j], pub_seed, (uint8_t)j, (uint8_t)i);
        }
    }
    uint8_t nonce = 0;
    for (int i = 0; i < p->k; i++) { poly_getnoise(&sp.vec[i], coins, nonce++, p->eta1); poly_ntt(sp.vec[i].coeffs); }
    for (int i = 0; i < p->k; i++) { poly_getnoise(&ep.vec[i], coins, nonce++, p->eta2); }
    poly_getnoise(&epp, coins, nonce++, p->eta2);

    for (int i = 0; i < p->k; i++) {
        polyvec_pointwise_acc(&b.vec[i], &at[i], &sp, p->k);
        poly_invntt(b.vec[i].coeffs);
        poly_add(&b.vec[i], &b.vec[i], &ep.vec[i]);
        poly_reduce(&b.vec[i]);
    }
    polyvec_pointwise_acc(&v, &pkpv, &sp, p->k);
    poly_invntt(v.coeffs);
    poly_add(&v, &v, &epp);
    poly_add(&v, &v, &k);
    poly_reduce(&v);

    size_t u_bytes = (size_t)p->k * (size_t)p->du * 32;
    polyvec_compress(ct, &b, p->k, p->du);
    poly_compress(ct + u_bytes, &v, p->dv);

    vss_secure_zero(&sp, sizeof(sp));
    vss_secure_zero(&ep, sizeof(ep));
    vss_secure_zero(&epp, sizeof(epp));
    vss_secure_zero(&k, sizeof(k));
    return true;
}

static void indcpa_dec(const MLKemParams *p, uint8_t m[32], const uint8_t *ct, const uint8_t *sk) {
    MLPolyVec b, skpv;
    MLPoly v, mp;
    size_t u_bytes = (size_t)p->k * (size_t)p->du * 32;
    polyvec_decompress(&b, ct, p->k, p->du);
    poly_decompress(&v, ct + u_bytes, p->dv);
    for (int i = 0; i < p->k; i++) {
        poly_frombytes(&skpv.vec[i], sk + i * 384);
        poly_ntt(b.vec[i].coeffs);
    }
    polyvec_pointwise_acc(&mp, &skpv, &b, p->k);
    poly_invntt(mp.coeffs);
    poly_sub(&mp, &v, &mp);
    poly_reduce(&mp);
    poly_tomsg(m, &mp);

    vss_secure_zero(&skpv, sizeof(skpv));
    vss_secure_zero(&mp, sizeof(mp));
}

bool vss_mlkem_keygen_derand(int level, uint8_t *pk, uint8_t *sk,
                             const uint8_t d[32], const uint8_t z[32]) {
    MLKemParams p;
    if (!pk || !sk || !d || !z || !mlkem_get_params(level, &p)) return false;
    size_t pke_sk_bytes = (size_t)p.k * 384;
    indcpa_keypair(&p, pk, sk, d);
    memcpy(sk + pke_sk_bytes, pk, p.pk_bytes);
    vss_sha3_256(pk, p.pk_bytes, sk + pke_sk_bytes + p.pk_bytes);
    memcpy(sk + pke_sk_bytes + p.pk_bytes + 32, z, 32);
    return true;
}

bool vss_mlkem_keygen(int level, uint8_t *pk, uint8_t *sk) {
    uint8_t d[32], z[32];
    if (!vss_csprng(d, 32) || !vss_csprng(z, 32)) {
        vss_secure_zero(d, sizeof(d));
        vss_secure_zero(z, sizeof(z));
        return false;
    }
    bool ok = vss_mlkem_keygen_derand(level, pk, sk, d, z);
    vss_secure_zero(d, sizeof(d));
    vss_secure_zero(z, sizeof(z));
    return ok;
}

bool vss_mlkem_encaps_derand(int level, uint8_t *ct, uint8_t ss[32],
                             const uint8_t *pk, const uint8_t m[32]) {
    MLKemParams p;
    if (!ct || !ss || !pk || !m || !mlkem_get_params(level, &p)) return false;
    uint8_t buf[64], kr[64];
    memcpy(buf, m, 32);
    vss_sha3_256(pk, p.pk_bytes, buf + 32);
    vss_sha3_512(buf, 64, kr);
    if (!indcpa_enc(&p, ct, m, pk, kr + 32, true)) {
        vss_secure_zero(buf, sizeof(buf));
        vss_secure_zero(kr, sizeof(kr));
        return false;
    }
    memcpy(ss, kr, 32);
    vss_secure_zero(buf, sizeof(buf));
    vss_secure_zero(kr, sizeof(kr));
    return true;
}

bool vss_mlkem_encaps(int level, uint8_t *ct, uint8_t ss[32], const uint8_t *pk) {
    uint8_t m[32];
    if (!vss_csprng(m, 32)) return false;
    bool ok = vss_mlkem_encaps_derand(level, ct, ss, pk, m);
    vss_secure_zero(m, sizeof(m));
    return ok;
}

bool vss_mlkem_decaps(int level, uint8_t ss[32], const uint8_t *ct, const uint8_t *sk) {
    MLKemParams p;
    if (!ss || !ct || !sk || !mlkem_get_params(level, &p)) return false;
    size_t pke_sk_bytes = (size_t)p.k * 384;
    const uint8_t *pk = sk + pke_sk_bytes;
    const uint8_t *h_pk = sk + pke_sk_bytes + p.pk_bytes;
    const uint8_t *z = sk + pke_sk_bytes + p.pk_bytes + 32;

    /* FIPS 203 §7.3 decapsulation key hash check: H(ek) == h */
    uint8_t h_calc[32];
    vss_sha3_256(pk, p.pk_bytes, h_calc);
    if (!vss_ct_memeq(h_calc, h_pk, 32)) {
        vss_secure_zero(h_calc, sizeof(h_calc));
        return false;
    }

    uint8_t m_prime[32], buf[64], kr[64], ct_cmp[VSS_MLKEM1024_CT_BYTES];
    indcpa_dec(&p, m_prime, ct, sk);
    memcpy(buf, m_prime, 32);
    memcpy(buf + 32, h_pk, 32);
    vss_sha3_512(buf, 64, kr);
    if (!indcpa_enc(&p, ct_cmp, m_prime, pk, kr + 32, false)) {
        vss_secure_zero(m_prime, sizeof(m_prime));
        vss_secure_zero(buf, sizeof(buf));
        vss_secure_zero(kr, sizeof(kr));
        return false;
    }

    uint8_t z_ct[32 + VSS_MLKEM1024_CT_BYTES], j_out[32];
    memcpy(z_ct, z, 32);
    memcpy(z_ct + 32, ct, p.ct_bytes);
    vss_shake256(z_ct, 32 + p.ct_bytes, j_out, 32);

    bool fail = !vss_ct_memeq(ct, ct_cmp, p.ct_bytes);
    uint8_t mask = fail ? 0xFF : 0x00;
    for (int i = 0; i < 32; i++) {
        ss[i] = (uint8_t)((kr[i] & ~mask) | (j_out[i] & mask));
    }

    vss_secure_zero(h_calc, sizeof(h_calc));
    vss_secure_zero(m_prime, sizeof(m_prime));
    vss_secure_zero(buf, sizeof(buf));
    vss_secure_zero(kr, sizeof(kr));
    vss_secure_zero(ct_cmp, sizeof(ct_cmp));
    vss_secure_zero(z_ct, sizeof(z_ct));
    vss_secure_zero(j_out, sizeof(j_out));
    return true;
}

bool vss_mlkem768_keygen(uint8_t pk[VSS_MLKEM768_PK_BYTES],
                         uint8_t sk[VSS_MLKEM768_SK_BYTES]) {
    return vss_mlkem_keygen(768, pk, sk);
}

bool vss_mlkem768_encaps(uint8_t ct[VSS_MLKEM768_CT_BYTES],
                         uint8_t ss[VSS_MLKEM768_SS_BYTES],
                         const uint8_t pk[VSS_MLKEM768_PK_BYTES]) {
    return vss_mlkem_encaps(768, ct, ss, pk);
}

bool vss_mlkem768_decaps(uint8_t ss[VSS_MLKEM768_SS_BYTES],
                         const uint8_t ct[VSS_MLKEM768_CT_BYTES],
                         const uint8_t sk[VSS_MLKEM768_SK_BYTES]) {
    return vss_mlkem_decaps(768, ss, ct, sk);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 4. Stateless Hash-Based PQ Signatures (FORS + WOTS+ Hypertree / SHAKE256)
 * ═══════════════════════════════════════════════════════════════════════════ */

#define PQS_N      VSS_PQSIG_N /* 16 */
#define PQS_D      4
#define PQS_HPRIME 4
#define PQS_WOTS_L 35
#define PQS_FORS_K 12
#define PQS_FORS_A 4

typedef struct {
    uint8_t layer;
    uint32_t tree;
    uint8_t type;
    uint32_t kp;
    uint32_t chain;
    uint32_t step;
} PqsAdrs;

static void pqs_prf(uint8_t out[PQS_N], const uint8_t pk_seed[32],
                    const uint8_t sk_seed[16], const PqsAdrs *adrs) {
    uint8_t in[32 + 16 + sizeof(PqsAdrs)];
    memcpy(in, pk_seed, 32);
    memcpy(in + 32, sk_seed, 16);
    memcpy(in + 48, adrs, sizeof(PqsAdrs));
    vss_shake256(in, sizeof(in), out, PQS_N);
}

static void pqs_f(uint8_t out[PQS_N], const uint8_t pk_seed[32],
                  const PqsAdrs *adrs, const uint8_t in_n[PQS_N]) {
    uint8_t buf[32 + sizeof(PqsAdrs) + PQS_N];
    memcpy(buf, pk_seed, 32);
    memcpy(buf + 32, adrs, sizeof(PqsAdrs));
    memcpy(buf + 32 + sizeof(PqsAdrs), in_n, PQS_N);
    vss_shake256(buf, sizeof(buf), out, PQS_N);
}

static void pqs_h(uint8_t out[PQS_N], const uint8_t pk_seed[32],
                  const PqsAdrs *adrs, const uint8_t left[PQS_N], const uint8_t right[PQS_N]) {
    uint8_t buf[32 + sizeof(PqsAdrs) + 2 * PQS_N];
    memcpy(buf, pk_seed, 32);
    memcpy(buf + 32, adrs, sizeof(PqsAdrs));
    memcpy(buf + 32 + sizeof(PqsAdrs), left, PQS_N);
    memcpy(buf + 32 + sizeof(PqsAdrs) + PQS_N, right, PQS_N);
    vss_shake256(buf, sizeof(buf), out, PQS_N);
}

static void pqs_th(uint8_t out[PQS_N], const uint8_t pk_seed[32],
                   const PqsAdrs *adrs, const uint8_t *in_many, size_t count) {
    uint8_t buf[32 + sizeof(PqsAdrs) + PQS_WOTS_L * PQS_N];
    memcpy(buf, pk_seed, 32);
    memcpy(buf + 32, adrs, sizeof(PqsAdrs));
    memcpy(buf + 32 + sizeof(PqsAdrs), in_many, count * PQS_N);
    vss_shake256(buf, 32 + sizeof(PqsAdrs) + count * PQS_N, out, PQS_N);
}

static void wots_chain(uint8_t out[PQS_N], const uint8_t in[PQS_N],
                       unsigned int start, unsigned int steps,
                       const uint8_t pk_seed[32], PqsAdrs *adrs) {
    memcpy(out, in, PQS_N);
    for (unsigned int i = start; i < start + steps; i++) {
        adrs->step = i;
        pqs_f(out, pk_seed, adrs, out);
    }
}

static void wots_lengths(const uint8_t msg[PQS_N], unsigned int lens[PQS_WOTS_L]) {
    unsigned int csum = 0;
    for (int i = 0; i < PQS_N; i++) {
        lens[2 * i]     = (msg[i] >> 4) & 0xF;
        lens[2 * i + 1] = msg[i] & 0xF;
    }
    for (int i = 0; i < 32; i++) csum += 15 - lens[i];
    lens[32] = (csum >> 8) & 0xF;
    lens[33] = (csum >> 4) & 0xF;
    lens[34] = csum & 0xF;
}

static void wots_pk_gen(uint8_t pk_out[PQS_N], const uint8_t sk_seed[16],
                        const uint8_t pk_seed[32], uint8_t layer, uint32_t tree, uint32_t kp) {
    uint8_t tmp[PQS_WOTS_L * PQS_N];
    PqsAdrs adrs;
    memset(&adrs, 0, sizeof(adrs));
    adrs.layer = layer; adrs.tree = tree; adrs.type = 0; adrs.kp = kp;
    for (uint32_t i = 0; i < PQS_WOTS_L; i++) {
        uint8_t sk_i[PQS_N];
        adrs.chain = i; adrs.step = 0;
        pqs_prf(sk_i, pk_seed, sk_seed, &adrs);
        wots_chain(tmp + i * PQS_N, sk_i, 0, 15, pk_seed, &adrs);
    }
    adrs.type = 1; adrs.chain = 0; adrs.step = 0;
    pqs_th(pk_out, pk_seed, &adrs, tmp, PQS_WOTS_L);
}

static void wots_sign(uint8_t sig_out[PQS_WOTS_L * PQS_N], const uint8_t msg[PQS_N],
                      const uint8_t sk_seed[16], const uint8_t pk_seed[32],
                      uint8_t layer, uint32_t tree, uint32_t kp) {
    unsigned int lens[PQS_WOTS_L];
    wots_lengths(msg, lens);
    PqsAdrs adrs;
    memset(&adrs, 0, sizeof(adrs));
    adrs.layer = layer; adrs.tree = tree; adrs.type = 0; adrs.kp = kp;
    for (uint32_t i = 0; i < PQS_WOTS_L; i++) {
        uint8_t sk_i[PQS_N];
        adrs.chain = i; adrs.step = 0;
        pqs_prf(sk_i, pk_seed, sk_seed, &adrs);
        wots_chain(sig_out + i * PQS_N, sk_i, 0, lens[i], pk_seed, &adrs);
    }
}

static void wots_pk_from_sig(uint8_t pk_out[PQS_N], const uint8_t sig[PQS_WOTS_L * PQS_N],
                             const uint8_t msg[PQS_N], const uint8_t pk_seed[32],
                             uint8_t layer, uint32_t tree, uint32_t kp) {
    unsigned int lens[PQS_WOTS_L];
    wots_lengths(msg, lens);
    uint8_t tmp[PQS_WOTS_L * PQS_N];
    PqsAdrs adrs;
    memset(&adrs, 0, sizeof(adrs));
    adrs.layer = layer; adrs.tree = tree; adrs.type = 0; adrs.kp = kp;
    for (uint32_t i = 0; i < PQS_WOTS_L; i++) {
        adrs.chain = i;
        wots_chain(tmp + i * PQS_N, sig + i * PQS_N, lens[i], 15 - lens[i], pk_seed, &adrs);
    }
    adrs.type = 1; adrs.chain = 0; adrs.step = 0;
    pqs_th(pk_out, pk_seed, &adrs, tmp, PQS_WOTS_L);
}

static void xmms_subtree(uint8_t root_out[PQS_N], uint8_t auth_out[PQS_HPRIME * PQS_N],
                         uint32_t target_leaf, const uint8_t sk_seed[16],
                         const uint8_t pk_seed[32], uint8_t layer, uint32_t tree) {
    uint8_t nodes[16][PQS_N];
    for (uint32_t i = 0; i < 16; i++) {
        wots_pk_gen(nodes[i], sk_seed, pk_seed, layer, tree, i);
    }
    PqsAdrs adrs;
    memset(&adrs, 0, sizeof(adrs));
    adrs.layer = layer; adrs.tree = tree; adrs.type = 2;
    uint32_t idx = target_leaf;
    unsigned int width = 16;
    for (unsigned int h = 0; h < PQS_HPRIME; h++) {
        if (auth_out) {
            memcpy(auth_out + h * PQS_N, nodes[idx ^ 1], PQS_N);
        }
        adrs.chain = h;
        for (unsigned int i = 0; i < width / 2; i++) {
            adrs.step = i;
            pqs_h(nodes[i], pk_seed, &adrs, nodes[2 * i], nodes[2 * i + 1]);
        }
        idx >>= 1;
        width >>= 1;
    }
    memcpy(root_out, nodes[0], PQS_N);
}

static void xmms_root_from_auth(uint8_t root_out[PQS_N], const uint8_t leaf[PQS_N],
                                const uint8_t auth[PQS_HPRIME * PQS_N], uint32_t leaf_idx,
                                const uint8_t pk_seed[32], uint8_t layer, uint32_t tree) {
    uint8_t cur[PQS_N];
    memcpy(cur, leaf, PQS_N);
    PqsAdrs adrs;
    memset(&adrs, 0, sizeof(adrs));
    adrs.layer = layer; adrs.tree = tree; adrs.type = 2;
    uint32_t idx = leaf_idx;
    for (unsigned int h = 0; h < PQS_HPRIME; h++) {
        adrs.chain = h;
        adrs.step = idx >> 1;
        if ((idx & 1) == 0) pqs_h(cur, pk_seed, &adrs, cur, auth + h * PQS_N);
        else                pqs_h(cur, pk_seed, &adrs, auth + h * PQS_N, cur);
        idx >>= 1;
    }
    memcpy(root_out, cur, PQS_N);
}

bool vss_pqsig_keygen(uint8_t pk[VSS_PQSIG_PK_BYTES],
                      uint8_t sk[VSS_PQSIG_SK_BYTES]) {
    if (!vss_csprng(sk, 64)) return false;
    const uint8_t *sk_seed = sk;
    const uint8_t *pk_seed = sk + 32;
    uint8_t root[PQS_N];
    xmms_subtree(root, NULL, 0, sk_seed, pk_seed, PQS_D - 1, 0);
    memcpy(pk, pk_seed, 32);
    memcpy(pk + 32, root, PQS_N);
    memset(pk + 48, 0, 16);
    return true;
}

static void pqs_hash_msg(const uint8_t R[32], const uint8_t pk[VSS_PQSIG_PK_BYTES],
                         const uint8_t *msg, size_t msg_len,
                         unsigned int fors_idx[PQS_FORS_K], uint32_t *tree_idx, uint32_t *leaf_idx) {
    uint8_t *buf = (uint8_t *)malloc(32 + VSS_PQSIG_PK_BYTES + msg_len);
    if (!buf) return;
    memcpy(buf, R, 32);
    memcpy(buf + 32, pk, VSS_PQSIG_PK_BYTES);
    if (msg_len > 0) memcpy(buf + 32 + VSS_PQSIG_PK_BYTES, msg, msg_len);
    uint8_t digest[16];
    vss_shake256(buf, 32 + VSS_PQSIG_PK_BYTES + msg_len, digest, sizeof(digest));
    free(buf);
    for (int i = 0; i < PQS_FORS_K; i++) {
        fors_idx[i] = (i % 2 == 0) ? ((digest[i / 2] >> 4) & 0xF) : (digest[i / 2] & 0xF);
    }
    *tree_idx = (((uint32_t)digest[6] << 4) | (digest[7] >> 4)) & 0xFFF;
    *leaf_idx = digest[7] & 0xF;
}

bool vss_pqsig_sign(uint8_t sig[VSS_PQSIG_SIG_BYTES],
                    const uint8_t *msg, size_t msg_len,
                    const uint8_t sk[VSS_PQSIG_SK_BYTES]) {
    const uint8_t *sk_seed = sk;
    const uint8_t *sk_prf  = sk + 16;
    const uint8_t *pk_seed = sk + 32;

    uint8_t pk[VSS_PQSIG_PK_BYTES];
    uint8_t root[PQS_N];
    xmms_subtree(root, NULL, 0, sk_seed, pk_seed, PQS_D - 1, 0);
    memcpy(pk, pk_seed, 32);
    memcpy(pk + 32, root, PQS_N);
    memset(pk + 48, 0, 16);

    uint8_t opt_rand[16];
    if (!vss_csprng(opt_rand, 16)) return false;
    uint8_t *rbuf = (uint8_t *)malloc(32 + msg_len);
    if (!rbuf) return false;
    memcpy(rbuf, sk_prf, 16);
    memcpy(rbuf + 16, opt_rand, 16);
    if (msg_len > 0) memcpy(rbuf + 32, msg, msg_len);
    uint8_t R[32];
    vss_shake256(rbuf, 32 + msg_len, R, 32);
    free(rbuf);

    unsigned int fors_idx[PQS_FORS_K];
    uint32_t tree_idx = 0, leaf_idx = 0;
    pqs_hash_msg(R, pk, msg, msg_len, fors_idx, &tree_idx, &leaf_idx);

    size_t off = 0;
    memcpy(sig + off, R, 32); off += 32;

    /* FORS */
    uint8_t fors_roots[PQS_FORS_K * PQS_N];
    PqsAdrs fadrs;
    memset(&fadrs, 0, sizeof(fadrs));
    fadrs.type = 3; fadrs.kp = tree_idx;
    for (int t = 0; t < PQS_FORS_K; t++) {
        uint8_t leaves[16][PQS_N];
        fadrs.chain = (uint32_t)t;
        for (uint32_t l = 0; l < 16; l++) {
            fadrs.step = l;
            pqs_prf(leaves[l], pk_seed, sk_seed, &fadrs);
        }
        memcpy(sig + off, leaves[fors_idx[t]], PQS_N); off += PQS_N;
        for (uint32_t l = 0; l < 16; l++) {
            fadrs.step = l;
            pqs_f(leaves[l], pk_seed, &fadrs, leaves[l]);
        }
        uint32_t idx = fors_idx[t];
        unsigned int w = 16;
        fadrs.type = 4;
        for (unsigned int h = 0; h < PQS_FORS_A; h++) {
            memcpy(sig + off, leaves[idx ^ 1], PQS_N); off += PQS_N;
            fadrs.step = h;
            for (unsigned int i = 0; i < w / 2; i++) {
                pqs_h(leaves[i], pk_seed, &fadrs, leaves[2 * i], leaves[2 * i + 1]);
            }
            idx >>= 1;
            w >>= 1;
        }
        fadrs.type = 3;
        memcpy(fors_roots + t * PQS_N, leaves[0], PQS_N);
    }
    uint8_t cur_root[PQS_N];
    fadrs.type = 5; fadrs.chain = 0; fadrs.step = 0;
    pqs_th(cur_root, pk_seed, &fadrs, fors_roots, PQS_FORS_K);

    /* Hypertree D=4 layers */
    uint32_t cur_tree = tree_idx;
    uint32_t cur_leaf = leaf_idx;
    for (uint8_t d = 0; d < PQS_D; d++) {
        wots_sign(sig + off, cur_root, sk_seed, pk_seed, d, cur_tree, cur_leaf);
        off += PQS_WOTS_L * PQS_N;
        xmms_subtree(cur_root, sig + off, cur_leaf, sk_seed, pk_seed, d, cur_tree);
        off += PQS_HPRIME * PQS_N;
        cur_leaf = cur_tree & 0xF;
        cur_tree >>= 4;
    }
    return true;
}

bool vss_pqsig_verify(const uint8_t sig[VSS_PQSIG_SIG_BYTES],
                      const uint8_t *msg, size_t msg_len,
                      const uint8_t pk[VSS_PQSIG_PK_BYTES]) {
    const uint8_t *pk_seed = pk;
    const uint8_t *expected_root = pk + 32;
    const uint8_t *R = sig;

    unsigned int fors_idx[PQS_FORS_K];
    uint32_t tree_idx = 0, leaf_idx = 0;
    pqs_hash_msg(R, pk, msg, msg_len, fors_idx, &tree_idx, &leaf_idx);

    size_t off = 32;
    uint8_t fors_roots[PQS_FORS_K * PQS_N];
    PqsAdrs fadrs;
    memset(&fadrs, 0, sizeof(fadrs));
    fadrs.kp = tree_idx;
    for (int t = 0; t < PQS_FORS_K; t++) {
        uint8_t cur[PQS_N];
        fadrs.type = 3; fadrs.chain = (uint32_t)t; fadrs.step = fors_idx[t];
        pqs_f(cur, pk_seed, &fadrs, sig + off); off += PQS_N;
        uint32_t idx = fors_idx[t];
        fadrs.type = 4;
        for (unsigned int h = 0; h < PQS_FORS_A; h++) {
            fadrs.step = h;
            if ((idx & 1) == 0) pqs_h(cur, pk_seed, &fadrs, cur, sig + off);
            else                pqs_h(cur, pk_seed, &fadrs, sig + off, cur);
            off += PQS_N;
            idx >>= 1;
        }
        memcpy(fors_roots + t * PQS_N, cur, PQS_N);
    }
    uint8_t cur_root[PQS_N];
    fadrs.type = 5; fadrs.chain = 0; fadrs.step = 0;
    pqs_th(cur_root, pk_seed, &fadrs, fors_roots, PQS_FORS_K);

    uint32_t cur_tree = tree_idx;
    uint32_t cur_leaf = leaf_idx;
    for (uint8_t d = 0; d < PQS_D; d++) {
        uint8_t wpk[PQS_N];
        wots_pk_from_sig(wpk, sig + off, cur_root, pk_seed, d, cur_tree, cur_leaf);
        off += PQS_WOTS_L * PQS_N;
        xmms_root_from_auth(cur_root, wpk, sig + off, cur_leaf, pk_seed, d, cur_tree);
        off += PQS_HPRIME * PQS_N;
        cur_leaf = cur_tree & 0xF;
        cur_tree >>= 4;
    }
    return vss_ct_memeq(cur_root, expected_root, PQS_N);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 5. Quantum-Resistant AEAD (SHAKE256-CTR + HMAC-SHA3-256)
 * ═══════════════════════════════════════════════════════════════════════════ */

static void derive_mac_key(const uint8_t key[32], uint8_t mac_key[32]) {
    uint8_t buf[14 + 32];
    memcpy(buf, "VSS-PQAEAD-MAC", 14);
    memcpy(buf + 14, key, 32);
    vss_sha3_256(buf, sizeof(buf), mac_key);
}

static void pqaead_keystream(const uint8_t key[32], const uint8_t nonce[24],
                             uint8_t *ks, size_t len) {
    uint8_t buf[14 + 32 + 24];
    memcpy(buf, "VSS-PQAEAD-ENC", 14);
    memcpy(buf + 14, key, 32);
    memcpy(buf + 46, nonce, 24);
    vss_shake256(buf, sizeof(buf), ks, len);
}

static void pqaead_mac(const uint8_t mac_key[32], const uint8_t nonce[24],
                       const uint8_t *aad, size_t aad_len,
                       const uint8_t *ct, size_t ct_len, uint8_t tag[32]) {
    size_t total = 24 + 8 + aad_len + 8 + ct_len;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return;
    size_t off = 0;
    memcpy(buf + off, nonce, 24); off += 24;
    store64_le(buf + off, (uint64_t)aad_len); off += 8;
    if (aad_len > 0) { memcpy(buf + off, aad, aad_len); off += aad_len; }
    store64_le(buf + off, (uint64_t)ct_len); off += 8;
    if (ct_len > 0) { memcpy(buf + off, ct, ct_len); off += ct_len; }
    vss_hmac_sha3_256(mac_key, 32, buf, total, tag);
    free(buf);
}

bool vss_pqaead_encrypt(const uint8_t key[VSS_PQAEAD_KEY_BYTES],
                        const uint8_t nonce[VSS_PQAEAD_NONCE_BYTES],
                        const uint8_t *pt, size_t pt_len,
                        const uint8_t *aad, size_t aad_len,
                        uint8_t *ct, uint8_t tag[VSS_PQAEAD_TAG_BYTES]) {
    uint8_t *ks = pt_len ? (uint8_t *)malloc(pt_len) : NULL;
    if (pt_len && !ks) return false;
    if (pt_len) {
        pqaead_keystream(key, nonce, ks, pt_len);
        for (size_t i = 0; i < pt_len; i++) ct[i] = (uint8_t)(pt[i] ^ ks[i]);
        free(ks);
    }
    uint8_t mac_key[32];
    derive_mac_key(key, mac_key);
    pqaead_mac(mac_key, nonce, aad, aad_len, ct, pt_len, tag);
    return true;
}

bool vss_pqaead_decrypt(const uint8_t key[VSS_PQAEAD_KEY_BYTES],
                        const uint8_t nonce[VSS_PQAEAD_NONCE_BYTES],
                        const uint8_t *ct, size_t ct_len,
                        const uint8_t *aad, size_t aad_len,
                        const uint8_t tag[VSS_PQAEAD_TAG_BYTES],
                        uint8_t *pt) {
    uint8_t mac_key[32], expected[32];
    derive_mac_key(key, mac_key);
    pqaead_mac(mac_key, nonce, aad, aad_len, ct, ct_len, expected);
    if (!vss_ct_memeq(expected, tag, 32)) return false;

    if (ct_len > 0) {
        uint8_t *ks = (uint8_t *)malloc(ct_len);
        if (!ks) return false;
        pqaead_keystream(key, nonce, ks, ct_len);
        for (size_t i = 0; i < ct_len; i++) pt[i] = (uint8_t)(ct[i] ^ ks[i]);
        vss_secure_zero(ks, ct_len);
        free(ks);
    }
    vss_secure_zero(mac_key, sizeof(mac_key));
    vss_secure_zero(expected, sizeof(expected));
    return true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 6. RFC 7748 X25519 & Hybrid X25519 + ML-KEM-768 Key Establishment
 * ═══════════════════════════════════════════════════════════════════════════ */

typedef int64_t fe25519[16];

static void fe_copy(fe25519 o, const fe25519 a) {
    for (int i = 0; i < 16; i++) o[i] = a[i];
}

static void fe_cswap(fe25519 p, fe25519 q, int b) {
    int64_t t, c = ~(b - 1);
    for (int i = 0; i < 16; i++) {
        t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void fe_car(fe25519 o) {
    int64_t c;
    for (int i = 0; i < 16; i++) {
        o[i] += (1LL << 16);
        c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= (int64_t)((uint64_t)c << 16);
    }
}

static void fe_add(fe25519 o, const fe25519 a, const fe25519 b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] + b[i];
}

static void fe_sub(fe25519 o, const fe25519 a, const fe25519 b) {
    for (int i = 0; i < 16; i++) o[i] = a[i] - b[i];
}

static void fe_mul(fe25519 o, const fe25519 a, const fe25519 b) {
    int64_t t[31];
    for (int i = 0; i < 31; i++) t[i] = 0;
    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    }
    for (int i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; i++) o[i] = t[i];
    fe_car(o);
    fe_car(o);
}

static void fe_inv(fe25519 o, const fe25519 i_in) {
    fe25519 c;
    fe_copy(c, i_in);
    for (int a = 253; a >= 0; a--) {
        fe_mul(c, c, c);
        if (a != 2 && a != 4) fe_mul(c, c, i_in);
    }
    fe_copy(o, c);
}

static void fe_unpack(fe25519 o, const uint8_t n[32]) {
    for (int i = 0; i < 16; i++) {
        o[i] = (int64_t)n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    }
    o[15] &= 0x7FFF;
}

static void fe_pack(uint8_t o[32], const fe25519 n) {
    fe25519 m, t;
    fe_copy(t, n);
    fe_car(t);
    fe_car(t);
    fe_car(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xFFED;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xFFFF - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        int b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xFFFF;
        fe_cswap(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)(t[i] & 0xFF);
        o[2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
}

static void x25519_scalarmult(uint8_t q[32], const uint8_t n_in[32], const uint8_t p_in[32]) {
    uint8_t z[32];
    memcpy(z, n_in, 32);
    z[0] &= 248;
    z[31] = (uint8_t)((z[31] & 127) | 64);

    fe25519 x, a, b, c, d, e, f;
    static const fe25519 c121665 = { 0xDB41, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    fe_unpack(x, p_in);
    for (int i = 0; i < 16; i++) {
        a[i] = b[i] = c[i] = d[i] = 0;
    }
    a[0] = d[0] = 1;
    fe_copy(b, x);

    for (int i = 254; i >= 0; i--) {
        int r = (z[i >> 3] >> (i & 7)) & 1;
        fe_cswap(a, b, r);
        fe_cswap(c, d, r);
        fe_add(e, a, c);
        fe_sub(a, a, c);
        fe_add(c, b, d);
        fe_sub(b, b, d);
        fe_mul(d, e, e);
        fe_mul(f, a, a);
        fe_mul(a, c, a);
        fe_mul(c, b, e);
        fe_add(e, a, c);
        fe_sub(a, a, c);
        fe_mul(b, a, a);
        fe_sub(c, d, f);
        fe_mul(a, c, c121665);
        fe_add(a, a, d);
        fe_mul(c, c, a);
        fe_mul(a, d, f);
        fe_mul(d, b, x);
        fe_mul(b, e, e);
        fe_cswap(a, b, r);
        fe_cswap(c, d, r);
    }
    fe_inv(c, c);
    fe_mul(a, a, c);
    fe_pack(q, a);
    vss_secure_zero(z, sizeof(z));
}

void vss_x25519_public(uint8_t pk[32], const uint8_t sk[32]) {
    static const uint8_t basepoint[32] = { 9 };
    x25519_scalarmult(pk, sk, basepoint);
}

bool vss_x25519_keygen(uint8_t pk[32], uint8_t sk[32]) {
    if (!pk || !sk || !vss_csprng(sk, 32)) return false;
    vss_x25519_public(pk, sk);
    return true;
}

bool vss_x25519_shared_secret(uint8_t ss[32], const uint8_t sk[32], const uint8_t pk[32]) {
    if (!ss || !sk || !pk) return false;
    x25519_scalarmult(ss, sk, pk);
    /* RFC 7748 §6.1: reject all-zero shared secret (low-order point check) */
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= ss[i];
    if (acc == 0) {
        vss_secure_zero(ss, 32);
        return false;
    }
    return true;
}

/* Hybrid X25519 + ML-KEM-768:
 * Combiner: HKDF-SHA-256(salt = "VSS-HYBRID-X25519-MLKEM768-v1",
 *                        ikm  = ss_pq || ss_x25519,
 *                        info = ct_pq || ct_x25519_eph || pk_pq || pk_x25519)
 * Binds both shared secrets, ciphertext, and full public key transcript. */
static bool hybrid_combine(uint8_t out_ss[32],
                           const uint8_t ss_pq[32], const uint8_t ss_cl[32],
                           const uint8_t ct[VSS_HYBRID_CT_BYTES],
                           const uint8_t pk[VSS_HYBRID_PK_BYTES]) {
    static const uint8_t domain[] = "VSS-HYBRID-X25519-MLKEM768-v1";
    uint8_t ikm[64];
    memcpy(ikm, ss_pq, 32);
    memcpy(ikm + 32, ss_cl, 32);

    uint8_t info[VSS_HYBRID_CT_BYTES + VSS_HYBRID_PK_BYTES];
    memcpy(info, ct, VSS_HYBRID_CT_BYTES);
    memcpy(info + VSS_HYBRID_CT_BYTES, pk, VSS_HYBRID_PK_BYTES);

    bool ok = vss_hkdf_sha256(domain, sizeof(domain) - 1,
                              ikm, sizeof(ikm),
                              info, sizeof(info),
                              out_ss, 32);
    vss_secure_zero(ikm, sizeof(ikm));
    return ok;
}

bool vss_hybrid_kem_keygen(uint8_t pk[VSS_HYBRID_PK_BYTES],
                           uint8_t sk[VSS_HYBRID_SK_BYTES]) {
    if (!pk || !sk) return false;
    if (!vss_mlkem768_keygen(pk, sk)) return false;
    if (!vss_x25519_keygen(pk + VSS_MLKEM768_PK_BYTES, sk + VSS_MLKEM768_SK_BYTES)) {
        vss_secure_zero(sk, VSS_HYBRID_SK_BYTES);
        return false;
    }
    memcpy(sk + VSS_MLKEM768_SK_BYTES + 32, pk + VSS_MLKEM768_PK_BYTES, 32);
    return true;
}

bool vss_hybrid_kem_encaps(uint8_t ct[VSS_HYBRID_CT_BYTES],
                           uint8_t ss[VSS_HYBRID_SS_BYTES],
                           const uint8_t pk[VSS_HYBRID_PK_BYTES]) {
    if (!ct || !ss || !pk) return false;
    uint8_t ss_pq[32], ss_cl[32], eph_sk[32];
    if (!vss_mlkem768_encaps(ct, ss_pq, pk)) return false;
    if (!vss_x25519_keygen(ct + VSS_MLKEM768_CT_BYTES, eph_sk) ||
        !vss_x25519_shared_secret(ss_cl, eph_sk, pk + VSS_MLKEM768_PK_BYTES)) {
        vss_secure_zero(ss_pq, 32);
        vss_secure_zero(eph_sk, 32);
        vss_secure_zero(ss_cl, 32);
        return false;
    }
    bool ok = hybrid_combine(ss, ss_pq, ss_cl, ct, pk);
    vss_secure_zero(ss_pq, 32);
    vss_secure_zero(ss_cl, 32);
    vss_secure_zero(eph_sk, 32);
    return ok;
}

bool vss_hybrid_kem_decaps(uint8_t ss[VSS_HYBRID_SS_BYTES],
                           const uint8_t ct[VSS_HYBRID_CT_BYTES],
                           const uint8_t sk[VSS_HYBRID_SK_BYTES]) {
    if (!ss || !ct || !sk) return false;
    uint8_t ss_pq[32], ss_cl[32];
    uint8_t pk[VSS_HYBRID_PK_BYTES];
    memcpy(pk, sk + 384 * 3, VSS_MLKEM768_PK_BYTES);
    memcpy(pk + VSS_MLKEM768_PK_BYTES, sk + VSS_MLKEM768_SK_BYTES + 32, 32);

    if (!vss_mlkem768_decaps(ss_pq, ct, sk) ||
        !vss_x25519_shared_secret(ss_cl, sk + VSS_MLKEM768_SK_BYTES, ct + VSS_MLKEM768_CT_BYTES)) {
        vss_secure_zero(ss_pq, 32);
        vss_secure_zero(ss_cl, 32);
        return false;
    }
    bool ok = hybrid_combine(ss, ss_pq, ss_cl, ct, pk);
    vss_secure_zero(ss_pq, 32);
    vss_secure_zero(ss_cl, 32);
    return ok;
}
