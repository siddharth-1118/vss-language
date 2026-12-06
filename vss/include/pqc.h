#ifndef VSS_PQC_H
#define VSS_PQC_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#if defined(VSS_PQC_SHARED)
  #if defined(_WIN32)
    #define VSS_PQC_API __declspec(dllexport)
  #else
    #define VSS_PQC_API __attribute__((visibility("default")))
  #endif
#else
  #define VSS_PQC_API
#endif

/* ── OS CSPRNG & Memory Zeroization ─────────────────────────────────────── */
VSS_PQC_API bool vss_csprng(uint8_t *out, size_t len);
VSS_PQC_API void vss_secure_zero(void *ptr, size_t len);

/* ── Constant-Time Helpers & Hex Encoding ───────────────────────────────── */
VSS_PQC_API bool vss_ct_memeq(const uint8_t *a, const uint8_t *b, size_t len);
VSS_PQC_API void vss_hex_encode(const uint8_t *in, size_t len, char *out_hex);
VSS_PQC_API bool vss_hex_decode(const char *hex, uint8_t *out, size_t out_len);

/* ── FIPS 180-4: SHA-256, SHA-384, SHA-512, HMAC-SHA256, HKDF-SHA256 ───── */
VSS_PQC_API void vss_sha256(const uint8_t *in, size_t in_len, uint8_t out[32]);
VSS_PQC_API void vss_sha384(const uint8_t *in, size_t in_len, uint8_t out[48]);
VSS_PQC_API void vss_sha512(const uint8_t *in, size_t in_len, uint8_t out[64]);
VSS_PQC_API void vss_hmac_sha256(const uint8_t *key, size_t key_len,
                                 const uint8_t *msg, size_t msg_len, uint8_t out[32]);
VSS_PQC_API bool vss_hkdf_sha256(const uint8_t *salt, size_t salt_len,
                                 const uint8_t *ikm, size_t ikm_len,
                                 const uint8_t *info, size_t info_len,
                                 uint8_t *okm, size_t okm_len);

/* ── FIPS 202: SHA3 & SHAKE ─────────────────────────────────────────────── */
VSS_PQC_API void vss_sha3_256(const uint8_t *in, size_t in_len, uint8_t out[32]);
VSS_PQC_API void vss_sha3_512(const uint8_t *in, size_t in_len, uint8_t out[64]);
VSS_PQC_API void vss_shake128(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
VSS_PQC_API void vss_shake256(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
VSS_PQC_API void vss_hmac_sha3_256(const uint8_t *key, size_t key_len,
                                   const uint8_t *msg, size_t msg_len, uint8_t out[32]);

/* ── FIPS 203: ML-KEM (512, 768, 1024) ──────────────────────────────────── */
#define VSS_MLKEM512_PK_BYTES  800
#define VSS_MLKEM512_SK_BYTES  1632
#define VSS_MLKEM512_CT_BYTES  768
#define VSS_MLKEM512_SS_BYTES  32

#define VSS_MLKEM768_PK_BYTES  1184
#define VSS_MLKEM768_SK_BYTES  2400
#define VSS_MLKEM768_CT_BYTES  1088
#define VSS_MLKEM768_SS_BYTES  32

#define VSS_MLKEM1024_PK_BYTES 1568
#define VSS_MLKEM1024_SK_BYTES 3168
#define VSS_MLKEM1024_CT_BYTES 1568
#define VSS_MLKEM1024_SS_BYTES 32

VSS_PQC_API bool vss_mlkem_keygen_derand(int level, uint8_t *pk, uint8_t *sk,
                                         const uint8_t d[32], const uint8_t z[32]);
VSS_PQC_API bool vss_mlkem_keygen(int level, uint8_t *pk, uint8_t *sk);
VSS_PQC_API bool vss_mlkem_encaps_derand(int level, uint8_t *ct, uint8_t ss[32],
                                         const uint8_t *pk, const uint8_t m[32]);
VSS_PQC_API bool vss_mlkem_encaps(int level, uint8_t *ct, uint8_t ss[32], const uint8_t *pk);
VSS_PQC_API bool vss_mlkem_decaps(int level, uint8_t ss[32], const uint8_t *ct, const uint8_t *sk);

VSS_PQC_API bool vss_mlkem768_keygen(uint8_t pk[VSS_MLKEM768_PK_BYTES],
                                     uint8_t sk[VSS_MLKEM768_SK_BYTES]);
VSS_PQC_API bool vss_mlkem768_encaps(uint8_t ct[VSS_MLKEM768_CT_BYTES],
                                     uint8_t ss[VSS_MLKEM768_SS_BYTES],
                                     const uint8_t pk[VSS_MLKEM768_PK_BYTES]);
VSS_PQC_API bool vss_mlkem768_decaps(uint8_t ss[VSS_MLKEM768_SS_BYTES],
                                     const uint8_t ct[VSS_MLKEM768_CT_BYTES],
                                     const uint8_t sk[VSS_MLKEM768_SK_BYTES]);

/* ── RFC 7748 X25519 & Hybrid X25519 + ML-KEM-768 ───────────────────────── */
#define VSS_X25519_KEY_BYTES 32
#define VSS_HYBRID_PK_BYTES  (VSS_MLKEM768_PK_BYTES + VSS_X25519_KEY_BYTES)
#define VSS_HYBRID_SK_BYTES  (VSS_MLKEM768_SK_BYTES + VSS_X25519_KEY_BYTES + VSS_X25519_KEY_BYTES)
#define VSS_HYBRID_CT_BYTES  (VSS_MLKEM768_CT_BYTES + VSS_X25519_KEY_BYTES)
#define VSS_HYBRID_SS_BYTES  32

VSS_PQC_API void vss_x25519_public(uint8_t pk[32], const uint8_t sk[32]);
VSS_PQC_API bool vss_x25519_keygen(uint8_t pk[32], uint8_t sk[32]);
VSS_PQC_API bool vss_x25519_shared_secret(uint8_t ss[32], const uint8_t sk[32], const uint8_t pk[32]);

VSS_PQC_API bool vss_hybrid_kem_keygen(uint8_t pk[VSS_HYBRID_PK_BYTES],
                                       uint8_t sk[VSS_HYBRID_SK_BYTES]);
VSS_PQC_API bool vss_hybrid_kem_encaps(uint8_t ct[VSS_HYBRID_CT_BYTES],
                                       uint8_t ss[VSS_HYBRID_SS_BYTES],
                                       const uint8_t pk[VSS_HYBRID_PK_BYTES]);
VSS_PQC_API bool vss_hybrid_kem_decaps(uint8_t ss[VSS_HYBRID_SS_BYTES],
                                       const uint8_t ct[VSS_HYBRID_CT_BYTES],
                                       const uint8_t sk[VSS_HYBRID_SK_BYTES]);

/* ── FIPS 204: ML-DSA (44, 65, 87) ──────────────────────────────────────── */
#define VSS_MLDSA44_PK_BYTES   1312
#define VSS_MLDSA44_SK_BYTES   2560
#define VSS_MLDSA44_SIG_BYTES  2420

#define VSS_MLDSA65_PK_BYTES   1952
#define VSS_MLDSA65_SK_BYTES   4032
#define VSS_MLDSA65_SIG_BYTES  3309

#define VSS_MLDSA87_PK_BYTES   2592
#define VSS_MLDSA87_SK_BYTES   4896
#define VSS_MLDSA87_SIG_BYTES  4627

VSS_PQC_API bool vss_mldsa_keygen_derand(int level, uint8_t *pk, uint8_t *sk, const uint8_t xi[32]);
VSS_PQC_API bool vss_mldsa_keygen(int level, uint8_t *pk, uint8_t *sk);
VSS_PQC_API bool vss_mldsa_sign_internal(int level, uint8_t *sig, size_t *sig_len,
                                         const uint8_t *msg, size_t msg_len,
                                         const uint8_t *ctx, size_t ctx_len,
                                         const uint8_t rnd[32], const uint8_t *sk);
VSS_PQC_API bool vss_mldsa_sign(int level, uint8_t *sig, size_t *sig_len,
                                const uint8_t *msg, size_t msg_len, const uint8_t *sk);
VSS_PQC_API bool vss_mldsa_verify(int level, const uint8_t *sig, size_t sig_len,
                                  const uint8_t *msg, size_t msg_len,
                                  const uint8_t *ctx, size_t ctx_len,
                                  const uint8_t *pk);

/* ── FIPS 205: SLH-DSA (SHAKE-128s, SHAKE-128f, SHA2-128s, SHA2-128f) ──── */
#define VSS_SLHDSA_SHAKE_128S_PK_BYTES  32
#define VSS_SLHDSA_SHAKE_128S_SK_BYTES  64
#define VSS_SLHDSA_SHAKE_128S_SIG_BYTES 7856

#define VSS_SLHDSA_SHAKE_128F_PK_BYTES  32
#define VSS_SLHDSA_SHAKE_128F_SK_BYTES  64
#define VSS_SLHDSA_SHAKE_128F_SIG_BYTES 17088

typedef enum {
    VSS_SLHDSA_SHAKE_128S = 0,
    VSS_SLHDSA_SHAKE_128F = 1,
    VSS_SLHDSA_SHA2_128S  = 2,
    VSS_SLHDSA_SHA2_128F  = 3
} VSS_SlhDsaParam;

VSS_PQC_API bool vss_slhdsa_keygen_derand(VSS_SlhDsaParam param, uint8_t *pk, uint8_t *sk,
                                          const uint8_t sk_seed[16], const uint8_t sk_prf[16],
                                          const uint8_t pk_seed[16]);
VSS_PQC_API bool vss_slhdsa_keygen(VSS_SlhDsaParam param, uint8_t *pk, uint8_t *sk);
VSS_PQC_API bool vss_slhdsa_sign_internal(VSS_SlhDsaParam param, uint8_t *sig, size_t *sig_len,
                                          const uint8_t *msg, size_t msg_len,
                                          const uint8_t *ctx, size_t ctx_len,
                                          const uint8_t *addrnd, const uint8_t *sk);
VSS_PQC_API bool vss_slhdsa_sign(VSS_SlhDsaParam param, uint8_t *sig, size_t *sig_len,
                                 const uint8_t *msg, size_t msg_len, const uint8_t *sk);
VSS_PQC_API bool vss_slhdsa_verify(VSS_SlhDsaParam param, const uint8_t *sig, size_t sig_len,
                                   const uint8_t *msg, size_t msg_len,
                                   const uint8_t *ctx, size_t ctx_len,
                                   const uint8_t *pk);

/* ── Stateless Hash-Based PQ Signatures (FORS + WOTS+ Hypertree / SHAKE256) */
#define VSS_PQSIG_PK_BYTES 64
#define VSS_PQSIG_SK_BYTES 64
/* Signature = R(32) + FORS(12 * (1 + 4) * 16 = 960) + 4 * (WOTS(35 * 16 = 560) + AUTH(4 * 16 = 64)) = 3488 bytes */
#define VSS_PQSIG_N 16
#define VSS_PQSIG_SIG_BYTES (32 + 12 * (1 + 4) * VSS_PQSIG_N + 4 * (35 * VSS_PQSIG_N + 4 * VSS_PQSIG_N))

VSS_PQC_API bool vss_pqsig_keygen(uint8_t pk[VSS_PQSIG_PK_BYTES],
                                  uint8_t sk[VSS_PQSIG_SK_BYTES]);
VSS_PQC_API bool vss_pqsig_sign(uint8_t sig[VSS_PQSIG_SIG_BYTES],
                                const uint8_t *msg, size_t msg_len,
                                const uint8_t sk[VSS_PQSIG_SK_BYTES]);
VSS_PQC_API bool vss_pqsig_verify(const uint8_t sig[VSS_PQSIG_SIG_BYTES],
                                  const uint8_t *msg, size_t msg_len,
                                  const uint8_t pk[VSS_PQSIG_PK_BYTES]);

/* ── Quantum-Resistant AEAD (SHAKE256-CTR + HMAC-SHA3-256) ─────────────── */
#define VSS_PQAEAD_KEY_BYTES   32
#define VSS_PQAEAD_NONCE_BYTES 24
#define VSS_PQAEAD_TAG_BYTES   32

VSS_PQC_API bool vss_pqaead_encrypt(const uint8_t key[VSS_PQAEAD_KEY_BYTES],
                                    const uint8_t nonce[VSS_PQAEAD_NONCE_BYTES],
                                    const uint8_t *pt, size_t pt_len,
                                    const uint8_t *aad, size_t aad_len,
                                    uint8_t *ct, uint8_t tag[VSS_PQAEAD_TAG_BYTES]);
VSS_PQC_API bool vss_pqaead_decrypt(const uint8_t key[VSS_PQAEAD_KEY_BYTES],
                                    const uint8_t nonce[VSS_PQAEAD_NONCE_BYTES],
                                    const uint8_t *ct, size_t ct_len,
                                    const uint8_t *aad, size_t aad_len,
                                    const uint8_t tag[VSS_PQAEAD_TAG_BYTES],
                                    uint8_t *pt);

#endif
