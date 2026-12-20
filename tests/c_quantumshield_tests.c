#include "pqc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

static void assert_hex(const uint8_t *buf, size_t len, const char *expected_hex, const char *label) {
    char hex[256];
    assert(len * 2 < sizeof(hex));
    vss_hex_encode(buf, len, hex);
    if (strcmp(hex, expected_hex) != 0) {
        fprintf(stderr, "FAIL %s:\n  got:      %s\n  expected: %s\n", label, hex, expected_hex);
        exit(1);
    }
}

static void test_hashes_and_kdf(void) {
    uint8_t out[64];

    /* FIPS 180-4 SHA-256 */
    vss_sha256((const uint8_t *)"", 0, out);
    assert_hex(out, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256('')");
    vss_sha256((const uint8_t *)"abc", 3, out);
    assert_hex(out, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256('abc')");

    /* FIPS 180-4 SHA-384 */
    vss_sha384((const uint8_t *)"", 0, out);
    assert_hex(out, 48, "38b060a751ac96384cd9327eb1b1e36a21fdb71114be07434c0cc7bf63f6e1da274edebfe76f65fbd51ad2f14898b95b", "SHA-384('')");
    vss_sha384((const uint8_t *)"abc", 3, out);
    assert_hex(out, 48, "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7", "SHA-384('abc')");

    /* FIPS 180-4 SHA-512 */
    vss_sha512((const uint8_t *)"", 0, out);
    assert_hex(out, 64, "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e", "SHA-512('')");
    vss_sha512((const uint8_t *)"abc", 3, out);
    assert_hex(out, 64, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f", "SHA-512('abc')");

    /* FIPS 202 SHA3-256, SHA3-512, SHAKE128, SHAKE256 */
    vss_sha3_256((const uint8_t *)"", 0, out);
    assert_hex(out, 32, "a7ffc6f8bf1ed76651c14756a061d662f580ff4de43b49fa82d80a4b80f8434a", "SHA3-256('')");
    vss_sha3_256((const uint8_t *)"abc", 3, out);
    assert_hex(out, 32, "3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532", "SHA3-256('abc')");
    vss_sha3_512((const uint8_t *)"", 0, out);
    assert_hex(out, 64, "a69f73cca23a9ac5c8b567dc185a756e97c982164fe25859e0d1dcc1475c80a615b2123af1f5f94c11e3e9402c3ac558f500199d95b6d3e301758586281dcd26", "SHA3-512('')");
    vss_shake128((const uint8_t *)"", 0, out, 32);
    assert_hex(out, 32, "7f9c2ba4e88f827d616045507605853ed73b8093f6efbc88eb1a6eacfa66ef26", "SHAKE128('')");
    vss_shake256((const uint8_t *)"", 0, out, 32);
    assert_hex(out, 32, "46b9dd2b0ba88d13233b3feb743eeb243fcd52ea62b81b82b50c27646ed5762f", "SHAKE256('')");

    /* RFC 5869 HKDF-SHA-256 Test Case 1 */
    uint8_t ikm[22], salt[13], info[10], okm[42];
    memset(ikm, 0x0b, sizeof(ikm));
    for (int i = 0; i < 13; i++) salt[i] = (uint8_t)i;
    for (int i = 0; i < 10; i++) info[i] = (uint8_t)(0xf0 + i);
    assert(vss_hkdf_sha256(salt, sizeof(salt), ikm, sizeof(ikm), info, sizeof(info), okm, sizeof(okm)));
    assert_hex(okm, 42, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865", "HKDF-SHA256 TC1");

    printf("PASS: FIPS 180-4 (SHA-256/384/512), FIPS 202 (SHA3/SHAKE), RFC 5869 HKDF-SHA256\n");
}

static void test_x25519_and_hybrid(void) {
    /* RFC 7748 §6.1 official test vector */
    uint8_t a_sk[32], a_pk[32], b_sk[32], b_pk[32], ss1[32], ss2[32];
    assert(vss_hex_decode("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a_sk, 32));
    assert(vss_hex_decode("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b_sk, 32));
    vss_x25519_public(a_pk, a_sk);
    vss_x25519_public(b_pk, b_sk);
    assert_hex(a_pk, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", "RFC7748 Alice PK");
    assert_hex(b_pk, 32, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", "RFC7748 Bob PK");
    assert(vss_x25519_shared_secret(ss1, a_sk, b_pk));
    assert(vss_x25519_shared_secret(ss2, b_sk, a_pk));
    assert(memcmp(ss1, ss2, 32) == 0);
    assert_hex(ss1, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", "RFC7748 Shared Secret");

    /* Low-order all-zero point rejection */
    uint8_t zero_pk[32] = {0};
    assert(!vss_x25519_shared_secret(ss1, a_sk, zero_pk));

    /* Hybrid X25519 + ML-KEM-768 */
    uint8_t h_pk[VSS_HYBRID_PK_BYTES], h_sk[VSS_HYBRID_SK_BYTES];
    uint8_t h_ct[VSS_HYBRID_CT_BYTES], h_ss1[32], h_ss2[32];
    assert(vss_hybrid_kem_keygen(h_pk, h_sk));
    assert(vss_hybrid_kem_encaps(h_ct, h_ss1, h_pk));
    assert(vss_hybrid_kem_decaps(h_ss2, h_ct, h_sk));
    assert(memcmp(h_ss1, h_ss2, 32) == 0);

    h_ct[0] ^= 0x01;
    assert(vss_hybrid_kem_decaps(h_ss2, h_ct, h_sk));
    assert(memcmp(h_ss1, h_ss2, 32) != 0);

    printf("PASS: RFC 7748 X25519 + Hybrid X25519-ML-KEM-768\n");
}

static void test_mlkem_all_levels(void) {
    const int levels[3] = {512, 768, 1024};
    const size_t pk_sz[3] = {VSS_MLKEM512_PK_BYTES, VSS_MLKEM768_PK_BYTES, VSS_MLKEM1024_PK_BYTES};
    const size_t sk_sz[3] = {VSS_MLKEM512_SK_BYTES, VSS_MLKEM768_SK_BYTES, VSS_MLKEM1024_SK_BYTES};
    const size_t ct_sz[3] = {VSS_MLKEM512_CT_BYTES, VSS_MLKEM768_CT_BYTES, VSS_MLKEM1024_CT_BYTES};

    for (int idx = 0; idx < 3; idx++) {
        uint8_t pk[VSS_MLKEM1024_PK_BYTES], sk[VSS_MLKEM1024_SK_BYTES];
        uint8_t ct[VSS_MLKEM1024_CT_BYTES], ss1[32], ss2[32];

        assert(vss_mlkem_keygen(levels[idx], pk, sk));
        assert(vss_mlkem_encaps(levels[idx], ct, ss1, pk));
        assert(vss_mlkem_decaps(levels[idx], ss2, ct, sk));
        assert(memcmp(ss1, ss2, 32) == 0);

        /* Implicit rejection on tampered ciphertext */
        ct[10] ^= 0x80;
        assert(vss_mlkem_decaps(levels[idx], ss2, ct, sk));
        assert(memcmp(ss1, ss2, 32) != 0);

        /* FIPS 203 §7.2: encapsulation key modulus check (>= 3329 rejected) */
        uint8_t bad_pk[VSS_MLKEM1024_PK_BYTES];
        memcpy(bad_pk, pk, pk_sz[idx]);
        bad_pk[0] = 0xFF; bad_pk[1] = 0x0F; /* 4095 >= 3329 */
        assert(!vss_mlkem_encaps(levels[idx], ct, ss1, bad_pk));

        /* FIPS 203 §7.3: decapsulation key H(ek) mismatch rejected */
        uint8_t bad_sk[VSS_MLKEM1024_SK_BYTES];
        memcpy(bad_sk, sk, sk_sz[idx]);
        bad_sk[sk_sz[idx] - 40] ^= 0x01;
        assert(!vss_mlkem_decaps(levels[idx], ss2, ct, bad_sk));

        /* Deterministic derand repeatability */
        uint8_t d[32], z[32], m[32], pk_a[VSS_MLKEM1024_PK_BYTES], pk_b[VSS_MLKEM1024_PK_BYTES];
        uint8_t sk_a[VSS_MLKEM1024_SK_BYTES], sk_b[VSS_MLKEM1024_SK_BYTES];
        uint8_t ct_a[VSS_MLKEM1024_CT_BYTES], ct_b[VSS_MLKEM1024_CT_BYTES], ssa[32], ssb[32];
        memset(d, 0x11, 32); memset(z, 0x22, 32); memset(m, 0x33, 32);
        assert(vss_mlkem_keygen_derand(levels[idx], pk_a, sk_a, d, z));
        assert(vss_mlkem_keygen_derand(levels[idx], pk_b, sk_b, d, z));
        assert(memcmp(pk_a, pk_b, pk_sz[idx]) == 0 && memcmp(sk_a, sk_b, sk_sz[idx]) == 0);
        assert(vss_mlkem_encaps_derand(levels[idx], ct_a, ssa, pk_a, m));
        assert(vss_mlkem_encaps_derand(levels[idx], ct_b, ssb, pk_a, m));
        assert(memcmp(ct_a, ct_b, ct_sz[idx]) == 0 && memcmp(ssa, ssb, 32) == 0);
    }
    printf("PASS: FIPS 203 ML-KEM-512, ML-KEM-768, ML-KEM-1024 (roundtrip, modulus check, H(ek) check, FO rejection, derand)\n");
}

static void test_mldsa_all_levels(void) {
    const int levels[3] = {44, 65, 87};
    const uint8_t msg[] = "QuantumShield FIPS 204 ML-DSA test message";
    const uint8_t ctx[] = "vss-ctx";

    for (int idx = 0; idx < 3; idx++) {
        uint8_t pk[VSS_MLDSA87_PK_BYTES], sk[VSS_MLDSA87_SK_BYTES], sig[VSS_MLDSA87_SIG_BYTES];
        size_t sig_len = 0;

        assert(vss_mldsa_keygen(levels[idx], pk, sk));
        assert(vss_mldsa_sign(levels[idx], sig, &sig_len, msg, sizeof(msg) - 1, sk));
        assert(vss_mldsa_verify(levels[idx], sig, sig_len, msg, sizeof(msg) - 1, NULL, 0, pk));

        /* Negative checks */
        uint8_t bad_msg[sizeof(msg)];
        memcpy(bad_msg, msg, sizeof(msg));
        bad_msg[0] ^= 0x01;
        assert(!vss_mldsa_verify(levels[idx], sig, sig_len, bad_msg, sizeof(msg) - 1, NULL, 0, pk));
        assert(!vss_mldsa_verify(levels[idx], sig, sig_len, msg, sizeof(msg) - 1, ctx, sizeof(ctx) - 1, pk));

        sig[0] ^= 0x01;
        assert(!vss_mldsa_verify(levels[idx], sig, sig_len, msg, sizeof(msg) - 1, NULL, 0, pk));
        sig[0] ^= 0x01;

        assert(!vss_mldsa_verify(levels[idx], sig, sig_len - 1, msg, sizeof(msg) - 1, NULL, 0, pk));

        /* Context binding test */
        uint8_t rnd[32] = {0};
        assert(vss_mldsa_sign_internal(levels[idx], sig, &sig_len, msg, sizeof(msg) - 1, ctx, sizeof(ctx) - 1, rnd, sk));
        assert(vss_mldsa_verify(levels[idx], sig, sig_len, msg, sizeof(msg) - 1, ctx, sizeof(ctx) - 1, pk));
        assert(!vss_mldsa_verify(levels[idx], sig, sig_len, msg, sizeof(msg) - 1, NULL, 0, pk));
    }
    printf("PASS: FIPS 204 ML-DSA-44, ML-DSA-65, ML-DSA-87 (sign/verify, ctx binding, negative checks)\n");
}

static void test_slhdsa_all_params(void) {
    const VSS_SlhDsaParam params[4] = {
        VSS_SLHDSA_SHAKE_128S, VSS_SLHDSA_SHAKE_128F,
        VSS_SLHDSA_SHA2_128S,  VSS_SLHDSA_SHA2_128F
    };
    const uint8_t msg[] = "QuantumShield FIPS 205 SLH-DSA test message";
    const uint8_t ctx[] = "slh-ctx";

    for (int idx = 0; idx < 4; idx++) {
        uint8_t pk[32], sk[64];
        uint8_t *sig = (uint8_t *)malloc(VSS_SLHDSA_SHAKE_128F_SIG_BYTES);
        assert(sig != NULL);
        size_t sig_len = 0;

        assert(vss_slhdsa_keygen(params[idx], pk, sk));
        assert(vss_slhdsa_sign(params[idx], sig, &sig_len, msg, sizeof(msg) - 1, sk));
        if (!vss_slhdsa_verify(params[idx], sig, sig_len, msg, sizeof(msg) - 1, NULL, 0, pk)) {
            fprintf(stderr, "SLH-DSA verify failed at idx=%d sig_len=%zu\n", idx, sig_len);
            exit(1);
        }

        /* Tamper checks */
        sig[0] ^= 0x01;
        assert(!vss_slhdsa_verify(params[idx], sig, sig_len, msg, sizeof(msg) - 1, NULL, 0, pk));
        sig[0] ^= 0x01;

        uint8_t bad_msg[sizeof(msg)];
        memcpy(bad_msg, msg, sizeof(msg));
        bad_msg[3] ^= 0x40;
        assert(!vss_slhdsa_verify(params[idx], sig, sig_len, bad_msg, sizeof(msg) - 1, NULL, 0, pk));
        assert(!vss_slhdsa_verify(params[idx], sig, sig_len, msg, sizeof(msg) - 1, ctx, sizeof(ctx) - 1, pk));

        free(sig);
    }
    printf("PASS: FIPS 205 SLH-DSA (SHAKE-128s, SHAKE-128f, SHA2-128s, SHA2-128f)\n");
}

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return x;
}

static void fill_fuzz(uint8_t *buf, size_t len, uint32_t *rng) {
    for (size_t i = 0; i < len; i++) buf[i] = (uint8_t)(xorshift32(rng) & 0xFF);
}

static void test_fuzz_malformed_inputs(void) {
    uint32_t rng = 0xDEADBEEFU;
    uint8_t pk[VSS_MLDSA87_PK_BYTES], sk[VSS_MLKEM1024_SK_BYTES];
    uint8_t ct[VSS_MLKEM1024_CT_BYTES], ss[32];
    uint8_t *sig = (uint8_t *)malloc(VSS_SLHDSA_SHAKE_128F_SIG_BYTES);
    assert(sig != NULL);

    for (int iter = 0; iter < 500; iter++) {
        fill_fuzz(pk, sizeof(pk), &rng);
        fill_fuzz(sk, sizeof(sk), &rng);
        fill_fuzz(ct, sizeof(ct), &rng);
        fill_fuzz(sig, 4627, &rng);

        (void)vss_mlkem_encaps(768, ct, ss, pk);
        (void)vss_mlkem_decaps(768, ss, ct, sk);
        assert(!vss_mldsa_verify(44, sig, VSS_MLDSA44_SIG_BYTES, (const uint8_t *)"fuzz", 4, NULL, 0, pk));
        assert(!vss_slhdsa_verify(VSS_SLHDSA_SHAKE_128F, sig, VSS_SLHDSA_SHAKE_128F_SIG_BYTES,
                                  (const uint8_t *)"fuzz", 4, NULL, 0, pk));
        (void)vss_x25519_shared_secret(ss, sk, pk);
    }
    free(sig);
    printf("PASS: Fuzz harness (500 iterations malformed ML-KEM, ML-DSA, SLH-DSA, X25519 — 0 crashes)\n");
}

int main(void) {
    test_hashes_and_kdf();
    test_x25519_and_hybrid();
    test_mlkem_all_levels();
    test_mldsa_all_levels();
    test_slhdsa_all_params();
    test_fuzz_malformed_inputs();
    printf("ALL QUANTUMSHIELD C99 TESTS PASSED!\n");
    return 0;
}
