#include "durable_serde.h"
#include "durable.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} SerdeBuf;

static bool sb_grow(SerdeBuf *b, size_t need) {
    if (b->len + need + 1 > VSS_DURABLE_SERDE_MAX_BYTES) return false;
    if (b->len + need + 1 <= b->cap) return true;
    size_t ncap = b->cap == 0 ? 128 : b->cap;
    while (ncap < b->len + need + 1) {
        if (ncap > VSS_DURABLE_SERDE_MAX_BYTES / 2) ncap = VSS_DURABLE_SERDE_MAX_BYTES;
        else ncap *= 2;
        if (ncap < b->len + need + 1 && ncap == VSS_DURABLE_SERDE_MAX_BYTES) return false;
    }
    char *nd = (char *)realloc(b->data, ncap);
    if (!nd) return false;
    b->data = nd;
    b->cap = ncap;
    return true;
}

static bool sb_append_n(SerdeBuf *b, const char *s, size_t n) {
    if (!sb_grow(b, n)) return false;
    if (n > 0) memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
    return true;
}

static bool sb_append(SerdeBuf *b, const char *s) {
    return sb_append_n(b, s, strlen(s));
}

static bool sb_append_json_str(SerdeBuf *b, const char *s) {
    if (!sb_append_n(b, "\"", 1)) return false;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            unsigned char c = *p;
            if (c == '"') { if (!sb_append(b, "\\\"")) return false; }
            else if (c == '\\') { if (!sb_append(b, "\\\\")) return false; }
            else if (c == '\n') { if (!sb_append(b, "\\n")) return false; }
            else if (c == '\r') { if (!sb_append(b, "\\r")) return false; }
            else if (c == '\t') { if (!sb_append(b, "\\t")) return false; }
            else if (c == '\b') { if (!sb_append(b, "\\b")) return false; }
            else if (c == '\f') { if (!sb_append(b, "\\f")) return false; }
            else if (c < 0x20) {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04x", c);
                if (!sb_append(b, esc)) return false;
            } else {
                if (!sb_append_n(b, (const char *)p, 1)) return false;
            }
        }
    }
    return sb_append_n(b, "\"", 1);
}

typedef struct {
    const void *ancestors[VSS_DURABLE_SERDE_MAX_DEPTH];
    int depth;
} SerdeCtx;

static int cmp_map_idx(const void *a, const void *b, void *ctx) {
    const VSS_ValMap *m = (const VSS_ValMap *)ctx;
    size_t ia = *(const size_t *)a;
    size_t ib = *(const size_t *)b;
    return strcmp(m->entries[ia].key, m->entries[ib].key);
}

/* Portable insertion sort for map indices (avoids qsort_r/qsort_s portability differences). */
static void sort_map_indices(const VSS_ValMap *m, size_t *idxs, size_t n) {
    for (size_t i = 1; i < n; i++) {
        size_t key_idx = idxs[i];
        const char *key_str = m->entries[key_idx].key;
        size_t j = i;
        while (j > 0 && strcmp(m->entries[idxs[j - 1]].key, key_str) > 0) {
            idxs[j] = idxs[j - 1];
            j--;
        }
        idxs[j] = key_idx;
    }
    (void)cmp_map_idx;
}

static bool ser_val(VSS_Value v, SerdeBuf *b, SerdeCtx *ctx, char *err_buf, size_t err_cap) {
    if (ctx->depth >= VSS_DURABLE_SERDE_MAX_DEPTH) {
        snprintf(err_buf, err_cap, "R1002: Value exceeds maximum durable serialization depth (%d).", VSS_DURABLE_SERDE_MAX_DEPTH);
        return false;
    }

    switch (v.type) {
        case VSS_VAL_EMPTY:
            return sb_append(b, "null");
        case VSS_VAL_BOOL:
            return sb_append(b, v.as.boolean ? "true" : "false");
        case VSS_VAL_NUMBER: {
            if (!isfinite(v.as.number)) {
                snprintf(err_buf, err_cap, "R1002: Non-finite number (NaN/Inf) cannot be deterministically serialized.");
                return false;
            }
            double d = (v.as.number == 0.0) ? 0.0 : v.as.number; /* normalize -0.0 */
            char nbuf[64];
            snprintf(nbuf, sizeof(nbuf), "%.17g", d);
            return sb_append(b, nbuf);
        }
        case VSS_VAL_STRING:
            return sb_append_json_str(b, v.as.string ? v.as.string->chars : "");
        case VSS_VAL_LIST: {
            const VSS_ValList *l = v.as.list;
            if (!l) return sb_append(b, "[]");
            if (l->count > VSS_DURABLE_SERDE_MAX_LIST) {
                snprintf(err_buf, err_cap, "R1002: List length (%zu) exceeds durable serialization limit (%u).", l->count, VSS_DURABLE_SERDE_MAX_LIST);
                return false;
            }
            for (int i = 0; i < ctx->depth; i++) {
                if (ctx->ancestors[i] == (const void *)l) {
                    snprintf(err_buf, err_cap, "R1002: Cyclic list cannot be serialized into durable state.");
                    return false;
                }
            }
            ctx->ancestors[ctx->depth++] = (const void *)l;
            bool ok = sb_append_n(b, "[", 1);
            for (size_t i = 0; ok && i < l->count; i++) {
                if (i > 0) ok = sb_append_n(b, ",", 1);
                if (ok) ok = ser_val(l->items[i], b, ctx, err_buf, err_cap);
            }
            if (ok) ok = sb_append_n(b, "]", 1);
            ctx->depth--;
            return ok;
        }
        case VSS_VAL_MAP: {
            const VSS_ValMap *m = v.as.map;
            if (!m) return sb_append(b, "{}");
            if (m->count > VSS_DURABLE_SERDE_MAX_MAP) {
                snprintf(err_buf, err_cap, "R1002: Map size (%zu) exceeds durable serialization limit (%u).", m->count, VSS_DURABLE_SERDE_MAX_MAP);
                return false;
            }
            for (int i = 0; i < ctx->depth; i++) {
                if (ctx->ancestors[i] == (const void *)m) {
                    snprintf(err_buf, err_cap, "R1002: Cyclic map cannot be serialized into durable state.");
                    return false;
                }
            }
            ctx->ancestors[ctx->depth++] = (const void *)m;
            size_t *idxs = m->count > 0 ? (size_t *)malloc(m->count * sizeof(size_t)) : NULL;
            if (m->count > 0 && !idxs) {
                ctx->depth--;
                snprintf(err_buf, err_cap, "Out of memory sorting map keys for serialization.");
                return false;
            }
            for (size_t i = 0; i < m->count; i++) idxs[i] = i;
            if (m->count > 1) sort_map_indices(m, idxs, m->count);

            bool ok = sb_append_n(b, "{", 1);
            for (size_t i = 0; ok && i < m->count; i++) {
                size_t ei = idxs[i];
                if (i > 0) ok = sb_append_n(b, ",", 1);
                if (ok) ok = sb_append_json_str(b, m->entries[ei].key);
                if (ok) ok = sb_append_n(b, ":", 1);
                if (ok) ok = ser_val(m->entries[ei].value, b, ctx, err_buf, err_cap);
            }
            if (ok) ok = sb_append_n(b, "}", 1);
            free(idxs);
            ctx->depth--;
            return ok;
        }
        case VSS_VAL_BUFFER:
            snprintf(err_buf, err_cap, "R1002: Buffers and SecretBuffers cannot be serialized into durable state.");
            return false;
        case VSS_VAL_TASK:
        case VSS_VAL_NATIVE:
        case VSS_VAL_BOUND_NATIVE:
        case VSS_VAL_CLOSURE:
        case VSS_VAL_FUNCTION:
            snprintf(err_buf, err_cap, "R1002: Tasks and closures cannot be serialized into durable state.");
            return false;
        case VSS_VAL_CLASS:
        case VSS_VAL_INSTANCE:
        case VSS_VAL_ENUM:
        case VSS_VAL_ENUM_VAL:
            snprintf(err_buf, err_cap, "R1002: Runtime object/class/handle cannot be serialized into durable state.");
            return false;
    }
    snprintf(err_buf, err_cap, "R1002: Unsupported value type in durable serialization.");
    return false;
}

bool vss_durable_serialize_value(
    VSS_Value val,
    char **out_json,
    size_t *out_len,
    char *err_buf,
    size_t err_cap
) {
    if (!out_json) return false;
    *out_json = NULL;
    if (out_len) *out_len = 0;

    SerdeBuf b = {0};
    SerdeCtx ctx;
    memset(&ctx, 0, sizeof(ctx));

    if (!sb_append(&b, "{\"v\":1,\"val\":")) {
        free(b.data);
        snprintf(err_buf, err_cap, "Out of memory starting durable serialization.");
        return false;
    }
    if (!ser_val(val, &b, &ctx, err_buf, err_cap)) {
        free(b.data);
        if (!err_buf[0]) snprintf(err_buf, err_cap, "R1002: Durable serialization failed or exceeded size limit.");
        return false;
    }
    if (!sb_append_n(&b, "}", 1)) {
        free(b.data);
        snprintf(err_buf, err_cap, "R1002: Durable serialized payload exceeds 16 MB limit.");
        return false;
    }
    *out_json = b.data;
    if (out_len) *out_len = b.len;
    return true;
}

/* ---- Strict Deserializer ---- */

static void skip_ws(const char **p, const char *end) {
    while (*p < end && isspace((unsigned char)**p)) (*p)++;
}

static bool parse_str(const char **p, const char *end, char **out_s, char *err_buf, size_t err_cap) {
    if (*p >= end || **p != '"') {
        snprintf(err_buf, err_cap, "Corrupted durable state: expected string.");
        return false;
    }
    (*p)++;
    SerdeBuf b = {0};
    while (*p < end && **p != '"') {
        unsigned char c = (unsigned char)**p;
        if (c == '\\') {
            (*p)++;
            if (*p >= end) { free(b.data); snprintf(err_buf, err_cap, "Truncated string escape in durable state."); return false; }
            char esc = **p;
            if (esc == 'u') {
                if (*p + 4 >= end) { free(b.data); snprintf(err_buf, err_cap, "Truncated \\uXXXX in durable state."); return false; }
                unsigned int cp = 0;
                for (int i = 0; i < 4; i++) {
                    (*p)++;
                    char hc = **p;
                    if (!isxdigit((unsigned char)hc)) { free(b.data); snprintf(err_buf, err_cap, "Invalid \\uXXXX in durable state."); return false; }
                    cp <<= 4;
                    if (hc >= '0' && hc <= '9') cp |= (unsigned int)(hc - '0');
                    else if (hc >= 'a' && hc <= 'f') cp |= (unsigned int)(hc - 'a' + 10);
                    else cp |= (unsigned int)(hc - 'A' + 10);
                }
                char u8[3];
                size_t ul = 0;
                if (cp < 0x80) { u8[0] = (char)cp; ul = 1; }
                else if (cp < 0x800) { u8[0] = (char)(0xC0 | (cp >> 6)); u8[1] = (char)(0x80 | (cp & 0x3F)); ul = 2; }
                else { u8[0] = (char)(0xE0 | (cp >> 12)); u8[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); u8[2] = (char)(0x80 | (cp & 0x3F)); ul = 3; }
                if (!sb_append_n(&b, u8, ul)) { free(b.data); return false; }
                (*p)++;
                continue;
            }
            char outc = esc;
            if (esc == 'n') outc = '\n';
            else if (esc == 'r') outc = '\r';
            else if (esc == 't') outc = '\t';
            else if (esc == 'b') outc = '\b';
            else if (esc == 'f') outc = '\f';
            if (!sb_append_n(&b, &outc, 1)) { free(b.data); return false; }
            (*p)++;
        } else {
            if (!sb_append_n(&b, (const char *)*p, 1)) { free(b.data); return false; }
            (*p)++;
        }
    }
    if (*p >= end || **p != '"') {
        free(b.data);
        snprintf(err_buf, err_cap, "Unterminated string in durable state.");
        return false;
    }
    (*p)++;
    *out_s = b.data ? b.data : (char *)calloc(1, 1);
    return *out_s != NULL;
}

static bool parse_val(const char **p, const char *end, int depth, VSS_Value *out, char *err_buf, size_t err_cap) {
    if (depth >= VSS_DURABLE_SERDE_MAX_DEPTH) {
        snprintf(err_buf, err_cap, "Corrupted durable state: recursion depth exceeded.");
        return false;
    }
    skip_ws(p, end);
    if (*p >= end) {
        snprintf(err_buf, err_cap, "Truncated durable state payload.");
        return false;
    }
    char c = **p;
    if (c == 'n' && end - *p >= 4 && strncmp(*p, "null", 4) == 0) {
        *p += 4;
        *out = vss_value_new_empty();
        return true;
    }
    if (c == 't' && end - *p >= 4 && strncmp(*p, "true", 4) == 0) {
        *p += 4;
        *out = vss_value_new_bool(true);
        return true;
    }
    if (c == 'f' && end - *p >= 5 && strncmp(*p, "false", 5) == 0) {
        *p += 5;
        *out = vss_value_new_bool(false);
        return true;
    }
    if (c == '"') {
        char *s = NULL;
        if (!parse_str(p, end, &s, err_buf, err_cap)) return false;
        *out = vss_value_new_string(s);
        free(s);
        return true;
    }
    if (c == '[') {
        (*p)++;
        VSS_Value list = vss_value_new_list();
        skip_ws(p, end);
        if (*p < end && **p == ']') { (*p)++; *out = list; return true; }
        for (;;) {
            if (list.as.list->count >= VSS_DURABLE_SERDE_MAX_LIST) {
                vss_value_release(list);
                snprintf(err_buf, err_cap, "Durable state list exceeds max elements.");
                return false;
            }
            VSS_Value elem;
            if (!parse_val(p, end, depth + 1, &elem, err_buf, err_cap)) {
                vss_value_release(list);
                return false;
            }
            vss_val_list_append(list.as.list, elem);
            vss_value_release(elem);
            skip_ws(p, end);
            if (*p < end && **p == ',') { (*p)++; continue; }
            if (*p < end && **p == ']') { (*p)++; *out = list; return true; }
            vss_value_release(list);
            snprintf(err_buf, err_cap, "Corrupted list in durable state.");
            return false;
        }
    }
    if (c == '{') {
        (*p)++;
        VSS_Value mp = vss_value_new_map();
        skip_ws(p, end);
        if (*p < end && **p == '}') { (*p)++; *out = mp; return true; }
        for (;;) {
            if (mp.as.map->count >= VSS_DURABLE_SERDE_MAX_MAP) {
                vss_value_release(mp);
                snprintf(err_buf, err_cap, "Durable state map exceeds max entries.");
                return false;
            }
            skip_ws(p, end);
            char *k = NULL;
            if (!parse_str(p, end, &k, err_buf, err_cap)) { vss_value_release(mp); return false; }
            skip_ws(p, end);
            if (*p >= end || **p != ':') { free(k); vss_value_release(mp); snprintf(err_buf, err_cap, "Expected ':' in durable map."); return false; }
            (*p)++;
            VSS_Value ev;
            if (!parse_val(p, end, depth + 1, &ev, err_buf, err_cap)) { free(k); vss_value_release(mp); return false; }
            VSS_ValMapEntry *ne = (VSS_ValMapEntry *)realloc(mp.as.map->entries, sizeof(VSS_ValMapEntry) * (mp.as.map->count + 1));
            if (!ne) { free(k); vss_value_release(ev); vss_value_release(mp); return false; }
            mp.as.map->entries = ne;
            mp.as.map->entries[mp.as.map->count].key = k;
            mp.as.map->entries[mp.as.map->count].value = ev;
            mp.as.map->count++;
            skip_ws(p, end);
            if (*p < end && **p == ',') { (*p)++; continue; }
            if (*p < end && **p == '}') { (*p)++; *out = mp; return true; }
            vss_value_release(mp);
            snprintf(err_buf, err_cap, "Corrupted map in durable state.");
            return false;
        }
    }
    if (c == '-' || isdigit((unsigned char)c)) {
        char *num_end = NULL;
        double d = strtod(*p, &num_end);
        if (num_end == *p || !isfinite(d)) {
            snprintf(err_buf, err_cap, "Invalid number in durable state.");
            return false;
        }
        *p = num_end;
        *out = vss_value_new_number(d);
        return true;
    }
    snprintf(err_buf, err_cap, "Unexpected token '%c' in durable state.", c);
    return false;
}

bool vss_durable_deserialize_value(
    const char *json_str,
    size_t json_len,
    VSS_Value *out_val,
    char *err_buf,
    size_t err_cap
) {
    if (!json_str || !out_val) return false;
    if (json_len > VSS_DURABLE_SERDE_MAX_BYTES) {
        snprintf(err_buf, err_cap, "Durable state payload exceeds max size.");
        return false;
    }
    const char *p = json_str;
    const char *end = json_str + json_len;
    VSS_Value env_obj;
    if (!parse_val(&p, end, 0, &env_obj, err_buf, err_cap)) return false;
    skip_ws(&p, end);
    if (p != end) {
        vss_value_release(env_obj);
        snprintf(err_buf, err_cap, "Trailing bytes in durable state payload.");
        return false;
    }
    if (env_obj.type != VSS_VAL_MAP) {
        vss_value_release(env_obj);
        snprintf(err_buf, err_cap, "Corrupted durable state envelope.");
        return false;
    }
    double ver = -1;
    bool has_val = false;
    VSS_Value inner = vss_value_new_empty();
    for (size_t i = 0; i < env_obj.as.map->count; i++) {
        const char *k = env_obj.as.map->entries[i].key;
        if (strcmp(k, "v") == 0 && env_obj.as.map->entries[i].value.type == VSS_VAL_NUMBER) {
            ver = env_obj.as.map->entries[i].value.as.number;
        } else if (strcmp(k, "val") == 0) {
            inner = env_obj.as.map->entries[i].value;
            vss_value_retain(inner);
            has_val = true;
        }
    }
    vss_value_release(env_obj);
    if (ver != (double)VSS_DURABLE_SERDE_VERSION || !has_val) {
        vss_value_release(inner);
        snprintf(err_buf, err_cap, "Incompatible or missing durable state version/value.");
        return false;
    }
    *out_val = inner;
    return true;
}

bool vss_durable_hash_value(
    VSS_Value val,
    char out_hex[65],
    char *err_buf,
    size_t err_cap
) {
    char *json = NULL;
    size_t len = 0;
    if (!vss_durable_serialize_value(val, &json, &len, err_buf, err_cap)) return false;
    vss_durable_sha256_hex((const uint8_t *)json, len, out_hex);
    free(json);
    return true;
}
