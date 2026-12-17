#include "argon2id.h"
#include "pqc.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ═══════════════════════════════════════════════════════════════════════════
 * RFC 7693: BLAKE2b (64-bit)
 * ═══════════════════════════════════════════════════════════════════════════ */

#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static const uint64_t blake2b_iv[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
    0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
    0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL
};

static const uint8_t blake2b_sigma[12][16] = {
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15},
    {14,10, 4, 8, 9,15,13, 6, 1,12, 0, 2,11, 7, 5, 3},
    {11, 8,12, 0, 5, 2,15,13,10,14, 3, 6, 7, 1, 9, 4},
    { 7, 9, 3, 1,13,12,11,14, 2, 6, 5,10, 4, 0,15, 8},
    { 9, 0, 5, 7, 2, 4,10,15,14, 1,11,12, 6, 8, 3,13},
    { 2,12, 6,10, 0,11, 8, 3, 4,13, 7, 5,15,14, 1, 9},
    {12, 5, 1,15,14,13, 4,10, 0, 7, 6, 3, 9, 2, 8,11},
    {13,11, 7,14,12, 1, 3, 9, 5, 0,15, 4, 8, 6, 2,10},
    { 6,15,14, 9,11, 3, 0, 8,12, 2,13, 7, 1, 4,10, 5},
    {10, 2, 8, 4, 7, 6, 1, 5,15,11, 9,14, 3,12,13, 0},
    { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15},
    {14,10, 4, 8, 9,15,13, 6, 1,12, 0, 2,11, 7, 5, 3}
};

static uint64_t load64_le(const uint8_t *p) {
    return ((uint64_t)p[0])       | ((uint64_t)p[1] << 8)  |
           ((uint64_t)p[2] << 16) | ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) | ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) | ((uint64_t)p[7] << 56);
}

static void store64_le(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
}

static void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

typedef struct {
    uint64_t h[8];
    uint64_t t[2];
    uint64_t f[2];
    uint8_t  buf[128];
    size_t   buflen;
    size_t   outlen;
} blake2b_ctx;

static void blake2b_compress(blake2b_ctx *S, const uint8_t block[128]) {
    uint64_t m[16], v[16];
    for (int i = 0; i < 16; i++) m[i] = load64_le(block + i * 8);
    for (int i = 0; i < 8; i++) {
        v[i] = S->h[i];
        v[i + 8] = blake2b_iv[i];
    }
    v[12] ^= S->t[0];
    v[13] ^= S->t[1];
    v[14] ^= S->f[0];
    v[15] ^= S->f[1];

#define B2B_G(r, i, a, b, c, d) do { \
    a = a + b + m[blake2b_sigma[r][2 * (i)]]; \
    d = ROR64(d ^ a, 32); \
    c = c + d; \
    b = ROR64(b ^ c, 24); \
    a = a + b + m[blake2b_sigma[r][2 * (i) + 1]]; \
    d = ROR64(d ^ a, 16); \
    c = c + d; \
    b = ROR64(b ^ c, 63); \
} while (0)

    for (int r = 0; r < 12; r++) {
        B2B_G(r, 0, v[0], v[4], v[ 8], v[12]);
        B2B_G(r, 1, v[1], v[5], v[ 9], v[13]);
        B2B_G(r, 2, v[2], v[6], v[10], v[14]);
        B2B_G(r, 3, v[3], v[7], v[11], v[15]);
        B2B_G(r, 4, v[0], v[5], v[10], v[15]);
        B2B_G(r, 5, v[1], v[6], v[11], v[12]);
        B2B_G(r, 6, v[2], v[7], v[ 8], v[13]);
        B2B_G(r, 7, v[3], v[4], v[ 9], v[14]);
    }
#undef B2B_G

    for (int i = 0; i < 8; i++) S->h[i] ^= v[i] ^ v[i + 8];
    vss_secure_zero(m, sizeof(m));
    vss_secure_zero(v, sizeof(v));
}

static void blake2b_init(blake2b_ctx *S, size_t outlen) {
    memset(S, 0, sizeof(*S));
    for (int i = 0; i < 8; i++) S->h[i] = blake2b_iv[i];
    S->h[0] ^= 0x01010000ULL ^ (uint64_t)outlen;
    S->outlen = outlen;
}

static void blake2b_update(blake2b_ctx *S, const uint8_t *in, size_t inlen) {
    if (inlen == 0) return;
    if (S->buflen + inlen > 128) {
        size_t fill = 128 - S->buflen;
        memcpy(S->buf + S->buflen, in, fill);
        S->t[0] += 128;
        if (S->t[0] < 128) S->t[1]++;
        blake2b_compress(S, S->buf);
        S->buflen = 0;
        in += fill;
        inlen -= fill;
        while (inlen > 128) {
            S->t[0] += 128;
            if (S->t[0] < 128) S->t[1]++;
            blake2b_compress(S, in);
            in += 128;
            inlen -= 128;
        }
    }
    memcpy(S->buf + S->buflen, in, inlen);
    S->buflen += inlen;
}

static void blake2b_final(blake2b_ctx *S, uint8_t *out) {
    S->t[0] += (uint64_t)S->buflen;
    if (S->t[0] < (uint64_t)S->buflen) S->t[1]++;
    S->f[0] = (uint64_t)-1;
    if (S->buflen < 128) memset(S->buf + S->buflen, 0, 128 - S->buflen);
    blake2b_compress(S, S->buf);
    uint8_t full[64];
    for (int i = 0; i < 8; i++) store64_le(full + i * 8, S->h[i]);
    memcpy(out, full, S->outlen);
    vss_secure_zero(full, sizeof(full));
    vss_secure_zero(S, sizeof(*S));
}

static void blake2b_hash(uint8_t *out, size_t outlen, const uint8_t *in, size_t inlen) {
    blake2b_ctx ctx;
    blake2b_init(&ctx, outlen);
    blake2b_update(&ctx, in, inlen);
    blake2b_final(&ctx, out);
}

/* RFC 9106 Section 3.2: Variable-length hash H'(X, tau) */
static void argon2_h_prime(uint8_t *out, uint32_t outlen, const uint8_t *in, size_t inlen) {
    uint8_t le_tau[4];
    store32_le(le_tau, outlen);
    if (outlen <= 64) {
        blake2b_ctx ctx;
        blake2b_init(&ctx, outlen);
        blake2b_update(&ctx, le_tau, 4);
        blake2b_update(&ctx, in, inlen);
        blake2b_final(&ctx, out);
        return;
    }
    uint8_t v[64];
    blake2b_ctx ctx;
    blake2b_init(&ctx, 64);
    blake2b_update(&ctx, le_tau, 4);
    blake2b_update(&ctx, in, inlen);
    blake2b_final(&ctx, v);
    memcpy(out, v, 32);

    uint32_t produced = 32;
    uint32_t rem = outlen - 32;
    while (rem > 64) {
        blake2b_hash(v, 64, v, 64);
        memcpy(out + produced, v, 32);
        produced += 32;
        rem -= 32;
    }
    blake2b_hash(out + produced, rem, v, 64);
    vss_secure_zero(v, sizeof(v));
}

/* ═══════════════════════════════════════════════════════════════════════════
 * RFC 9106: Argon2id Core
 * ═══════════════════════════════════════════════════════════════════════════ */

#define ARGON2_BLOCK_WORDS 128U
#define ARGON2_BLOCK_BYTES 1024U
#define ARGON2_SYNC_POINTS 4U
#define ARGON2_TYPE_ID     2U
#define ARGON2_VERSION_13  0x13U

typedef struct {
    uint64_t v[ARGON2_BLOCK_WORDS];
} argon2_block;

static uint64_t fblamka(uint64_t x, uint64_t y) {
    uint64_t m = (uint64_t)(uint32_t)x * (uint64_t)(uint32_t)y;
    return x + y + 2ULL * m;
}

#define ARGON2_GB(a, b, c, d) do { \
    a = fblamka(a, b); d = ROR64(d ^ a, 32); \
    c = fblamka(c, d); b = ROR64(b ^ c, 24); \
    a = fblamka(a, b); d = ROR64(d ^ a, 16); \
    c = fblamka(c, d); b = ROR64(b ^ c, 63); \
} while (0)

#define ARGON2_P(v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15) do { \
    ARGON2_GB(v0, v4,  v8, v12); \
    ARGON2_GB(v1, v5,  v9, v13); \
    ARGON2_GB(v2, v6, v10, v14); \
    ARGON2_GB(v3, v7, v11, v15); \
    ARGON2_GB(v0, v5, v10, v15); \
    ARGON2_GB(v1, v6, v11, v12); \
    ARGON2_GB(v2, v7,  v8, v13); \
    ARGON2_GB(v3, v4,  v9, v14); \
} while (0)

static void argon2_compress_block(argon2_block *next, const argon2_block *prev,
                                  const argon2_block *ref, bool xor_with_next) {
    argon2_block R, Q;
    for (size_t i = 0; i < ARGON2_BLOCK_WORDS; i++) {
        R.v[i] = prev->v[i] ^ ref->v[i];
        Q.v[i] = R.v[i];
    }

    /* Apply P row-wise (8 rows of 16 uint64_t) */
    for (size_t i = 0; i < 8; i++) {
        size_t r = 16 * i;
        ARGON2_P(Q.v[r + 0], Q.v[r + 1], Q.v[r + 2],  Q.v[r + 3],
                 Q.v[r + 4], Q.v[r + 5], Q.v[r + 6],  Q.v[r + 7],
                 Q.v[r + 8], Q.v[r + 9], Q.v[r + 10], Q.v[r + 11],
                 Q.v[r + 12],Q.v[r + 13],Q.v[r + 14], Q.v[r + 15]);
    }

    /* Apply P column-wise (8 columns of 8 pairs = 16 uint64_t) */
    for (size_t i = 0; i < 8; i++) {
        size_t c = 2 * i;
        ARGON2_P(Q.v[c + 0],   Q.v[c + 1],   Q.v[c + 16],  Q.v[c + 17],
                 Q.v[c + 32],  Q.v[c + 33],  Q.v[c + 48],  Q.v[c + 49],
                 Q.v[c + 64],  Q.v[c + 65],  Q.v[c + 80],  Q.v[c + 81],
                 Q.v[c + 96],  Q.v[c + 97],  Q.v[c + 112], Q.v[c + 113]);
    }

    if (xor_with_next) {
        for (size_t i = 0; i < ARGON2_BLOCK_WORDS; i++) {
            next->v[i] ^= Q.v[i] ^ R.v[i];
        }
    } else {
        for (size_t i = 0; i < ARGON2_BLOCK_WORDS; i++) {
            next->v[i] = Q.v[i] ^ R.v[i];
        }
    }
    vss_secure_zero(&R, sizeof(R));
    vss_secure_zero(&Q, sizeof(Q));
}

static void argon2_next_addresses(argon2_block *addr_block, argon2_block *input_block,
                                  const argon2_block *zero_block) {
    input_block->v[6]++;
    argon2_compress_block(addr_block, zero_block, input_block, false);
    argon2_compress_block(addr_block, zero_block, addr_block, false);
}

static uint32_t argon2_index_alpha(uint32_t pass, uint32_t slice, uint32_t index,
                                   uint32_t segment_length, uint32_t lane_length,
                                   uint32_t pseudo_rand, bool same_lane) {
    uint32_t ref_area_size;
    if (pass == 0) {
        if (slice == 0) {
            ref_area_size = index - 1;
        } else {
            ref_area_size = same_lane
                ? (slice * segment_length + index - 1)
                : (slice * segment_length - ((index == 0) ? 1 : 0));
        }
    } else {
        ref_area_size = same_lane
            ? (lane_length - segment_length + index - 1)
            : (lane_length - segment_length - ((index == 0) ? 1 : 0));
    }

    uint64_t rel_pos = (uint64_t)pseudo_rand;
    rel_pos = (rel_pos * rel_pos) >> 32;
    rel_pos = (uint64_t)ref_area_size - 1ULL - (((uint64_t)ref_area_size * rel_pos) >> 32);

    uint32_t start_pos = 0;
    if (pass != 0) {
        start_pos = (slice == ARGON2_SYNC_POINTS - 1) ? 0 : (slice + 1) * segment_length;
    }
    return (start_pos + (uint32_t)rel_pos) % lane_length;
}

bool vss_argon2id_raw(
    const uint8_t *pwd, size_t pwd_len,
    const uint8_t *salt, size_t salt_len,
    const uint8_t *secret, size_t secret_len,
    const uint8_t *ad, size_t ad_len,
    uint32_t t_cost, uint32_t m_cost, uint32_t p_cost,
    uint8_t *out, size_t out_len)
{
    if (!out || out_len < 4 || out_len > 0xFFFFFFFFU) return false;
    if ((!pwd && pwd_len > 0) || pwd_len > 0xFFFFFFFFU) return false;
    if (!salt || salt_len < 8 || salt_len > 0xFFFFFFFFU) return false;
    if ((!secret && secret_len > 0) || secret_len > 0xFFFFFFFFU) return false;
    if ((!ad && ad_len > 0) || ad_len > 0xFFFFFFFFU) return false;
    if (t_cost < 1 || p_cost < 1 || p_cost > 0xFFFFFFU) return false;
    if (m_cost < 8U * p_cost || m_cost > 2097152U) return false;

    uint32_t segment_length = m_cost / (ARGON2_SYNC_POINTS * p_cost);
    uint32_t lane_length = segment_length * ARGON2_SYNC_POINTS;
    uint32_t mem_blocks = lane_length * p_cost;

    argon2_block *memory = (argon2_block *)calloc(mem_blocks, sizeof(argon2_block));
    if (!memory) return false;

    /* Initial hash H_0 */
    uint8_t h0[64];
    uint8_t u32buf[4];
    blake2b_ctx ctx;
    blake2b_init(&ctx, 64);
    store32_le(u32buf, p_cost);               blake2b_update(&ctx, u32buf, 4);
    store32_le(u32buf, (uint32_t)out_len);    blake2b_update(&ctx, u32buf, 4);
    store32_le(u32buf, m_cost);               blake2b_update(&ctx, u32buf, 4);
    store32_le(u32buf, t_cost);               blake2b_update(&ctx, u32buf, 4);
    store32_le(u32buf, ARGON2_VERSION_13);    blake2b_update(&ctx, u32buf, 4);
    store32_le(u32buf, ARGON2_TYPE_ID);       blake2b_update(&ctx, u32buf, 4);
    store32_le(u32buf, (uint32_t)pwd_len);    blake2b_update(&ctx, u32buf, 4);
    if (pwd_len > 0)                          blake2b_update(&ctx, pwd, pwd_len);
    store32_le(u32buf, (uint32_t)salt_len);   blake2b_update(&ctx, u32buf, 4);
    blake2b_update(&ctx, salt, salt_len);
    store32_le(u32buf, (uint32_t)secret_len); blake2b_update(&ctx, u32buf, 4);
    if (secret_len > 0)                       blake2b_update(&ctx, secret, secret_len);
    store32_le(u32buf, (uint32_t)ad_len);     blake2b_update(&ctx, u32buf, 4);
    if (ad_len > 0)                           blake2b_update(&ctx, ad, ad_len);
    blake2b_final(&ctx, h0);

    /* Fill first two blocks of each lane */
    uint8_t h0_init[72];
    uint8_t raw_block[ARGON2_BLOCK_BYTES];
    memcpy(h0_init, h0, 64);
    for (uint32_t lane = 0; lane < p_cost; lane++) {
        store32_le(h0_init + 68, lane);
        for (uint32_t blk = 0; blk < 2; blk++) {
            store32_le(h0_init + 64, blk);
            argon2_h_prime(raw_block, ARGON2_BLOCK_BYTES, h0_init, 72);
            argon2_block *dst = &memory[lane * lane_length + blk];
            for (size_t w = 0; w < ARGON2_BLOCK_WORDS; w++) {
                dst->v[w] = load64_le(raw_block + w * 8);
            }
        }
    }
    vss_secure_zero(h0, sizeof(h0));
    vss_secure_zero(h0_init, sizeof(h0_init));
    vss_secure_zero(raw_block, sizeof(raw_block));

    argon2_block zero_block, input_block, addr_block;
    memset(&zero_block, 0, sizeof(zero_block));

    for (uint32_t pass = 0; pass < t_cost; pass++) {
        for (uint32_t slice = 0; slice < ARGON2_SYNC_POINTS; slice++) {
            for (uint32_t lane = 0; lane < p_cost; lane++) {
                bool data_independent = (pass == 0 && slice < 2);
                if (data_independent) {
                    memset(&input_block, 0, sizeof(input_block));
                    input_block.v[0] = pass;
                    input_block.v[1] = lane;
                    input_block.v[2] = slice;
                    input_block.v[3] = mem_blocks;
                    input_block.v[4] = t_cost;
                    input_block.v[5] = ARGON2_TYPE_ID;
                }

                uint32_t start_idx = (pass == 0 && slice == 0) ? 2U : 0U;
                uint32_t cur_offset = lane * lane_length + slice * segment_length + start_idx;
                uint32_t prev_offset = (slice == 0 && start_idx == 0)
                    ? (lane * lane_length + lane_length - 1)
                    : (cur_offset - 1);

                for (uint32_t i = start_idx; i < segment_length; i++) {
                    if (data_independent && (i % ARGON2_BLOCK_WORDS == 0 || i == start_idx)) {
                        if (i == start_idx && i > 0) {
                            /* start_idx == 2 in pass 0, slice 0: compute first address block */
                            argon2_next_addresses(&addr_block, &input_block, &zero_block);
                        } else if (i % ARGON2_BLOCK_WORDS == 0) {
                            argon2_next_addresses(&addr_block, &input_block, &zero_block);
                        }
                    }

                    uint64_t pseudo_rand = data_independent
                        ? addr_block.v[i % ARGON2_BLOCK_WORDS]
                        : memory[prev_offset].v[0];

                    uint32_t j1 = (uint32_t)pseudo_rand;
                    uint32_t j2 = (uint32_t)(pseudo_rand >> 32);
                    uint32_t ref_lane = (pass == 0 && slice == 0) ? lane : (j2 % p_cost);
                    uint32_t ref_index = argon2_index_alpha(
                        pass, slice, i, segment_length, lane_length, j1, ref_lane == lane);
                    uint32_t ref_offset = ref_lane * lane_length + ref_index;

                    argon2_compress_block(
                        &memory[cur_offset],
                        &memory[prev_offset],
                        &memory[ref_offset],
                        pass != 0);

                    prev_offset = cur_offset;
                    cur_offset++;
                }
            }
        }
    }

    /* Finalize: XOR last block of each lane */
    argon2_block final_blk = memory[lane_length - 1];
    for (uint32_t lane = 1; lane < p_cost; lane++) {
        const argon2_block *last = &memory[lane * lane_length + lane_length - 1];
        for (size_t w = 0; w < ARGON2_BLOCK_WORDS; w++) final_blk.v[w] ^= last->v[w];
    }

    uint8_t final_bytes[ARGON2_BLOCK_BYTES];
    for (size_t w = 0; w < ARGON2_BLOCK_WORDS; w++) {
        store64_le(final_bytes + w * 8, final_blk.v[w]);
    }
    argon2_h_prime(out, (uint32_t)out_len, final_bytes, ARGON2_BLOCK_BYTES);

    vss_secure_zero(&input_block, sizeof(input_block));
    vss_secure_zero(&addr_block, sizeof(addr_block));
    vss_secure_zero(&final_blk, sizeof(final_blk));
    vss_secure_zero(final_bytes, sizeof(final_bytes));
    vss_secure_zero(memory, (size_t)mem_blocks * sizeof(argon2_block));
    free(memory);
    return true;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Base64 (no padding, PHC format) & PHC String Formatting / Verification
 * ═══════════════════════════════════════════════════════════════════════════ */

static const char b64_alpha[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_nopad_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
    size_t j = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < len) v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t)in[i + 2];
        size_t need = (i + 2 < len) ? 4 : ((i + 1 < len) ? 3 : 2);
        if (j + need >= out_cap) return 0;
        out[j++] = b64_alpha[(v >> 18) & 0x3F];
        out[j++] = b64_alpha[(v >> 12) & 0x3F];
        if (i + 1 < len) out[j++] = b64_alpha[(v >> 6) & 0x3F];
        if (i + 2 < len) out[j++] = b64_alpha[v & 0x3F];
    }
    out[j] = '\0';
    return j;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static bool b64_nopad_decode(const char *in, size_t in_len, uint8_t *out, size_t *out_len, size_t max_out) {
    if (in_len == 0 || (in_len % 4) == 1) return false;
    size_t j = 0;
    for (size_t i = 0; i < in_len; i += 4) {
        size_t rem = in_len - i;
        int v0 = b64_val(in[i]);
        int v1 = b64_val(in[i + 1]);
        int v2 = (rem >= 3) ? b64_val(in[i + 2]) : 0;
        int v3 = (rem >= 4) ? b64_val(in[i + 3]) : 0;
        if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) return false;
        uint32_t acc = ((uint32_t)v0 << 18) | ((uint32_t)v1 << 12) | ((uint32_t)v2 << 6) | (uint32_t)v3;
        if (j >= max_out) return false;
        out[j++] = (uint8_t)((acc >> 16) & 0xFF);
        if (rem >= 3) {
            if (j >= max_out) return false;
            out[j++] = (uint8_t)((acc >> 8) & 0xFF);
        }
        if (rem >= 4) {
            if (j >= max_out) return false;
            out[j++] = (uint8_t)(acc & 0xFF);
        }
    }
    *out_len = j;
    return true;
}

bool vss_argon2id_hash_password(
    const char *password, size_t password_len,
    uint32_t m_cost, uint32_t t_cost, uint32_t p_cost,
    char *out_phc, size_t out_phc_cap)
{
    if (!password || !out_phc || out_phc_cap < 128) return false;
    uint8_t salt[VSS_ARGON2ID_SALT_LEN];
    uint8_t tag[VSS_ARGON2ID_TAG_LEN];
    if (!vss_csprng(salt, sizeof(salt))) return false;

    if (!vss_argon2id_raw((const uint8_t *)password, password_len,
                          salt, sizeof(salt), NULL, 0, NULL, 0,
                          t_cost, m_cost, p_cost, tag, sizeof(tag))) {
        vss_secure_zero(salt, sizeof(salt));
        return false;
    }

    char salt_b64[64];
    char tag_b64[128];
    b64_nopad_encode(salt, sizeof(salt), salt_b64, sizeof(salt_b64));
    b64_nopad_encode(tag, sizeof(tag), tag_b64, sizeof(tag_b64));

    int n = snprintf(out_phc, out_phc_cap, "$argon2id$v=19$m=%u,t=%u,p=%u$%s$%s",
                     m_cost, t_cost, p_cost, salt_b64, tag_b64);

    vss_secure_zero(salt, sizeof(salt));
    vss_secure_zero(tag, sizeof(tag));
    vss_secure_zero(salt_b64, sizeof(salt_b64));
    vss_secure_zero(tag_b64, sizeof(tag_b64));

    return n > 0 && (size_t)n < out_phc_cap;
}

static bool parse_u32_strict(const char *s, const char *end, uint32_t *out) {
    if (s >= end) return false;
    uint64_t v = 0;
    for (const char *p = s; p < end; p++) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (uint64_t)(*p - '0');
        if (v > 0xFFFFFFFFULL) return false;
    }
    *out = (uint32_t)v;
    return true;
}

bool vss_argon2id_verify_password(
    const char *password, size_t password_len,
    const char *phc_hash)
{
    if (!password || !phc_hash) return false;
    if (strncmp(phc_hash, "$argon2id$v=19$", 15) != 0) return false;

    const char *p = phc_hash + 15;
    const char *dollar1 = strchr(p, '$');
    if (!dollar1) return false;
    const char *dollar2 = strchr(dollar1 + 1, '$');
    if (!dollar2 || strchr(dollar2 + 1, '$') != NULL) return false;

    /* Parse m=<m>,t=<t>,p=<p> */
    uint32_t m_cost = 0, t_cost = 0, p_cost = 0;
    const char *comma1 = memchr(p, ',', (size_t)(dollar1 - p));
    if (!comma1) return false;
    const char *comma2 = memchr(comma1 + 1, ',', (size_t)(dollar1 - (comma1 + 1)));
    if (!comma2) return false;

    if (strncmp(p, "m=", 2) != 0 || strncmp(comma1 + 1, "t=", 2) != 0 || strncmp(comma2 + 1, "p=", 2) != 0)
        return false;
    if (!parse_u32_strict(p + 2, comma1, &m_cost) ||
        !parse_u32_strict(comma1 + 3, comma2, &t_cost) ||
        !parse_u32_strict(comma2 + 3, dollar1, &p_cost))
        return false;

    /* Reject abusive memory requests (> 1 GiB) to avoid DoS */
    if (m_cost > 1048576U || t_cost > 100U || p_cost > 64U) return false;

    uint8_t salt[64];
    uint8_t expected_tag[64];
    size_t salt_len = 0, tag_len = 0;
    if (!b64_nopad_decode(dollar1 + 1, (size_t)(dollar2 - (dollar1 + 1)), salt, &salt_len, sizeof(salt)))
        return false;
    if (!b64_nopad_decode(dollar2 + 1, strlen(dollar2 + 1), expected_tag, &tag_len, sizeof(expected_tag)))
        return false;
    if (salt_len < 8 || tag_len < 16) return false;

    uint8_t computed_tag[64];
    bool ok = vss_argon2id_raw((const uint8_t *)password, password_len,
                               salt, salt_len, NULL, 0, NULL, 0,
                               t_cost, m_cost, p_cost, computed_tag, tag_len);
    bool match = ok && vss_ct_memeq(computed_tag, expected_tag, tag_len);

    vss_secure_zero(salt, sizeof(salt));
    vss_secure_zero(expected_tag, sizeof(expected_tag));
    vss_secure_zero(computed_tag, sizeof(computed_tag));
    return match;
}
