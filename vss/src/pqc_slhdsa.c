#include "pqc.h"
#include <stdlib.h>
#include <string.h>

/* ═══════════════════════════════════════════════════════════════════════════
 * NIST FIPS 205: SLH-DSA (SHAKE-128s/f, SHA2-128s/f) — ISO C99
 * ═══════════════════════════════════════════════════════════════════════════ */

#define SLH_N 16
#define SLH_LEN 35 /* 2*16 + 3 = 35 for n=16, w=16 */

typedef struct {
    bool is_shake;
    int h;
    int d;
    int hp;
    int a;
    int k;
    int m;
    size_t sig_bytes;
} SlhParams;

static bool slh_get_params(VSS_SlhDsaParam param, SlhParams *p) {
    if (!p) return false;
    switch (param) {
        case VSS_SLHDSA_SHAKE_128S:
            p->is_shake = true; p->h = 63; p->d = 7; p->hp = 9; p->a = 12; p->k = 14; p->m = 30;
            p->sig_bytes = VSS_SLHDSA_SHAKE_128S_SIG_BYTES;
            return true;
        case VSS_SLHDSA_SHAKE_128F:
            p->is_shake = true; p->h = 66; p->d = 22; p->hp = 3; p->a = 6; p->k = 33; p->m = 34;
            p->sig_bytes = VSS_SLHDSA_SHAKE_128F_SIG_BYTES;
            return true;
        case VSS_SLHDSA_SHA2_128S:
            p->is_shake = false; p->h = 63; p->d = 7; p->hp = 9; p->a = 12; p->k = 14; p->m = 30;
            p->sig_bytes = VSS_SLHDSA_SHAKE_128S_SIG_BYTES;
            return true;
        case VSS_SLHDSA_SHA2_128F:
            p->is_shake = false; p->h = 66; p->d = 22; p->hp = 3; p->a = 6; p->k = 33; p->m = 34;
            p->sig_bytes = VSS_SLHDSA_SHAKE_128F_SIG_BYTES;
            return true;
        default:
            return false;
    }
}

/* FIPS 205 32-byte ADRS helpers */
enum {
    SLH_ADRS_WOTS_HASH  = 0,
    SLH_ADRS_WOTS_PK    = 1,
    SLH_ADRS_TREE       = 2,
    SLH_ADRS_FORS_TREE  = 3,
    SLH_ADRS_FORS_ROOTS = 4,
    SLH_ADRS_WOTS_PRF   = 5,
    SLH_ADRS_FORS_PRF   = 6
};

static void put_be32(uint8_t out[4], uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)(v);
}

static void put_be64(uint8_t out[8], uint64_t v) {
    for (int i = 0; i < 8; i++) out[i] = (uint8_t)(v >> (56 - 8 * i));
}

static void adrs_set_layer(uint8_t adrs[32], uint32_t layer) { put_be32(adrs, layer); }
static void adrs_set_tree(uint8_t adrs[32], uint64_t tree) {
    memset(adrs + 4, 0, 4);
    put_be64(adrs + 8, tree);
}
static void adrs_set_type(uint8_t adrs[32], uint32_t type) {
    put_be32(adrs + 16, type);
    memset(adrs + 20, 0, 12);
}
static void adrs_set_kp(uint8_t adrs[32], uint32_t kp) { put_be32(adrs + 20, kp); }
static void adrs_set_chain(uint8_t adrs[32], uint32_t ch) { put_be32(adrs + 24, ch); }
static void adrs_set_hash(uint8_t adrs[32], uint32_t h) { put_be32(adrs + 28, h); }
static void adrs_set_tree_height(uint8_t adrs[32], uint32_t th) { put_be32(adrs + 24, th); }
static void adrs_set_tree_index(uint8_t adrs[32], uint32_t ti) { put_be32(adrs + 28, ti); }

static void adrs_compress(const uint8_t adrs[32], uint8_t adrsc[22]) {
    adrsc[0] = adrs[3];
    memcpy(adrsc + 1, adrs + 8, 8);
    adrsc[9] = adrs[19];
    memcpy(adrsc + 10, adrs + 20, 12);
}

static bool slh_th(const SlhParams *p, const uint8_t pk_seed[SLH_N],
                   const uint8_t adrs[32], const uint8_t *in, size_t in_len,
                   uint8_t out[SLH_N]) {
    if (p->is_shake) {
        size_t total = SLH_N + 32 + in_len;
        uint8_t *buf = (uint8_t *)malloc(total);
        if (!buf) return false;
        memcpy(buf, pk_seed, SLH_N);
        memcpy(buf + SLH_N, adrs, 32);
        if (in_len > 0) memcpy(buf + SLH_N + 32, in, in_len);
        vss_shake256(buf, total, out, SLH_N);
        vss_secure_zero(buf, total);
        free(buf);
        return true;
    } else {
        uint8_t adrsc[22];
        adrs_compress(adrs, adrsc);
        size_t total = 64 + 22 + in_len;
        uint8_t *buf = (uint8_t *)malloc(total);
        if (!buf) return false;
        memcpy(buf, pk_seed, SLH_N);
        memset(buf + SLH_N, 0, 64 - SLH_N);
        memcpy(buf + 64, adrsc, 22);
        if (in_len > 0) memcpy(buf + 64 + 22, in, in_len);
        uint8_t digest[32];
        vss_sha256(buf, total, digest);
        memcpy(out, digest, SLH_N);
        vss_secure_zero(buf, total);
        vss_secure_zero(digest, sizeof(digest));
        free(buf);
        return true;
    }
}

static bool slh_prf(const SlhParams *p, const uint8_t pk_seed[SLH_N],
                    const uint8_t sk_seed[SLH_N], const uint8_t adrs[32],
                    uint8_t out[SLH_N]) {
    return slh_th(p, pk_seed, adrs, sk_seed, SLH_N, out);
}

static bool slh_prf_msg(const SlhParams *p, const uint8_t sk_prf[SLH_N],
                        const uint8_t opt_rand[SLH_N],
                        const uint8_t *m_prime, size_t m_prime_len,
                        uint8_t out[SLH_N]) {
    if (p->is_shake) {
        size_t total = SLH_N + SLH_N + m_prime_len;
        uint8_t *buf = (uint8_t *)malloc(total);
        if (!buf) return false;
        memcpy(buf, sk_prf, SLH_N);
        memcpy(buf + SLH_N, opt_rand, SLH_N);
        if (m_prime_len > 0) memcpy(buf + 2 * SLH_N, m_prime, m_prime_len);
        vss_shake256(buf, total, out, SLH_N);
        vss_secure_zero(buf, total);
        free(buf);
        return true;
    } else {
        size_t msg_total = SLH_N + m_prime_len;
        uint8_t *buf = (uint8_t *)malloc(msg_total);
        if (!buf) return false;
        memcpy(buf, opt_rand, SLH_N);
        if (m_prime_len > 0) memcpy(buf + SLH_N, m_prime, m_prime_len);
        uint8_t mac[32];
        vss_hmac_sha256(sk_prf, SLH_N, buf, msg_total, mac);
        memcpy(out, mac, SLH_N);
        vss_secure_zero(buf, msg_total);
        vss_secure_zero(mac, sizeof(mac));
        free(buf);
        return true;
    }
}

static bool slh_h_msg(const SlhParams *p, const uint8_t R[SLH_N],
                      const uint8_t pk_seed[SLH_N], const uint8_t pk_root[SLH_N],
                      const uint8_t *m_prime, size_t m_prime_len,
                      uint8_t *out) {
    size_t total = 3 * SLH_N + m_prime_len;
    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) return false;
    memcpy(buf, R, SLH_N);
    memcpy(buf + SLH_N, pk_seed, SLH_N);
    memcpy(buf + 2 * SLH_N, pk_root, SLH_N);
    if (m_prime_len > 0) memcpy(buf + 3 * SLH_N, m_prime, m_prime_len);

    if (p->is_shake) {
        vss_shake256(buf, total, out, (size_t)p->m);
    } else {
        uint8_t seed[2 * SLH_N + 32 + 4];
        memcpy(seed, R, SLH_N);
        memcpy(seed + SLH_N, pk_seed, SLH_N);
        vss_sha256(buf, total, seed + 2 * SLH_N);
        uint32_t ctr = 0;
        size_t pos = 0;
        while (pos < (size_t)p->m) {
            put_be32(seed + 2 * SLH_N + 32, ctr++);
            uint8_t block[32];
            vss_sha256(seed, sizeof(seed), block);
            size_t take = ((size_t)p->m - pos < 32) ? ((size_t)p->m - pos) : 32;
            memcpy(out + pos, block, take);
            pos += take;
        }
    }
    vss_secure_zero(buf, total);
    free(buf);
    return true;
}

/* WOTS+ */
static bool wots_chain(const SlhParams *p, uint8_t out[SLH_N], const uint8_t in[SLH_N],
                       int start, int steps, const uint8_t pk_seed[SLH_N], uint8_t adrs[32]) {
    memcpy(out, in, SLH_N);
    for (int i = start; i < start + steps; i++) {
        adrs_set_hash(adrs, (uint32_t)i);
        if (!slh_th(p, pk_seed, adrs, out, SLH_N, out)) return false;
    }
    return true;
}

static void wots_base_w_csum(const uint8_t msg[SLH_N], int out_steps[SLH_LEN]) {
    int csum = 0;
    for (int i = 0; i < SLH_N; i++) {
        int hi = (msg[i] >> 4) & 0xF;
        int lo = msg[i] & 0xF;
        out_steps[2 * i] = hi;
        out_steps[2 * i + 1] = lo;
        csum += (15 - hi) + (15 - lo);
    }
    out_steps[32] = (csum >> 8) & 0xF;
    out_steps[33] = (csum >> 4) & 0xF;
    out_steps[34] = csum & 0xF;
}

static bool wots_pk_gen(const SlhParams *p, uint8_t pk[SLH_N],
                        const uint8_t sk_seed[SLH_N], const uint8_t pk_seed[SLH_N],
                        const uint8_t adrs_in[32]) {
    uint8_t sk_adrs[32], adrs[32], pk_adrs[32];
    memcpy(sk_adrs, adrs_in, 32);
    adrs_set_type(sk_adrs, SLH_ADRS_WOTS_PRF);
    memcpy(sk_adrs + 20, adrs_in + 20, 4);

    memcpy(adrs, adrs_in, 32);
    uint8_t tmp[SLH_LEN * SLH_N];
    for (int i = 0; i < SLH_LEN; i++) {
        uint8_t sk_i[SLH_N];
        adrs_set_chain(sk_adrs, (uint32_t)i);
        adrs_set_hash(sk_adrs, 0);
        if (!slh_prf(p, pk_seed, sk_seed, sk_adrs, sk_i)) {
            vss_secure_zero(sk_i, SLH_N); vss_secure_zero(tmp, sizeof(tmp));
            return false;
        }
        adrs_set_chain(adrs, (uint32_t)i);
        if (!wots_chain(p, tmp + i * SLH_N, sk_i, 0, 15, pk_seed, adrs)) {
            vss_secure_zero(sk_i, SLH_N); vss_secure_zero(tmp, sizeof(tmp));
            return false;
        }
        vss_secure_zero(sk_i, SLH_N);
    }
    memcpy(pk_adrs, adrs_in, 32);
    adrs_set_type(pk_adrs, SLH_ADRS_WOTS_PK);
    memcpy(pk_adrs + 20, adrs_in + 20, 4);
    bool ok = slh_th(p, pk_seed, pk_adrs, tmp, sizeof(tmp), pk);
    vss_secure_zero(tmp, sizeof(tmp));
    return ok;
}

static bool wots_sign(const SlhParams *p, uint8_t sig[SLH_LEN * SLH_N],
                      const uint8_t msg[SLH_N], const uint8_t sk_seed[SLH_N],
                      const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    int steps[SLH_LEN];
    wots_base_w_csum(msg, steps);
    uint8_t sk_adrs[32], adrs[32];
    memcpy(sk_adrs, adrs_in, 32);
    adrs_set_type(sk_adrs, SLH_ADRS_WOTS_PRF);
    memcpy(sk_adrs + 20, adrs_in + 20, 4);
    memcpy(adrs, adrs_in, 32);
    for (int i = 0; i < SLH_LEN; i++) {
        uint8_t sk_i[SLH_N];
        adrs_set_chain(sk_adrs, (uint32_t)i);
        adrs_set_hash(sk_adrs, 0);
        if (!slh_prf(p, pk_seed, sk_seed, sk_adrs, sk_i)) {
            vss_secure_zero(sk_i, SLH_N); return false;
        }
        adrs_set_chain(adrs, (uint32_t)i);
        if (!wots_chain(p, sig + i * SLH_N, sk_i, 0, steps[i], pk_seed, adrs)) {
            vss_secure_zero(sk_i, SLH_N); return false;
        }
        vss_secure_zero(sk_i, SLH_N);
    }
    return true;
}

static bool wots_pk_from_sig(const SlhParams *p, uint8_t pk[SLH_N],
                             const uint8_t sig[SLH_LEN * SLH_N], const uint8_t msg[SLH_N],
                             const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    int steps[SLH_LEN];
    wots_base_w_csum(msg, steps);
    uint8_t adrs[32], pk_adrs[32];
    memcpy(adrs, adrs_in, 32);
    uint8_t tmp[SLH_LEN * SLH_N];
    for (int i = 0; i < SLH_LEN; i++) {
        adrs_set_chain(adrs, (uint32_t)i);
        if (!wots_chain(p, tmp + i * SLH_N, sig + i * SLH_N, steps[i], 15 - steps[i], pk_seed, adrs)) return false;
    }
    memcpy(pk_adrs, adrs_in, 32);
    adrs_set_type(pk_adrs, SLH_ADRS_WOTS_PK);
    memcpy(pk_adrs + 20, adrs_in + 20, 4);
    return slh_th(p, pk_seed, pk_adrs, tmp, sizeof(tmp), pk);
}

/* XMSS */
static bool xmss_node(const SlhParams *p, uint8_t node[SLH_N],
                      const uint8_t sk_seed[SLH_N], uint32_t idx, uint32_t z,
                      const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    if (z == 0) {
        uint8_t adrs[32];
        memcpy(adrs, adrs_in, 32);
        adrs_set_type(adrs, SLH_ADRS_WOTS_HASH);
        adrs_set_kp(adrs, idx);
        return wots_pk_gen(p, node, sk_seed, pk_seed, adrs);
    } else {
        uint8_t pair[2 * SLH_N];
        if (!xmss_node(p, pair, sk_seed, 2 * idx, z - 1, pk_seed, adrs_in)) return false;
        if (!xmss_node(p, pair + SLH_N, sk_seed, 2 * idx + 1, z - 1, pk_seed, adrs_in)) return false;
        uint8_t adrs[32];
        memcpy(adrs, adrs_in, 32);
        adrs_set_type(adrs, SLH_ADRS_TREE);
        adrs_set_tree_height(adrs, z);
        adrs_set_tree_index(adrs, idx);
        return slh_th(p, pk_seed, adrs, pair, sizeof(pair), node);
    }
}

static bool xmss_sign(const SlhParams *p, uint8_t *sig, const uint8_t msg[SLH_N],
                      const uint8_t sk_seed[SLH_N], uint32_t idx,
                      const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    uint8_t adrs[32];
    memcpy(adrs, adrs_in, 32);
    adrs_set_type(adrs, SLH_ADRS_WOTS_HASH);
    adrs_set_kp(adrs, idx);
    if (!wots_sign(p, sig, msg, sk_seed, pk_seed, adrs)) return false;
    uint8_t *auth = sig + SLH_LEN * SLH_N;
    for (int j = 0; j < p->hp; j++) {
        uint32_t k = (idx >> j) ^ 1U;
        if (!xmss_node(p, auth + j * SLH_N, sk_seed, k, (uint32_t)j, pk_seed, adrs_in)) return false;
    }
    return true;
}

static bool xmss_pk_from_sig(const SlhParams *p, uint8_t root[SLH_N],
                             uint32_t idx, const uint8_t *sig, const uint8_t msg[SLH_N],
                             const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    uint8_t adrs[32];
    memcpy(adrs, adrs_in, 32);
    adrs_set_type(adrs, SLH_ADRS_WOTS_HASH);
    adrs_set_kp(adrs, idx);
    uint8_t node[SLH_N];
    if (!wots_pk_from_sig(p, node, sig, msg, pk_seed, adrs)) return false;

    const uint8_t *auth = sig + SLH_LEN * SLH_N;
    adrs_set_type(adrs, SLH_ADRS_TREE);
    for (int k = 0; k < p->hp; k++) {
        adrs_set_tree_height(adrs, (uint32_t)(k + 1));
        uint8_t pair[2 * SLH_N];
        if ((idx & 1U) == 0) {
            memcpy(pair, node, SLH_N);
            memcpy(pair + SLH_N, auth + k * SLH_N, SLH_N);
        } else {
            memcpy(pair, auth + k * SLH_N, SLH_N);
            memcpy(pair + SLH_N, node, SLH_N);
        }
        idx >>= 1;
        adrs_set_tree_index(adrs, idx);
        if (!slh_th(p, pk_seed, adrs, pair, sizeof(pair), node)) return false;
    }
    memcpy(root, node, SLH_N);
    return true;
}

/* FORS */
static bool fors_sk_gen(const SlhParams *p, uint8_t out[SLH_N],
                        const uint8_t sk_seed[SLH_N], const uint8_t pk_seed[SLH_N],
                        const uint8_t adrs_in[32], uint32_t idx) {
    uint8_t sk_adrs[32];
    memcpy(sk_adrs, adrs_in, 32);
    adrs_set_type(sk_adrs, SLH_ADRS_FORS_PRF);
    memcpy(sk_adrs + 20, adrs_in + 20, 4);
    adrs_set_tree_index(sk_adrs, idx);
    return slh_prf(p, pk_seed, sk_seed, sk_adrs, out);
}

static bool fors_node(const SlhParams *p, uint8_t node[SLH_N],
                      const uint8_t sk_seed[SLH_N], uint32_t idx, uint32_t z,
                      const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    if (z == 0) {
        uint8_t sk_val[SLH_N], adrs[32];
        if (!fors_sk_gen(p, sk_val, sk_seed, pk_seed, adrs_in, idx)) {
            vss_secure_zero(sk_val, SLH_N); return false;
        }
        memcpy(adrs, adrs_in, 32);
        adrs_set_tree_height(adrs, 0);
        adrs_set_tree_index(adrs, idx);
        bool ok = slh_th(p, pk_seed, adrs, sk_val, SLH_N, node);
        vss_secure_zero(sk_val, SLH_N);
        return ok;
    } else {
        uint8_t pair[2 * SLH_N];
        if (!fors_node(p, pair, sk_seed, 2 * idx, z - 1, pk_seed, adrs_in)) return false;
        if (!fors_node(p, pair + SLH_N, sk_seed, 2 * idx + 1, z - 1, pk_seed, adrs_in)) return false;
        uint8_t adrs[32];
        memcpy(adrs, adrs_in, 32);
        adrs_set_tree_height(adrs, z);
        adrs_set_tree_index(adrs, idx);
        return slh_th(p, pk_seed, adrs, pair, sizeof(pair), node);
    }
}

static void fors_base_2b(const uint8_t *x, int b, int out_len, uint32_t *out) {
    int in_idx = 0, bits = 0;
    uint32_t total = 0;
    for (int i = 0; i < out_len; i++) {
        while (bits < b) {
            total = (total << 8) | x[in_idx++];
            bits += 8;
        }
        bits -= b;
        out[i] = (total >> bits) & ((1U << b) - 1U);
    }
}

static bool fors_sign(const SlhParams *p, uint8_t *sig, const uint8_t *md,
                      const uint8_t sk_seed[SLH_N], const uint8_t pk_seed[SLH_N],
                      const uint8_t adrs_in[32]) {
    uint32_t indices[33];
    fors_base_2b(md, p->a, p->k, indices);
    size_t step = (size_t)(1 + p->a) * SLH_N;
    for (int i = 0; i < p->k; i++) {
        uint32_t idx = (uint32_t)(i * (1 << p->a)) + indices[i];
        if (!fors_sk_gen(p, sig + (size_t)i * step, sk_seed, pk_seed, adrs_in, idx)) return false;
        for (int j = 0; j < p->a; j++) {
            uint32_t s_idx = (indices[i] >> j) ^ 1U;
            uint32_t node_idx = (uint32_t)(i * (1 << (p->a - j))) + s_idx;
            if (!fors_node(p, sig + (size_t)i * step + (size_t)(1 + j) * SLH_N,
                           sk_seed, node_idx, (uint32_t)j, pk_seed, adrs_in)) return false;
        }
    }
    return true;
}

static bool fors_pk_from_sig(const SlhParams *p, uint8_t pk[SLH_N],
                             const uint8_t *sig, const uint8_t *md,
                             const uint8_t pk_seed[SLH_N], const uint8_t adrs_in[32]) {
    uint32_t indices[33];
    fors_base_2b(md, p->a, p->k, indices);
    uint8_t roots[33 * SLH_N];
    uint8_t adrs[32];
    memcpy(adrs, adrs_in, 32);
    size_t step = (size_t)(1 + p->a) * SLH_N;

    for (int i = 0; i < p->k; i++) {
        const uint8_t *sk_i = sig + (size_t)i * step;
        const uint8_t *auth = sk_i + SLH_N;
        uint32_t idx = (uint32_t)(i * (1 << p->a)) + indices[i];
        uint8_t node[SLH_N];
        adrs_set_tree_height(adrs, 0);
        adrs_set_tree_index(adrs, idx);
        if (!slh_th(p, pk_seed, adrs, sk_i, SLH_N, node)) return false;

        for (int j = 0; j < p->a; j++) {
            adrs_set_tree_height(adrs, (uint32_t)(j + 1));
            uint8_t pair[2 * SLH_N];
            if (((indices[i] >> j) & 1U) == 0) {
                memcpy(pair, node, SLH_N);
                memcpy(pair + SLH_N, auth + j * SLH_N, SLH_N);
            } else {
                memcpy(pair, auth + j * SLH_N, SLH_N);
                memcpy(pair + SLH_N, node, SLH_N);
            }
            idx >>= 1;
            adrs_set_tree_index(adrs, idx);
            if (!slh_th(p, pk_seed, adrs, pair, sizeof(pair), node)) return false;
        }
        memcpy(roots + i * SLH_N, node, SLH_N);
    }

    uint8_t pk_adrs[32];
    memcpy(pk_adrs, adrs_in, 32);
    adrs_set_type(pk_adrs, SLH_ADRS_FORS_ROOTS);
    memcpy(pk_adrs + 20, adrs_in + 20, 4);
    return slh_th(p, pk_seed, pk_adrs, roots, (size_t)p->k * SLH_N, pk);
}

/* Public API */
bool vss_slhdsa_keygen_derand(VSS_SlhDsaParam param, uint8_t *pk, uint8_t *sk,
                              const uint8_t sk_seed[16], const uint8_t sk_prf[16],
                              const uint8_t pk_seed[16]) {
    SlhParams p;
    if (!pk || !sk || !sk_seed || !sk_prf || !pk_seed || !slh_get_params(param, &p)) return false;

    uint8_t adrs[32];
    memset(adrs, 0, sizeof(adrs));
    adrs_set_layer(adrs, (uint32_t)(p.d - 1));
    uint8_t pk_root[SLH_N];
    if (!xmss_node(&p, pk_root, sk_seed, 0, (uint32_t)p.hp, pk_seed, adrs)) return false;

    memcpy(pk, pk_seed, SLH_N);
    memcpy(pk + SLH_N, pk_root, SLH_N);
    memcpy(sk, sk_seed, SLH_N);
    memcpy(sk + SLH_N, sk_prf, SLH_N);
    memcpy(sk + 2 * SLH_N, pk_seed, SLH_N);
    memcpy(sk + 3 * SLH_N, pk_root, SLH_N);
    return true;
}

bool vss_slhdsa_keygen(VSS_SlhDsaParam param, uint8_t *pk, uint8_t *sk) {
    uint8_t seeds[48];
    if (!vss_csprng(seeds, sizeof(seeds))) return false;
    bool ok = vss_slhdsa_keygen_derand(param, pk, sk, seeds, seeds + 16, seeds + 32);
    vss_secure_zero(seeds, sizeof(seeds));
    return ok;
}

static uint8_t *build_m_prime(const uint8_t *msg, size_t msg_len,
                              const uint8_t *ctx, size_t ctx_len, size_t *out_len) {
    *out_len = 2 + ctx_len + msg_len;
    uint8_t *m_prime = (uint8_t *)malloc(*out_len);
    if (!m_prime) return NULL;
    m_prime[0] = 0x00;
    m_prime[1] = (uint8_t)ctx_len;
    if (ctx_len > 0) memcpy(m_prime + 2, ctx, ctx_len);
    if (msg_len > 0) memcpy(m_prime + 2 + ctx_len, msg, msg_len);
    return m_prime;
}

static void parse_digest_indices(const SlhParams *p, const uint8_t *digest,
                                 const uint8_t **md_out, uint64_t *idx_tree, uint32_t *idx_leaf) {
    size_t ka_bytes = (size_t)((p->k * p->a + 7) / 8);
    size_t tree_bytes = (size_t)((p->h - p->hp + 7) / 8);
    size_t leaf_bytes = (size_t)((p->hp + 7) / 8);
    *md_out = digest;

    uint64_t t = 0;
    for (size_t i = 0; i < tree_bytes; i++) t = (t << 8) | digest[ka_bytes + i];
    uint64_t tree_mask = ((p->h - p->hp) >= 64) ? ~0ULL : ((1ULL << (p->h - p->hp)) - 1ULL);
    *idx_tree = t & tree_mask;

    uint32_t l = 0;
    for (size_t i = 0; i < leaf_bytes; i++) l = (l << 8) | digest[ka_bytes + tree_bytes + i];
    *idx_leaf = l & ((1U << p->hp) - 1U);
}

bool vss_slhdsa_sign_internal(VSS_SlhDsaParam param, uint8_t *sig, size_t *sig_len,
                              const uint8_t *msg, size_t msg_len,
                              const uint8_t *ctx, size_t ctx_len,
                              const uint8_t *addrnd, const uint8_t *sk) {
    SlhParams p;
    if (!sig || !sig_len || (!msg && msg_len > 0) || (!ctx && ctx_len > 0) ||
        ctx_len > 255 || !sk || !slh_get_params(param, &p)) {
        return false;
    }

    const uint8_t *sk_seed = sk;
    const uint8_t *sk_prf  = sk + SLH_N;
    const uint8_t *pk_seed = sk + 2 * SLH_N;
    const uint8_t *pk_root = sk + 3 * SLH_N;

    size_t m_prime_len = 0;
    uint8_t *m_prime = build_m_prime(msg, msg_len, ctx, ctx_len, &m_prime_len);
    if (!m_prime) return false;

    const uint8_t *opt_rand = addrnd ? addrnd : pk_seed;
    uint8_t R[SLH_N];
    if (!slh_prf_msg(&p, sk_prf, opt_rand, m_prime, m_prime_len, R)) {
        vss_secure_zero(m_prime, m_prime_len); free(m_prime); return false;
    }
    memcpy(sig, R, SLH_N);

    uint8_t digest[64];
    bool h_ok = slh_h_msg(&p, R, pk_seed, pk_root, m_prime, m_prime_len, digest);
    vss_secure_zero(m_prime, m_prime_len);
    free(m_prime);
    if (!h_ok) return false;

    const uint8_t *md = NULL;
    uint64_t idx_tree = 0;
    uint32_t idx_leaf = 0;
    parse_digest_indices(&p, digest, &md, &idx_tree, &idx_leaf);

    uint8_t adrs[32];
    memset(adrs, 0, sizeof(adrs));
    adrs_set_tree(adrs, idx_tree);
    adrs_set_type(adrs, SLH_ADRS_FORS_TREE);
    adrs_set_kp(adrs, idx_leaf);

    size_t off = SLH_N;
    if (!fors_sign(&p, sig + off, md, sk_seed, pk_seed, adrs)) return false;
    uint8_t pk_fors[SLH_N];
    if (!fors_pk_from_sig(&p, pk_fors, sig + off, md, pk_seed, adrs)) return false;
    off += (size_t)p.k * (size_t)(1 + p.a) * SLH_N;

    /* Hypertree sign */
    uint8_t node[SLH_N];
    memcpy(node, pk_fors, SLH_N);
    size_t xmss_sig_bytes = (size_t)(SLH_LEN + p.hp) * SLH_N;
    for (int j = 0; j < p.d; j++) {
        memset(adrs, 0, sizeof(adrs));
        adrs_set_layer(adrs, (uint32_t)j);
        adrs_set_tree(adrs, idx_tree);
        if (!xmss_sign(&p, sig + off, node, sk_seed, idx_leaf, pk_seed, adrs)) return false;
        if (j < p.d - 1) {
            if (!xmss_pk_from_sig(&p, node, idx_leaf, sig + off, node, pk_seed, adrs)) return false;
            idx_leaf = (uint32_t)(idx_tree & ((1ULL << p.hp) - 1ULL));
            idx_tree >>= p.hp;
        }
        off += xmss_sig_bytes;
    }

    *sig_len = p.sig_bytes;
    return true;
}

bool vss_slhdsa_sign(VSS_SlhDsaParam param, uint8_t *sig, size_t *sig_len,
                     const uint8_t *msg, size_t msg_len, const uint8_t *sk) {
    uint8_t addrnd[SLH_N];
    if (!vss_csprng(addrnd, SLH_N)) return false;
    bool ok = vss_slhdsa_sign_internal(param, sig, sig_len, msg, msg_len, NULL, 0, addrnd, sk);
    vss_secure_zero(addrnd, sizeof(addrnd));
    return ok;
}

bool vss_slhdsa_verify(VSS_SlhDsaParam param, const uint8_t *sig, size_t sig_len,
                       const uint8_t *msg, size_t msg_len,
                       const uint8_t *ctx, size_t ctx_len,
                       const uint8_t *pk) {
    SlhParams p;
    if (!sig || !pk || (!msg && msg_len > 0) || (!ctx && ctx_len > 0) ||
        ctx_len > 255 || !slh_get_params(param, &p) || sig_len != p.sig_bytes) {
        return false;
    }

    const uint8_t *pk_seed = pk;
    const uint8_t *pk_root = pk + SLH_N;
    const uint8_t *R = sig;

    size_t m_prime_len = 0;
    uint8_t *m_prime = build_m_prime(msg, msg_len, ctx, ctx_len, &m_prime_len);
    if (!m_prime) return false;

    uint8_t digest[64];
    bool h_ok = slh_h_msg(&p, R, pk_seed, pk_root, m_prime, m_prime_len, digest);
    free(m_prime);
    if (!h_ok) return false;

    const uint8_t *md = NULL;
    uint64_t idx_tree = 0;
    uint32_t idx_leaf = 0;
    parse_digest_indices(&p, digest, &md, &idx_tree, &idx_leaf);

    uint8_t adrs[32];
    memset(adrs, 0, sizeof(adrs));
    adrs_set_tree(adrs, idx_tree);
    adrs_set_type(adrs, SLH_ADRS_FORS_TREE);
    adrs_set_kp(adrs, idx_leaf);

    size_t off = SLH_N;
    uint8_t node[SLH_N];
    if (!fors_pk_from_sig(&p, node, sig + off, md, pk_seed, adrs)) return false;
    off += (size_t)p.k * (size_t)(1 + p.a) * SLH_N;

    size_t xmss_sig_bytes = (size_t)(SLH_LEN + p.hp) * SLH_N;
    for (int j = 0; j < p.d; j++) {
        memset(adrs, 0, sizeof(adrs));
        adrs_set_layer(adrs, (uint32_t)j);
        adrs_set_tree(adrs, idx_tree);
        if (!xmss_pk_from_sig(&p, node, idx_leaf, sig + off, node, pk_seed, adrs)) return false;
        idx_leaf = (uint32_t)(idx_tree & ((1ULL << p.hp) - 1ULL));
        idx_tree >>= p.hp;
        off += xmss_sig_bytes;
    }

    return vss_ct_memeq(node, pk_root, SLH_N);
}
