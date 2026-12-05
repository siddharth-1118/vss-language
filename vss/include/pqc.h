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

/* ── OS CSPRNG ──────────────────────────────────────────────────────────── */
VSS_PQC_API bool vss_csprng(uint8_t *out, size_t len);

/* ── Constant-Time Helpers & Hex Encoding ───────────────────────────────── */
VSS_PQC_API bool vss_ct_memeq(const uint8_t *a, const uint8_t *b, size_t len);
VSS_PQC_API void vss_hex_encode(const uint8_t *in, size_t len, char *out_hex);
VSS_PQC_API bool vss_hex_decode(const char *hex, uint8_t *out, size_t out_len);

/* ── FIPS 202: SHA3 & SHAKE ─────────────────────────────────────────────── */
VSS_PQC_API void vss_sha3_256(const uint8_t *in, size_t in_len, uint8_t out[32]);
VSS_PQC_API void vss_sha3_512(const uint8_t *in, size_t in_len, uint8_t out[64]);
VSS_PQC_API void vss_shake128(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
VSS_PQC_API void vss_shake256(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);
VSS_PQC_API void vss_hmac_sha3_256(const uint8_t *key, size_t key_len,
                                   const uint8_t *msg, size_t msg_len, uint8_t out[32]);

/* ── FIPS 203: ML-KEM-768 (Kyber-768) ───────────────────────────────────── */
#define VSS_MLKEM768_PK_BYTES 1184
#define VSS_MLKEM768_SK_BYTES 2400
#define VSS_MLKEM768_CT_BYTES 1088
#define VSS_MLKEM768_SS_BYTES 32

VSS_PQC_API bool vss_mlkem768_keygen(uint8_t pk[VSS_MLKEM768_PK_BYTES],
                                     uint8_t sk[VSS_MLKEM768_SK_BYTES]);
VSS_PQC_API bool vss_mlkem768_encaps(uint8_t ct[VSS_MLKEM768_CT_BYTES],
                                     uint8_t ss[VSS_MLKEM768_SS_BYTES],
                                     const uint8_t pk[VSS_MLKEM768_PK_BYTES]);
VSS_PQC_API bool vss_mlkem768_decaps(uint8_t ss[VSS_MLKEM768_SS_BYTES],
                                     const uint8_t ct[VSS_MLKEM768_CT_BYTES],
                                     const uint8_t sk[VSS_MLKEM768_SK_BYTES]);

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
