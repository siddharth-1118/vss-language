#include "pqc.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#if defined(_WIN32) && !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
#include <windows.h>
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 * 1. OS CSPRNG & Constant-Time Utilities
 * ═══════════════════════════════════════════════════════════════════════════ */

bool vss_csprng(uint8_t *out, size_t len) {
    if (!out || len == 0) return len == 0;
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    return false;
#elif defined(_WIN32)
    typedef BOOLEAN (WINAPI *fn_RtlGenRandom)(PVOID, ULONG);
    static fn_RtlGenRandom p_rtl_gen_random = NULL;
    if (!p_rtl_gen_random) {
        HMODULE adv = LoadLibraryA("advapi32.dll");
        if (!adv) return false;
        FARPROC fp = GetProcAddress(adv, "SystemFunction036");
        if (!fp) return false;
        memcpy(&p_rtl_gen_random, &fp, sizeof(p_rtl_gen_random));
    }
    while (len > 0) {
        ULONG chunk = (len > 0x7FFFFFFFUL) ? 0x7FFFFFFFUL : (ULONG)len;
        if (!p_rtl_gen_random(out, chunk)) return false;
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
    return diff == 0;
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
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 3. FIPS 203: ML-KEM-768 (Kyber-768)
 * ═══════════════════════════════════════════════════════════════════════════ */

#define MLKEM_N 256
#define MLKEM_Q 3329
#define MLKEM_K 3
#define MLKEM_QINV (-3327) /* q^-1 mod 2^16 */

typedef struct { int16_t coeffs[MLKEM_N]; } MLPoly;
typedef struct { MLPoly vec[MLKEM_K]; } MLPolyVec;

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

static void poly_getnoise_eta2(MLPoly *r, const uint8_t seed[32], uint8_t nonce) {
    uint8_t ext[33], buf[128];
    memcpy(ext, seed, 32);
    ext[32] = nonce;
    vss_shake256(ext, 33, buf, sizeof(buf));
    poly_cbd2(r, buf);
}

static void gen_matrix_elem(MLPoly *a, const uint8_t seed[32], uint8_t i, uint8_t j) {
    uint8_t ext[34], xof_buf[672]; /* 4 * 168 bytes */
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

static void polyvec_compress_d10(uint8_t r[960], const MLPolyVec *a_in) {
    MLPolyVec a = *a_in;
    for (int k = 0; k < MLKEM_K; k++) poly_csubq(&a.vec[k]);
    for (int k = 0; k < MLKEM_K; k++) {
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

static void polyvec_decompress_d10(MLPolyVec *r, const uint8_t a[960]) {
    for (int k = 0; k < MLKEM_K; k++) {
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

static void poly_compress_d4(uint8_t r[128], const MLPoly *a_in) {
    MLPoly a = *a_in;
    poly_csubq(&a);
    for (int i = 0; i < MLKEM_N / 2; i++) {
        uint32_t u0 = (((uint32_t)a.coeffs[2 * i + 0] << 4) + MLKEM_Q / 2) / MLKEM_Q;
        uint32_t u1 = (((uint32_t)a.coeffs[2 * i + 1] << 4) + MLKEM_Q / 2) / MLKEM_Q;
        r[i] = (uint8_t)((u0 & 0xF) | ((u1 & 0xF) << 4));
    }
}

static void poly_decompress_d4(MLPoly *r, const uint8_t a[128]) {
    for (int i = 0; i < MLKEM_N / 2; i++) {
        r->coeffs[2 * i + 0] = (int16_t)(((uint32_t)(a[i] & 0xF) * MLKEM_Q + 8) >> 4);
        r->coeffs[2 * i + 1] = (int16_t)(((uint32_t)(a[i] >> 4)  * MLKEM_Q + 8) >> 4);
    }
}

static void polyvec_pointwise_acc(MLPoly *r, const MLPolyVec *a, const MLPolyVec *b) {
    MLPoly t;
    poly_basemul_mont(r, &a->vec[0], &b->vec[0]);
    for (int i = 1; i < MLKEM_K; i++) {
        poly_basemul_mont(&t, &a->vec[i], &b->vec[i]);
        poly_add(r, r, &t);
    }
    poly_reduce(r);
}

static void indcpa_keypair(uint8_t pk[1184], uint8_t sk[1152], const uint8_t d[32]) {
    uint8_t buf[64], d_ext[33];
    memcpy(d_ext, d, 32);
    d_ext[32] = MLKEM_K;
    vss_sha3_512(d_ext, 33, buf);
    const uint8_t *pub_seed = buf;
    const uint8_t *noise_seed = buf + 32;

    MLPolyVec a[MLKEM_K], s, e, pkpv;
    for (int i = 0; i < MLKEM_K; i++) {
        for (int j = 0; j < MLKEM_K; j++) {
            gen_matrix_elem(&a[i].vec[j], pub_seed, (uint8_t)i, (uint8_t)j);
        }
    }
    uint8_t nonce = 0;
    for (int i = 0; i < MLKEM_K; i++) { poly_getnoise_eta2(&s.vec[i], noise_seed, nonce++); poly_ntt(s.vec[i].coeffs); }
    for (int i = 0; i < MLKEM_K; i++) { poly_getnoise_eta2(&e.vec[i], noise_seed, nonce++); poly_ntt(e.vec[i].coeffs); }

    for (int i = 0; i < MLKEM_K; i++) {
        polyvec_pointwise_acc(&pkpv.vec[i], &a[i], &s);
        poly_tomont(&pkpv.vec[i]);
        poly_add(&pkpv.vec[i], &pkpv.vec[i], &e.vec[i]);
        poly_reduce(&pkpv.vec[i]);
    }
    for (int i = 0; i < MLKEM_K; i++) poly_tobytes(sk + i * 384, &s.vec[i]);
    for (int i = 0; i < MLKEM_K; i++) poly_tobytes(pk + i * 384, &pkpv.vec[i]);
    memcpy(pk + 1152, pub_seed, 32);
}

static void indcpa_enc(uint8_t ct[1088], const uint8_t m[32], const uint8_t pk[1184], const uint8_t coins[32]) {
    MLPolyVec pkpv, sp, ep, at[MLKEM_K], b;
    MLPoly v, k, epp;
    for (int i = 0; i < MLKEM_K; i++) poly_frombytes(&pkpv.vec[i], pk + i * 384);
    const uint8_t *pub_seed = pk + 1152;
    poly_frommsg(&k, m);

    for (int i = 0; i < MLKEM_K; i++) {
        for (int j = 0; j < MLKEM_K; j++) {
            gen_matrix_elem(&at[i].vec[j], pub_seed, (uint8_t)j, (uint8_t)i);
        }
    }
    uint8_t nonce = 0;
    for (int i = 0; i < MLKEM_K; i++) { poly_getnoise_eta2(&sp.vec[i], coins, nonce++); poly_ntt(sp.vec[i].coeffs); }
    for (int i = 0; i < MLKEM_K; i++) { poly_getnoise_eta2(&ep.vec[i], coins, nonce++); }
    poly_getnoise_eta2(&epp, coins, nonce++);

    for (int i = 0; i < MLKEM_K; i++) {
        polyvec_pointwise_acc(&b.vec[i], &at[i], &sp);
        poly_invntt(b.vec[i].coeffs);
        poly_add(&b.vec[i], &b.vec[i], &ep.vec[i]);
        poly_reduce(&b.vec[i]);
    }
    polyvec_pointwise_acc(&v, &pkpv, &sp);
    poly_invntt(v.coeffs);
    poly_add(&v, &v, &epp);
    poly_add(&v, &v, &k);
    poly_reduce(&v);

    polyvec_compress_d10(ct, &b);
    poly_compress_d4(ct + 960, &v);
}

static void indcpa_dec(uint8_t m[32], const uint8_t ct[1088], const uint8_t sk[1152]) {
    MLPolyVec b, skpv;
    MLPoly v, mp;
    polyvec_decompress_d10(&b, ct);
    poly_decompress_d4(&v, ct + 960);
    for (int i = 0; i < MLKEM_K; i++) {
        poly_frombytes(&skpv.vec[i], sk + i * 384);
        poly_ntt(b.vec[i].coeffs);
    }
    polyvec_pointwise_acc(&mp, &skpv, &b);
    poly_invntt(mp.coeffs);
    poly_sub(&mp, &v, &mp);
    poly_reduce(&mp);
    poly_tomsg(m, &mp);
}

bool vss_mlkem768_keygen(uint8_t pk[VSS_MLKEM768_PK_BYTES],
                         uint8_t sk[VSS_MLKEM768_SK_BYTES]) {
    uint8_t d[32], z[32];
    if (!vss_csprng(d, 32) || !vss_csprng(z, 32)) return false;
    indcpa_keypair(pk, sk, d);
    memcpy(sk + 1152, pk, 1184);
    vss_sha3_256(pk, 1184, sk + 1152 + 1184);
    memcpy(sk + 1152 + 1184 + 32, z, 32);
    return true;
}

bool vss_mlkem768_encaps(uint8_t ct[VSS_MLKEM768_CT_BYTES],
                         uint8_t ss[VSS_MLKEM768_SS_BYTES],
                         const uint8_t pk[VSS_MLKEM768_PK_BYTES]) {
    uint8_t m[32], buf[64], kr[64];
    if (!vss_csprng(m, 32)) return false;
    memcpy(buf, m, 32);
    vss_sha3_256(pk, VSS_MLKEM768_PK_BYTES, buf + 32);
    vss_sha3_512(buf, 64, kr);
    indcpa_enc(ct, m, pk, kr + 32);
    memcpy(ss, kr, 32);
    return true;
}

bool vss_mlkem768_decaps(uint8_t ss[VSS_MLKEM768_SS_BYTES],
                         const uint8_t ct[VSS_MLKEM768_CT_BYTES],
                         const uint8_t sk[VSS_MLKEM768_SK_BYTES]) {
    const uint8_t *pk = sk + 1152;
    const uint8_t *h_pk = sk + 1152 + 1184;
    const uint8_t *z = sk + 1152 + 1184 + 32;

    uint8_t m_prime[32], buf[64], kr[64], ct_cmp[VSS_MLKEM768_CT_BYTES];
    indcpa_dec(m_prime, ct, sk);
    memcpy(buf, m_prime, 32);
    memcpy(buf + 32, h_pk, 32);
    vss_sha3_512(buf, 64, kr);
    indcpa_enc(ct_cmp, m_prime, pk, kr + 32);

    uint8_t z_ct[32 + VSS_MLKEM768_CT_BYTES], j_out[32];
    memcpy(z_ct, z, 32);
    memcpy(z_ct + 32, ct, VSS_MLKEM768_CT_BYTES);
    vss_shake256(z_ct, sizeof(z_ct), j_out, 32);

    bool fail = !vss_ct_memeq(ct, ct_cmp, VSS_MLKEM768_CT_BYTES);
    uint8_t mask = fail ? 0xFF : 0x00;
    for (int i = 0; i < 32; i++) {
        ss[i] = (uint8_t)((kr[i] & ~mask) | (j_out[i] & mask));
    }
    return true;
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
        free(ks);
    }
    return true;
}
