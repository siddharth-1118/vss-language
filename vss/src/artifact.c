#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "artifact.h"
#include "durable.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

static void maybe_artifact_pause(const char *stage, int64_t item_id) {
#ifdef VSS_DURABLE_TEST_HOOKS
    const char *st_env = getenv("VSS_ARTIFACT_PAUSE_STAGE");
    if (!st_env || strcmp(st_env, stage) != 0) return;
    const char *it_env = getenv("VSS_ARTIFACT_PAUSE_ITEM");
    if (it_env && it_env[0]) {
        int64_t target = strtoll(it_env, NULL, 10);
        if (target != item_id) return;
    }
    fprintf(stdout, "ARTIFACT_TEST_BREAKPOINT_%s_%lld\n", stage, (long long)item_id);
    fflush(stdout);
    for (;;) {
#ifdef _WIN32
        Sleep(50);
#else
        struct timespec ts = {0, 50000000L};
        nanosleep(&ts, NULL);
#endif
    }
#else
    (void)stage;
    (void)item_id;
#endif
}

static bool maybe_fail_disk_write(int64_t item_id, char *err_buf, size_t err_cap) {
#ifdef VSS_DURABLE_TEST_HOOKS
    const char *env = getenv("VSS_ARTIFACT_FAIL_WRITE_ITEM");
    if (env && env[0] && strtoll(env, NULL, 10) == item_id) {
        snprintf(err_buf, err_cap, "Injected disk write failure (ENOSPC) for item %lld.", (long long)item_id);
        return true;
    }
#else
    (void)item_id; (void)err_buf; (void)err_cap;
#endif
    return false;
}

static bool maybe_fail_db_commit(int64_t item_id, char *err_buf, size_t err_cap) {
#ifdef VSS_DURABLE_TEST_HOOKS
    const char *env = getenv("VSS_ARTIFACT_FAIL_COMMIT_ITEM");
    if (env && env[0] && strtoll(env, NULL, 10) == item_id) {
        snprintf(err_buf, err_cap, "Injected artifact SQLite commit failure for item %lld.", (long long)item_id);
        return true;
    }
#else
    (void)item_id; (void)err_buf; (void)err_cap;
#endif
    return false;
}

bool vss_artifact_validate_rel_path(const char *rel_path, char *err_buf, size_t err_cap) {
    if (!rel_path || !rel_path[0]) {
        snprintf(err_buf, err_cap, "R1008: Artifact path cannot be empty.");
        return false;
    }
    if (rel_path[0] == '/' || rel_path[0] == '\\') {
        snprintf(err_buf, err_cap, "R1008: Artifact path '%s' must be relative to managed output directory.", rel_path);
        return false;
    }
    if (strlen(rel_path) >= 2 && rel_path[1] == ':') {
        snprintf(err_buf, err_cap, "R1008: Drive-qualified path '%s' escapes managed output directory.", rel_path);
        return false;
    }
    const char *p = rel_path;
    while (*p) {
        const char *seg_start = p;
        while (*p && *p != '/' && *p != '\\') p++;
        size_t slen = (size_t)(p - seg_start);
        if (slen == 2 && seg_start[0] == '.' && seg_start[1] == '.') {
            snprintf(err_buf, err_cap, "R1008: Path traversal '..' in '%s' escapes managed output directory.", rel_path);
            return false;
        }
        if (*p) p++;
    }
    return true;
}

static bool mkdir_p(const char *path) {
    if (!path || !path[0]) return false;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) tmp[--len] = '\0';
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') {
#ifdef _WIN32
            if (i == 2 && tmp[1] == ':') continue;
#endif
            char ch = tmp[i];
            tmp[i] = '\0';
            if (!vss_dir_exists(tmp)) {
#ifdef _WIN32
                if (!CreateDirectoryA(tmp, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
#else
                if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
#endif
            }
            tmp[i] = ch;
        }
    }
    if (!vss_dir_exists(tmp)) {
#ifdef _WIN32
        if (!CreateDirectoryA(tmp, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
#else
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
#endif
    }
    return vss_dir_exists(tmp);
}

static bool ensure_parent_dirs(const char *abs_file_path) {
    char parent[512];
    snprintf(parent, sizeof(parent), "%s", abs_file_path);
    char *ls = strrchr(parent, '/');
    char *lb = strrchr(parent, '\\');
    char *sep = (ls && (!lb || ls > lb)) ? ls : lb;
    if (!sep) return true;
    *sep = '\0';
    if (!parent[0]) return true;
    return mkdir_p(parent);
}

bool vss_artifact_resolve_output_dir(const char *source_path, const char *job_name, char *out_dir, size_t cap, char *err_buf, size_t err_cap) {
    const char *env_out = getenv("VSS_OUTPUT_DIR");
    if (env_out && env_out[0]) {
        snprintf(out_dir, cap, "%s", env_out);
        return true;
    }
    char base_dir[384] = ".";
    if (source_path && source_path[0]) {
        snprintf(base_dir, sizeof(base_dir), "%s", source_path);
        char *ls = strrchr(base_dir, '/');
        char *lb = strrchr(base_dir, '\\');
        char *sep = (ls && (!lb || ls > lb)) ? ls : lb;
        if (sep) *sep = '\0';
        else snprintf(base_dir, sizeof(base_dir), ".");
    }
#ifdef _WIN32
    snprintf(out_dir, cap, "%s\\durable_out\\%s", base_dir, job_name && job_name[0] ? job_name : "job");
#else
    snprintf(out_dir, cap, "%s/durable_out/%s", base_dir, job_name && job_name[0] ? job_name : "job");
#endif
    (void)err_buf;
    (void)err_cap;
    return true;
}

static void join_path(const char *base, const char *rel, char *out, size_t cap) {
    if (!out || cap == 0) return;
    size_t blen = base ? strlen(base) : 0;
    size_t rlen = rel ? strlen(rel) : 0;
    if (blen >= cap) blen = cap - 1;
    if (blen > 0) memcpy(out, base, blen);
    if (blen + 1 < cap) {
#ifdef _WIN32
        out[blen++] = '\\';
#else
        out[blen++] = '/';
#endif
        size_t rem = cap - 1 - blen;
        if (rlen > rem) rlen = rem;
        if (rlen > 0) memcpy(out + blen, rel, rlen);
        out[blen + rlen] = '\0';
    } else {
        out[blen] = '\0';
    }
#ifdef _WIN32
    for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
#else
    for (char *p = out; *p; p++) if (*p == '\\') *p = '/';
#endif
}

/* Streaming SHA-256 over file in 16 KB chunks using FIPS 180-4 */
typedef struct {
    uint32_t state[8];
    uint64_t total_len;
    uint8_t buf[64];
    size_t buf_len;
} StreamSha256;

static inline uint32_t s_rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); }

static const uint32_t SK256[64] = {
    0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
    0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
    0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
    0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
    0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
    0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
    0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
    0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
};

static void s_sha_block(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) | ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = s_rotr32(w[i - 15], 7) ^ s_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = s_rotr32(w[i - 2], 17) ^ s_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = s_rotr32(e, 6) ^ s_rotr32(e, 11) ^ s_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SK256[i] + w[i];
        uint32_t S0 = s_rotr32(a, 2) ^ s_rotr32(a, 13) ^ s_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

bool vss_artifact_hash_file(const char *abs_path, int64_t *out_size, char out_hex[65]) {
    FILE *f = fopen(abs_path, "rb");
    if (!f) return false;
    StreamSha256 s;
    uint32_t init[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };
    memcpy(s.state, init, sizeof(init));
    s.total_len = 0;
    s.buf_len = 0;

    uint8_t chunk[16384];
    size_t nr;
    while ((nr = fread(chunk, 1, sizeof(chunk), f)) > 0) {
        s.total_len += (uint64_t)nr;
        size_t off = 0;
        if (s.buf_len > 0) {
            size_t need = 64 - s.buf_len;
            size_t take = nr < need ? nr : need;
            memcpy(s.buf + s.buf_len, chunk, take);
            s.buf_len += take;
            off += take;
            if (s.buf_len == 64) {
                s_sha_block(s.state, s.buf);
                s.buf_len = 0;
            }
        }
        while (off + 64 <= nr) {
            s_sha_block(s.state, chunk + off);
            off += 64;
        }
        if (off < nr) {
            s.buf_len = nr - off;
            memcpy(s.buf, chunk + off, s.buf_len);
        }
    }
    fclose(f);

    uint8_t pad[64];
    memset(pad, 0, sizeof(pad));
    if (s.buf_len > 0) memcpy(pad, s.buf, s.buf_len);
    pad[s.buf_len] = 0x80;
    if (s.buf_len >= 56) {
        s_sha_block(s.state, pad);
        memset(pad, 0, sizeof(pad));
    }
    uint64_t bit_len = s.total_len * 8ULL;
    for (int j = 0; j < 8; j++) pad[63 - j] = (uint8_t)((bit_len >> (j * 8)) & 0xFF);
    s_sha_block(s.state, pad);

    static const char hex[] = "0123456789abcdef";
    for (int j = 0; j < 8; j++) {
        out_hex[j * 8 + 0] = hex[(s.state[j] >> 28) & 0xF];
        out_hex[j * 8 + 1] = hex[(s.state[j] >> 24) & 0xF];
        out_hex[j * 8 + 2] = hex[(s.state[j] >> 20) & 0xF];
        out_hex[j * 8 + 3] = hex[(s.state[j] >> 16) & 0xF];
        out_hex[j * 8 + 4] = hex[(s.state[j] >> 12) & 0xF];
        out_hex[j * 8 + 5] = hex[(s.state[j] >> 8) & 0xF];
        out_hex[j * 8 + 6] = hex[(s.state[j] >> 4) & 0xF];
        out_hex[j * 8 + 7] = hex[s.state[j] & 0xF];
    }
    out_hex[64] = '\0';
    if (out_size) *out_size = (int64_t)s.total_len;
    return true;
}

static bool write_and_sync_temp(const char *tmp_abs, const uint8_t *content, size_t content_len, int64_t item_id, char *err_buf, size_t err_cap) {
#ifdef _WIN32
    HANDLE h = CreateFileA(tmp_abs, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        snprintf(err_buf, err_cap, "Cannot create temporary artifact file '%s' (Win32 error %lu).", tmp_abs, (unsigned long)GetLastError());
        return false;
    }
    size_t half = content_len / 2;
    size_t off = 0;
    while (off < content_len) {
        if (maybe_fail_disk_write(item_id, err_buf, err_cap)) {
            CloseHandle(h);
            return false;
        }
        DWORD chunk = (DWORD)((content_len - off > 65536) ? 65536 : (content_len - off));
        if (off == 0 && half > 0 && half < chunk) chunk = (DWORD)half;
        DWORD written = 0;
        if (!WriteFile(h, content + off, chunk, &written, NULL) || written != chunk) {
            snprintf(err_buf, err_cap, "Failed writing temporary artifact file '%s'.", tmp_abs);
            CloseHandle(h);
            return false;
        }
        off += written;
        if (off > 0 && off < content_len) {
            maybe_artifact_pause("DURING_TMP_WRITE", item_id);
        }
    }
    if (content_len == 0) {
        if (maybe_fail_disk_write(item_id, err_buf, err_cap)) { CloseHandle(h); return false; }
    }
    FlushFileBuffers(h);
    CloseHandle(h);
    return true;
#else
    int fd = open(tmp_abs, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        snprintf(err_buf, err_cap, "Cannot create temporary artifact file '%s': %s", tmp_abs, strerror(errno));
        return false;
    }
    size_t half = content_len / 2;
    size_t off = 0;
    while (off < content_len) {
        if (maybe_fail_disk_write(item_id, err_buf, err_cap)) { close(fd); return false; }
        size_t chunk = (content_len - off > 65536) ? 65536 : (content_len - off);
        if (off == 0 && half > 0 && half < chunk) chunk = half;
        ssize_t w = write(fd, content + off, chunk);
        if (w <= 0) {
            snprintf(err_buf, err_cap, "Failed writing temporary artifact file '%s': %s", tmp_abs, strerror(errno));
            close(fd);
            return false;
        }
        off += (size_t)w;
        if (off > 0 && off < content_len) {
            maybe_artifact_pause("DURING_TMP_WRITE", item_id);
        }
    }
    if (content_len == 0) {
        if (maybe_fail_disk_write(item_id, err_buf, err_cap)) { close(fd); return false; }
    }
    fsync(fd);
    close(fd);
    return true;
#endif
}

static bool atomic_publish_file(const char *tmp_abs, const char *dest_abs, char *err_buf, size_t err_cap) {
#ifdef _WIN32
    if (!MoveFileExA(tmp_abs, dest_abs, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        snprintf(err_buf, err_cap, "Atomic publish failed for '%s' (Win32 error %lu).", dest_abs, (unsigned long)GetLastError());
        return false;
    }
    return true;
#else
    if (rename(tmp_abs, dest_abs) != 0) {
        snprintf(err_buf, err_cap, "Atomic publish failed for '%s': %s", dest_abs, strerror(errno));
        return false;
    }
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", dest_abs);
    char *sep = strrchr(dir, '/');
    if (sep) {
        *sep = '\0';
        int dfd = open(dir[0] ? dir : ".", O_RDONLY);
        if (dfd >= 0) { fsync(dfd); close(dfd); }
    }
    return true;
#endif
}

bool vss_artifact_publish(
    VssRunStore *store,
    const char *run_id,
    const char *step_id,
    int64_t item_id,
    const char *managed_output_dir,
    const char *rel_path,
    const uint8_t *content,
    size_t content_len,
    bool *out_reused,
    bool *out_repaired,
    char *err_buf,
    size_t err_cap
) {
    if (out_reused) *out_reused = false;
    if (out_repaired) *out_repaired = false;
    if (!store || !run_id || !step_id || !managed_output_dir || !rel_path) return false;
    if (!vss_artifact_validate_rel_path(rel_path, err_buf, err_cap)) return false;

    if (!mkdir_p(managed_output_dir)) {
        snprintf(err_buf, err_cap, "Managed output directory '%s' is unavailable.", managed_output_dir);
        return false;
    }

    char expected_hash[65];
    vss_durable_sha256_hex(content ? content : (const uint8_t *)"", content_len, expected_hash);
    int64_t expected_size = (int64_t)content_len;

    char art_id[256];
    snprintf(art_id, sizeof(art_id), "%s:%s", step_id, rel_path);

    char dest_abs[512];
    join_path(managed_output_dir, rel_path, dest_abs, sizeof(dest_abs));
    if (!ensure_parent_dirs(dest_abs)) {
        snprintf(err_buf, err_cap, "Cannot create parent directory for '%s'.", dest_abs);
        return false;
    }

    VssArtifactRecord existing;
    bool has_existing = false;
    if (!vss_run_store_get_artifact(store, run_id, art_id, &existing, &has_existing, err_buf, err_cap)) {
        return false;
    }

    /* Check destination file on disk */
    bool dest_exists = vss_file_exists(dest_abs);
    if (dest_exists) {
        int64_t disk_sz = -1;
        char disk_hash[65] = {0};
        bool hashed = vss_artifact_hash_file(dest_abs, &disk_sz, disk_hash);
        if (has_existing &&
            (existing.publication_state == VSS_ART_PUBLISHED ||
             existing.publication_state == VSS_ART_VERIFIED ||
             existing.publication_state == VSS_ART_MISSING)) {
            if (hashed && disk_sz == expected_size && strcmp(disk_hash, expected_hash) == 0) {
                /* Already valid on disk! */
                if (existing.publication_state != VSS_ART_VERIFIED) {
                    existing.publication_state = VSS_ART_VERIFIED;
                    existing.verified_at = (int64_t)time(NULL);
                    vss_run_store_upsert_artifact(store, &existing, err_buf, err_cap);
                }
                if (out_reused) *out_reused = true;
                return true;
            }
            /* Destination exists with different size/hash -> external modification conflict! */
            existing.publication_state = VSS_ART_CONFLICT;
            snprintf(existing.last_error, sizeof(existing.last_error),
                     "R1005: Output '%s' was modified externally.", rel_path);
            vss_run_store_upsert_artifact(store, &existing, err_buf, err_cap);
            snprintf(err_buf, err_cap, "R1005: Managed output '%s' was externally modified; refusing to overwrite.", rel_path);
            return false;
        } else if (has_existing && existing.publication_state == VSS_ART_PREPARED &&
                   hashed && disk_sz == expected_size && strcmp(disk_hash, expected_hash) == 0) {
            /* Crash happened right after rename before final DB update! Finish DB update without rewriting. */
            existing.publication_state = VSS_ART_VERIFIED;
            existing.published_at = (int64_t)time(NULL);
            existing.verified_at = existing.published_at;
            if (!vss_run_store_upsert_artifact(store, &existing, err_buf, err_cap)) return false;
            if (out_reused) *out_reused = true;
            return true;
        } else {
            /* Untracked existing file at destination -> ownership conflict! */
            VssArtifactRecord conf;
            memset(&conf, 0, sizeof(conf));
            snprintf(conf.artifact_id, sizeof(conf.artifact_id), "%s", art_id);
            snprintf(conf.run_id, sizeof(conf.run_id), "%s", run_id);
            snprintf(conf.step_id, sizeof(conf.step_id), "%s", step_id);
            conf.item_id = item_id;
            snprintf(conf.logical_output_name, sizeof(conf.logical_output_name), "%s", rel_path);
            snprintf(conf.managed_relative_path, sizeof(conf.managed_relative_path), "%s", rel_path);
            conf.expected_size = expected_size;
            snprintf(conf.expected_content_identity, sizeof(conf.expected_content_identity), "%s", expected_hash);
            conf.publication_state = VSS_ART_CONFLICT;
            conf.created_at = (int64_t)time(NULL);
            snprintf(conf.last_error, sizeof(conf.last_error), "R1007: Conflicting untracked file exists at '%s'.", rel_path);
            vss_run_store_upsert_artifact(store, &conf, err_buf, err_cap);
            snprintf(err_buf, err_cap, "R1007: Destination '%s' already exists and is not owned by run '%s'.", rel_path, run_id);
            return false;
        }
    } else if (has_existing && (existing.publication_state == VSS_ART_PUBLISHED ||
                                existing.publication_state == VSS_ART_VERIFIED ||
                                existing.publication_state == VSS_ART_MISSING)) {
        if (out_repaired) *out_repaired = true;
    }

    maybe_artifact_pause("BEFORE_INTENT", item_id);

    /* Step 1-2: Record publication intent (STAGING) */
    char tmp_rel[512];
    snprintf(tmp_rel, sizeof(tmp_rel), "%s.vss_tmp.%s", rel_path, run_id);
    char tmp_abs[512];
    join_path(managed_output_dir, tmp_rel, tmp_abs, sizeof(tmp_abs));

    VssArtifactRecord art;
    memset(&art, 0, sizeof(art));
    snprintf(art.artifact_id, sizeof(art.artifact_id), "%s", art_id);
    snprintf(art.run_id, sizeof(art.run_id), "%s", run_id);
    snprintf(art.step_id, sizeof(art.step_id), "%s", step_id);
    art.item_id = item_id;
    snprintf(art.logical_output_name, sizeof(art.logical_output_name), "%s", rel_path);
    snprintf(art.managed_relative_path, sizeof(art.managed_relative_path), "%s", rel_path);
    snprintf(art.temporary_path, sizeof(art.temporary_path), "%s", tmp_rel);
    art.expected_size = expected_size;
    snprintf(art.expected_content_identity, sizeof(art.expected_content_identity), "%s", expected_hash);
    art.publication_state = VSS_ART_STAGING;
    art.created_at = has_existing ? existing.created_at : (int64_t)time(NULL);

    if (!vss_run_store_upsert_artifact(store, &art, err_buf, err_cap)) return false;

    maybe_artifact_pause("AFTER_INTENT", item_id);

    /* Step 3-5: Create, write, flush, sync temporary file */
    if (!write_and_sync_temp(tmp_abs, content ? content : (const uint8_t *)"", content_len, item_id, err_buf, err_cap)) {
        art.publication_state = VSS_ART_FAILED;
        snprintf(art.last_error, sizeof(art.last_error), "%s", err_buf);
        char d_err[128];
        vss_run_store_upsert_artifact(store, &art, d_err, sizeof(d_err));
        return false;
    }

    maybe_artifact_pause("AFTER_TMP_COMPLETE", item_id);

    /* Step 6-7: Record PREPARED metadata */
    art.publication_state = VSS_ART_PREPARED;
    if (!vss_run_store_upsert_artifact(store, &art, err_buf, err_cap)) return false;

    maybe_artifact_pause("BEFORE_PUBLISH", item_id);

    /* Step 8-9: Atomic publication */
    if (!atomic_publish_file(tmp_abs, dest_abs, err_buf, err_cap)) {
        art.publication_state = VSS_ART_FAILED;
        snprintf(art.last_error, sizeof(art.last_error), "%s", err_buf);
        char d_err[128];
        vss_run_store_upsert_artifact(store, &art, d_err, sizeof(d_err));
        return false;
    }

    maybe_artifact_pause("AFTER_PUBLISH_BEFORE_DB", item_id);

    if (maybe_fail_db_commit(item_id, err_buf, err_cap)) {
        return false;
    }

    /* Step 10: Transactional recording of published/verified state */
    art.publication_state = VSS_ART_VERIFIED;
    art.temporary_path[0] = '\0';
    art.published_at = (int64_t)time(NULL);
    art.verified_at = art.published_at;
    if (!vss_run_store_upsert_artifact(store, &art, err_buf, err_cap)) return false;

    maybe_artifact_pause("AFTER_DB_COMMIT", item_id);
    return true;
}

bool vss_artifact_verify_run(
    VssRunStore *store,
    const VssRunRecord *rec,
    VssArtifactSummary *out_sum,
    char *err_buf,
    size_t err_cap
) {
    memset(out_sum, 0, sizeof(*out_sum));
    if (!store || !rec) return false;
    VssArtifactRecord *arts = NULL;
    size_t count = 0;
    if (!vss_run_store_list_artifacts(store, rec->run_id, &arts, &count, err_buf, err_cap)) {
        return false;
    }
    out_sum->total_artifacts = count;
    for (size_t i = 0; i < count; i++) {
        if (arts[i].publication_state == VSS_ART_CONFLICT) {
            out_sum->modified_conflict_count++;
            continue;
        }
        if (arts[i].publication_state != VSS_ART_PUBLISHED && arts[i].publication_state != VSS_ART_VERIFIED) {
            out_sum->incomplete_count++;
            continue;
        }
        char dest_abs[512];
        join_path(rec->managed_output_dir, arts[i].managed_relative_path, dest_abs, sizeof(dest_abs));
        if (!vss_file_exists(dest_abs)) {
            out_sum->missing_count++;
            continue;
        }
        int64_t sz = -1;
        char hex[65] = {0};
        if (!vss_artifact_hash_file(dest_abs, &sz, hex) ||
            sz != arts[i].expected_size ||
            strcmp(hex, arts[i].expected_content_identity) != 0) {
            out_sum->modified_conflict_count++;
            continue;
        }
        out_sum->verified_count++;
    }
    free(arts);
    return true;
}

bool vss_artifact_reconcile_for_resume(
    VssRunStore *store,
    const VssRunRecord *rec,
    VssArtifactSummary *out_sum,
    char *err_buf,
    size_t err_cap
) {
    memset(out_sum, 0, sizeof(*out_sum));
    if (!store || !rec) return false;
    VssArtifactRecord *arts = NULL;
    size_t count = 0;
    if (!vss_run_store_list_artifacts(store, rec->run_id, &arts, &count, err_buf, err_cap)) {
        return false;
    }
    out_sum->total_artifacts = count;
    for (size_t i = 0; i < count; i++) {
        VssArtifactRecord *a = &arts[i];
        /* Clean up leftover temp file belonging strictly to this run */
        if (a->temporary_path[0]) {
            char tmp_abs[512];
            join_path(rec->managed_output_dir, a->temporary_path, tmp_abs, sizeof(tmp_abs));
            if (vss_file_exists(tmp_abs)) {
                remove(tmp_abs);
            }
        }
        if (a->publication_state == VSS_ART_CONFLICT) {
            out_sum->modified_conflict_count++;
            continue;
        }
        char dest_abs[512];
        join_path(rec->managed_output_dir, a->managed_relative_path, dest_abs, sizeof(dest_abs));
        if (a->publication_state == VSS_ART_PUBLISHED || a->publication_state == VSS_ART_VERIFIED) {
            if (!vss_file_exists(dest_abs)) {
                a->publication_state = VSS_ART_MISSING;
                vss_run_store_upsert_artifact(store, a, err_buf, err_cap);
                out_sum->missing_count++;
            } else {
                int64_t sz = -1;
                char hex[65] = {0};
                if (vss_artifact_hash_file(dest_abs, &sz, hex) &&
                    sz == a->expected_size &&
                    strcmp(hex, a->expected_content_identity) == 0) {
                    out_sum->verified_count++;
                } else {
                    a->publication_state = VSS_ART_CONFLICT;
                    snprintf(a->last_error, sizeof(a->last_error), "R1005: Externally modified or truncated output '%.440s'.", a->managed_relative_path);
                    vss_run_store_upsert_artifact(store, a, err_buf, err_cap);
                    out_sum->modified_conflict_count++;
                }
            }
        } else if (a->publication_state == VSS_ART_PREPARED && vss_file_exists(dest_abs)) {
            int64_t sz = -1;
            char hex[65] = {0};
            if (vss_artifact_hash_file(dest_abs, &sz, hex) &&
                sz == a->expected_size &&
                strcmp(hex, a->expected_content_identity) == 0) {
                a->publication_state = VSS_ART_VERIFIED;
                a->temporary_path[0] = '\0';
                a->published_at = (int64_t)time(NULL);
                a->verified_at = a->published_at;
                vss_run_store_upsert_artifact(store, a, err_buf, err_cap);
                out_sum->verified_count++;
            } else {
                out_sum->incomplete_count++;
            }
        } else {
            out_sum->incomplete_count++;
        }
    }
    free(arts);
    return true;
}
