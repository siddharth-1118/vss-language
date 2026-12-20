#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#endif
#include "run_store.h"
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
#include <direct.h>
#else
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef VSS_SQLITE_STATIC
#include "../third_party/sqlite3/sqlite3.h"
#else
typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
#endif

typedef int (*rs_open_v2_fn)(const char *, sqlite3 **, int, const char *);
typedef int (*rs_close_v2_fn)(sqlite3 *);
typedef int (*rs_exec_fn)(sqlite3 *, const char *, int (*)(void *, int, char **, char **), void *, char **);
typedef void (*rs_free_fn)(void *);
typedef int (*rs_prepare_v2_fn)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **);
typedef int (*rs_step_fn)(sqlite3_stmt *);
typedef int (*rs_finalize_fn)(sqlite3_stmt *);
typedef int (*rs_reset_fn)(sqlite3_stmt *);
typedef int (*rs_bind_text_fn)(sqlite3_stmt *, int, const char *, int, void (*)(void *));
typedef int (*rs_bind_int64_fn)(sqlite3_stmt *, int, int64_t);
typedef int (*rs_bind_null_fn)(sqlite3_stmt *, int);
typedef int (*rs_column_type_fn)(sqlite3_stmt *, int);
typedef int64_t (*rs_column_int64_fn)(sqlite3_stmt *, int);
typedef const unsigned char *(*rs_column_text_fn)(sqlite3_stmt *, int);
typedef const char *(*rs_errmsg_fn)(sqlite3 *);
typedef const char *(*rs_libversion_fn)(void);
typedef int (*rs_changes_fn)(sqlite3 *);

#define RS_SQLITE_OK 0
#define RS_SQLITE_ROW 100
#define RS_SQLITE_DONE 101
#define RS_SQLITE_NULL 5
#define RS_SQLITE_OPEN_READWRITE 0x00000002
#define RS_SQLITE_OPEN_CREATE 0x00000004
#define RS_SQLITE_TRANSIENT ((void (*)(void *))-1)

static struct {
    bool attempted;
    bool loaded;
    char backend_type[64];
    void *handle;
    rs_open_v2_fn open_v2;
    rs_close_v2_fn close_v2;
    rs_exec_fn exec;
    rs_free_fn sfree;
    rs_prepare_v2_fn prepare_v2;
    rs_step_fn step;
    rs_finalize_fn finalize;
    rs_reset_fn reset;
    rs_bind_text_fn bind_text;
    rs_bind_int64_fn bind_int64;
    rs_bind_null_fn bind_null;
    rs_column_type_fn column_type;
    rs_column_int64_fn column_int64;
    rs_column_text_fn column_text;
    rs_errmsg_fn errmsg;
    rs_libversion_fn libversion;
    rs_changes_fn changes;
} g_sq = {0};

struct VssRunStore {
    sqlite3 *db;
    char state_dir[512];
    char locks_dir[512];
    char db_path[512];
    char sqlite_ver[64];
};

struct VssRunLock {
#ifdef _WIN32
    HANDLE hFile;
#else
    int fd;
#endif
    char path[512];
};

static bool ensure_real_sqlite(char *err_buf, size_t err_cap) {
    const char *override = getenv("VSS_SQLITE_LIB");
    if (g_sq.loaded && (!override || !override[0])) return true;

#ifdef VSS_SQLITE_STATIC
    if (!override || !override[0]) {
        g_sq.open_v2 = (rs_open_v2_fn)sqlite3_open_v2;
        g_sq.close_v2 = (rs_close_v2_fn)sqlite3_close_v2;
        g_sq.exec = (rs_exec_fn)sqlite3_exec;
        g_sq.sfree = (rs_free_fn)sqlite3_free;
        g_sq.prepare_v2 = (rs_prepare_v2_fn)sqlite3_prepare_v2;
        g_sq.step = (rs_step_fn)sqlite3_step;
        g_sq.finalize = (rs_finalize_fn)sqlite3_finalize;
        g_sq.reset = (rs_reset_fn)sqlite3_reset;
        g_sq.bind_text = (rs_bind_text_fn)sqlite3_bind_text;
        g_sq.bind_int64 = (rs_bind_int64_fn)sqlite3_bind_int64;
        g_sq.bind_null = (rs_bind_null_fn)sqlite3_bind_null;
        g_sq.column_type = (rs_column_type_fn)sqlite3_column_type;
        g_sq.column_int64 = (rs_column_int64_fn)sqlite3_column_int64;
        g_sq.column_text = (rs_column_text_fn)sqlite3_column_text;
        g_sq.errmsg = (rs_errmsg_fn)sqlite3_errmsg;
        g_sq.libversion = (rs_libversion_fn)sqlite3_libversion;
        g_sq.changes = (rs_changes_fn)sqlite3_changes;
        snprintf(g_sq.backend_type, sizeof(g_sq.backend_type), "static-amalgamation");
        g_sq.attempted = true;
        g_sq.loaded = true;
        return true;
    }
#endif

    /* Dynamic shared library path (explicit VSS_SQLITE_LIB override or system library) */
#ifdef _WIN32
    HMODULE h = NULL;
    if (override && override[0]) {
        h = LoadLibraryA(override);
    } else {
        char exe_dir[384] = {0};
        if (vss_get_exe_dir(exe_dir, sizeof(exe_dir))) {
            char cand[512];
            snprintf(cand, sizeof(cand), "%s\\sqlite3.dll", exe_dir);
            h = LoadLibraryA(cand);
        }
        if (!h) h = LoadLibraryA("sqlite3.dll");
    }
    if (!h) {
        snprintf(err_buf, err_cap,
                 "Real SQLite library (sqlite3.dll) is required for durable execution; none found%s%s.",
                 (override && override[0]) ? " at VSS_SQLITE_LIB=" : "",
                 (override && override[0]) ? override : "");
        return false;
    }
#define SQ_SYM(field, type, name) do { \
        FARPROC fp = GetProcAddress(h, name); \
        if (!fp) { FreeLibrary(h); snprintf(err_buf, err_cap, "Missing SQLite symbol: %s", name); return false; } \
        memcpy(&g_sq.field, &fp, sizeof(fp)); \
    } while (0)
#else
    void *h = NULL;
    if (override && override[0]) {
        h = dlopen(override, RTLD_LAZY);
    } else {
#ifdef __APPLE__
        const char *cands[] = { "libsqlite3.dylib", "/usr/lib/libsqlite3.dylib", NULL };
#else
        const char *cands[] = { "libsqlite3.so.0", "libsqlite3.so", NULL };
#endif
        for (int i = 0; cands[i] && !h; i++) {
            h = dlopen(cands[i], RTLD_LAZY);
        }
    }
    if (!h) {
        snprintf(err_buf, err_cap,
                 "Real SQLite library (libsqlite3) is required for durable execution; none found.");
        return false;
    }
#define SQ_SYM(field, type, name) do { \
        void *sp = dlsym(h, name); \
        if (!sp) { dlclose(h); snprintf(err_buf, err_cap, "Missing SQLite symbol: %s", name); return false; } \
        memcpy(&g_sq.field, &sp, sizeof(sp)); \
    } while (0)
#endif

    SQ_SYM(open_v2, rs_open_v2_fn, "sqlite3_open_v2");
    SQ_SYM(close_v2, rs_close_v2_fn, "sqlite3_close_v2");
    SQ_SYM(exec, rs_exec_fn, "sqlite3_exec");
    SQ_SYM(sfree, rs_free_fn, "sqlite3_free");
    SQ_SYM(prepare_v2, rs_prepare_v2_fn, "sqlite3_prepare_v2");
    SQ_SYM(step, rs_step_fn, "sqlite3_step");
    SQ_SYM(finalize, rs_finalize_fn, "sqlite3_finalize");
    SQ_SYM(reset, rs_reset_fn, "sqlite3_reset");
    SQ_SYM(bind_text, rs_bind_text_fn, "sqlite3_bind_text");
    SQ_SYM(bind_int64, rs_bind_int64_fn, "sqlite3_bind_int64");
    SQ_SYM(bind_null, rs_bind_null_fn, "sqlite3_bind_null");
    SQ_SYM(column_type, rs_column_type_fn, "sqlite3_column_type");
    SQ_SYM(column_int64, rs_column_int64_fn, "sqlite3_column_int64");
    SQ_SYM(column_text, rs_column_text_fn, "sqlite3_column_text");
    SQ_SYM(errmsg, rs_errmsg_fn, "sqlite3_errmsg");
    SQ_SYM(libversion, rs_libversion_fn, "sqlite3_libversion");
    SQ_SYM(changes, rs_changes_fn, "sqlite3_changes");
#undef SQ_SYM

    snprintf(g_sq.backend_type, sizeof(g_sq.backend_type),
             (override && override[0]) ? "dynamic-override" : "dynamic-shared-library");
    g_sq.handle = (void *)h;
    g_sq.attempted = true;
    g_sq.loaded = true;
    return true;
}

static bool mkdir_recursive(const char *path) {
    if (!path || !path[0]) return false;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) {
        tmp[--len] = '\0';
    }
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
                if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return false;
#endif
            }
            tmp[i] = ch;
        }
    }
    if (!vss_dir_exists(tmp)) {
#ifdef _WIN32
        if (!CreateDirectoryA(tmp, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
#else
        if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return false;
#endif
    }
    return vss_dir_exists(tmp);
}

const char *vss_run_status_str(VssRunStatus status) {
    switch (status) {
        case VSS_RUN_CREATED: return "CREATED";
        case VSS_RUN_RUNNING: return "RUNNING";
        case VSS_RUN_INTERRUPTED: return "INTERRUPTED";
        case VSS_RUN_FAILED: return "FAILED";
        case VSS_RUN_COMPLETED: return "COMPLETED";
        case VSS_RUN_CANCELLED: return "CANCELLED";
    }
    return "UNKNOWN";
}

bool vss_run_status_parse(const char *s, VssRunStatus *out_status) {
    if (!s || !out_status) return false;
    if (strcmp(s, "CREATED") == 0) { *out_status = VSS_RUN_CREATED; return true; }
    if (strcmp(s, "RUNNING") == 0) { *out_status = VSS_RUN_RUNNING; return true; }
    if (strcmp(s, "INTERRUPTED") == 0) { *out_status = VSS_RUN_INTERRUPTED; return true; }
    if (strcmp(s, "FAILED") == 0) { *out_status = VSS_RUN_FAILED; return true; }
    if (strcmp(s, "COMPLETED") == 0) { *out_status = VSS_RUN_COMPLETED; return true; }
    if (strcmp(s, "CANCELLED") == 0) { *out_status = VSS_RUN_CANCELLED; return true; }
    return false;
}

bool vss_run_store_resolve_state_dir(char *out_dir, size_t cap, char *err_buf, size_t err_cap) {
    const char *env_dir = getenv("VSS_STATE_DIR");
    if (env_dir && env_dir[0]) {
        snprintf(out_dir, cap, "%s", env_dir);
        return true;
    }
#ifdef _WIN32
    const char *local_app = getenv("LOCALAPPDATA");
    if (local_app && local_app[0]) {
        snprintf(out_dir, cap, "%s\\VSS\\durable", local_app);
        return true;
    }
    const char *user_prof = getenv("USERPROFILE");
    if (user_prof && user_prof[0]) {
        snprintf(out_dir, cap, "%s\\.vss\\durable", user_prof);
        return true;
    }
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]) {
        snprintf(out_dir, cap, "%s/vss/durable", xdg);
        return true;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out_dir, cap, "%s/.local/share/vss/durable", home);
        return true;
    }
#endif
    snprintf(err_buf, err_cap, "Unable to resolve user state directory; set VSS_STATE_DIR.");
    return false;
}

static bool exec_sql_checked(sqlite3 *db, const char *sql, char *err_buf, size_t err_cap) {
    char *errmsg = NULL;
    int rc = g_sq.exec(db, sql, NULL, NULL, &errmsg);
    if (rc != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "SQLite error (%d): %s", rc, errmsg ? errmsg : g_sq.errmsg(db));
        if (errmsg) g_sq.sfree(errmsg);
        return false;
    }
    return true;
}

static bool copy_backup_file(const char *src_path, const char *dst_path) {
    FILE *in = fopen(src_path, "rb");
    if (!in) return false;
    FILE *out = fopen(dst_path, "wb");
    if (!out) { fclose(in); return false; }
    char buf[8192];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    if (ferror(in)) ok = false;
    fclose(in);
    if (fflush(out) != 0) ok = false;
    fclose(out);
    return ok;
}

static bool probe_schema_version(sqlite3 *db, bool *out_has_meta, int *out_ver, char *err_buf, size_t err_cap) {
    *out_has_meta = false;
    *out_ver = 0;
    sqlite3_stmt *chk = NULL;
    if (g_sq.prepare_v2(db, "SELECT name FROM sqlite_master WHERE type='table' AND name='schema_metadata';", -1, &chk, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Schema probe failed: %s", g_sq.errmsg(db));
        return false;
    }
    int rc = g_sq.step(chk);
    bool exists = (rc == RS_SQLITE_ROW);
    g_sq.finalize(chk);
    if (!exists) return true;

    *out_has_meta = true;
    sqlite3_stmt *vs = NULL;
    if (g_sq.prepare_v2(db, "SELECT value FROM schema_metadata WHERE key='checkpoint_format_version';", -1, &vs, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Schema version query failed: %s", g_sq.errmsg(db));
        return false;
    }
    if (g_sq.step(vs) == RS_SQLITE_ROW) {
        const unsigned char *t = g_sq.column_text(vs, 0);
        if (t) *out_ver = atoi((const char *)t);
    }
    g_sq.finalize(vs);
    return true;
}

static const char *V2_STEPS_ARTIFACTS_SQL =
    "CREATE TABLE IF NOT EXISTS steps ("
    "  step_id TEXT NOT NULL,"
    "  run_id TEXT NOT NULL,"
    "  parent_task TEXT NOT NULL,"
    "  step_name TEXT NOT NULL,"
    "  iteration_key TEXT NOT NULL,"
    "  input_identity TEXT NOT NULL,"
    "  step_compat_identity TEXT NOT NULL,"
    "  status TEXT NOT NULL,"
    "  attempt_count INTEGER NOT NULL,"
    "  serialized_output TEXT,"
    "  started_at INTEGER,"
    "  completed_at INTEGER,"
    "  last_error TEXT,"
    "  PRIMARY KEY (run_id, step_id),"
    "  FOREIGN KEY (run_id) REFERENCES runs(run_id)"
    ");"
    "CREATE TABLE IF NOT EXISTS artifacts ("
    "  artifact_id TEXT NOT NULL,"
    "  run_id TEXT NOT NULL,"
    "  step_id TEXT NOT NULL,"
    "  item_id INTEGER NOT NULL,"
    "  logical_output_name TEXT NOT NULL,"
    "  managed_relative_path TEXT NOT NULL,"
    "  temporary_path TEXT,"
    "  expected_size INTEGER NOT NULL,"
    "  expected_content_identity TEXT NOT NULL,"
    "  publication_state TEXT NOT NULL,"
    "  created_at INTEGER NOT NULL,"
    "  published_at INTEGER,"
    "  verified_at INTEGER,"
    "  last_error TEXT,"
    "  PRIMARY KEY (run_id, artifact_id),"
    "  FOREIGN KEY (run_id) REFERENCES runs(run_id)"
    ");";

VssRunStore *vss_run_store_open(const char *state_dir_override, char *err_buf, size_t err_cap) {
    if (!ensure_real_sqlite(err_buf, err_cap)) {
        return NULL;
    }

    char dir[512];
    if (state_dir_override && state_dir_override[0]) {
        snprintf(dir, sizeof(dir), "%s", state_dir_override);
    } else if (!vss_run_store_resolve_state_dir(dir, sizeof(dir), err_buf, err_cap)) {
        return NULL;
    }

    if (!mkdir_recursive(dir)) {
        snprintf(err_buf, err_cap, "Cannot create durable state directory '%s'.", dir);
        return NULL;
    }

    char locks[560];
#ifdef _WIN32
    snprintf(locks, sizeof(locks), "%.500s\\locks", dir);
#else
    snprintf(locks, sizeof(locks), "%.500s/locks", dir);
#endif
    if (!mkdir_recursive(locks)) {
        snprintf(err_buf, err_cap, "Cannot create durable locks directory '%s'.", locks);
        return NULL;
    }

    VssRunStore *store = (VssRunStore *)calloc(1, sizeof(VssRunStore));
    if (!store) {
        snprintf(err_buf, err_cap, "Out of memory allocating VssRunStore.");
        return NULL;
    }
    snprintf(store->state_dir, sizeof(store->state_dir), "%.511s", dir);
    snprintf(store->locks_dir, sizeof(store->locks_dir), "%.511s", locks);
#ifdef _WIN32
    snprintf(store->db_path, sizeof(store->db_path), "%.495s\\durable.sqlite", dir);
#else
    snprintf(store->db_path, sizeof(store->db_path), "%.495s/durable.sqlite", dir);
#endif
    snprintf(store->sqlite_ver, sizeof(store->sqlite_ver), "%s", g_sq.libversion());

    int rc = g_sq.open_v2(store->db_path, &store->db, RS_SQLITE_OPEN_READWRITE | RS_SQLITE_OPEN_CREATE, NULL);
    if (rc != RS_SQLITE_OK || !store->db) {
        snprintf(err_buf, err_cap, "Cannot open durable SQLite database '%s': %s",
                 store->db_path, store->db ? g_sq.errmsg(store->db) : "open failed");
        if (store->db) g_sq.close_v2(store->db);
        free(store);
        return NULL;
    }

    if (!exec_sql_checked(store->db,
                          "PRAGMA busy_timeout = 5000;"
                          "PRAGMA journal_mode = WAL;"
                          "PRAGMA synchronous = FULL;"
                          "PRAGMA foreign_keys = ON;",
                          err_buf, err_cap)) {
        g_sq.close_v2(store->db);
        free(store);
        return NULL;
    }

    bool has_meta = false;
    int existing_ver = 0;
    if (!probe_schema_version(store->db, &has_meta, &existing_ver, err_buf, err_cap)) {
        g_sq.close_v2(store->db);
        free(store);
        return NULL;
    }

    if (has_meta && existing_ver > VSS_CHECKPOINT_FORMAT_VERSION) {
        snprintf(err_buf, err_cap,
                 "R1004: Unsupported future checkpoint schema version v%d (max supported: v%d). Refusing to modify '%s'.",
                 existing_ver, VSS_CHECKPOINT_FORMAT_VERSION, store->db_path);
        g_sq.close_v2(store->db);
        free(store);
        return NULL;
    }

    if (has_meta && existing_ver == 1) {
        char bak_path[540];
        snprintf(bak_path, sizeof(bak_path), "%s.v1.bak", store->db_path);
        g_sq.close_v2(store->db);
        store->db = NULL;
        copy_backup_file(store->db_path, bak_path);
        int mrc = g_sq.open_v2(store->db_path, &store->db, RS_SQLITE_OPEN_READWRITE, NULL);
        if (mrc != RS_SQLITE_OK || !store->db) {
            snprintf(err_buf, err_cap, "Failed to reopen DB after v1 backup.");
            if (store->db) g_sq.close_v2(store->db);
            free(store);
            return NULL;
        }
        if (!exec_sql_checked(store->db,
                              "PRAGMA busy_timeout = 5000;"
                              "PRAGMA journal_mode = WAL;"
                              "PRAGMA synchronous = FULL;"
                              "PRAGMA foreign_keys = ON;"
                              "BEGIN IMMEDIATE;"
                              "ALTER TABLE runs ADD COLUMN managed_output_dir TEXT DEFAULT '';",
                              err_buf, err_cap) ||
            !exec_sql_checked(store->db, V2_STEPS_ARTIFACTS_SQL, err_buf, err_cap) ||
            !exec_sql_checked(store->db,
                              "UPDATE schema_metadata SET value = '2' WHERE key = 'checkpoint_format_version';"
                              "COMMIT;",
                              err_buf, err_cap)) {
            vss_run_store_rollback(store);
            g_sq.close_v2(store->db);
            free(store);
            return NULL;
        }
    } else {
        const char *init_sql =
            "CREATE TABLE IF NOT EXISTS schema_metadata ("
            "  key TEXT PRIMARY KEY,"
            "  value TEXT NOT NULL"
            ");"
            "INSERT OR IGNORE INTO schema_metadata(key, value) VALUES('checkpoint_format_version', '2');"
            "CREATE TABLE IF NOT EXISTS runs ("
            "  run_id TEXT PRIMARY KEY,"
            "  job_name TEXT NOT NULL,"
            "  source_path TEXT NOT NULL,"
            "  source_identity TEXT NOT NULL,"
            "  dependency_identity TEXT NOT NULL,"
            "  runtime_compatibility_version TEXT NOT NULL,"
            "  checkpoint_format_version INTEGER NOT NULL,"
            "  input_identity TEXT NOT NULL,"
            "  input_start INTEGER NOT NULL,"
            "  input_end INTEGER NOT NULL,"
            "  batch_size INTEGER NOT NULL,"
            "  next_item INTEGER NOT NULL,"
            "  total_items INTEGER NOT NULL,"
            "  committed_items INTEGER NOT NULL,"
            "  status TEXT NOT NULL,"
            "  created_at INTEGER NOT NULL,"
            "  updated_at INTEGER NOT NULL,"
            "  completed_at INTEGER,"
            "  last_error TEXT,"
            "  managed_output_dir TEXT DEFAULT ''"
            ");"
            "CREATE TABLE IF NOT EXISTS results ("
            "  run_id TEXT NOT NULL,"
            "  item_id INTEGER NOT NULL,"
            "  result_type TEXT NOT NULL,"
            "  serialized_result TEXT NOT NULL,"
            "  PRIMARY KEY (run_id, item_id),"
            "  FOREIGN KEY (run_id) REFERENCES runs(run_id)"
            ");";

        if (!exec_sql_checked(store->db, init_sql, err_buf, err_cap) ||
            !exec_sql_checked(store->db, V2_STEPS_ARTIFACTS_SQL, err_buf, err_cap)) {
            g_sq.close_v2(store->db);
            free(store);
            return NULL;
        }
    }
    return store;
}

void vss_run_store_close(VssRunStore *store) {
    if (!store) return;
    if (store->db) {
        g_sq.close_v2(store->db);
        store->db = NULL;
    }
    free(store);
}

const char *vss_run_store_db_path(const VssRunStore *store) {
    return store ? store->db_path : "";
}

const char *vss_run_store_sqlite_version(const VssRunStore *store) {
    return store ? store->sqlite_ver : "";
}

const char *vss_run_store_backend_type(void) {
    return g_sq.loaded ? g_sq.backend_type : "unavailable";
}

void vss_run_store_probe_diagnostics(VssDurableDiagnostics *out_diag) {
    if (!out_diag) return;
    memset(out_diag, 0, sizeof(*out_diag));
    out_diag->checkpoint_format_version = VSS_CHECKPOINT_FORMAT_VERSION;
    char err_buf[256] = {0};
    if (!vss_run_store_resolve_state_dir(out_diag->state_dir, sizeof(out_diag->state_dir), err_buf, sizeof(err_buf))) {
        snprintf(out_diag->state_dir, sizeof(out_diag->state_dir), "(unresolved)");
    }
    if (ensure_real_sqlite(err_buf, sizeof(err_buf))) {
        out_diag->sqlite_available = true;
        snprintf(out_diag->sqlite_version, sizeof(out_diag->sqlite_version), "%s", g_sq.libversion());
        snprintf(out_diag->backend_type, sizeof(out_diag->backend_type), "%s", g_sq.backend_type);
        out_diag->durable_available = (out_diag->state_dir[0] != '(');
    } else {
        out_diag->sqlite_available = false;
        snprintf(out_diag->sqlite_version, sizeof(out_diag->sqlite_version), "none");
        snprintf(out_diag->backend_type, sizeof(out_diag->backend_type), "unavailable");
        out_diag->durable_available = false;
        snprintf(out_diag->error_msg, sizeof(out_diag->error_msg), "%s", err_buf);
    }
}

VssRunLock *vss_run_lock_acquire(const VssRunStore *store, const char *run_id, char *err_buf, size_t err_cap) {
    if (!store || !run_id || !run_id[0]) {
        snprintf(err_buf, err_cap, "Invalid store or run_id for lock acquisition.");
        return NULL;
    }
    VssRunLock *lk = (VssRunLock *)calloc(1, sizeof(VssRunLock));
    if (!lk) {
        snprintf(err_buf, err_cap, "Out of memory allocating run lock.");
        return NULL;
    }
#ifdef _WIN32
    snprintf(lk->path, sizeof(lk->path), "%.440s\\%.63s.lock", store->locks_dir, run_id);
    lk->hFile = CreateFileA(
        lk->path,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );
    if (lk->hFile == INVALID_HANDLE_VALUE) {
        snprintf(err_buf, err_cap, "Failed to open lock file '%s' (Win32 error %lu).", lk->path, (unsigned long)GetLastError());
        free(lk);
        return NULL;
    }
    OVERLAPPED ov;
    memset(&ov, 0, sizeof(ov));
    if (!LockFileEx(lk->hFile, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
        snprintf(err_buf, err_cap, "Run '%s' is already locked by another active worker.", run_id);
        CloseHandle(lk->hFile);
        free(lk);
        return NULL;
    }
#else
    snprintf(lk->path, sizeof(lk->path), "%.440s/%.63s.lock", store->locks_dir, run_id);
    lk->fd = open(lk->path, O_CREAT | O_RDWR, 0600);
    if (lk->fd < 0) {
        snprintf(err_buf, err_cap, "Failed to open lock file '%s': %s", lk->path, strerror(errno));
        free(lk);
        return NULL;
    }
    if (flock(lk->fd, LOCK_EX | LOCK_NB) != 0) {
        snprintf(err_buf, err_cap, "Run '%s' is already locked by another active worker.", run_id);
        close(lk->fd);
        free(lk);
        return NULL;
    }
#endif
    return lk;
}

void vss_run_lock_release(VssRunLock *lock) {
    if (!lock) return;
#ifdef _WIN32
    if (lock->hFile != INVALID_HANDLE_VALUE) {
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        UnlockFileEx(lock->hFile, 0, 1, 0, &ov);
        CloseHandle(lock->hFile);
        lock->hFile = INVALID_HANDLE_VALUE;
    }
#else
    if (lock->fd >= 0) {
        flock(lock->fd, LOCK_UN);
        close(lock->fd);
        lock->fd = -1;
    }
#endif
    free(lock);
}

bool vss_run_store_create_run(VssRunStore *store, const VssRunRecord *rec, char *err_buf, size_t err_cap) {
    if (!store || !rec) return false;
    const char *sql =
        "INSERT INTO runs ("
        "run_id, job_name, source_path, source_identity, dependency_identity, "
        "runtime_compatibility_version, checkpoint_format_version, input_identity, "
        "input_start, input_end, batch_size, next_item, total_items, committed_items, "
        "status, created_at, updated_at, completed_at, last_error, managed_output_dir"
        ") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare create_run failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, rec->run_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 2, rec->job_name, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 3, rec->source_path, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 4, rec->source_identity, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 5, rec->dependency_identity, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 6, rec->runtime_compat_version, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 7, (int64_t)rec->checkpoint_format_version);
    g_sq.bind_text(stmt, 8, rec->input_identity, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 9, rec->input_start);
    g_sq.bind_int64(stmt, 10, rec->input_end);
    g_sq.bind_int64(stmt, 11, rec->batch_size);
    g_sq.bind_int64(stmt, 12, rec->next_item);
    g_sq.bind_int64(stmt, 13, rec->total_items);
    g_sq.bind_int64(stmt, 14, rec->committed_items);
    g_sq.bind_text(stmt, 15, vss_run_status_str(rec->status), -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 16, rec->created_at);
    g_sq.bind_int64(stmt, 17, rec->updated_at);
    if (rec->completed_at > 0) g_sq.bind_int64(stmt, 18, rec->completed_at);
    else g_sq.bind_null(stmt, 18);
    if (rec->last_error[0]) g_sq.bind_text(stmt, 19, rec->last_error, -1, RS_SQLITE_TRANSIENT);
    else g_sq.bind_null(stmt, 19);
    g_sq.bind_text(stmt, 20, rec->managed_output_dir, -1, RS_SQLITE_TRANSIENT);

    int rc = g_sq.step(stmt);
    g_sq.finalize(stmt);
    if (rc != RS_SQLITE_DONE) {
        snprintf(err_buf, err_cap, "Insert run failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    return true;
}

static void read_run_row(sqlite3_stmt *stmt, VssRunRecord *r) {
    memset(r, 0, sizeof(*r));
    const unsigned char *s;
    s = g_sq.column_text(stmt, 0); if (s) snprintf(r->run_id, sizeof(r->run_id), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 1); if (s) snprintf(r->job_name, sizeof(r->job_name), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 2); if (s) snprintf(r->source_path, sizeof(r->source_path), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 3); if (s) snprintf(r->source_identity, sizeof(r->source_identity), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 4); if (s) snprintf(r->dependency_identity, sizeof(r->dependency_identity), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 5); if (s) snprintf(r->runtime_compat_version, sizeof(r->runtime_compat_version), "%s", (const char *)s);
    r->checkpoint_format_version = (int)g_sq.column_int64(stmt, 6);
    s = g_sq.column_text(stmt, 7); if (s) snprintf(r->input_identity, sizeof(r->input_identity), "%s", (const char *)s);
    r->input_start = g_sq.column_int64(stmt, 8);
    r->input_end = g_sq.column_int64(stmt, 9);
    r->batch_size = g_sq.column_int64(stmt, 10);
    r->next_item = g_sq.column_int64(stmt, 11);
    r->total_items = g_sq.column_int64(stmt, 12);
    r->committed_items = g_sq.column_int64(stmt, 13);
    s = g_sq.column_text(stmt, 14);
    if (!s || !vss_run_status_parse((const char *)s, &r->status)) {
        r->status = VSS_RUN_FAILED;
    }
    r->created_at = g_sq.column_int64(stmt, 15);
    r->updated_at = g_sq.column_int64(stmt, 16);
    r->completed_at = (g_sq.column_type(stmt, 17) == RS_SQLITE_NULL) ? 0 : g_sq.column_int64(stmt, 17);
    s = g_sq.column_text(stmt, 18); if (s) snprintf(r->last_error, sizeof(r->last_error), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 19); if (s) snprintf(r->managed_output_dir, sizeof(r->managed_output_dir), "%s", (const char *)s);
}

bool vss_run_store_get_run(VssRunStore *store, const char *run_id, VssRunRecord *out_rec, bool *out_found, char *err_buf, size_t err_cap) {
    if (out_found) *out_found = false;
    if (!store || !run_id || !out_rec) return false;
    const char *sql =
        "SELECT run_id, job_name, source_path, source_identity, dependency_identity, "
        "runtime_compatibility_version, checkpoint_format_version, input_identity, "
        "input_start, input_end, batch_size, next_item, total_items, committed_items, "
        "status, created_at, updated_at, completed_at, last_error, managed_output_dir "
        "FROM runs WHERE run_id = ?;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare get_run failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, run_id, -1, RS_SQLITE_TRANSIENT);
    int rc = g_sq.step(stmt);
    if (rc == RS_SQLITE_ROW) {
        read_run_row(stmt, out_rec);
        if (out_found) *out_found = true;
        g_sq.finalize(stmt);
        return true;
    }
    g_sq.finalize(stmt);
    if (rc == RS_SQLITE_DONE) return true;
    snprintf(err_buf, err_cap, "Step get_run failed: %s", g_sq.errmsg(store->db));
    return false;
}

bool vss_run_store_list_runs(VssRunStore *store, VssRunRecord **out_recs, size_t *out_count, char *err_buf, size_t err_cap) {
    *out_recs = NULL;
    *out_count = 0;
    if (!store) return false;
    const char *sql =
        "SELECT run_id, job_name, source_path, source_identity, dependency_identity, "
        "runtime_compatibility_version, checkpoint_format_version, input_identity, "
        "input_start, input_end, batch_size, next_item, total_items, committed_items, "
        "status, created_at, updated_at, completed_at, last_error, managed_output_dir "
        "FROM runs ORDER BY created_at DESC, rowid DESC;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare list_runs failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    size_t cap = 0;
    int rc;
    while ((rc = g_sq.step(stmt)) == RS_SQLITE_ROW) {
        if (*out_count >= cap) {
            size_t ncap = cap == 0 ? 16 : cap * 2;
            VssRunRecord *nr = (VssRunRecord *)realloc(*out_recs, ncap * sizeof(VssRunRecord));
            if (!nr) {
                free(*out_recs); *out_recs = NULL; *out_count = 0;
                g_sq.finalize(stmt);
                snprintf(err_buf, err_cap, "Out of memory listing runs.");
                return false;
            }
            *out_recs = nr;
            cap = ncap;
        }
        read_run_row(stmt, &(*out_recs)[(*out_count)++]);
    }
    g_sq.finalize(stmt);
    if (rc != RS_SQLITE_DONE) {
        free(*out_recs); *out_recs = NULL; *out_count = 0;
        snprintf(err_buf, err_cap, "Step list_runs failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    return true;
}

bool vss_run_store_set_status(VssRunStore *store, const char *run_id, VssRunStatus status, const char *last_error, char *err_buf, size_t err_cap) {
    if (!store || !run_id) return false;
    const char *sql = "UPDATE runs SET status = ?, updated_at = ?, last_error = ? WHERE run_id = ?;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare set_status failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, vss_run_status_str(status), -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 2, (int64_t)time(NULL));
    if (last_error && last_error[0]) g_sq.bind_text(stmt, 3, last_error, -1, RS_SQLITE_TRANSIENT);
    else g_sq.bind_null(stmt, 3);
    g_sq.bind_text(stmt, 4, run_id, -1, RS_SQLITE_TRANSIENT);
    int rc = g_sq.step(stmt);
    g_sq.finalize(stmt);
    if (rc != RS_SQLITE_DONE) {
        snprintf(err_buf, err_cap, "Update status failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    return true;
}

bool vss_run_store_begin_immediate(VssRunStore *store, char *err_buf, size_t err_cap) {
    return exec_sql_checked(store->db, "BEGIN IMMEDIATE;", err_buf, err_cap);
}

bool vss_run_store_commit(VssRunStore *store, char *err_buf, size_t err_cap) {
    return exec_sql_checked(store->db, "COMMIT;", err_buf, err_cap);
}

void vss_run_store_rollback(VssRunStore *store) {
    char dummy[64];
    if (store && store->db) {
        exec_sql_checked(store->db, "ROLLBACK;", dummy, sizeof(dummy));
    }
}

bool vss_run_store_commit_batch_tx(
    VssRunStore *store,
    const char *run_id,
    int64_t expected_next_item,
    int64_t new_next_item,
    int64_t new_committed_items,
    bool completed,
    const int64_t *item_ids,
    const char *const *result_types,
    const char *const *serialized_results,
    size_t count,
    char *err_buf,
    size_t err_cap
) {
    if (!store || !run_id) return false;
    if (!vss_run_store_begin_immediate(store, err_buf, err_cap)) {
        return false;
    }

    if (count > 0) {
        const char *ins_sql =
            "INSERT INTO results (run_id, item_id, result_type, serialized_result) VALUES (?,?,?,?);";
        sqlite3_stmt *ins = NULL;
        if (g_sq.prepare_v2(store->db, ins_sql, -1, &ins, NULL) != RS_SQLITE_OK) {
            snprintf(err_buf, err_cap, "Prepare insert result failed: %s", g_sq.errmsg(store->db));
            vss_run_store_rollback(store);
            return false;
        }
        for (size_t i = 0; i < count; i++) {
            g_sq.reset(ins);
            g_sq.bind_text(ins, 1, run_id, -1, RS_SQLITE_TRANSIENT);
            g_sq.bind_int64(ins, 2, item_ids[i]);
            g_sq.bind_text(ins, 3, result_types[i], -1, RS_SQLITE_TRANSIENT);
            g_sq.bind_text(ins, 4, serialized_results[i], -1, RS_SQLITE_TRANSIENT);
            if (g_sq.step(ins) != RS_SQLITE_DONE) {
                snprintf(err_buf, err_cap, "Insert result item %lld failed: %s",
                         (long long)item_ids[i], g_sq.errmsg(store->db));
                g_sq.finalize(ins);
                vss_run_store_rollback(store);
                return false;
            }
        }
        g_sq.finalize(ins);
    }

    const char *upd_sql =
        "UPDATE runs SET next_item = ?, committed_items = ?, status = ?, updated_at = ?, completed_at = ?, last_error = NULL "
        "WHERE run_id = ? AND next_item = ?;";
    sqlite3_stmt *upd = NULL;
    if (g_sq.prepare_v2(store->db, upd_sql, -1, &upd, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare update cursor failed: %s", g_sq.errmsg(store->db));
        vss_run_store_rollback(store);
        return false;
    }
    int64_t now = (int64_t)time(NULL);
    g_sq.bind_int64(upd, 1, new_next_item);
    g_sq.bind_int64(upd, 2, new_committed_items);
    g_sq.bind_text(upd, 3, completed ? "COMPLETED" : "RUNNING", -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(upd, 4, now);
    if (completed) g_sq.bind_int64(upd, 5, now);
    else g_sq.bind_null(upd, 5);
    g_sq.bind_text(upd, 6, run_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(upd, 7, expected_next_item);

    int rc = g_sq.step(upd);
    int chg = g_sq.changes(store->db);
    g_sq.finalize(upd);
    if (rc != RS_SQLITE_DONE || chg != 1) {
        snprintf(err_buf, err_cap,
                 "Checkpoint cursor mismatch or update failed (expected next_item=%lld, changes=%d).",
                 (long long)expected_next_item, chg);
        vss_run_store_rollback(store);
        return false;
    }

    if (!vss_run_store_commit(store, err_buf, err_cap)) {
        vss_run_store_rollback(store);
        return false;
    }
    return true;
}

const char *vss_step_status_str(VssStepStatus status) {
    switch (status) {
        case VSS_STEP_PENDING: return "PENDING";
        case VSS_STEP_RUNNING: return "RUNNING";
        case VSS_STEP_COMPLETED: return "COMPLETED";
        case VSS_STEP_FAILED: return "FAILED";
    }
    return "UNKNOWN";
}

bool vss_step_status_parse(const char *s, VssStepStatus *out_status) {
    if (!s || !out_status) return false;
    if (strcmp(s, "PENDING") == 0) { *out_status = VSS_STEP_PENDING; return true; }
    if (strcmp(s, "RUNNING") == 0) { *out_status = VSS_STEP_RUNNING; return true; }
    if (strcmp(s, "COMPLETED") == 0) { *out_status = VSS_STEP_COMPLETED; return true; }
    if (strcmp(s, "FAILED") == 0) { *out_status = VSS_STEP_FAILED; return true; }
    return false;
}

const char *vss_artifact_state_str(VssArtifactState st) {
    switch (st) {
        case VSS_ART_PLANNED: return "PLANNED";
        case VSS_ART_STAGING: return "STAGING";
        case VSS_ART_PREPARED: return "PREPARED";
        case VSS_ART_PUBLISHED: return "PUBLISHED";
        case VSS_ART_VERIFIED: return "VERIFIED";
        case VSS_ART_MISSING: return "MISSING";
        case VSS_ART_CONFLICT: return "CONFLICT";
        case VSS_ART_FAILED: return "FAILED";
    }
    return "FAILED";
}

bool vss_artifact_state_parse(const char *s, VssArtifactState *out_st) {
    if (!s || !out_st) return false;
    if (strcmp(s, "PLANNED") == 0) { *out_st = VSS_ART_PLANNED; return true; }
    if (strcmp(s, "STAGING") == 0) { *out_st = VSS_ART_STAGING; return true; }
    if (strcmp(s, "PREPARED") == 0) { *out_st = VSS_ART_PREPARED; return true; }
    if (strcmp(s, "PUBLISHED") == 0) { *out_st = VSS_ART_PUBLISHED; return true; }
    if (strcmp(s, "VERIFIED") == 0) { *out_st = VSS_ART_VERIFIED; return true; }
    if (strcmp(s, "MISSING") == 0) { *out_st = VSS_ART_MISSING; return true; }
    if (strcmp(s, "CONFLICT") == 0) { *out_st = VSS_ART_CONFLICT; return true; }
    if (strcmp(s, "FAILED") == 0) { *out_st = VSS_ART_FAILED; return true; }
    return false;
}

void vss_step_record_free(VssStepRecord *rec) {
    if (!rec) return;
    free(rec->serialized_output);
    rec->serialized_output = NULL;
}

bool vss_run_store_upsert_step(VssRunStore *store, const VssStepRecord *step, char *err_buf, size_t err_cap) {
    if (!store || !step) return false;
    const char *sql =
        "INSERT INTO steps ("
        "step_id, run_id, parent_task, step_name, iteration_key, input_identity, "
        "step_compat_identity, status, attempt_count, serialized_output, started_at, completed_at, last_error"
        ") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(run_id, step_id) DO UPDATE SET "
        "input_identity=excluded.input_identity, step_compat_identity=excluded.step_compat_identity, "
        "status=excluded.status, attempt_count=excluded.attempt_count, "
        "serialized_output=excluded.serialized_output, started_at=excluded.started_at, "
        "completed_at=excluded.completed_at, last_error=excluded.last_error;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare upsert_step failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, step->step_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 2, step->run_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 3, step->parent_task, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 4, step->step_name, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 5, step->iteration_key, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 6, step->input_identity, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 7, step->step_compat_identity, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 8, vss_step_status_str(step->status), -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 9, step->attempt_count);
    if (step->serialized_output) g_sq.bind_text(stmt, 10, step->serialized_output, -1, RS_SQLITE_TRANSIENT);
    else g_sq.bind_null(stmt, 10);
    g_sq.bind_int64(stmt, 11, step->started_at);
    if (step->completed_at > 0) g_sq.bind_int64(stmt, 12, step->completed_at);
    else g_sq.bind_null(stmt, 12);
    if (step->last_error[0]) g_sq.bind_text(stmt, 13, step->last_error, -1, RS_SQLITE_TRANSIENT);
    else g_sq.bind_null(stmt, 13);

    int rc = g_sq.step(stmt);
    g_sq.finalize(stmt);
    if (rc != RS_SQLITE_DONE) {
        snprintf(err_buf, err_cap, "Upsert step failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    return true;
}

static void read_step_row(sqlite3_stmt *stmt, VssStepRecord *r) {
    memset(r, 0, sizeof(*r));
    const unsigned char *s;
    s = g_sq.column_text(stmt, 0); if (s) snprintf(r->step_id, sizeof(r->step_id), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 1); if (s) snprintf(r->run_id, sizeof(r->run_id), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 2); if (s) snprintf(r->parent_task, sizeof(r->parent_task), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 3); if (s) snprintf(r->step_name, sizeof(r->step_name), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 4); if (s) snprintf(r->iteration_key, sizeof(r->iteration_key), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 5); if (s) snprintf(r->input_identity, sizeof(r->input_identity), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 6); if (s) snprintf(r->step_compat_identity, sizeof(r->step_compat_identity), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 7);
    if (!s || !vss_step_status_parse((const char *)s, &r->status)) r->status = VSS_STEP_FAILED;
    r->attempt_count = g_sq.column_int64(stmt, 8);
    if (g_sq.column_type(stmt, 9) != RS_SQLITE_NULL) {
        const unsigned char *out = g_sq.column_text(stmt, 9);
        if (out) {
            size_t len = strlen((const char *)out);
            r->serialized_output = (char *)malloc(len + 1);
            if (r->serialized_output) memcpy(r->serialized_output, out, len + 1);
        }
    }
    r->started_at = g_sq.column_int64(stmt, 10);
    r->completed_at = (g_sq.column_type(stmt, 11) == RS_SQLITE_NULL) ? 0 : g_sq.column_int64(stmt, 11);
    s = g_sq.column_text(stmt, 12); if (s) snprintf(r->last_error, sizeof(r->last_error), "%s", (const char *)s);
}

bool vss_run_store_get_step(VssRunStore *store, const char *run_id, const char *step_id, VssStepRecord *out_step, bool *out_found, char *err_buf, size_t err_cap) {
    if (out_found) *out_found = false;
    if (!store || !run_id || !step_id || !out_step) return false;
    const char *sql =
        "SELECT step_id, run_id, parent_task, step_name, iteration_key, input_identity, "
        "step_compat_identity, status, attempt_count, serialized_output, started_at, completed_at, last_error "
        "FROM steps WHERE run_id = ? AND step_id = ?;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare get_step failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, run_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 2, step_id, -1, RS_SQLITE_TRANSIENT);
    int rc = g_sq.step(stmt);
    if (rc == RS_SQLITE_ROW) {
        read_step_row(stmt, out_step);
        if (out_found) *out_found = true;
        g_sq.finalize(stmt);
        return true;
    }
    g_sq.finalize(stmt);
    if (rc == RS_SQLITE_DONE) return true;
    snprintf(err_buf, err_cap, "Step get_step failed: %s", g_sq.errmsg(store->db));
    return false;
}

bool vss_run_store_list_steps(VssRunStore *store, const char *run_id, VssStepRecord **out_steps, size_t *out_count, char *err_buf, size_t err_cap) {
    *out_steps = NULL;
    *out_count = 0;
    if (!store || !run_id) return false;
    const char *sql =
        "SELECT step_id, run_id, parent_task, step_name, iteration_key, input_identity, "
        "step_compat_identity, status, attempt_count, serialized_output, started_at, completed_at, last_error "
        "FROM steps WHERE run_id = ? ORDER BY rowid ASC;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare list_steps failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, run_id, -1, RS_SQLITE_TRANSIENT);
    size_t cap = 0;
    int rc;
    while ((rc = g_sq.step(stmt)) == RS_SQLITE_ROW) {
        if (*out_count >= cap) {
            size_t ncap = cap == 0 ? 16 : cap * 2;
            VssStepRecord *nr = (VssStepRecord *)realloc(*out_steps, ncap * sizeof(VssStepRecord));
            if (!nr) {
                for (size_t i = 0; i < *out_count; i++) vss_step_record_free(&(*out_steps)[i]);
                free(*out_steps); *out_steps = NULL; *out_count = 0;
                g_sq.finalize(stmt);
                return false;
            }
            *out_steps = nr;
            cap = ncap;
        }
        read_step_row(stmt, &(*out_steps)[(*out_count)++]);
    }
    g_sq.finalize(stmt);
    return rc == RS_SQLITE_DONE;
}

bool vss_run_store_upsert_artifact(VssRunStore *store, const VssArtifactRecord *art, char *err_buf, size_t err_cap) {
    if (!store || !art) return false;
    const char *sql =
        "INSERT INTO artifacts ("
        "artifact_id, run_id, step_id, item_id, logical_output_name, managed_relative_path, "
        "temporary_path, expected_size, expected_content_identity, publication_state, "
        "created_at, published_at, verified_at, last_error"
        ") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(run_id, artifact_id) DO UPDATE SET "
        "temporary_path=excluded.temporary_path, expected_size=excluded.expected_size, "
        "expected_content_identity=excluded.expected_content_identity, "
        "publication_state=excluded.publication_state, published_at=excluded.published_at, "
        "verified_at=excluded.verified_at, last_error=excluded.last_error;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare upsert_artifact failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, art->artifact_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 2, art->run_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 3, art->step_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 4, art->item_id);
    g_sq.bind_text(stmt, 5, art->logical_output_name, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 6, art->managed_relative_path, -1, RS_SQLITE_TRANSIENT);
    if (art->temporary_path[0]) g_sq.bind_text(stmt, 7, art->temporary_path, -1, RS_SQLITE_TRANSIENT);
    else g_sq.bind_null(stmt, 7);
    g_sq.bind_int64(stmt, 8, art->expected_size);
    g_sq.bind_text(stmt, 9, art->expected_content_identity, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 10, vss_artifact_state_str(art->publication_state), -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_int64(stmt, 11, art->created_at);
    if (art->published_at > 0) g_sq.bind_int64(stmt, 12, art->published_at);
    else g_sq.bind_null(stmt, 12);
    if (art->verified_at > 0) g_sq.bind_int64(stmt, 13, art->verified_at);
    else g_sq.bind_null(stmt, 13);
    if (art->last_error[0]) g_sq.bind_text(stmt, 14, art->last_error, -1, RS_SQLITE_TRANSIENT);
    else g_sq.bind_null(stmt, 14);

    int rc = g_sq.step(stmt);
    g_sq.finalize(stmt);
    if (rc != RS_SQLITE_DONE) {
        snprintf(err_buf, err_cap, "Upsert artifact failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    return true;
}

static void read_artifact_row(sqlite3_stmt *stmt, VssArtifactRecord *a) {
    memset(a, 0, sizeof(*a));
    const unsigned char *s;
    s = g_sq.column_text(stmt, 0); if (s) snprintf(a->artifact_id, sizeof(a->artifact_id), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 1); if (s) snprintf(a->run_id, sizeof(a->run_id), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 2); if (s) snprintf(a->step_id, sizeof(a->step_id), "%s", (const char *)s);
    a->item_id = g_sq.column_int64(stmt, 3);
    s = g_sq.column_text(stmt, 4); if (s) snprintf(a->logical_output_name, sizeof(a->logical_output_name), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 5); if (s) snprintf(a->managed_relative_path, sizeof(a->managed_relative_path), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 6); if (s) snprintf(a->temporary_path, sizeof(a->temporary_path), "%s", (const char *)s);
    a->expected_size = g_sq.column_int64(stmt, 7);
    s = g_sq.column_text(stmt, 8); if (s) snprintf(a->expected_content_identity, sizeof(a->expected_content_identity), "%s", (const char *)s);
    s = g_sq.column_text(stmt, 9);
    if (!s || !vss_artifact_state_parse((const char *)s, &a->publication_state)) a->publication_state = VSS_ART_FAILED;
    a->created_at = g_sq.column_int64(stmt, 10);
    a->published_at = (g_sq.column_type(stmt, 11) == RS_SQLITE_NULL) ? 0 : g_sq.column_int64(stmt, 11);
    a->verified_at = (g_sq.column_type(stmt, 12) == RS_SQLITE_NULL) ? 0 : g_sq.column_int64(stmt, 12);
    s = g_sq.column_text(stmt, 13); if (s) snprintf(a->last_error, sizeof(a->last_error), "%s", (const char *)s);
}

bool vss_run_store_get_artifact(VssRunStore *store, const char *run_id, const char *artifact_id, VssArtifactRecord *out_art, bool *out_found, char *err_buf, size_t err_cap) {
    if (out_found) *out_found = false;
    if (!store || !run_id || !artifact_id || !out_art) return false;
    const char *sql =
        "SELECT artifact_id, run_id, step_id, item_id, logical_output_name, managed_relative_path, "
        "temporary_path, expected_size, expected_content_identity, publication_state, "
        "created_at, published_at, verified_at, last_error "
        "FROM artifacts WHERE run_id = ? AND artifact_id = ?;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare get_artifact failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, run_id, -1, RS_SQLITE_TRANSIENT);
    g_sq.bind_text(stmt, 2, artifact_id, -1, RS_SQLITE_TRANSIENT);
    int rc = g_sq.step(stmt);
    if (rc == RS_SQLITE_ROW) {
        read_artifact_row(stmt, out_art);
        if (out_found) *out_found = true;
        g_sq.finalize(stmt);
        return true;
    }
    g_sq.finalize(stmt);
    if (rc == RS_SQLITE_DONE) return true;
    snprintf(err_buf, err_cap, "Step get_artifact failed: %s", g_sq.errmsg(store->db));
    return false;
}

bool vss_run_store_list_artifacts(VssRunStore *store, const char *run_id, VssArtifactRecord **out_arts, size_t *out_count, char *err_buf, size_t err_cap) {
    *out_arts = NULL;
    *out_count = 0;
    if (!store || !run_id) return false;
    const char *sql =
        "SELECT artifact_id, run_id, step_id, item_id, logical_output_name, managed_relative_path, "
        "temporary_path, expected_size, expected_content_identity, publication_state, "
        "created_at, published_at, verified_at, last_error "
        "FROM artifacts WHERE run_id = ? ORDER BY item_id ASC, rowid ASC;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(store->db, sql, -1, &stmt, NULL) != RS_SQLITE_OK) {
        snprintf(err_buf, err_cap, "Prepare list_artifacts failed: %s", g_sq.errmsg(store->db));
        return false;
    }
    g_sq.bind_text(stmt, 1, run_id, -1, RS_SQLITE_TRANSIENT);
    size_t cap = 0;
    int rc;
    while ((rc = g_sq.step(stmt)) == RS_SQLITE_ROW) {
        if (*out_count >= cap) {
            size_t ncap = cap == 0 ? 16 : cap * 2;
            VssArtifactRecord *nr = (VssArtifactRecord *)realloc(*out_arts, ncap * sizeof(VssArtifactRecord));
            if (!nr) {
                free(*out_arts); *out_arts = NULL; *out_count = 0;
                g_sq.finalize(stmt);
                return false;
            }
            *out_arts = nr;
            cap = ncap;
        }
        read_artifact_row(stmt, &(*out_arts)[(*out_count)++]);
    }
    g_sq.finalize(stmt);
    return rc == RS_SQLITE_DONE;
}
