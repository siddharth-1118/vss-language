#ifndef VSS_DURABLE_SERDE_H
#define VSS_DURABLE_SERDE_H

#include "value.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VSS_DURABLE_SERDE_VERSION 1
#define VSS_DURABLE_SERDE_MAX_DEPTH 64
#define VSS_DURABLE_SERDE_MAX_BYTES (16U * 1024U * 1024U)
#define VSS_DURABLE_SERDE_MAX_LIST 65536U
#define VSS_DURABLE_SERDE_MAX_MAP 4096U

/* Deterministically serializes a supported VSS_Value into canonical JSON.
 * Rejects SecretBuffer, buffers, closures, tasks, native handles, classes,
 * instances, NaN/Inf, and cyclic containers with an R1002 diagnostic. */
bool vss_durable_serialize_value(
    VSS_Value val,
    char **out_json,
    size_t *out_len,
    char *err_buf,
    size_t err_cap
);

/* Deserializes and strictly validates a canonical serialized value. */
bool vss_durable_deserialize_value(
    const char *json_str,
    size_t json_len,
    VSS_Value *out_val,
    char *err_buf,
    size_t err_cap
);

/* Computes SHA-256 hex digest of a deterministically serialized value. */
bool vss_durable_hash_value(
    VSS_Value val,
    char out_hex[65],
    char *err_buf,
    size_t err_cap
);

#endif
