#include "pqc.h"
#include <stdlib.h>
#include <string.h>

/* ═══════════════════════════════════════════════════════════════════════════
 * NIST FIPS 204: ML-DSA (44, 65, 87) — Pure ISO C99 Implementation
 * ═══════════════════════════════════════════════════════════════════════════ */

#define MLDSA_N 256
#define MLDSA_Q 8380417
#define MLDSA_D 13
#define MLDSA_QINV 58728449 /* q^-1 mod 2^32 */
#define MLDSA_MAX_K 8
#define MLDSA_MAX_L 7

typedef struct { int32_t coeffs[MLDSA_N]; } DSAPoly;
typedef struct { DSAPoly vec[MLDSA_MAX_L]; } DSAPolyVecL;
typedef struct { DSAPoly vec[MLDSA_MAX_K]; } DSAPolyVecK;

typedef struct {
    int level;
    int k;
    int l;
    int eta;
    int tau;
    int beta;
    int32_t gamma1;
    int32_t gamma2;
    int omega;
    size_t lambda_bytes;
    size_t polyeta_bytes;
    size_t polyz_bytes;
    size_t polyw1_bytes;
    size_t pk_bytes;
    size_t sk_bytes;
    size_t sig_bytes;
} MLDSAParams;

static bool mldsa_get_params(int level, MLDSAParams *p) {
    if (!p) return false;
    if (level == 44) {
        p->level = 44; p->k = 4; p->l = 4; p->eta = 2; p->tau = 39;
        p->beta = 78; p->gamma1 = (1 << 17); p->gamma2 = (MLDSA_Q - 1) / 88;
        p->omega = 80; p->lambda_bytes = 32;
        p->polyeta_bytes = 96; p->polyz_bytes = 576; p->polyw1_bytes = 192;
        p->pk_bytes = VSS_MLDSA44_PK_BYTES;
        p->sk_bytes = VSS_MLDSA44_SK_BYTES;
        p->sig_bytes = VSS_MLDSA44_SIG_BYTES;
        return true;
    } else if (level == 65) {
        p->level = 65; p->k = 6; p->l = 5; p->eta = 4; p->tau = 49;
        p->beta = 196; p->gamma1 = (1 << 19); p->gamma2 = (MLDSA_Q - 1) / 32;
        p->omega = 55; p->lambda_bytes = 48;
        p->polyeta_bytes = 128; p->polyz_bytes = 640; p->polyw1_bytes = 128;
        p->pk_bytes = VSS_MLDSA65_PK_BYTES;
        p->sk_bytes = VSS_MLDSA65_SK_BYTES;
        p->sig_bytes = VSS_MLDSA65_SIG_BYTES;
        return true;
    } else if (level == 87) {
        p->level = 87; p->k = 8; p->l = 7; p->eta = 2; p->tau = 60;
        p->beta = 120; p->gamma1 = (1 << 19); p->gamma2 = (MLDSA_Q - 1) / 32;
        p->omega = 75; p->lambda_bytes = 64;
        p->polyeta_bytes = 96; p->polyz_bytes = 640; p->polyw1_bytes = 128;
        p->pk_bytes = VSS_MLDSA87_PK_BYTES;
        p->sk_bytes = VSS_MLDSA87_SK_BYTES;
        p->sig_bytes = VSS_MLDSA87_SIG_BYTES;
        return true;
    }
    return false;
}

static const int32_t dsa_zetas[MLDSA_N] = {
    0, 25847, -2608894, -518909, 237124, -777960, -876248, 466468,
    1826347, 2353451, -359251, -2091905, 3119733, -2884855, 3111497, 2680103,
    2725464, 1024112, -1079900, 3585928, -549488, -1119584, 2619752, -2108549,
    -2118186, -3859737, -1399561, -3277672, 1757237, -19422, 4010497, 280005,
    2706023, 95776, 3077325, 3530437, -1661693, -3592148, -2537516, 3915439,
    -3861115, -3043716, 3574422, -2867647, 3539968, -300467, 2348700, -539299,
    -1699267, -1643818, 3505694, -3821735, 3507263, -2140649, -1600420, 3699596,
    811944, 531354, 954230, 3881043, 3900724, -2556880, 2071892, -2797779,
    -3930395, -1528703, -3677745, -3041255, -1452451, 3475950, 2176455, -1585221,
    -1257611, 1939314, -4083598, -1000202, -3190144, -3157330, -3632928, 126922,
    3412210, -983419, 2147896, 2715295, -2967645, -3693493, -411027, -2477047,
    -671102, -1228525, -22981, -1308169, -381987, 1349076, 1852771, -1430430,
    -3343383, 264944, 508951, 3097992, 44288, -1100098, 904516, 3958618,
    -3724342, -8578, 1653064, -3249728, 2389356, -210977, 759969, -1316856,
    189548, -3553272, 3159746, -1851402, -2409325, -177440, 1315589, 1341330,
    1285669, -1584928, -812732, -1439742, -3019102, -3881060, -3628969, 3839961,
    2091667, 3407706, 2316500, 3817976, -3342478, 2244091, -2446433, -3562462,
    266997, 2434439, -1235728, 3513181, -3520352, -3759364, -1197226, -3193378,
    900702, 1859098, 909542, 819034, 495491, -1613174, -43260, -522500,
    -655327, -3122442, 2031748, 3207046, -3556995, -525098, -768622, -3595838,
    342297, 286988, -2437823, 4108315, 3437287, -3342277, 1735879, 203044,
    2842341, 2691481, -2590150, 1265009, 4055324, 1247620, 2486353, 1595974,
    -3767016, 1250494, 2635921, -3548272, -2994039, 1869119, 1903435, -1050970,
    -1333058, 1237275, -3318210, -1430225, -451100, 1312455, 3306115, -1962642,
    -1279661, 1917081, -2546312, -1374803, 1500165, 777191, 2235880, 3406031,
    -542412, -2831860, -1671176, -1846953, -2584293, -3724270, 594136, -3776993,
    -2013608, 2432395, 2454455, -164721, 1957272, 3369112, 185531, -1207385,
    -3183426, 162844, 1616392, 3014001, 810149, 1652634, -3694233, -1799107,
    -3038916, 3523897, 3866901, 269760, 2213111, -975884, 1717735, 472078,
    -426683, 1723600, -1803090, 1910376, -1667432, -1104333, -260646, -3833893,
    -2939036, -2235985, -420899, -2286327, 183443, -976891, 1612842, -3545687,
    -554416, 3919660, -48306, -1362209, 3937738, 1400424, -846154, 1976782
};

static int32_t dsa_mont_reduce(int64_t a) {
    int32_t t = (int32_t)((uint64_t)a * (uint64_t)MLDSA_QINV);
    return (int32_t)((a - (int64_t)t * MLDSA_Q) >> 32);
}

static int32_t dsa_reduce32(int32_t a) {
    int32_t t = (a + (1 << 22)) >> 23;
    return a - t * MLDSA_Q;
}

static int32_t dsa_caddq(int32_t a) {
    a += (a >> 31) & MLDSA_Q;
    return a;
}

static void dsa_poly_reduce(DSAPoly *a) {
    for (int i = 0; i < MLDSA_N; i++) a->coeffs[i] = dsa_reduce32(a->coeffs[i]);
}

static void dsa_poly_caddq(DSAPoly *a) {
    for (int i = 0; i < MLDSA_N; i++) a->coeffs[i] = dsa_caddq(a->coeffs[i]);
}

static void dsa_poly_add(DSAPoly *c, const DSAPoly *a, const DSAPoly *b) {
    for (int i = 0; i < MLDSA_N; i++) c->coeffs[i] = a->coeffs[i] + b->coeffs[i];
}

static void dsa_poly_sub(DSAPoly *c, const DSAPoly *a, const DSAPoly *b) {
    for (int i = 0; i < MLDSA_N; i++) c->coeffs[i] = a->coeffs[i] - b->coeffs[i];
}

static void dsa_poly_shiftl(DSAPoly *a) {
    for (int i = 0; i < MLDSA_N; i++) a->coeffs[i] <<= MLDSA_D;
}

static void dsa_poly_ntt(DSAPoly *a_in) {
    int32_t *a = a_in->coeffs;
    unsigned int k = 0;
    for (unsigned int len = 128; len > 0; len >>= 1) {
        for (unsigned int start = 0; start < MLDSA_N; start += 2 * len) {
            int32_t zeta = dsa_zetas[++k];
            for (unsigned int j = start; j < start + len; j++) {
                int32_t t = dsa_mont_reduce((int64_t)zeta * a[j + len]);
                a[j + len] = a[j] - t;
                a[j] = a[j] + t;
            }
        }
    }
}

static void dsa_poly_invntt_tomont(DSAPoly *a_in) {
    int32_t *a = a_in->coeffs;
    const int32_t f = 41978; /* mont^2/256 */
    unsigned int k = 256;
    for (unsigned int len = 1; len < MLDSA_N; len <<= 1) {
        for (unsigned int start = 0; start < MLDSA_N; start += 2 * len) {
            int32_t zeta = -dsa_zetas[--k];
            for (unsigned int j = start; j < start + len; j++) {
                int32_t t = a[j];
                a[j] = t + a[j + len];
                a[j + len] = t - a[j + len];
                a[j + len] = dsa_mont_reduce((int64_t)zeta * a[j + len]);
            }
        }
    }
    for (int j = 0; j < MLDSA_N; j++) {
        a[j] = dsa_mont_reduce((int64_t)f * a[j]);
    }
}

static void dsa_poly_pointwise_mont(DSAPoly *c, const DSAPoly *a, const DSAPoly *b) {
    for (int i = 0; i < MLDSA_N; i++) {
        c->coeffs[i] = dsa_mont_reduce((int64_t)a->coeffs[i] * b->coeffs[i]);
    }
}

static int32_t dsa_power2round(int32_t *a0, int32_t a) {
    int32_t a1 = (a + (1 << (MLDSA_D - 1)) - 1) >> MLDSA_D;
    *a0 = a - (a1 << MLDSA_D);
    return a1;
}

static int32_t dsa_decompose(int32_t *a0, int32_t a, int32_t gamma2) {
    int32_t a1 = (a + 127) >> 7;
    if (gamma2 == (MLDSA_Q - 1) / 32) {
        a1 = (a1 * 1025 + (1 << 21)) >> 22;
        a1 &= 15;
    } else {
        a1 = (a1 * 11275 + (1 << 23)) >> 24;
        a1 ^= ((43 - a1) >> 31) & a1;
    }
    *a0 = a - a1 * 2 * gamma2;
    *a0 -= (((MLDSA_Q - 1) / 2 - *a0) >> 31) & MLDSA_Q;
    return a1;
}

static unsigned int dsa_make_hint(int32_t a0, int32_t a1, int32_t gamma2) {
    if (a0 > gamma2 || a0 < -gamma2 || (a0 == -gamma2 && a1 != 0)) return 1;
    return 0;
}

static int32_t dsa_use_hint(int32_t a, unsigned int hint, int32_t gamma2) {
    int32_t a0, a1;
    a1 = dsa_decompose(&a0, a, gamma2);
    if (hint == 0) return a1;
    if (gamma2 == (MLDSA_Q - 1) / 32) {
        return (a0 > 0) ? ((a1 + 1) & 15) : ((a1 - 1) & 15);
    } else {
        if (a0 > 0) return (a1 == 43) ? 0 : a1 + 1;
        return (a1 == 0) ? 43 : a1 - 1;
    }
}

static bool dsa_poly_chknorm(const DSAPoly *a, int32_t B) {
    if (B > (MLDSA_Q - 1) / 8) return true;
    uint32_t bad = 0;
    for (int i = 0; i < MLDSA_N; i++) {
        int32_t t = a->coeffs[i] >> 31;
        t = a->coeffs[i] - (t & (2 * a->coeffs[i]));
        /* Set MSB of bad if t >= B (i.e. B - 1 - t < 0) without branching */
        bad |= (uint32_t)(B - 1 - t) >> 31;
    }
    return bad != 0;
}

static void dsa_poly_uniform(DSAPoly *a, const uint8_t seed[32], uint16_t nonce) {
    uint8_t ext[34], xof_buf[840]; /* 5 * 168 */
    memcpy(ext, seed, 32);
    ext[32] = (uint8_t)(nonce & 0xFF);
    ext[33] = (uint8_t)(nonce >> 8);
    vss_shake128(ext, 34, xof_buf, sizeof(xof_buf));
    int ctr = 0, pos = 0;
    while (ctr < MLDSA_N && pos + 3 <= (int)sizeof(xof_buf)) {
        uint32_t t = (uint32_t)xof_buf[pos] | ((uint32_t)xof_buf[pos + 1] << 8) |
                     ((uint32_t)(xof_buf[pos + 2] & 0x7F) << 16);
        pos += 3;
        if (t < (uint32_t)MLDSA_Q) a->coeffs[ctr++] = (int32_t)t;
    }
}

static void dsa_poly_uniform_eta(DSAPoly *a, const uint8_t seed[64], uint16_t nonce, int eta) {
    uint8_t ext[66], xof_buf[408]; /* 3 * 136 */
    memcpy(ext, seed, 64);
    ext[64] = (uint8_t)(nonce & 0xFF);
    ext[65] = (uint8_t)(nonce >> 8);
    vss_shake256(ext, 66, xof_buf, sizeof(xof_buf));
    int ctr = 0;
    size_t pos = 0;
    while (ctr < MLDSA_N && pos < sizeof(xof_buf)) {
        uint32_t t0 = xof_buf[pos] & 0x0F;
        uint32_t t1 = xof_buf[pos] >> 4;
        pos++;
        if (eta == 2) {
            if (t0 < 15) {
                t0 = t0 - (205 * t0 >> 10) * 5;
                a->coeffs[ctr++] = (int32_t)(2 - t0);
            }
            if (ctr < MLDSA_N && t1 < 15) {
                t1 = t1 - (205 * t1 >> 10) * 5;
                a->coeffs[ctr++] = (int32_t)(2 - t1);
            }
        } else {
            if (t0 < 9) a->coeffs[ctr++] = (int32_t)(4 - t0);
            if (ctr < MLDSA_N && t1 < 9) a->coeffs[ctr++] = (int32_t)(4 - t1);
        }
    }
    vss_secure_zero(ext, sizeof(ext));
    vss_secure_zero(xof_buf, sizeof(xof_buf));
}

static void dsa_poly_uniform_gamma1(DSAPoly *a, const uint8_t seed[64], uint16_t nonce, int32_t gamma1) {
    uint8_t ext[66], buf[680]; /* 5 * 136 = 680 >= 640 */
    memcpy(ext, seed, 64);
    ext[64] = (uint8_t)(nonce & 0xFF);
    ext[65] = (uint8_t)(nonce >> 8);
    size_t need = (gamma1 == (1 << 17)) ? 576 : 640;
    vss_shake256(ext, 66, buf, need);
    if (gamma1 == (1 << 17)) {
        for (int i = 0; i < MLDSA_N / 4; i++) {
            a->coeffs[4 * i + 0] = (int32_t)(buf[9 * i + 0] | ((uint32_t)buf[9 * i + 1] << 8) | (((uint32_t)buf[9 * i + 2] & 0x03) << 16));
            a->coeffs[4 * i + 1] = (int32_t)((buf[9 * i + 2] >> 2) | ((uint32_t)buf[9 * i + 3] << 6) | (((uint32_t)buf[9 * i + 4] & 0x0F) << 14));
            a->coeffs[4 * i + 2] = (int32_t)((buf[9 * i + 4] >> 4) | ((uint32_t)buf[9 * i + 5] << 4) | (((uint32_t)buf[9 * i + 6] & 0x3F) << 12));
            a->coeffs[4 * i + 3] = (int32_t)((buf[9 * i + 6] >> 6) | ((uint32_t)buf[9 * i + 7] << 2) | ((uint32_t)buf[9 * i + 8] << 10));
            for (int j = 0; j < 4; j++) a->coeffs[4 * i + j] = gamma1 - a->coeffs[4 * i + j];
        }
    } else {
        for (int i = 0; i < MLDSA_N / 2; i++) {
            a->coeffs[2 * i + 0] = (int32_t)(buf[5 * i + 0] | ((uint32_t)buf[5 * i + 1] << 8) | (((uint32_t)buf[5 * i + 2] & 0x0F) << 16));
            a->coeffs[2 * i + 1] = (int32_t)((buf[5 * i + 2] >> 4) | ((uint32_t)buf[5 * i + 3] << 4) | ((uint32_t)buf[5 * i + 4] << 12));
            a->coeffs[2 * i + 0] = gamma1 - a->coeffs[2 * i + 0];
            a->coeffs[2 * i + 1] = gamma1 - a->coeffs[2 * i + 1];
        }
    }
    vss_secure_zero(ext, sizeof(ext));
    vss_secure_zero(buf, sizeof(buf));
}

static void dsa_poly_challenge(DSAPoly *c, const uint8_t *seed, size_t seed_len, int tau) {
    uint8_t buf[272]; /* 2 * 136 */
    vss_shake256(seed, seed_len, buf, sizeof(buf));
    uint64_t signs = 0;
    for (int i = 0; i < 8; i++) signs |= (uint64_t)buf[i] << (8 * i);
    for (int i = 0; i < MLDSA_N; i++) c->coeffs[i] = 0;
    size_t pos = 8;
    for (int i = MLDSA_N - tau; i < MLDSA_N; i++) {
        int b;
        do {
            if (pos >= sizeof(buf)) return;
            b = buf[pos++];
        } while (b > i);
        c->coeffs[i] = c->coeffs[b];
        c->coeffs[b] = 1 - 2 * (int32_t)(signs & 1);
        signs >>= 1;
    }
}

/* Bit packing */
static void dsa_polyeta_pack(uint8_t *r, const DSAPoly *a, int eta) {
    if (eta == 2) {
        for (int i = 0; i < MLDSA_N / 8; i++) {
            uint8_t t[8];
            for (int j = 0; j < 8; j++) t[j] = (uint8_t)(eta - a->coeffs[8 * i + j]);
            r[3 * i + 0] = (uint8_t)((t[0] >> 0) | (t[1] << 3) | (t[2] << 6));
            r[3 * i + 1] = (uint8_t)((t[2] >> 2) | (t[3] << 1) | (t[4] << 4) | (t[5] << 7));
            r[3 * i + 2] = (uint8_t)((t[5] >> 1) | (t[6] << 2) | (t[7] << 5));
        }
    } else {
        for (int i = 0; i < MLDSA_N / 2; i++) {
            uint32_t t0 = (uint32_t)(eta - a->coeffs[2 * i + 0]);
            uint32_t t1 = (uint32_t)(eta - a->coeffs[2 * i + 1]);
            r[i] = (uint8_t)(t0 | (t1 << 4));
        }
    }
}

static void dsa_polyeta_unpack(DSAPoly *r, const uint8_t *a, int eta) {
    if (eta == 2) {
        for (int i = 0; i < MLDSA_N / 8; i++) {
            r->coeffs[8 * i + 0] = (a[3 * i + 0] >> 0) & 7;
            r->coeffs[8 * i + 1] = (a[3 * i + 0] >> 3) & 7;
            r->coeffs[8 * i + 2] = ((a[3 * i + 0] >> 6) | (a[3 * i + 1] << 2)) & 7;
            r->coeffs[8 * i + 3] = (a[3 * i + 1] >> 1) & 7;
            r->coeffs[8 * i + 4] = (a[3 * i + 1] >> 4) & 7;
            r->coeffs[8 * i + 5] = ((a[3 * i + 1] >> 7) | (a[3 * i + 2] << 1)) & 7;
            r->coeffs[8 * i + 6] = (a[3 * i + 2] >> 2) & 7;
            r->coeffs[8 * i + 7] = (a[3 * i + 2] >> 5) & 7;
            for (int j = 0; j < 8; j++) r->coeffs[8 * i + j] = eta - r->coeffs[8 * i + j];
        }
    } else {
        for (int i = 0; i < MLDSA_N / 2; i++) {
            r->coeffs[2 * i + 0] = eta - (int32_t)(a[i] & 0x0F);
            r->coeffs[2 * i + 1] = eta - (int32_t)(a[i] >> 4);
        }
    }
}

static void dsa_polyt1_pack(uint8_t r[320], const DSAPoly *a) {
    for (int i = 0; i < MLDSA_N / 4; i++) {
        r[5 * i + 0] = (uint8_t)(a->coeffs[4 * i + 0] >> 0);
        r[5 * i + 1] = (uint8_t)((a->coeffs[4 * i + 0] >> 8) | (a->coeffs[4 * i + 1] << 2));
        r[5 * i + 2] = (uint8_t)((a->coeffs[4 * i + 1] >> 6) | (a->coeffs[4 * i + 2] << 4));
        r[5 * i + 3] = (uint8_t)((a->coeffs[4 * i + 2] >> 4) | (a->coeffs[4 * i + 3] << 6));
        r[5 * i + 4] = (uint8_t)(a->coeffs[4 * i + 3] >> 2);
    }
}

static void dsa_polyt1_unpack(DSAPoly *r, const uint8_t a[320]) {
    for (int i = 0; i < MLDSA_N / 4; i++) {
        r->coeffs[4 * i + 0] = (int32_t)(((a[5 * i + 0] >> 0) | ((uint32_t)a[5 * i + 1] << 8)) & 0x3FF);
        r->coeffs[4 * i + 1] = (int32_t)(((a[5 * i + 1] >> 2) | ((uint32_t)a[5 * i + 2] << 6)) & 0x3FF);
        r->coeffs[4 * i + 2] = (int32_t)(((a[5 * i + 2] >> 4) | ((uint32_t)a[5 * i + 3] << 4)) & 0x3FF);
        r->coeffs[4 * i + 3] = (int32_t)(((a[5 * i + 3] >> 6) | ((uint32_t)a[5 * i + 4] << 2)) & 0x3FF);
    }
}

static void dsa_polyt0_pack(uint8_t r[416], const DSAPoly *a) {
    for (int i = 0; i < MLDSA_N / 8; i++) {
        uint32_t t[8];
        for (int j = 0; j < 8; j++) t[j] = (uint32_t)((1 << (MLDSA_D - 1)) - a->coeffs[8 * i + j]);
        r[13 * i + 0]  = (uint8_t)t[0];
        r[13 * i + 1]  = (uint8_t)((t[0] >> 8) | (t[1] << 5));
        r[13 * i + 2]  = (uint8_t)(t[1] >> 3);
        r[13 * i + 3]  = (uint8_t)((t[1] >> 11) | (t[2] << 2));
        r[13 * i + 4]  = (uint8_t)((t[2] >> 6) | (t[3] << 7));
        r[13 * i + 5]  = (uint8_t)(t[3] >> 1);
        r[13 * i + 6]  = (uint8_t)((t[3] >> 9) | (t[4] << 4));
        r[13 * i + 7]  = (uint8_t)(t[4] >> 4);
        r[13 * i + 8]  = (uint8_t)((t[4] >> 12) | (t[5] << 1));
        r[13 * i + 9]  = (uint8_t)((t[5] >> 7) | (t[6] << 6));
        r[13 * i + 10] = (uint8_t)(t[6] >> 2);
        r[13 * i + 11] = (uint8_t)((t[6] >> 10) | (t[7] << 3));
        r[13 * i + 12] = (uint8_t)(t[7] >> 5);
    }
}

static void dsa_polyt0_unpack(DSAPoly *r, const uint8_t a[416]) {
    for (int i = 0; i < MLDSA_N / 8; i++) {
        r->coeffs[8 * i + 0] = (int32_t)((a[13 * i + 0] | ((uint32_t)a[13 * i + 1] << 8)) & 0x1FFF);
        r->coeffs[8 * i + 1] = (int32_t)(((a[13 * i + 1] >> 5) | ((uint32_t)a[13 * i + 2] << 3) | ((uint32_t)a[13 * i + 3] << 11)) & 0x1FFF);
        r->coeffs[8 * i + 2] = (int32_t)(((a[13 * i + 3] >> 2) | ((uint32_t)a[13 * i + 4] << 6)) & 0x1FFF);
        r->coeffs[8 * i + 3] = (int32_t)(((a[13 * i + 4] >> 7) | ((uint32_t)a[13 * i + 5] << 1) | ((uint32_t)a[13 * i + 6] << 9)) & 0x1FFF);
        r->coeffs[8 * i + 4] = (int32_t)(((a[13 * i + 6] >> 4) | ((uint32_t)a[13 * i + 7] << 4) | ((uint32_t)a[13 * i + 8] << 12)) & 0x1FFF);
        r->coeffs[8 * i + 5] = (int32_t)(((a[13 * i + 8] >> 1) | ((uint32_t)a[13 * i + 9] << 7)) & 0x1FFF);
        r->coeffs[8 * i + 6] = (int32_t)(((a[13 * i + 9] >> 6) | ((uint32_t)a[13 * i + 10] << 2) | ((uint32_t)a[13 * i + 11] << 10)) & 0x1FFF);
        r->coeffs[8 * i + 7] = (int32_t)(((a[13 * i + 11] >> 3) | ((uint32_t)a[13 * i + 12] << 5)) & 0x1FFF);
        for (int j = 0; j < 8; j++) r->coeffs[8 * i + j] = (1 << (MLDSA_D - 1)) - r->coeffs[8 * i + j];
    }
}

static void dsa_polyz_pack(uint8_t *r, const DSAPoly *a, int32_t gamma1) {
    if (gamma1 == (1 << 17)) {
        for (int i = 0; i < MLDSA_N / 4; i++) {
            uint32_t t[4];
            for (int j = 0; j < 4; j++) t[j] = (uint32_t)(gamma1 - a->coeffs[4 * i + j]);
            r[9 * i + 0] = (uint8_t)t[0];
            r[9 * i + 1] = (uint8_t)(t[0] >> 8);
            r[9 * i + 2] = (uint8_t)((t[0] >> 16) | (t[1] << 2));
            r[9 * i + 3] = (uint8_t)(t[1] >> 6);
            r[9 * i + 4] = (uint8_t)((t[1] >> 14) | (t[2] << 4));
            r[9 * i + 5] = (uint8_t)(t[2] >> 4);
            r[9 * i + 6] = (uint8_t)((t[2] >> 12) | (t[3] << 6));
            r[9 * i + 7] = (uint8_t)(t[3] >> 2);
            r[9 * i + 8] = (uint8_t)(t[3] >> 10);
        }
    } else {
        for (int i = 0; i < MLDSA_N / 2; i++) {
            uint32_t t0 = (uint32_t)(gamma1 - a->coeffs[2 * i + 0]);
            uint32_t t1 = (uint32_t)(gamma1 - a->coeffs[2 * i + 1]);
            r[5 * i + 0] = (uint8_t)t0;
            r[5 * i + 1] = (uint8_t)(t0 >> 8);
            r[5 * i + 2] = (uint8_t)((t0 >> 16) | (t1 << 4));
            r[5 * i + 3] = (uint8_t)(t1 >> 4);
            r[5 * i + 4] = (uint8_t)(t1 >> 12);
        }
    }
}

static void dsa_polyz_unpack(DSAPoly *r, const uint8_t *a, int32_t gamma1) {
    if (gamma1 == (1 << 17)) {
        for (int i = 0; i < MLDSA_N / 4; i++) {
            r->coeffs[4 * i + 0] = (int32_t)(a[9 * i + 0] | ((uint32_t)a[9 * i + 1] << 8) | (((uint32_t)a[9 * i + 2] & 0x03) << 16));
            r->coeffs[4 * i + 1] = (int32_t)((a[9 * i + 2] >> 2) | ((uint32_t)a[9 * i + 3] << 6) | (((uint32_t)a[9 * i + 4] & 0x0F) << 14));
            r->coeffs[4 * i + 2] = (int32_t)((a[9 * i + 4] >> 4) | ((uint32_t)a[9 * i + 5] << 4) | (((uint32_t)a[9 * i + 6] & 0x3F) << 12));
            r->coeffs[4 * i + 3] = (int32_t)((a[9 * i + 6] >> 6) | ((uint32_t)a[9 * i + 7] << 2) | ((uint32_t)a[9 * i + 8] << 10));
            for (int j = 0; j < 4; j++) r->coeffs[4 * i + j] = gamma1 - r->coeffs[4 * i + j];
        }
    } else {
        for (int i = 0; i < MLDSA_N / 2; i++) {
            r->coeffs[2 * i + 0] = (int32_t)(a[5 * i + 0] | ((uint32_t)a[5 * i + 1] << 8) | (((uint32_t)a[5 * i + 2] & 0x0F) << 16));
            r->coeffs[2 * i + 1] = (int32_t)((a[5 * i + 2] >> 4) | ((uint32_t)a[5 * i + 3] << 4) | ((uint32_t)a[5 * i + 4] << 12));
            r->coeffs[2 * i + 0] = gamma1 - r->coeffs[2 * i + 0];
            r->coeffs[2 * i + 1] = gamma1 - r->coeffs[2 * i + 1];
        }
    }
}

static void dsa_polyw1_pack(uint8_t *r, const DSAPoly *a, int32_t gamma2) {
    if (gamma2 == (MLDSA_Q - 1) / 88) {
        for (int i = 0; i < MLDSA_N / 4; i++) {
            r[3 * i + 0] = (uint8_t)((a->coeffs[4 * i + 0]) | (a->coeffs[4 * i + 1] << 6));
            r[3 * i + 1] = (uint8_t)((a->coeffs[4 * i + 1] >> 2) | (a->coeffs[4 * i + 2] << 4));
            r[3 * i + 2] = (uint8_t)((a->coeffs[4 * i + 2] >> 4) | (a->coeffs[4 * i + 3] << 2));
        }
    } else {
        for (int i = 0; i < MLDSA_N / 2; i++) {
            r[i] = (uint8_t)(a->coeffs[2 * i + 0] | (a->coeffs[2 * i + 1] << 4));
        }
    }
}

bool vss_mldsa_keygen_derand(int level, uint8_t *pk, uint8_t *sk, const uint8_t xi[32]) {
    MLDSAParams p;
    if (!pk || !sk || !xi || !mldsa_get_params(level, &p)) return false;

    uint8_t seedbuf[128], xi_ext[34];
    memcpy(xi_ext, xi, 32);
    xi_ext[32] = (uint8_t)p.k;
    xi_ext[33] = (uint8_t)p.l;
    vss_shake256(xi_ext, 34, seedbuf, 128);
    const uint8_t *rho = seedbuf;
    const uint8_t *rhoprime = seedbuf + 32;
    const uint8_t *key = seedbuf + 96;

    DSAPolyVecL mat[MLDSA_MAX_K], s1, s1hat;
    DSAPolyVecK s2, t1, t0;

    for (int i = 0; i < p.k; i++) {
        for (int j = 0; j < p.l; j++) {
            dsa_poly_uniform(&mat[i].vec[j], rho, (uint16_t)((i << 8) + j));
        }
    }
    for (int i = 0; i < p.l; i++) dsa_poly_uniform_eta(&s1.vec[i], rhoprime, (uint16_t)i, p.eta);
    for (int i = 0; i < p.k; i++) dsa_poly_uniform_eta(&s2.vec[i], rhoprime, (uint16_t)(p.l + i), p.eta);

    s1hat = s1;
    for (int i = 0; i < p.l; i++) dsa_poly_ntt(&s1hat.vec[i]);

    for (int i = 0; i < p.k; i++) {
        DSAPoly acc, prod;
        dsa_poly_pointwise_mont(&acc, &mat[i].vec[0], &s1hat.vec[0]);
        for (int j = 1; j < p.l; j++) {
            dsa_poly_pointwise_mont(&prod, &mat[i].vec[j], &s1hat.vec[j]);
            dsa_poly_add(&acc, &acc, &prod);
        }
        dsa_poly_reduce(&acc);
        dsa_poly_invntt_tomont(&acc);
        dsa_poly_add(&acc, &acc, &s2.vec[i]);
        dsa_poly_caddq(&acc);
        for (int j = 0; j < MLDSA_N; j++) {
            t1.vec[i].coeffs[j] = dsa_power2round(&t0.vec[i].coeffs[j], acc.coeffs[j]);
        }
    }

    memcpy(pk, rho, 32);
    for (int i = 0; i < p.k; i++) dsa_polyt1_pack(pk + 32 + (size_t)i * 320, &t1.vec[i]);

    uint8_t tr[64];
    vss_shake256(pk, p.pk_bytes, tr, 64);

    size_t off = 0;
    memcpy(sk + off, rho, 32); off += 32;
    memcpy(sk + off, key, 32); off += 32;
    memcpy(sk + off, tr, 64);  off += 64;
    for (int i = 0; i < p.l; i++) { dsa_polyeta_pack(sk + off, &s1.vec[i], p.eta); off += p.polyeta_bytes; }
    for (int i = 0; i < p.k; i++) { dsa_polyeta_pack(sk + off, &s2.vec[i], p.eta); off += p.polyeta_bytes; }
    for (int i = 0; i < p.k; i++) { dsa_polyt0_pack(sk + off, &t0.vec[i]); off += 416; }

    vss_secure_zero(seedbuf, sizeof(seedbuf));
    vss_secure_zero(xi_ext, sizeof(xi_ext));
    vss_secure_zero(&s1, sizeof(s1));
    vss_secure_zero(&s1hat, sizeof(s1hat));
    vss_secure_zero(&s2, sizeof(s2));
    vss_secure_zero(&t0, sizeof(t0));
    return true;
}

bool vss_mldsa_keygen(int level, uint8_t *pk, uint8_t *sk) {
    uint8_t xi[32];
    if (!vss_csprng(xi, 32)) return false;
    bool ok = vss_mldsa_keygen_derand(level, pk, sk, xi);
    vss_secure_zero(xi, sizeof(xi));
    return ok;
}

bool vss_mldsa_sign_internal(int level, uint8_t *sig, size_t *sig_len,
                             const uint8_t *msg, size_t msg_len,
                             const uint8_t *ctx, size_t ctx_len,
                             const uint8_t rnd[32], const uint8_t *sk) {
    MLDSAParams p;
    if (!sig || !sig_len || (!msg && msg_len > 0) || (!ctx && ctx_len > 0) ||
        ctx_len > 255 || !rnd || !sk || !mldsa_get_params(level, &p)) {
        return false;
    }

    const uint8_t *rho = sk;
    const uint8_t *key = sk + 32;
    const uint8_t *tr  = sk + 64;

    DSAPolyVecL mat[MLDSA_MAX_K], s1, y, z;
    DSAPolyVecK s2, t0, w1, w0, h;
    size_t off = 128;
    for (int i = 0; i < p.l; i++) { dsa_polyeta_unpack(&s1.vec[i], sk + off, p.eta); off += p.polyeta_bytes; }
    for (int i = 0; i < p.k; i++) { dsa_polyeta_unpack(&s2.vec[i], sk + off, p.eta); off += p.polyeta_bytes; }
    for (int i = 0; i < p.k; i++) { dsa_polyt0_unpack(&t0.vec[i], sk + off); off += 416; }

    /* mu = SHAKE256(tr || 0x00 || ctx_len || ctx || msg, 64) */
    size_t mu_in_len = 64 + 2 + ctx_len + msg_len;
    uint8_t *mu_in = (uint8_t *)malloc(mu_in_len);
    if (!mu_in) {
        vss_secure_zero(&s1, sizeof(s1));
        vss_secure_zero(&s2, sizeof(s2));
        vss_secure_zero(&t0, sizeof(t0));
        return false;
    }
    memcpy(mu_in, tr, 64);
    mu_in[64] = 0x00;
    mu_in[65] = (uint8_t)ctx_len;
    if (ctx_len > 0) memcpy(mu_in + 66, ctx, ctx_len);
    if (msg_len > 0) memcpy(mu_in + 66 + ctx_len, msg, msg_len);
    uint8_t mu[64];
    vss_shake256(mu_in, mu_in_len, mu, 64);
    free(mu_in);

    uint8_t rho_in[128], rhoprime[64];
    memcpy(rho_in, key, 32);
    memcpy(rho_in + 32, rnd, 32);
    memcpy(rho_in + 64, mu, 64);
    vss_shake256(rho_in, 128, rhoprime, 64);
    vss_secure_zero(rho_in, sizeof(rho_in));

    for (int i = 0; i < p.k; i++) {
        for (int j = 0; j < p.l; j++) {
            dsa_poly_uniform(&mat[i].vec[j], rho, (uint16_t)((i << 8) + j));
        }
    }
    for (int i = 0; i < p.l; i++) dsa_poly_ntt(&s1.vec[i]);
    for (int i = 0; i < p.k; i++) dsa_poly_ntt(&s2.vec[i]);
    for (int i = 0; i < p.k; i++) dsa_poly_ntt(&t0.vec[i]);

    uint8_t *w1_buf = (uint8_t *)malloc(64 + (size_t)p.k * p.polyw1_bytes);
    if (!w1_buf) {
        vss_secure_zero(rhoprime, sizeof(rhoprime));
        vss_secure_zero(&s1, sizeof(s1));
        vss_secure_zero(&s2, sizeof(s2));
        vss_secure_zero(&t0, sizeof(t0));
        return false;
    }
    memcpy(w1_buf, mu, 64);

    uint16_t nonce = 0;
    bool ok = false;
    for (int attempt = 0; attempt < 4096; attempt++) {
        for (int i = 0; i < p.l; i++) {
            dsa_poly_uniform_gamma1(&y.vec[i], rhoprime, nonce++, p.gamma1);
        }
        z = y;
        for (int i = 0; i < p.l; i++) dsa_poly_ntt(&z.vec[i]);

        for (int i = 0; i < p.k; i++) {
            DSAPoly acc, prod;
            dsa_poly_pointwise_mont(&acc, &mat[i].vec[0], &z.vec[0]);
            for (int j = 1; j < p.l; j++) {
                dsa_poly_pointwise_mont(&prod, &mat[i].vec[j], &z.vec[j]);
                dsa_poly_add(&acc, &acc, &prod);
            }
            dsa_poly_reduce(&acc);
            dsa_poly_invntt_tomont(&acc);
            dsa_poly_caddq(&acc);
            for (int j = 0; j < MLDSA_N; j++) {
                w1.vec[i].coeffs[j] = dsa_decompose(&w0.vec[i].coeffs[j], acc.coeffs[j], p.gamma2);
            }
            dsa_polyw1_pack(w1_buf + 64 + (size_t)i * p.polyw1_bytes, &w1.vec[i], p.gamma2);
        }

        uint8_t c_tilde[64];
        vss_shake256(w1_buf, 64 + (size_t)p.k * p.polyw1_bytes, c_tilde, p.lambda_bytes);

        DSAPoly cp;
        dsa_poly_challenge(&cp, c_tilde, p.lambda_bytes, p.tau);
        dsa_poly_ntt(&cp);

        bool reject = false;
        for (int i = 0; i < p.l; i++) {
            dsa_poly_pointwise_mont(&z.vec[i], &cp, &s1.vec[i]);
            dsa_poly_invntt_tomont(&z.vec[i]);
            dsa_poly_add(&z.vec[i], &z.vec[i], &y.vec[i]);
            dsa_poly_reduce(&z.vec[i]);
            if (dsa_poly_chknorm(&z.vec[i], p.gamma1 - p.beta)) reject = true;
        }
        if (reject) continue;

        for (int i = 0; i < p.k; i++) {
            DSAPoly cs2;
            dsa_poly_pointwise_mont(&cs2, &cp, &s2.vec[i]);
            dsa_poly_invntt_tomont(&cs2);
            dsa_poly_sub(&w0.vec[i], &w0.vec[i], &cs2);
            dsa_poly_reduce(&w0.vec[i]);
            if (dsa_poly_chknorm(&w0.vec[i], p.gamma2 - p.beta)) reject = true;
            vss_secure_zero(&cs2, sizeof(cs2));
        }
        if (reject) continue;

        int hint_count = 0;
        for (int i = 0; i < p.k; i++) {
            DSAPoly ct0;
            dsa_poly_pointwise_mont(&ct0, &cp, &t0.vec[i]);
            dsa_poly_invntt_tomont(&ct0);
            dsa_poly_reduce(&ct0);
            if (dsa_poly_chknorm(&ct0, p.gamma2)) reject = true;
            dsa_poly_add(&w0.vec[i], &w0.vec[i], &ct0);
            vss_secure_zero(&ct0, sizeof(ct0));
            for (int j = 0; j < MLDSA_N; j++) {
                h.vec[i].coeffs[j] = (int32_t)dsa_make_hint(w0.vec[i].coeffs[j], w1.vec[i].coeffs[j], p.gamma2);
                hint_count += h.vec[i].coeffs[j];
            }
        }
        vss_secure_zero(&cp, sizeof(cp));
        if (reject || hint_count > p.omega) continue;

        /* Pack signature: c_tilde || z || h */
        size_t s_off = 0;
        memcpy(sig + s_off, c_tilde, p.lambda_bytes); s_off += p.lambda_bytes;
        for (int i = 0; i < p.l; i++) {
            dsa_polyz_pack(sig + s_off, &z.vec[i], p.gamma1);
            s_off += p.polyz_bytes;
        }
        memset(sig + s_off, 0, (size_t)p.omega + (size_t)p.k);
        int k_idx = 0;
        for (int i = 0; i < p.k; i++) {
            for (int j = 0; j < MLDSA_N; j++) {
                if (h.vec[i].coeffs[j] != 0) sig[s_off + k_idx++] = (uint8_t)j;
            }
            sig[s_off + p.omega + i] = (uint8_t)k_idx;
        }
        *sig_len = p.sig_bytes;
        ok = true;
        break;
    }

    free(w1_buf);
    vss_secure_zero(rhoprime, sizeof(rhoprime));
    vss_secure_zero(&s1, sizeof(s1));
    vss_secure_zero(&s2, sizeof(s2));
    vss_secure_zero(&t0, sizeof(t0));
    vss_secure_zero(&y, sizeof(y));
    vss_secure_zero(&z, sizeof(z));
    vss_secure_zero(&w0, sizeof(w0));
    vss_secure_zero(&w1, sizeof(w1));
    vss_secure_zero(&h, sizeof(h));
    return ok;
}

bool vss_mldsa_sign(int level, uint8_t *sig, size_t *sig_len,
                    const uint8_t *msg, size_t msg_len, const uint8_t *sk) {
    uint8_t rnd[32];
    if (!vss_csprng(rnd, 32)) return false;
    bool ok = vss_mldsa_sign_internal(level, sig, sig_len, msg, msg_len, NULL, 0, rnd, sk);
    vss_secure_zero(rnd, sizeof(rnd));
    return ok;
}

bool vss_mldsa_verify(int level, const uint8_t *sig, size_t sig_len,
                      const uint8_t *msg, size_t msg_len,
                      const uint8_t *ctx, size_t ctx_len,
                      const uint8_t *pk) {
    MLDSAParams p;
    if (!sig || !pk || (!msg && msg_len > 0) || (!ctx && ctx_len > 0) ||
        ctx_len > 255 || !mldsa_get_params(level, &p) || sig_len != p.sig_bytes) {
        return false;
    }

    const uint8_t *rho = pk;
    DSAPolyVecK t1, w1, h;
    for (int i = 0; i < p.k; i++) dsa_polyt1_unpack(&t1.vec[i], pk + 32 + (size_t)i * 320);

    const uint8_t *c_tilde = sig;
    size_t s_off = p.lambda_bytes;
    DSAPolyVecL z;
    for (int i = 0; i < p.l; i++) {
        dsa_polyz_unpack(&z.vec[i], sig + s_off, p.gamma1);
        if (dsa_poly_chknorm(&z.vec[i], p.gamma1 - p.beta)) return false;
        s_off += p.polyz_bytes;
    }

    /* Unpack hints with FIPS 204 strict ordering & zero-padding checks */
    const uint8_t *h_bytes = sig + s_off;
    int k_prev = 0;
    for (int i = 0; i < p.k; i++) {
        for (int j = 0; j < MLDSA_N; j++) h.vec[i].coeffs[j] = 0;
        int k_cur = h_bytes[p.omega + i];
        if (k_cur < k_prev || k_cur > p.omega) return false;
        for (int j = k_prev; j < k_cur; j++) {
            if (j > k_prev && h_bytes[j] <= h_bytes[j - 1]) return false;
            h.vec[i].coeffs[h_bytes[j]] = 1;
        }
        k_prev = k_cur;
    }
    for (int j = k_prev; j < p.omega; j++) {
        if (h_bytes[j] != 0) return false;
    }

    uint8_t tr[64];
    vss_shake256(pk, p.pk_bytes, tr, 64);

    size_t mu_in_len = 64 + 2 + ctx_len + msg_len;
    uint8_t *mu_in = (uint8_t *)malloc(mu_in_len);
    if (!mu_in) return false;
    memcpy(mu_in, tr, 64);
    mu_in[64] = 0x00;
    mu_in[65] = (uint8_t)ctx_len;
    if (ctx_len > 0) memcpy(mu_in + 66, ctx, ctx_len);
    if (msg_len > 0) memcpy(mu_in + 66 + ctx_len, msg, msg_len);
    uint8_t mu[64];
    vss_shake256(mu_in, mu_in_len, mu, 64);
    free(mu_in);

    DSAPoly cp;
    dsa_poly_challenge(&cp, c_tilde, p.lambda_bytes, p.tau);
    dsa_poly_ntt(&cp);

    DSAPolyVecL mat[MLDSA_MAX_K];
    for (int i = 0; i < p.k; i++) {
        for (int j = 0; j < p.l; j++) {
            dsa_poly_uniform(&mat[i].vec[j], rho, (uint16_t)((i << 8) + j));
        }
    }
    for (int i = 0; i < p.l; i++) dsa_poly_ntt(&z.vec[i]);

    uint8_t *w1_buf = (uint8_t *)malloc(64 + (size_t)p.k * p.polyw1_bytes);
    if (!w1_buf) return false;
    memcpy(w1_buf, mu, 64);

    for (int i = 0; i < p.k; i++) {
        DSAPoly acc, prod, ct1;
        dsa_poly_pointwise_mont(&acc, &mat[i].vec[0], &z.vec[0]);
        for (int j = 1; j < p.l; j++) {
            dsa_poly_pointwise_mont(&prod, &mat[i].vec[j], &z.vec[j]);
            dsa_poly_add(&acc, &acc, &prod);
        }
        dsa_poly_shiftl(&t1.vec[i]);
        dsa_poly_ntt(&t1.vec[i]);
        dsa_poly_pointwise_mont(&ct1, &cp, &t1.vec[i]);
        dsa_poly_sub(&acc, &acc, &ct1);
        dsa_poly_reduce(&acc);
        dsa_poly_invntt_tomont(&acc);
        dsa_poly_caddq(&acc);
        for (int j = 0; j < MLDSA_N; j++) {
            w1.vec[i].coeffs[j] = dsa_use_hint(acc.coeffs[j], (unsigned int)h.vec[i].coeffs[j], p.gamma2);
        }
        dsa_polyw1_pack(w1_buf + 64 + (size_t)i * p.polyw1_bytes, &w1.vec[i], p.gamma2);
    }

    uint8_t c_check[64];
    vss_shake256(w1_buf, 64 + (size_t)p.k * p.polyw1_bytes, c_check, p.lambda_bytes);
    free(w1_buf);
    return vss_ct_memeq(c_tilde, c_check, p.lambda_bytes);
}
