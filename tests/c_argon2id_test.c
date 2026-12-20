#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <assert.h>
#include "argon2id.h"
#include "pqc.h"

int main(void) {
    /* RFC 9106 Section 5.3 Argon2id test vector:
       p=4, T=32, m=32, t=3, v=19, P=0x01*32, S=0x02*16, K=0x03*8, X=0x04*12 */
    uint8_t pwd[32], salt[16], key[8], ad[12], out[32];
    memset(pwd, 0x01, sizeof(pwd));
    memset(salt, 0x02, sizeof(salt));
    memset(key, 0x03, sizeof(key));
    memset(ad, 0x04, sizeof(ad));

    assert(vss_argon2id_raw(pwd, 32, salt, 16, key, 8, ad, 12, 3, 32, 4, out, 32));
    char hex[65];
    vss_hex_encode(out, 32, hex);
    const char *expected = "0d640df58d78766c08c037a34a8b53c9d01ef0452d75b65eb52520e96b01e659";
    if (strcmp(hex, expected) != 0) {
        fprintf(stderr, "RFC 9106 Argon2id vector mismatch:\n  got: %s\n  exp: %s\n", hex, expected);
        return 1;
    }
    printf("[PASS] RFC 9106 Section 5.3 Argon2id vector: %s\n", hex);

    /* PHC hash & constant-time verify */
    char phc1[VSS_ARGON2ID_PHC_MAX_LEN], phc2[VSS_ARGON2ID_PHC_MAX_LEN];
    const char *pw = "S3cur3-P@ssphrase!";
    assert(vss_argon2id_hash_password(pw, strlen(pw), 8192, 2, 1, phc1, sizeof(phc1)));
    assert(vss_argon2id_hash_password(pw, strlen(pw), 8192, 2, 1, phc2, sizeof(phc2)));
    assert(strcmp(phc1, phc2) != 0); /* Unique CSPRNG salts */
    assert(vss_argon2id_verify_password(pw, strlen(pw), phc1));
    assert(vss_argon2id_verify_password(pw, strlen(pw), phc2));
    assert(!vss_argon2id_verify_password("wrong", 5, phc1));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=8192,t=2,p=1$bad$bad"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$2b$12$invalid"));
    /* Adversarial PHC parser edge cases */
    assert(!vss_argon2id_verify_password(pw, strlen(pw), ""));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=0,t=2,p=1$AAAAAAAAAAAAAAAAAAAAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=8192,t=0,p=1$AAAAAAAAAAAAAAAAAAAAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=8192,t=2,p=0$AAAAAAAAAAAAAAAAAAAAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=8192,t=2,p=1$AAAAAAAAAAAAAAAAAAAAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA$extra"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=999999999,t=2,p=1$AAAAAAAAAAAAAAAAAAAAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=8192,t=2,p=1$AA==$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    assert(!vss_argon2id_verify_password(pw, strlen(pw), "$argon2id$v=19$m=8192,t=2,p=1$AAAA$AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"));
    /* Overflow / parameter bounds */
    assert(!vss_argon2id_raw(pwd, 32, salt, 16, NULL, 0, NULL, 0, 1, 0xFFFFFFFFU, 1, out, 32));
    assert(!vss_argon2id_raw(pwd, 32, salt, 16, NULL, 0, NULL, 0, 1, 32, 8, out, 32)); /* m < 8*p */
    printf("[PASS] Argon2id PHC hash/verify + adversarial bounds & malformed rejection\n");
    return 0;
}
