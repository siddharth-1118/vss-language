#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "pqc.h"

int main(void) {
    /* 1. NIST FIPS 202 SHA3-256("") test vector */
    uint8_t digest[32];
    char hex[65];
    vss_sha3_256((const uint8_t *)"", 0, digest);
    vss_hex_encode(digest, 32, hex);
    assert(strcmp(hex, "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a") == 0);
    printf("PASS: FIPS 202 SHA3-256(\"\") vector\n");

    /* 2. FIPS 203 ML-KEM-768 roundtrip + implicit rejection */
    uint8_t pk[VSS_MLKEM768_PK_BYTES], sk[VSS_MLKEM768_SK_BYTES];
    uint8_t ct[VSS_MLKEM768_CT_BYTES], ss1[32], ss2[32], ss_bad[32];
    assert(vss_mlkem768_keygen(pk, sk));
    assert(vss_mlkem768_encaps(ct, ss1, pk));
    assert(vss_mlkem768_decaps(ss2, ct, sk));
    assert(vss_ct_memeq(ss1, ss2, 32));
    ct[0] ^= 0x01;
    assert(vss_mlkem768_decaps(ss_bad, ct, sk));
    assert(!vss_ct_memeq(ss1, ss_bad, 32));
    printf("PASS: FIPS 203 ML-KEM-768 encaps/decaps & tampered ct rejection\n");

    /* 3. Stateless Hash-Based PQ Signatures */
    uint8_t sig_pk[VSS_PQSIG_PK_BYTES], sig_sk[VSS_PQSIG_SK_BYTES];
    uint8_t sig[VSS_PQSIG_SIG_BYTES];
    const char *msg = "Quantum-resistant VSS package manifest v1";
    assert(vss_pqsig_keygen(sig_pk, sig_sk));
    assert(vss_pqsig_sign(sig, (const uint8_t *)msg, strlen(msg), sig_sk));
    assert(vss_pqsig_verify(sig, (const uint8_t *)msg, strlen(msg), sig_pk));
    assert(!vss_pqsig_verify(sig, (const uint8_t *)"Tampered message", 16, sig_pk));
    sig[100] ^= 0x80;
    assert(!vss_pqsig_verify(sig, (const uint8_t *)msg, strlen(msg), sig_pk));
    printf("PASS: Stateless Hash-Based PQ Signature sign/verify & tamper rejection\n");

    /* 4. PQ AEAD */
    uint8_t key[32], nonce[24], tag[32];
    assert(vss_csprng(key, 32) && vss_csprng(nonce, 24));
    const char *pt = "Secret payload protected against quantum adversaries";
    size_t pt_len = strlen(pt);
    uint8_t ct_buf[128], dec_buf[128];
    assert(vss_pqaead_encrypt(key, nonce, (const uint8_t *)pt, pt_len, (const uint8_t *)"aad", 3, ct_buf, tag));
    assert(vss_pqaead_decrypt(key, nonce, ct_buf, pt_len, (const uint8_t *)"aad", 3, tag, dec_buf));
    assert(memcmp(pt, dec_buf, pt_len) == 0);
    assert(!vss_pqaead_decrypt(key, nonce, ct_buf, pt_len, (const uint8_t *)"bad", 3, tag, dec_buf));
    ct_buf[0] ^= 0x01;
    assert(!vss_pqaead_decrypt(key, nonce, ct_buf, pt_len, (const uint8_t *)"aad", 3, tag, dec_buf));
    printf("PASS: PQ AEAD (SHAKE256-CTR + HMAC-SHA3-256) & tamper rejection\n");

    printf("ALL C PQC TESTS PASSED!\n");
    return 0;
}
