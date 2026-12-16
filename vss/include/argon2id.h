#ifndef VSS_ARGON2ID_H
#define VSS_ARGON2ID_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Default OWASP-aligned work factors: 19 MiB, 2 iterations, 1 lane */
#define VSS_ARGON2ID_DEFAULT_M_COST 19456U
#define VSS_ARGON2ID_DEFAULT_T_COST 2U
#define VSS_ARGON2ID_DEFAULT_P_COST 1U
#define VSS_ARGON2ID_SALT_LEN       16U
#define VSS_ARGON2ID_TAG_LEN        32U
#define VSS_ARGON2ID_PHC_MAX_LEN    256U

/**
 * Low-level RFC 9106 Argon2id raw derivation (supports optional secret key and associated data
 * for RFC 9106 test vector verification).
 */
bool vss_argon2id_raw(
    const uint8_t *pwd, size_t pwd_len,
    const uint8_t *salt, size_t salt_len,
    const uint8_t *secret, size_t secret_len,
    const uint8_t *ad, size_t ad_len,
    uint32_t t_cost, uint32_t m_cost, uint32_t p_cost,
    uint8_t *out, size_t out_len);

/**
 * Hash a password into a PHC-formatted string:
 * $argon2id$v=19$m=<m_cost>,t=<t_cost>,p=<p_cost>$<salt_b64>$<hash_b64>
 * Uses a fresh 16-byte OS CSPRNG salt.
 */
bool vss_argon2id_hash_password(
    const char *password, size_t password_len,
    uint32_t m_cost, uint32_t t_cost, uint32_t p_cost,
    char *out_phc, size_t out_phc_cap);

/**
 * Verify a password against a PHC-formatted Argon2id string in constant time.
 * Returns false on malformed PHC strings, unsupported parameters, or mismatch.
 */
bool vss_argon2id_verify_password(
    const char *password, size_t password_len,
    const char *phc_hash);

#endif
