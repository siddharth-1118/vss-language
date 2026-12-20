#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "durable.h"
#include "durable_serde.h"
#include "artifact.h"
#include "checkpoint.h"
#include "platform.h"
#include "value.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

static void dur_sleep_ms(int64_t ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000);
    ts.tv_nsec = (long)((ms % 1000) * 1000000L);
    nanosleep(&ts, NULL);
#endif
}

/* ---- Compact FIPS 180-4 SHA-256 ---- */

static inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32 - n));
}

static const uint32_t K256[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + K256[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

void vss_durable_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    uint32_t state[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    uint8_t block[64];
    size_t i = 0;
    while (i + 64 <= len) {
        sha256_transform(state, data + i);
        i += 64;
    }
    size_t rem = len - i;
    memset(block, 0, sizeof(block));
    if (rem > 0) memcpy(block, data + i, rem);
    block[rem] = 0x80;
    if (rem >= 56) {
        sha256_transform(state, block);
        memset(block, 0, sizeof(block));
    }
    uint64_t bit_len = (uint64_t)len * 8ULL;
    for (int j = 0; j < 8; j++) {
        block[63 - j] = (uint8_t)((bit_len >> (j * 8)) & 0xFF);
    }
    sha256_transform(state, block);
    static const char hex[] = "0123456789abcdef";
    for (int j = 0; j < 8; j++) {
        out_hex[j * 8 + 0] = hex[(state[j] >> 28) & 0xF];
        out_hex[j * 8 + 1] = hex[(state[j] >> 24) & 0xF];
        out_hex[j * 8 + 2] = hex[(state[j] >> 20) & 0xF];
        out_hex[j * 8 + 3] = hex[(state[j] >> 16) & 0xF];
        out_hex[j * 8 + 4] = hex[(state[j] >> 12) & 0xF];
        out_hex[j * 8 + 5] = hex[(state[j] >> 8) & 0xF];
        out_hex[j * 8 + 6] = hex[(state[j] >> 4) & 0xF];
        out_hex[j * 8 + 7] = hex[state[j] & 0xF];
    }
    out_hex[64] = '\0';
}

const char *vss_effect_class_str(VssEffectClass eff) {
    switch (eff) {
        case VSS_EFF_PURE: return "PURE";
        case VSS_EFF_TRANSACTIONAL: return "TRANSACTIONAL";
        case VSS_EFF_MANAGED_ARTIFACT: return "MANAGED_ARTIFACT";
        case VSS_EFF_EXTERNAL: return "EXTERNAL";
        case VSS_EFF_UNKNOWN: return "UNKNOWN";
    }
    return "UNKNOWN";
}

bool vss_durable_has_job(VSS_Block program) {
    for (size_t i = 0; i < program.count; i++) {
        VSS_Stmt *s = program.statements[i];
        if (s && s->kind == VSS_STMT_TASK && s->as.task.is_durable) {
            return true;
        }
    }
    return false;
}

static bool eval_const_int(const VSS_Expr *e, int64_t *out_val) {
    if (!e) return false;
    if (e->kind == VSS_EXPR_NUMBER) {
        *out_val = (int64_t)e->as.number;
        return true;
    }
    if (e->kind == VSS_EXPR_UNARY && e->as.unary.op == VSS_TOKEN_MINUS) {
        int64_t v = 0;
        if (eval_const_int(e->as.unary.operand, &v)) {
            *out_val = -v;
            return true;
        }
    }
    if (e->kind == VSS_EXPR_BINARY) {
        int64_t l = 0, r = 0;
        if (eval_const_int(e->as.binary.left, &l) && eval_const_int(e->as.binary.right, &r)) {
            switch (e->as.binary.op) {
                case VSS_TOKEN_PLUS: *out_val = l + r; return true;
                case VSS_TOKEN_MINUS: *out_val = l - r; return true;
                case VSS_TOKEN_STAR: *out_val = l * r; return true;
                case VSS_TOKEN_SLASH: if (r != 0) { *out_val = l / r; return true; } break;
                case VSS_TOKEN_PERCENT: if (r != 0) { *out_val = l % r; return true; } break;
                default: break;
            }
        }
    }
    return false;
}

static bool extract_range_from_expr(const VSS_Expr *e, int64_t *out_start, int64_t *out_end) {
    if (!e) return false;
    if (e->kind == VSS_EXPR_CALL && e->as.call.callee && e->as.call.callee->kind == VSS_EXPR_NAME) {
        const char *fn = e->as.call.callee->as.name;
        if ((strcmp(fn, "range") == 0 || strcmp(fn, "durable_range") == 0) && e->as.call.count == 2) {
            return eval_const_int(e->as.call.args[0], out_start) &&
                   eval_const_int(e->as.call.args[1], out_end);
        }
    }
    return false;
}

static bool find_checkpoint_interval(VSS_Block blk, int64_t *out_batch) {
    for (size_t i = 0; i < blk.count; i++) {
        VSS_Stmt *s = blk.statements[i];
        if (!s) continue;
        if (s->kind == VSS_STMT_CHECKPOINT) {
            int64_t v = 0;
            if (eval_const_int(s->as.checkpoint.interval_expr, &v) && v > 0) {
                *out_batch = v;
                return true;
            }
            return false;
        }
        if (s->kind == VSS_STMT_STEP && find_checkpoint_interval(s->as.step.body, out_batch)) return true;
        if (s->kind == VSS_STMT_RETRY && find_checkpoint_interval(s->as.retry.body, out_batch)) return true;
        if (s->kind == VSS_STMT_REPEAT_EACH && find_checkpoint_interval(s->as.repeat_each.body, out_batch)) return true;
        if (s->kind == VSS_STMT_REPEAT_COUNT && find_checkpoint_interval(s->as.repeat_count.body, out_batch)) return true;
        if (s->kind == VSS_STMT_REPEAT_RANGE && find_checkpoint_interval(s->as.repeat_range.body, out_batch)) return true;
        if (s->kind == VSS_STMT_DURING && find_checkpoint_interval(s->as.during.body, out_batch)) return true;
        if (s->kind == VSS_STMT_WHEN) {
            for (size_t b = 0; b < s->as.when.branch_count; b++) {
                if (find_checkpoint_interval(s->as.when.branches[b].block, out_batch)) return true;
            }
            if (find_checkpoint_interval(s->as.when.otherwise_branch, out_batch)) return true;
        }
    }
    return false;
}

static void scan_job_features(VSS_Block blk, bool *has_steps, bool *has_arts) {
    for (size_t i = 0; i < blk.count; i++) {
        VSS_Stmt *s = blk.statements[i];
        if (!s) continue;
        if (s->kind == VSS_STMT_STEP) {
            *has_steps = true;
            scan_job_features(s->as.step.body, has_steps, has_arts);
        } else if (s->kind == VSS_STMT_RETRY) {
            scan_job_features(s->as.retry.body, has_steps, has_arts);
        } else if (s->kind == VSS_STMT_REPEAT_EACH) {
            scan_job_features(s->as.repeat_each.body, has_steps, has_arts);
        } else if (s->kind == VSS_STMT_WHEN) {
            for (size_t b = 0; b < s->as.when.branch_count; b++) {
                scan_job_features(s->as.when.branches[b].block, has_steps, has_arts);
            }
            scan_job_features(s->as.when.otherwise_branch, has_steps, has_arts);
        } else if (s->kind == VSS_STMT_EXPR && s->as.expr_stmt.expression &&
                   s->as.expr_stmt.expression->kind == VSS_EXPR_CALL) {
            const VSS_Expr *cal = s->as.expr_stmt.expression->as.call.callee;
            if (cal && cal->kind == VSS_EXPR_NAME && strcmp(cal->as.name, "durable_output") == 0) {
                *has_arts = true;
            } else if (cal && cal->kind == VSS_EXPR_FIELD_ACCESS &&
                       cal->as.field_access.map && cal->as.field_access.map->kind == VSS_EXPR_NAME &&
                       strcmp(cal->as.field_access.map->as.name, "durable") == 0) {
                *has_arts = true;
            }
        }
    }
}

static void compute_dependency_identity(VSS_Block program, char out_hex[65]) {
    size_t cap = 512;
    size_t len = 0;
    char *acc = (char *)malloc(cap);
    if (!acc) {
        vss_durable_sha256_hex((const uint8_t *)"", 0, out_hex);
        return;
    }
    acc[0] = '\0';

    char exe_dir[384] = {0};
    vss_get_exe_dir(exe_dir, sizeof(exe_dir));
    const char *stdlib_env = getenv("VSS_STDLIB_DIR");

    for (size_t i = 0; i < program.count; i++) {
        VSS_Stmt *s = program.statements[i];
        if (!s || s->kind != VSS_STMT_GRAB) continue;
        const char *mod = s->as.grab.module_name;
        char cands[6][512];
        int nc = 0;
        snprintf(cands[nc++], 512, "%s.vss", mod);
        snprintf(cands[nc++], 512, ".vss_modules/%s.vss", mod);
        if (stdlib_env && stdlib_env[0]) snprintf(cands[nc++], 512, "%s/%s.vss", stdlib_env, mod);
        if (exe_dir[0]) {
            snprintf(cands[nc++], 512, "%s/../packages/%s.vss", exe_dir, mod);
            snprintf(cands[nc++], 512, "%s/packages/%s.vss", exe_dir, mod);
        }
        snprintf(cands[nc++], 512, "packages/%s.vss", mod);

        char mod_hash[65];
        vss_durable_sha256_hex((const uint8_t *)"MISSING", 7, mod_hash);
        for (int ci = 0; ci < nc; ci++) {
            FILE *f = fopen(cands[ci], "rb");
            if (f) {
                fseek(f, 0, SEEK_END);
                long sz = ftell(f);
                rewind(f);
                if (sz >= 0 && sz <= 16777216L) {
                    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1);
                    if (buf) {
                        size_t rb = fread(buf, 1, (size_t)sz, f);
                        vss_durable_sha256_hex(buf, rb, mod_hash);
                        free(buf);
                    }
                }
                fclose(f);
                break;
            }
        }
        char entry[256];
        int elen = snprintf(entry, sizeof(entry), "%s=%s;", mod, mod_hash);
        if (len + (size_t)elen + 1 >= cap) {
            cap = (len + (size_t)elen + 1) * 2;
            char *nacc = (char *)realloc(acc, cap);
            if (!nacc) break;
            acc = nacc;
        }
        memcpy(acc + len, entry, (size_t)elen + 1);
        len += (size_t)elen;
    }
    vss_durable_sha256_hex((const uint8_t *)acc, len, out_hex);
    free(acc);
}

bool vss_durable_extract_spec(
    VSS_Block program,
    const char *source_text,
    const char *source_path,
    VssDurableJobSpec *out_spec,
    char *err_buf,
    size_t err_cap
) {
    memset(out_spec, 0, sizeof(*out_spec));
    const VSS_Stmt *dtask = NULL;
    for (size_t i = 0; i < program.count; i++) {
        VSS_Stmt *s = program.statements[i];
        if (s && s->kind == VSS_STMT_TASK && s->as.task.is_durable) {
            if (dtask) {
                snprintf(err_buf, err_cap, "R1008: Multiple 'durable task' definitions in one file are not yet supported.");
                return false;
            }
            dtask = s;
        }
    }
    if (!dtask) {
        out_spec->has_durable_task = false;
        return true;
    }
    out_spec->has_durable_task = true;
    out_spec->durable_task = dtask;
    snprintf(out_spec->job_name, sizeof(out_spec->job_name), "%s", dtask->as.task.name);

    const VSS_Stmt *loop = NULL;
    for (size_t i = 0; i < dtask->as.task.body.count; i++) {
        VSS_Stmt *s = dtask->as.task.body.statements[i];
        if (s && s->kind == VSS_STMT_REPEAT_EACH) {
            loop = s;
            break;
        }
    }
    if (!loop) {
        snprintf(err_buf, err_cap, "R1008: Durable task '%s' must contain a 'repeat each <id> in <ids>' loop.", out_spec->job_name);
        return false;
    }
    out_spec->loop_stmt = loop;

    int64_t batch = 100;
    if (!find_checkpoint_interval(loop->as.repeat_each.body, &batch) || batch <= 0) {
        snprintf(err_buf, err_cap, "R1008: Durable task '%s' must contain 'checkpoint every <N> items' with N > 0.", out_spec->job_name);
        return false;
    }
    out_spec->batch_size = batch;
    scan_job_features(dtask->as.task.body, &out_spec->has_steps, &out_spec->has_managed_artifacts);

    bool found_call = false;
    int64_t in_start = 1, in_end = 0;
    for (size_t i = 0; i < program.count; i++) {
        VSS_Stmt *s = program.statements[i];
        if (!s || s->kind != VSS_STMT_EXPR) continue;
        VSS_Expr *ex = s->as.expr_stmt.expression;
        if (!ex || ex->kind != VSS_EXPR_CALL || !ex->as.call.callee ||
            ex->as.call.callee->kind != VSS_EXPR_NAME) continue;
        if (strcmp(ex->as.call.callee->as.name, out_spec->job_name) != 0) continue;

        if (ex->as.call.count == 1) {
            VSS_Expr *arg0 = ex->as.call.args[0];
            if (extract_range_from_expr(arg0, &in_start, &in_end)) {
                found_call = true;
            } else if (arg0->kind == VSS_EXPR_NAME) {
                for (size_t k = 0; k < i; k++) {
                    VSS_Stmt *prev = program.statements[k];
                    if (prev && prev->kind == VSS_STMT_MAKE && strcmp(prev->as.make.name, arg0->as.name) == 0) {
                        if (extract_range_from_expr(prev->as.make.initializer, &in_start, &in_end)) found_call = true;
                    } else if (prev && prev->kind == VSS_STMT_KEEP && strcmp(prev->as.keep.name, arg0->as.name) == 0) {
                        if (extract_range_from_expr(prev->as.keep.initializer, &in_start, &in_end)) found_call = true;
                    }
                }
            }
        } else if (ex->as.call.count == 2) {
            if (eval_const_int(ex->as.call.args[0], &in_start) &&
                eval_const_int(ex->as.call.args[1], &in_end)) {
                found_call = true;
            }
        }
        if (found_call) break;
    }

    if (!found_call) {
        snprintf(err_buf, err_cap,
                 "R1008: Durable job '%s' must be invoked at top level with range(start, end) or (start, end).",
                 out_spec->job_name);
        return false;
    }

    out_spec->input_start = in_start;
    out_spec->input_end = in_end;
    out_spec->total_items = (in_end >= in_start) ? (in_end - in_start + 1) : 0;

    vss_durable_sha256_hex((const uint8_t *)source_text, strlen(source_text), out_spec->source_identity);
    compute_dependency_identity(program, out_spec->dependency_identity);

    char range_buf[128];
    snprintf(range_buf, sizeof(range_buf), "range:%lld:%lld:batch:%lld",
             (long long)in_start, (long long)in_end, (long long)batch);
    vss_durable_sha256_hex((const uint8_t *)range_buf, strlen(range_buf), out_spec->input_identity);
    (void)source_path;
    return true;
}

/* ---- Conservative Effect-Class Analyzer (R1001-R1008) ---- */

static const VSS_Stmt *find_local_task(VSS_Block program, const char *name) {
    for (size_t i = 0; i < program.count; i++) {
        VSS_Stmt *s = program.statements[i];
        if (s && s->kind == VSS_STMT_TASK && strcmp(s->as.task.name, name) == 0) {
            return s;
        }
    }
    return NULL;
}

static bool is_known_pure_builtin(const char *name) {
    if (!name) return false;
    return strcmp(name, "range") == 0 ||
           strcmp(name, "durable_range") == 0 ||
           strcmp(name, "__math_sin") == 0 ||
           strcmp(name, "__math_cos") == 0 ||
           strcmp(name, "__math_tan") == 0 ||
           strcmp(name, "__math_sqrt") == 0 ||
           strcmp(name, "__math_log") == 0 ||
           strcmp(name, "__math_ceil") == 0 ||
           strcmp(name, "__math_floor") == 0 ||
           strcmp(name, "__math_pow") == 0 ||
           strcmp(name, "__string_length") == 0 ||
           strcmp(name, "__string_lower") == 0 ||
           strcmp(name, "__string_upper") == 0 ||
           strcmp(name, "__string_trim") == 0 ||
           strcmp(name, "__string_substring") == 0 ||
           strcmp(name, "__string_find") == 0 ||
           strcmp(name, "__string_replace") == 0 ||
           strcmp(name, "__to_number") == 0 ||
           strcmp(name, "__to_string") == 0 ||
           strcmp(name, "__size") == 0 ||
           strcmp(name, "__abs") == 0 ||
           strcmp(name, "__durable_test_fail_once") == 0;
}

static bool is_managed_artifact_call(const VSS_Expr *callee) {
    if (!callee) return false;
    if (callee->kind == VSS_EXPR_NAME && strcmp(callee->as.name, "durable_output") == 0) return true;
    if (callee->kind == VSS_EXPR_FIELD_ACCESS &&
        callee->as.field_access.map && callee->as.field_access.map->kind == VSS_EXPR_NAME &&
        strcmp(callee->as.field_access.map->as.name, "durable") == 0 &&
        callee->as.field_access.field && callee->as.field_access.field->kind == VSS_EXPR_STRING &&
        strcmp(callee->as.field_access.field->as.string, "output") == 0) {
        return true;
    }
    return false;
}

static bool is_known_external_name(const char *name) {
    if (!name) return false;
    return strncmp(name, "__http", 6) == 0 ||
           strncmp(name, "__system", 8) == 0 ||
           strncmp(name, "__write", 7) == 0 ||
           strncmp(name, "__add", 5) == 0 ||
           strncmp(name, "__erase", 7) == 0 ||
           strncmp(name, "__mkdir", 7) == 0 ||
           strncmp(name, "__file_", 7) == 0 ||
           strncmp(name, "__socket_", 9) == 0 ||
           strncmp(name, "__ffi_", 6) == 0 ||
           strncmp(name, "__process_", 10) == 0 ||
           strncmp(name, "__pipe_", 7) == 0 ||
           strncmp(name, "__thread_", 9) == 0 ||
           strncmp(name, "__db_", 5) == 0 ||
           strncmp(name, "__time_", 7) == 0 ||
           strncmp(name, "__random", 8) == 0 ||
           strcmp(name, "send_email") == 0 ||
           strcmp(name, "charge_card") == 0 ||
           strcmp(name, "http_request") == 0;
}

static VssEffectClass merge_eff(VssEffectClass a, VssEffectClass b) {
    return (a > b) ? a : b;
}

typedef struct {
    const char *step_names[64];
    size_t step_count;
    int step_depth;
} EffWalkCtx;

static VssEffectClass check_block_effects(
    VSS_Block program,
    VSS_Block blk,
    const char **visited_tasks,
    size_t visited_count,
    EffWalkCtx *ectx,
    char *err_buf,
    size_t err_cap
);

static VssEffectClass check_expr_effects(
    VSS_Block program,
    const VSS_Expr *e,
    const char **visited_tasks,
    size_t visited_count,
    char *err_buf,
    size_t err_cap
) {
    if (!e) return VSS_EFF_PURE;
    switch (e->kind) {
        case VSS_EXPR_NUMBER:
        case VSS_EXPR_STRING:
        case VSS_EXPR_BOOL:
        case VSS_EXPR_EMPTY:
        case VSS_EXPR_NAME:
            return VSS_EFF_PURE;
        case VSS_EXPR_UNARY:
            return check_expr_effects(program, e->as.unary.operand, visited_tasks, visited_count, err_buf, err_cap);
        case VSS_EXPR_BINARY: {
            VssEffectClass l = check_expr_effects(program, e->as.binary.left, visited_tasks, visited_count, err_buf, err_cap);
            if (l >= VSS_EFF_EXTERNAL) return l;
            VssEffectClass r = check_expr_effects(program, e->as.binary.right, visited_tasks, visited_count, err_buf, err_cap);
            return merge_eff(l, r);
        }
        case VSS_EXPR_LIST: {
            VssEffectClass eff = VSS_EFF_PURE;
            for (size_t i = 0; i < e->as.list.count; i++) {
                eff = merge_eff(eff, check_expr_effects(program, e->as.list.elements[i], visited_tasks, visited_count, err_buf, err_cap));
                if (eff >= VSS_EFF_EXTERNAL) return eff;
            }
            return eff;
        }
        case VSS_EXPR_MAP: {
            VssEffectClass eff = VSS_EFF_PURE;
            for (size_t i = 0; i < e->as.map.count; i++) {
                eff = merge_eff(eff, check_expr_effects(program, e->as.map.values[i], visited_tasks, visited_count, err_buf, err_cap));
                if (eff >= VSS_EFF_EXTERNAL) return eff;
            }
            return eff;
        }
        case VSS_EXPR_FIELD_ACCESS: {
            VssEffectClass l = check_expr_effects(program, e->as.field_access.map, visited_tasks, visited_count, err_buf, err_cap);
            if (l >= VSS_EFF_EXTERNAL) return l;
            return merge_eff(l, check_expr_effects(program, e->as.field_access.field, visited_tasks, visited_count, err_buf, err_cap));
        }
        case VSS_EXPR_ITEM_ACCESS: {
            VssEffectClass l = check_expr_effects(program, e->as.item_access.list, visited_tasks, visited_count, err_buf, err_cap);
            if (l >= VSS_EFF_EXTERNAL) return l;
            return merge_eff(l, check_expr_effects(program, e->as.item_access.index, visited_tasks, visited_count, err_buf, err_cap));
        }
        case VSS_EXPR_CALL: {
            VssEffectClass eff = VSS_EFF_PURE;
            for (size_t i = 0; i < e->as.call.count; i++) {
                eff = merge_eff(eff, check_expr_effects(program, e->as.call.args[i], visited_tasks, visited_count, err_buf, err_cap));
                if (eff >= VSS_EFF_EXTERNAL) return eff;
            }
            if (is_managed_artifact_call(e->as.call.callee)) {
                return merge_eff(eff, VSS_EFF_MANAGED_ARTIFACT);
            }
            if (!e->as.call.callee || e->as.call.callee->kind != VSS_EXPR_NAME) {
                snprintf(err_buf, err_cap,
                         "R1001: Indirect or dynamic call at line %d is not recoverable (effect: UNKNOWN).",
                         e->line);
                return VSS_EFF_UNKNOWN;
            }
            const char *cname = e->as.call.callee->as.name;
            if (is_known_pure_builtin(cname)) return eff;
            if (is_known_external_name(cname)) {
                snprintf(err_buf, err_cap,
                         "R1001: Operation is not recoverable. External operation '%s' at line %d may repeat on resume.",
                         cname, e->line);
                return VSS_EFF_EXTERNAL;
            }
            const VSS_Stmt *target = find_local_task(program, cname);
            if (!target) {
                snprintf(err_buf, err_cap,
                         "R1001: Operation '%s' at line %d has unknown recovery behavior (effect: UNKNOWN).",
                         cname, e->line);
                return VSS_EFF_UNKNOWN;
            }
            for (size_t v = 0; v < visited_count; v++) {
                if (strcmp(visited_tasks[v], cname) == 0) return eff;
            }
            if (visited_count >= 32) {
                snprintf(err_buf, err_cap, "R1001: Call depth exceeded analyzing '%s'.", cname);
                return VSS_EFF_UNKNOWN;
            }
            const char *next_vis[32];
            for (size_t v = 0; v < visited_count; v++) next_vis[v] = visited_tasks[v];
            next_vis[visited_count] = cname;
            EffWalkCtx sub_ctx;
            memset(&sub_ctx, 0, sizeof(sub_ctx));
            VssEffectClass sub = check_block_effects(program, target->as.task.body, next_vis, visited_count + 1, &sub_ctx, err_buf, err_cap);
            return merge_eff(eff, sub);
        }
        default:
            snprintf(err_buf, err_cap,
                     "R1008: Unsupported expression kind (%d) at line %d in durable task.",
                     (int)e->kind, e->line);
            return VSS_EFF_UNKNOWN;
    }
}

static VssEffectClass check_block_effects(
    VSS_Block program,
    VSS_Block blk,
    const char **visited_tasks,
    size_t visited_count,
    EffWalkCtx *ectx,
    char *err_buf,
    size_t err_cap
) {
    VssEffectClass eff = VSS_EFF_PURE;
    for (size_t i = 0; i < blk.count; i++) {
        VSS_Stmt *s = blk.statements[i];
        if (!s) continue;
        switch (s->kind) {
            case VSS_STMT_MAKE:
                eff = merge_eff(eff, check_expr_effects(program, s->as.make.initializer, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_KEEP:
                eff = merge_eff(eff, check_expr_effects(program, s->as.keep.initializer, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_ASSIGN:
                eff = merge_eff(eff, check_expr_effects(program, s->as.assign.value, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_SET_FIELD:
                eff = merge_eff(eff, check_expr_effects(program, s->as.set_field.map, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_expr_effects(program, s->as.set_field.value, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_SET_ITEM:
                eff = merge_eff(eff, check_expr_effects(program, s->as.set_item.list, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_expr_effects(program, s->as.set_item.index, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_expr_effects(program, s->as.set_item.value, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_PUT:
                eff = merge_eff(eff, check_expr_effects(program, s->as.put.value, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_expr_effects(program, s->as.put.list, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_SEND:
                eff = merge_eff(eff, check_expr_effects(program, s->as.send.expression, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_EXPR:
                eff = merge_eff(eff, check_expr_effects(program, s->as.expr_stmt.expression, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_EMIT:
                eff = merge_eff(eff, VSS_EFF_TRANSACTIONAL);
                eff = merge_eff(eff, check_expr_effects(program, s->as.emit.key_expr, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) {
                    eff = merge_eff(eff, check_expr_effects(program, s->as.emit.val_expr, visited_tasks, visited_count, err_buf, err_cap));
                }
                break;
            case VSS_STMT_CHECKPOINT:
                eff = merge_eff(eff, VSS_EFF_TRANSACTIONAL);
                eff = merge_eff(eff, check_expr_effects(program, s->as.checkpoint.interval_expr, visited_tasks, visited_count, err_buf, err_cap));
                break;
            case VSS_STMT_STEP: {
                if (ectx->step_depth > 0) {
                    snprintf(err_buf, err_cap, "R1008: Nested durable step '%s' at line %d is not supported.", s->as.step.name, s->line);
                    return VSS_EFF_UNKNOWN;
                }
                for (size_t k = 0; k < ectx->step_count; k++) {
                    if (strcmp(ectx->step_names[k], s->as.step.name) == 0) {
                        snprintf(err_buf, err_cap, "R1003: Ambiguous duplicate step name '%s' at line %d.", s->as.step.name, s->line);
                        return VSS_EFF_UNKNOWN;
                    }
                }
                if (ectx->step_count < 64) ectx->step_names[ectx->step_count++] = s->as.step.name;
                ectx->step_depth++;
                VssEffectClass sub = check_block_effects(program, s->as.step.body, visited_tasks, visited_count, ectx, err_buf, err_cap);
                ectx->step_depth--;
                eff = merge_eff(eff, merge_eff(VSS_EFF_TRANSACTIONAL, sub));
                break;
            }
            case VSS_STMT_RETRY: {
                int64_t m_att = 0;
                if (!eval_const_int(s->as.retry.max_attempts_expr, &m_att) || m_att <= 0 || m_att > 100) {
                    snprintf(err_buf, err_cap, "R1006: Unsafe retry count at line %d (must be constant 1..100).", s->line);
                    return VSS_EFF_UNKNOWN;
                }
                VssEffectClass sub = check_block_effects(program, s->as.retry.body, visited_tasks, visited_count, ectx, err_buf, err_cap);
                if (sub >= VSS_EFF_EXTERNAL) {
                    /* Ensure R1006 is clear when retry wraps unsafe external ops */
                    if (!err_buf[0]) {
                        snprintf(err_buf, err_cap, "R1006: Retry block at line %d contains non-repeatable external effect.", s->line);
                    }
                    return sub;
                }
                eff = merge_eff(eff, sub);
                break;
            }
            case VSS_STMT_WHEN:
                for (size_t b = 0; b < s->as.when.branch_count; b++) {
                    eff = merge_eff(eff, check_expr_effects(program, s->as.when.branches[b].condition, visited_tasks, visited_count, err_buf, err_cap));
                    if (eff >= VSS_EFF_EXTERNAL) return eff;
                    eff = merge_eff(eff, check_block_effects(program, s->as.when.branches[b].block, visited_tasks, visited_count, ectx, err_buf, err_cap));
                    if (eff >= VSS_EFF_EXTERNAL) return eff;
                }
                eff = merge_eff(eff, check_block_effects(program, s->as.when.otherwise_branch, visited_tasks, visited_count, ectx, err_buf, err_cap));
                break;
            case VSS_STMT_REPEAT_EACH:
                eff = merge_eff(eff, check_block_effects(program, s->as.repeat_each.body, visited_tasks, visited_count, ectx, err_buf, err_cap));
                break;
            case VSS_STMT_REPEAT_COUNT:
                eff = merge_eff(eff, check_expr_effects(program, s->as.repeat_count.count_expr, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_block_effects(program, s->as.repeat_count.body, visited_tasks, visited_count, ectx, err_buf, err_cap));
                break;
            case VSS_STMT_REPEAT_RANGE:
                eff = merge_eff(eff, check_expr_effects(program, s->as.repeat_range.start, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_expr_effects(program, s->as.repeat_range.end, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_block_effects(program, s->as.repeat_range.body, visited_tasks, visited_count, ectx, err_buf, err_cap));
                break;
            case VSS_STMT_DURING:
                eff = merge_eff(eff, check_expr_effects(program, s->as.during.condition, visited_tasks, visited_count, err_buf, err_cap));
                if (eff < VSS_EFF_EXTERNAL) eff = merge_eff(eff, check_block_effects(program, s->as.during.body, visited_tasks, visited_count, ectx, err_buf, err_cap));
                break;
            case VSS_STMT_LEAVE:
            case VSS_STMT_SKIP:
                break;
            case VSS_STMT_SAY:
            case VSS_STMT_GRAB:
            default:
                snprintf(err_buf, err_cap,
                         "R1001: Statement at line %d is not allowed inside a durable task (effect: EXTERNAL).",
                         s->line);
                return VSS_EFF_EXTERNAL;
        }
        if (eff >= VSS_EFF_EXTERNAL) return eff;
    }
    return eff;
}

bool vss_durable_check_effects(
    VSS_Block program,
    const VSS_Stmt *durable_task,
    VssEffectClass *out_effect,
    char *err_buf,
    size_t err_cap
) {
    if (!durable_task || durable_task->kind != VSS_STMT_TASK) return false;
    const char *vis[32];
    vis[0] = durable_task->as.task.name;
    EffWalkCtx ectx;
    memset(&ectx, 0, sizeof(ectx));
    VssEffectClass eff = check_block_effects(program, durable_task->as.task.body, vis, 1, &ectx, err_buf, err_cap);
    if (out_effect) *out_effect = eff;
    return eff < VSS_EFF_EXTERNAL;
}

/* ---- Full VSS_Value Durable Evaluator ---- */

typedef struct {
    char name[64];
    VSS_Value val;
    bool is_const;
} DurVar;

typedef struct {
    DurVar vars[96];
    size_t count;
} DurScope;

typedef struct {
    VssRunStore *store;
    VssRunRecord *rec;
    VssCheckpointBatcher *batcher;
    int64_t current_item_id;
    char current_step_id[192];
    VssDurableExecStats *stats;
    int64_t fail_once_counter;
    bool repair_only;
} DurRuntimeCtx;

static void dur_scope_pop_to(DurScope *sc, size_t target) {
    while (sc->count > target) {
        sc->count--;
        vss_value_release(sc->vars[sc->count].val);
    }
}

static bool dur_get(const DurScope *sc, const char *name, VSS_Value *out) {
    for (size_t i = sc->count; i > 0; i--) {
        if (strcmp(sc->vars[i - 1].name, name) == 0) {
            *out = sc->vars[i - 1].val;
            vss_value_retain(*out);
            return true;
        }
    }
    return false;
}

static bool dur_set(DurScope *sc, const char *name, VSS_Value val, bool define, bool is_const, char *err_buf, size_t err_cap) {
    if (!define) {
        for (size_t i = sc->count; i > 0; i--) {
            if (strcmp(sc->vars[i - 1].name, name) == 0) {
                if (sc->vars[i - 1].is_const) {
                    snprintf(err_buf, err_cap, "Cannot reassign constant '%s'.", name);
                    return false;
                }
                vss_value_release(sc->vars[i - 1].val);
                sc->vars[i - 1].val = val;
                vss_value_retain(val);
                return true;
            }
        }
        snprintf(err_buf, err_cap, "Undefined variable '%s'.", name);
        return false;
    }
    if (sc->count >= 96) {
        snprintf(err_buf, err_cap, "Local variable limit exceeded in durable task.");
        return false;
    }
    snprintf(sc->vars[sc->count].name, sizeof(sc->vars[0].name), "%s", name);
    sc->vars[sc->count].val = val;
    vss_value_retain(val);
    sc->vars[sc->count].is_const = is_const;
    sc->count++;
    return true;
}

static bool dur_map_set(VSS_ValMap *m, const char *key, VSS_Value val) {
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            vss_value_release(m->entries[i].value);
            m->entries[i].value = val;
            vss_value_retain(val);
            return true;
        }
    }
    VSS_ValMapEntry *ne = (VSS_ValMapEntry *)realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
    if (!ne) return false;
    m->entries = ne;
    size_t kl = strlen(key);
    m->entries[m->count].key = (char *)malloc(kl + 1);
    if (!m->entries[m->count].key) return false;
    memcpy(m->entries[m->count].key, key, kl + 1);
    m->entries[m->count].value = val;
    vss_value_retain(val);
    m->count++;
    m->capacity = m->count;
    return true;
}

typedef enum {
    DUR_FLOW_OK = 0,
    DUR_FLOW_SEND = 1,
    DUR_FLOW_LEAVE = 2,
    DUR_FLOW_SKIP = 3,
    DUR_FLOW_ERR = 4
} DurFlow;

static DurFlow eval_dur_block(
    VSS_Block program,
    VSS_Block blk,
    DurScope *sc,
    DurRuntimeCtx *rctx,
    VSS_Value *out_ret,
    char *err_buf,
    size_t err_cap
);

static bool eval_dur_expr(
    VSS_Block program,
    const VSS_Expr *e,
    DurScope *sc,
    DurRuntimeCtx *rctx,
    VSS_Value *out_val,
    char *err_buf,
    size_t err_cap
) {
    if (!e) { *out_val = vss_value_new_empty(); return true; }
    switch (e->kind) {
        case VSS_EXPR_NUMBER:
            *out_val = vss_value_new_number(e->as.number);
            return true;
        case VSS_EXPR_STRING:
            *out_val = vss_value_new_string(e->as.string ? e->as.string : "");
            return true;
        case VSS_EXPR_BOOL:
            *out_val = vss_value_new_bool(e->as.boolean);
            return true;
        case VSS_EXPR_EMPTY:
            *out_val = vss_value_new_empty();
            return true;
        case VSS_EXPR_NAME:
            if (!dur_get(sc, e->as.name, out_val)) {
                snprintf(err_buf, err_cap, "Undefined variable '%s'.", e->as.name);
                return false;
            }
            return true;
        case VSS_EXPR_LIST: {
            VSS_Value list = vss_value_new_list();
            for (size_t i = 0; i < e->as.list.count; i++) {
                VSS_Value elem;
                if (!eval_dur_expr(program, e->as.list.elements[i], sc, rctx, &elem, err_buf, err_cap)) {
                    vss_value_release(list);
                    return false;
                }
                vss_val_list_append(list.as.list, elem);
            }
            *out_val = list;
            return true;
        }
        case VSS_EXPR_MAP: {
            VSS_Value mp = vss_value_new_map();
            for (size_t i = 0; i < e->as.map.count; i++) {
                VSS_Value vv;
                if (!eval_dur_expr(program, e->as.map.values[i], sc, rctx, &vv, err_buf, err_cap)) {
                    vss_value_release(mp); return false;
                }
                dur_map_set(mp.as.map, e->as.map.keys[i], vv);
                vss_value_release(vv);
            }
            *out_val = mp;
            return true;
        }
        case VSS_EXPR_FIELD_ACCESS: {
            VSS_Value mv, fv;
            if (!eval_dur_expr(program, e->as.field_access.map, sc, rctx, &mv, err_buf, err_cap)) return false;
            if (!eval_dur_expr(program, e->as.field_access.field, sc, rctx, &fv, err_buf, err_cap)) {
                vss_value_release(mv); return false;
            }
            char *fk = vss_value_to_string(fv);
            vss_value_release(fv);
            VSS_Value res = vss_value_new_empty();
            if (mv.type == VSS_VAL_MAP && mv.as.map) {
                for (size_t i = 0; i < mv.as.map->count; i++) {
                    if (strcmp(mv.as.map->entries[i].key, fk) == 0) {
                        res = mv.as.map->entries[i].value;
                        vss_value_retain(res);
                        break;
                    }
                }
            }
            free(fk);
            vss_value_release(mv);
            *out_val = res;
            return true;
        }
        case VSS_EXPR_ITEM_ACCESS: {
            VSS_Value lv, iv;
            if (!eval_dur_expr(program, e->as.item_access.list, sc, rctx, &lv, err_buf, err_cap)) return false;
            if (!eval_dur_expr(program, e->as.item_access.index, sc, rctx, &iv, err_buf, err_cap)) {
                vss_value_release(lv); return false;
            }
            if (lv.type != VSS_VAL_LIST || iv.type != VSS_VAL_NUMBER) {
                vss_value_release(lv); vss_value_release(iv);
                snprintf(err_buf, err_cap, "Invalid item access in durable task.");
                return false;
            }
            int64_t idx = (int64_t)iv.as.number;
            if (idx < 0 || (size_t)idx >= lv.as.list->count) {
                vss_value_release(lv); vss_value_release(iv);
                snprintf(err_buf, err_cap, "List index %lld out of bounds.", (long long)idx);
                return false;
            }
            *out_val = lv.as.list->items[idx];
            vss_value_retain(*out_val);
            vss_value_release(lv);
            vss_value_release(iv);
            return true;
        }
        case VSS_EXPR_UNARY: {
            VSS_Value rv;
            if (!eval_dur_expr(program, e->as.unary.operand, sc, rctx, &rv, err_buf, err_cap)) return false;
            if (e->as.unary.op == VSS_TOKEN_MINUS && rv.type == VSS_VAL_NUMBER) {
                *out_val = vss_value_new_number(-rv.as.number);
                vss_value_release(rv);
                return true;
            }
            if (e->as.unary.op == VSS_TOKEN_NOT) {
                bool t = vss_value_truthy(rv);
                vss_value_release(rv);
                *out_val = vss_value_new_bool(!t);
                return true;
            }
            vss_value_release(rv);
            return false;
        }
        case VSS_EXPR_BINARY: {
            VSS_Value lv;
            if (!eval_dur_expr(program, e->as.binary.left, sc, rctx, &lv, err_buf, err_cap)) return false;
            if (e->as.binary.op == VSS_TOKEN_AND) {
                if (!vss_value_truthy(lv)) { *out_val = lv; return true; }
                vss_value_release(lv);
                return eval_dur_expr(program, e->as.binary.right, sc, rctx, out_val, err_buf, err_cap);
            }
            if (e->as.binary.op == VSS_TOKEN_OR) {
                if (vss_value_truthy(lv)) { *out_val = lv; return true; }
                vss_value_release(lv);
                return eval_dur_expr(program, e->as.binary.right, sc, rctx, out_val, err_buf, err_cap);
            }
            VSS_Value rv;
            if (!eval_dur_expr(program, e->as.binary.right, sc, rctx, &rv, err_buf, err_cap)) {
                vss_value_release(lv);
                return false;
            }
            VSS_TokenType op = e->as.binary.op;
            if (op == VSS_TOKEN_PLUS && (lv.type == VSS_VAL_STRING || rv.type == VSS_VAL_STRING)) {
                char *ls = vss_value_to_string(lv);
                char *rs = vss_value_to_string(rv);
                size_t l1 = strlen(ls), l2 = strlen(rs);
                char *comb = (char *)malloc(l1 + l2 + 1);
                if (!comb) { free(ls); free(rs); vss_value_release(lv); vss_value_release(rv); return false; }
                memcpy(comb, ls, l1);
                memcpy(comb + l1, rs, l2 + 1);
                free(ls); free(rs);
                vss_value_release(lv); vss_value_release(rv);
                *out_val = vss_value_new_string(comb);
                free(comb);
                return true;
            }
            if (op == VSS_TOKEN_SAME_AS || op == VSS_TOKEN_NOT_SAME_AS) {
                bool eq = vss_value_same_as(lv, rv);
                vss_value_release(lv); vss_value_release(rv);
                *out_val = vss_value_new_bool(op == VSS_TOKEN_SAME_AS ? eq : !eq);
                return true;
            }
            if (lv.type != VSS_VAL_NUMBER || rv.type != VSS_VAL_NUMBER) {
                vss_value_release(lv); vss_value_release(rv);
                snprintf(err_buf, err_cap, "Numeric operands required in durable expression.");
                return false;
            }
            double l = lv.as.number, r = rv.as.number;
            vss_value_release(lv); vss_value_release(rv);
            switch (op) {
                case VSS_TOKEN_PLUS: *out_val = vss_value_new_number(l + r); return true;
                case VSS_TOKEN_MINUS: *out_val = vss_value_new_number(l - r); return true;
                case VSS_TOKEN_STAR: *out_val = vss_value_new_number(l * r); return true;
                case VSS_TOKEN_SLASH:
                    if (r == 0.0) { snprintf(err_buf, err_cap, "Division by zero in durable task."); return false; }
                    *out_val = vss_value_new_number(l / r); return true;
                case VSS_TOKEN_PERCENT:
                    if (r == 0.0) { snprintf(err_buf, err_cap, "Modulo by zero in durable task."); return false; }
                    if (floor(l) == l && floor(r) == r && fabs(l) < 9e15 && fabs(r) < 9e15) {
                        *out_val = vss_value_new_number((double)((long long)l % (long long)r));
                    } else {
                        *out_val = vss_value_new_number(fmod(l, r));
                    }
                    return true;
                case VSS_TOKEN_ABOVE: *out_val = vss_value_new_bool(l > r); return true;
                case VSS_TOKEN_BELOW: *out_val = vss_value_new_bool(l < r); return true;
                case VSS_TOKEN_AT_LEAST: *out_val = vss_value_new_bool(l >= r); return true;
                case VSS_TOKEN_AT_MOST: *out_val = vss_value_new_bool(l <= r); return true;
                default: return false;
            }
        }
        case VSS_EXPR_CALL: {
            if (is_managed_artifact_call(e->as.call.callee)) {
                if (e->as.call.count != 2 || !rctx || !rctx->store || !rctx->rec) {
                    snprintf(err_buf, err_cap, "durable.output expects (relative_path, content).");
                    return false;
                }
                VSS_Value pv, cv;
                if (!eval_dur_expr(program, e->as.call.args[0], sc, rctx, &pv, err_buf, err_cap)) return false;
                if (!eval_dur_expr(program, e->as.call.args[1], sc, rctx, &cv, err_buf, err_cap)) {
                    vss_value_release(pv); return false;
                }
                char *ps = vss_value_to_string(pv);
                char *cs = vss_value_to_string(cv);
                vss_value_release(pv);
                vss_value_release(cv);
                bool reused = false, repaired = false;
                const char *sid = rctx->current_step_id[0] ? rctx->current_step_id : "job#0";
                bool ok = vss_artifact_publish(
                    rctx->store, rctx->rec->run_id, sid, rctx->current_item_id,
                    rctx->rec->managed_output_dir, ps, (const uint8_t *)cs, strlen(cs),
                    &reused, &repaired, err_buf, err_cap);
                free(ps);
                free(cs);
                if (!ok) return false;
                if (rctx->stats) {
                    if (reused) rctx->stats->reused_artifacts++;
                    else if (repaired) rctx->stats->repaired_artifacts++;
                    else rctx->stats->published_artifacts++;
                }
                *out_val = vss_value_new_bool(true);
                return true;
            }

            const char *cname = e->as.call.callee->as.name;
            if (strcmp(cname, "__abs") == 0 && e->as.call.count == 1) {
                VSS_Value av;
                if (!eval_dur_expr(program, e->as.call.args[0], sc, rctx, &av, err_buf, err_cap)) return false;
                double v = (av.type == VSS_VAL_NUMBER && av.as.number < 0) ? -av.as.number : av.as.number;
                vss_value_release(av);
                *out_val = vss_value_new_number(v);
                return true;
            }
            if (strcmp(cname, "__math_floor") == 0 && e->as.call.count == 1) {
                VSS_Value av;
                if (!eval_dur_expr(program, e->as.call.args[0], sc, rctx, &av, err_buf, err_cap)) return false;
                double v = (av.type == VSS_VAL_NUMBER) ? floor(av.as.number) : 0.0;
                vss_value_release(av);
                *out_val = vss_value_new_number(v);
                return true;
            }
            if (strcmp(cname, "__to_string") == 0 && e->as.call.count == 1) {
                VSS_Value av;
                if (!eval_dur_expr(program, e->as.call.args[0], sc, rctx, &av, err_buf, err_cap)) return false;
                char *s = vss_value_to_string(av);
                vss_value_release(av);
                *out_val = vss_value_new_string(s);
                free(s);
                return true;
            }
            if (strcmp(cname, "__size") == 0 && e->as.call.count == 1) {
                VSS_Value cv;
                if (!eval_dur_expr(program, e->as.call.args[0], sc, rctx, &cv, err_buf, err_cap)) return false;
                double sz = (cv.type == VSS_VAL_LIST) ? (double)cv.as.list->count :
                            (cv.type == VSS_VAL_MAP) ? (double)cv.as.map->count :
                            (cv.type == VSS_VAL_STRING) ? (double)strlen(cv.as.string->chars) : 0.0;
                vss_value_release(cv);
                *out_val = vss_value_new_number(sz);
                return true;
            }
            if (strcmp(cname, "__durable_test_fail_once") == 0 && e->as.call.count == 1) {
                VSS_Value av;
                if (!eval_dur_expr(program, e->as.call.args[0], sc, rctx, &av, err_buf, err_cap)) return false;
                int64_t fail_n = (av.type == VSS_VAL_NUMBER) ? (int64_t)av.as.number : 1;
                vss_value_release(av);
                if (rctx && rctx->fail_once_counter < fail_n) {
                    rctx->fail_once_counter++;
                    snprintf(err_buf, err_cap, "Transient error (attempt %lld/%lld).",
                             (long long)rctx->fail_once_counter, (long long)fail_n);
                    return false;
                }
                *out_val = vss_value_new_bool(true);
                return true;
            }

            const VSS_Stmt *fn = find_local_task(program, cname);
            if (!fn || fn->as.task.param_count != e->as.call.count) {
                snprintf(err_buf, err_cap, "Unsupported call '%s' in durable task.", cname);
                return false;
            }
            DurScope child;
            memset(&child, 0, sizeof(child));
            for (size_t i = 0; i < fn->as.task.param_count; i++) {
                VSS_Value av;
                if (!eval_dur_expr(program, e->as.call.args[i], sc, rctx, &av, err_buf, err_cap)) {
                    dur_scope_pop_to(&child, 0);
                    return false;
                }
                if (!dur_set(&child, fn->as.task.params[i], av, true, false, err_buf, err_cap)) {
                    vss_value_release(av);
                    dur_scope_pop_to(&child, 0);
                    return false;
                }
                vss_value_release(av);
            }
            VSS_Value ret = vss_value_new_empty();
            DurFlow fl = eval_dur_block(program, fn->as.task.body, &child, rctx, &ret, err_buf, err_cap);
            dur_scope_pop_to(&child, 0);
            if (fl == DUR_FLOW_ERR) {
                vss_value_release(ret);
                return false;
            }
            *out_val = ret;
            return true;
        }
        default:
            snprintf(err_buf, err_cap, "Unsupported expression in durable task.");
            return false;
    }
}

static DurFlow eval_dur_block(
    VSS_Block program,
    VSS_Block blk,
    DurScope *sc,
    DurRuntimeCtx *rctx,
    VSS_Value *out_ret,
    char *err_buf,
    size_t err_cap
) {
    size_t saved_count = sc->count;
    for (size_t i = 0; i < blk.count; i++) {
        VSS_Stmt *s = blk.statements[i];
        if (!s) continue;
        switch (s->kind) {
            case VSS_STMT_MAKE: {
                VSS_Value v;
                if (!eval_dur_expr(program, s->as.make.initializer, sc, rctx, &v, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                if (!dur_set(sc, s->as.make.name, v, true, false, err_buf, err_cap)) {
                    vss_value_release(v); dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                vss_value_release(v);
                break;
            }
            case VSS_STMT_KEEP: {
                VSS_Value v;
                if (!eval_dur_expr(program, s->as.keep.initializer, sc, rctx, &v, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                if (!dur_set(sc, s->as.keep.name, v, true, true, err_buf, err_cap)) {
                    vss_value_release(v); dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                vss_value_release(v);
                break;
            }
            case VSS_STMT_ASSIGN: {
                VSS_Value v;
                if (!eval_dur_expr(program, s->as.assign.value, sc, rctx, &v, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                if (!dur_set(sc, s->as.assign.name, v, false, false, err_buf, err_cap)) {
                    vss_value_release(v); dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                vss_value_release(v);
                break;
            }
            case VSS_STMT_SET_FIELD: {
                if (s->as.set_field.map->kind != VSS_EXPR_NAME) {
                    snprintf(err_buf, err_cap, "Unsupported set_field target in durable task.");
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                VSS_Value mv, fv, vv;
                if (!dur_get(sc, s->as.set_field.map->as.name, &mv) || mv.type != VSS_VAL_MAP) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                if (!eval_dur_expr(program, s->as.set_field.field, sc, rctx, &fv, err_buf, err_cap) ||
                    !eval_dur_expr(program, s->as.set_field.value, sc, rctx, &vv, err_buf, err_cap)) {
                    vss_value_release(mv); dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                char *fk = vss_value_to_string(fv);
                dur_map_set(mv.as.map, fk, vv);
                free(fk);
                vss_value_release(fv); vss_value_release(vv); vss_value_release(mv);
                break;
            }
            case VSS_STMT_PUT: {
                if (s->as.put.list->kind != VSS_EXPR_NAME) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                VSS_Value lv, vv;
                if (!dur_get(sc, s->as.put.list->as.name, &lv) || lv.type != VSS_VAL_LIST) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                if (!eval_dur_expr(program, s->as.put.value, sc, rctx, &vv, err_buf, err_cap)) {
                    vss_value_release(lv); dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                vss_val_list_append(lv.as.list, vv);
                vss_value_release(lv);
                break;
            }
            case VSS_STMT_EXPR: {
                VSS_Value tmp;
                if (!eval_dur_expr(program, s->as.expr_stmt.expression, sc, rctx, &tmp, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                vss_value_release(tmp);
                break;
            }
            case VSS_STMT_SEND: {
                VSS_Value v = vss_value_new_empty();
                if (s->as.send.expression) {
                    if (!eval_dur_expr(program, s->as.send.expression, sc, rctx, &v, err_buf, err_cap)) {
                        dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                    }
                }
                if (out_ret) { vss_value_release(*out_ret); *out_ret = v; }
                else vss_value_release(v);
                dur_scope_pop_to(sc, saved_count);
                return DUR_FLOW_SEND;
            }
            case VSS_STMT_WHEN: {
                bool taken = false;
                for (size_t b = 0; b < s->as.when.branch_count; b++) {
                    VSS_Value cv;
                    if (!eval_dur_expr(program, s->as.when.branches[b].condition, sc, rctx, &cv, err_buf, err_cap)) {
                        dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                    }
                    bool cond = vss_value_truthy(cv);
                    vss_value_release(cv);
                    if (cond) {
                        taken = true;
                        DurFlow fl = eval_dur_block(program, s->as.when.branches[b].block, sc, rctx, out_ret, err_buf, err_cap);
                        if (fl != DUR_FLOW_OK) { dur_scope_pop_to(sc, saved_count); return fl; }
                        break;
                    }
                }
                if (!taken && s->as.when.otherwise_branch.count > 0) {
                    DurFlow fl = eval_dur_block(program, s->as.when.otherwise_branch, sc, rctx, out_ret, err_buf, err_cap);
                    if (fl != DUR_FLOW_OK) { dur_scope_pop_to(sc, saved_count); return fl; }
                }
                break;
            }
            case VSS_STMT_REPEAT_COUNT: {
                VSS_Value cv;
                if (!eval_dur_expr(program, s->as.repeat_count.count_expr, sc, rctx, &cv, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                int64_t cnt = (cv.type == VSS_VAL_NUMBER) ? (int64_t)cv.as.number : 0;
                vss_value_release(cv);
                for (int64_t r = 0; r < cnt; r++) {
                    DurFlow fl = eval_dur_block(program, s->as.repeat_count.body, sc, rctx, out_ret, err_buf, err_cap);
                    if (fl == DUR_FLOW_LEAVE) break;
                    if (fl == DUR_FLOW_SEND || fl == DUR_FLOW_ERR) { dur_scope_pop_to(sc, saved_count); return fl; }
                }
                break;
            }
            case VSS_STMT_DURING: {
                for (;;) {
                    VSS_Value cv;
                    if (!eval_dur_expr(program, s->as.during.condition, sc, rctx, &cv, err_buf, err_cap)) {
                        dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                    }
                    bool cond = vss_value_truthy(cv);
                    vss_value_release(cv);
                    if (!cond) break;
                    DurFlow fl = eval_dur_block(program, s->as.during.body, sc, rctx, out_ret, err_buf, err_cap);
                    if (fl == DUR_FLOW_LEAVE) break;
                    if (fl == DUR_FLOW_SEND || fl == DUR_FLOW_ERR) { dur_scope_pop_to(sc, saved_count); return fl; }
                }
                break;
            }
            case VSS_STMT_LEAVE:
                dur_scope_pop_to(sc, saved_count);
                return DUR_FLOW_LEAVE;
            case VSS_STMT_SKIP:
                dur_scope_pop_to(sc, saved_count);
                return DUR_FLOW_SKIP;
            case VSS_STMT_STEP: {
                if (!rctx || !rctx->store || !rctx->rec) {
                    snprintf(err_buf, err_cap, "'step' requires an active durable run context.");
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                char step_id[192];
                snprintf(step_id, sizeof(step_id), "%s#%lld", s->as.step.name, (long long)rctx->current_item_id);
                snprintf(rctx->current_step_id, sizeof(rctx->current_step_id), "%s", step_id);

                /* Compute input identity from current scope variables */
                VSS_Value scope_map = vss_value_new_map();
                for (size_t vi = 0; vi < sc->count; vi++) {
                    dur_map_set(scope_map.as.map, sc->vars[vi].name, sc->vars[vi].val);
                }
                char in_hash[65];
                bool h_ok = vss_durable_hash_value(scope_map, in_hash, err_buf, err_cap);
                vss_value_release(scope_map);
                if (!h_ok) { dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR; }

                VssStepRecord srec;
                bool has_srec = false;
                if (!vss_run_store_get_step(rctx->store, rctx->rec->run_id, step_id, &srec, &has_srec, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                bool step_has_artifact = false;
                if (rctx->repair_only) {
                    VssEffectClass seff = VSS_EFF_PURE;
                    const char *vtmp[64];
                    char serr[64];
                    EffWalkCtx ectx_tmp;
                    memset(&ectx_tmp, 0, sizeof(ectx_tmp));
                    seff = check_block_effects(program, s->as.step.body, vtmp, 0, &ectx_tmp, serr, sizeof(serr));
                    if (seff == VSS_EFF_MANAGED_ARTIFACT) step_has_artifact = true;
                }
                if (has_srec && srec.status == VSS_STEP_COMPLETED &&
                    !step_has_artifact &&
                    strcmp(srec.input_identity, in_hash) == 0 &&
                    strcmp(srec.step_compat_identity, rctx->rec->source_identity) == 0) {
                    /* Step already completed with compatible inputs & source -> reuse output! */
                    if (s->as.step.out_var && srec.serialized_output) {
                        VSS_Value restored;
                        if (!vss_durable_deserialize_value(srec.serialized_output, strlen(srec.serialized_output), &restored, err_buf, err_cap)) {
                            vss_step_record_free(&srec);
                            dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                        }
                        dur_set(sc, s->as.step.out_var, restored, true, false, err_buf, err_cap);
                        vss_value_release(restored);
                    }
                    vss_step_record_free(&srec);
                    if (rctx->stats) rctx->stats->reused_steps++;
                    rctx->current_step_id[0] = '\0';
                    break;
                }
                if (has_srec) vss_step_record_free(&srec);

                /* Execute step */
                memset(&srec, 0, sizeof(srec));
                snprintf(srec.step_id, sizeof(srec.step_id), "%s", step_id);
                snprintf(srec.run_id, sizeof(srec.run_id), "%s", rctx->rec->run_id);
                snprintf(srec.parent_task, sizeof(srec.parent_task), "%s", rctx->rec->job_name);
                snprintf(srec.step_name, sizeof(srec.step_name), "%s", s->as.step.name);
                snprintf(srec.iteration_key, sizeof(srec.iteration_key), "%lld", (long long)rctx->current_item_id);
                snprintf(srec.input_identity, sizeof(srec.input_identity), "%s", in_hash);
                snprintf(srec.step_compat_identity, sizeof(srec.step_compat_identity), "%s", rctx->rec->source_identity);
                srec.status = VSS_STEP_RUNNING;
                srec.attempt_count = has_srec ? (srec.attempt_count + 1) : 1;
                srec.started_at = (int64_t)time(NULL);
                vss_run_store_upsert_step(rctx->store, &srec, err_buf, err_cap);

                VSS_Value step_ret = vss_value_new_empty();
                DurFlow fl = eval_dur_block(program, s->as.step.body, sc, rctx, &step_ret, err_buf, err_cap);
                if (fl == DUR_FLOW_ERR) {
                    srec.status = VSS_STEP_FAILED;
                    snprintf(srec.last_error, sizeof(srec.last_error), "%s", err_buf);
                    char d_err[128];
                    vss_run_store_upsert_step(rctx->store, &srec, d_err, sizeof(d_err));
                    vss_value_release(step_ret);
                    rctx->current_step_id[0] = '\0';
                    dur_scope_pop_to(sc, saved_count);
                    return DUR_FLOW_ERR;
                }

                char *ser_out = NULL;
                size_t ser_len = 0;
                if (!vss_durable_serialize_value(step_ret, &ser_out, &ser_len, err_buf, err_cap)) {
                    vss_value_release(step_ret);
                    rctx->current_step_id[0] = '\0';
                    dur_scope_pop_to(sc, saved_count);
                    return DUR_FLOW_ERR;
                }
                srec.status = VSS_STEP_COMPLETED;
                srec.serialized_output = ser_out;
                srec.completed_at = (int64_t)time(NULL);
                if (!vss_run_store_upsert_step(rctx->store, &srec, err_buf, err_cap)) {
                    vss_step_record_free(&srec);
                    vss_value_release(step_ret);
                    rctx->current_step_id[0] = '\0';
                    dur_scope_pop_to(sc, saved_count);
                    return DUR_FLOW_ERR;
                }
                vss_step_record_free(&srec);

                if (s->as.step.out_var) {
                    dur_set(sc, s->as.step.out_var, step_ret, true, false, err_buf, err_cap);
                }
                vss_value_release(step_ret);
                if (rctx->stats) rctx->stats->executed_steps++;
                rctx->current_step_id[0] = '\0';
                break;
            }
            case VSS_STMT_RETRY: {
                VSS_Value mv;
                if (!eval_dur_expr(program, s->as.retry.max_attempts_expr, sc, rctx, &mv, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                int64_t max_att = (mv.type == VSS_VAL_NUMBER) ? (int64_t)mv.as.number : 1;
                vss_value_release(mv);
                int64_t base_delay = 10;
                if (s->as.retry.delay_ms_expr) {
                    VSS_Value dv;
                    if (!eval_dur_expr(program, s->as.retry.delay_ms_expr, sc, rctx, &dv, err_buf, err_cap)) {
                        dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                    }
                    if (dv.type == VSS_VAL_NUMBER) base_delay = (int64_t)dv.as.number;
                    vss_value_release(dv);
                }
                if (base_delay < 0) base_delay = 0;
                if (base_delay > 5000) base_delay = 5000;

                bool succeeded = false;
                for (int64_t att = 1; att <= max_att; att++) {
                    err_buf[0] = '\0';
                    DurFlow fl = eval_dur_block(program, s->as.retry.body, sc, rctx, out_ret, err_buf, err_cap);
                    if (fl != DUR_FLOW_ERR) {
                        succeeded = true;
                        if (fl == DUR_FLOW_SEND || fl == DUR_FLOW_LEAVE || fl == DUR_FLOW_SKIP) {
                            dur_scope_pop_to(sc, saved_count);
                            return fl;
                        }
                        break;
                    }
                    if (att < max_att && base_delay > 0) {
                        int64_t wait_ms = base_delay * (1LL << (att > 6 ? 6 : (att - 1)));
                        if (wait_ms > 5000) wait_ms = 5000;
                        dur_sleep_ms(wait_ms);
                    }
                }
                if (!succeeded) {
                    char tmp_msg[384];
                    snprintf(tmp_msg, sizeof(tmp_msg), "%s", err_buf[0] ? err_buf : "operation failed");
                    snprintf(err_buf, err_cap, "Retry policy exhausted after %lld attempts: %s",
                             (long long)max_att, tmp_msg);
                    dur_scope_pop_to(sc, saved_count);
                    return DUR_FLOW_ERR;
                }
                break;
            }
            case VSS_STMT_EMIT: {
                if (rctx && rctx->repair_only) break;
                if (!rctx || !rctx->batcher) {
                    snprintf(err_buf, err_cap, "'emit' used outside durable checkpoint context.");
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                VSS_Value kv, vv;
                if (!eval_dur_expr(program, s->as.emit.key_expr, sc, rctx, &kv, err_buf, err_cap) ||
                    !eval_dur_expr(program, s->as.emit.val_expr, sc, rctx, &vv, err_buf, err_cap)) {
                    dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR;
                }
                int64_t key = (kv.type == VSS_VAL_NUMBER) ? (int64_t)kv.as.number : rctx->current_item_id;
                vss_value_release(kv);
                char num_buf[64];
                char *vs = NULL;
                const char *rtype = "json";
                if (vv.type == VSS_VAL_NUMBER) {
                    if (vv.as.number >= -9007199254740992.0 && vv.as.number <= 9007199254740992.0 &&
                        (double)(int64_t)vv.as.number == vv.as.number) {
                        snprintf(num_buf, sizeof(num_buf), "%lld", (long long)(int64_t)vv.as.number);
                        rtype = "i64";
                    } else {
                        snprintf(num_buf, sizeof(num_buf), "%.15g", vv.as.number);
                        rtype = "f64";
                    }
                    size_t nlen = strlen(num_buf);
                    vs = (char *)malloc(nlen + 1);
                    if (vs) memcpy(vs, num_buf, nlen + 1);
                } else {
                    vs = vss_value_to_string(vv);
                    rtype = (vv.type == VSS_VAL_STRING) ? "string" :
                            (vv.type == VSS_VAL_BOOL) ? "bool" : "json";
                }
                vss_value_release(vv);
                bool ok = vs && vss_checkpoint_stage(rctx->batcher, key, rtype, vs, err_buf, err_cap);
                free(vs);
                if (!ok) { dur_scope_pop_to(sc, saved_count); return DUR_FLOW_ERR; }
                break;
            }
            case VSS_STMT_CHECKPOINT:
                break;
            default:
                snprintf(err_buf, err_cap, "Unsupported statement in durable execution.");
                dur_scope_pop_to(sc, saved_count);
                return DUR_FLOW_ERR;
        }
    }
    dur_scope_pop_to(sc, saved_count);
    return DUR_FLOW_OK;
}

bool vss_durable_execute_run(
    VSS_Block program,
    const VssDurableJobSpec *spec,
    VssRunStore *store,
    VssRunRecord *rec,
    bool quiet,
    VssDurableExecStats *out_stats,
    char *err_buf,
    size_t err_cap
) {
    if (!spec || !spec->loop_stmt || !store || !rec) return false;
    if (out_stats) memset(out_stats, 0, sizeof(*out_stats));

    VssCheckpointBatcher batcher;
    if (!vss_checkpoint_init(&batcher, store, rec, spec->batch_size, err_buf, err_cap)) {
        return false;
    }

    DurRuntimeCtx rctx;
    memset(&rctx, 0, sizeof(rctx));
    rctx.store = store;
    rctx.rec = rec;
    rctx.batcher = &batcher;
    rctx.stats = out_stats;
    rctx.repair_only = (rec->total_items > 0 && rec->committed_items >= rec->total_items && rec->next_item <= rec->input_end);

    const char *iter_var = spec->loop_stmt->as.repeat_each.var_name;
    VSS_Block loop_body = spec->loop_stmt->as.repeat_each.body;

    if (rec->total_items == 0 || rec->next_item > rec->input_end) {
        if (!vss_checkpoint_commit(&batcher, rec->next_item, true, err_buf, err_cap)) {
            vss_checkpoint_free(&batcher);
            return false;
        }
        rec->status = VSS_RUN_COMPLETED;
        vss_checkpoint_free(&batcher);
        return true;
    }

    for (int64_t cur = rec->next_item; cur <= rec->input_end; cur++) {
        rctx.current_item_id = cur;
        rctx.current_step_id[0] = '\0';
        DurScope sc;
        memset(&sc, 0, sizeof(sc));
        VSS_Value cur_v = vss_value_new_number((double)cur);
        if (!dur_set(&sc, iter_var, cur_v, true, false, err_buf, err_cap)) {
            vss_value_release(cur_v);
            vss_checkpoint_free(&batcher);
            return false;
        }
        vss_value_release(cur_v);

        DurFlow fl = eval_dur_block(program, loop_body, &sc, &rctx, NULL, err_buf, err_cap);
        dur_scope_pop_to(&sc, 0);
        if (fl == DUR_FLOW_ERR) {
            vss_checkpoint_free(&batcher);
            return false;
        }

        bool is_last = (cur == rec->input_end);
        if (rctx.repair_only) {
            if (is_last) {
                int64_t next_pos = cur + 1;
                if (!vss_run_store_set_status(store, rec->run_id, VSS_RUN_COMPLETED, NULL, err_buf, err_cap)) {
                    vss_checkpoint_free(&batcher);
                    return false;
                }
                rec->next_item = next_pos;
                rec->status = VSS_RUN_COMPLETED;
            }
        } else if ((int64_t)batcher.staged_count >= spec->batch_size || is_last) {
            int64_t next_pos = cur + 1;
            if (!vss_checkpoint_commit(&batcher, next_pos, is_last, err_buf, err_cap)) {
                vss_checkpoint_free(&batcher);
                return false;
            }
            rec->next_item = next_pos;
            rec->committed_items = batcher.committed_items;
            if (is_last) rec->status = VSS_RUN_COMPLETED;
            if (!quiet && (is_last || (rec->committed_items % (spec->batch_size * 10) == 0))) {
                printf("Progress: %lld / %lld\n", (long long)rec->committed_items, (long long)rec->total_items);
                fflush(stdout);
            }
        }
    }

    vss_checkpoint_free(&batcher);
    return true;
}
