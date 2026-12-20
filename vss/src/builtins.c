/* Feature-test macros MUST come before every #include */
#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#  ifndef _DEFAULT_SOURCE
#    define _DEFAULT_SOURCE 1
#  endif
#  ifndef _XOPEN_SOURCE
#    define _XOPEN_SOURCE 700
#  endif
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include "value.h"
#include "env.h"
#include "platform.h"
#include "json.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "compiler.h"
#include "vm.h"
#include "interpreter.h"
#include "explorer.h"
#include "pqc.h"
#include "prism_native.h"
#include "vss_regex.h"
#include "argon2id.h"

#if !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
#  ifdef _WIN32
#    include <windows.h>
#    include <winsock2.h>
#    include <ws2tcpip.h>
#    define strdup  _strdup
#    define popen   _popen
#    define pclose  _pclose
#  else
#    include <unistd.h>
#    include <sys/wait.h>
#    include <dlfcn.h>
#    include <sys/socket.h>
#    include <netdb.h>
#    include <arpa/inet.h>
#    include <netinet/in.h>
#  endif
#endif

// MD5 and SHA256 self-contained implementations
#define LEFTROTATE(x, c) (((x) << (c)) | ((x) >> (32 - (c))))

static void md5(const uint8_t *initial_msg, size_t initial_len, uint8_t *digest) {
    uint32_t h0 = 0x67452301;
    uint32_t h1 = 0xefcdab89;
    uint32_t h2 = 0x98badcfe;
    uint32_t h3 = 0x10325476;

    static const uint32_t r[] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
    };

    static const uint32_t k[] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee,
        0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
        0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
        0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
        0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
        0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039,
        0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
    };

    size_t new_len = ((((initial_len + 8) / 64) + 1) * 64);
    uint8_t *msg = calloc(new_len, 1);
    memcpy(msg, initial_msg, initial_len);
    msg[initial_len] = 128;

    uint32_t bits_len = (uint32_t)(initial_len * 8);
    memcpy(msg + new_len - 8, &bits_len, 4);

    for (size_t offset = 0; offset < new_len; offset += 64) {
        uint32_t *w = (uint32_t *)(msg + offset);
        uint32_t a = h0;
        uint32_t b = h1;
        uint32_t c = h2;
        uint32_t d = h3;

        for (uint32_t i = 0; i < 64; i++) {
            uint32_t f, g;
            if (i < 16) {
                f = (b & c) | ((~b) & d);
                g = i;
            } else if (i < 32) {
                f = (d & b) | ((~d) & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = b ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (b | (~d));
                g = (7 * i) % 16;
            }
            uint32_t temp = d;
            d = c;
            c = b;
            b = b + LEFTROTATE((a + f + k[i] + w[g]), r[i]);
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
    }
    free(msg);

    memcpy(digest, &h0, 4);
    memcpy(digest + 4, &h1, 4);
    memcpy(digest + 8, &h2, 4);
    memcpy(digest + 12, &h3, 4);
}

// SHA-256 implementation
static const uint32_t sha256_k[] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

static void sha256(const uint8_t *data, size_t len, uint8_t *digest) {
    uint32_t h[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
    };
    
    size_t new_len = (len + 8 + 64) & ~63;
    uint8_t *msg = calloc(new_len, 1);
    memcpy(msg, data, len);
    msg[len] = 0x80;
    
    uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) {
        msg[new_len - 1 - i] = (uint8_t)(bits >> (i * 8));
    }
    
    for (size_t offset = 0; offset < new_len; offset += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            uint8_t *p = msg + offset + i * 4;
            w[i] = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
        }
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ((w[i-15] >> 7) | (w[i-15] << 25)) ^ ((w[i-15] >> 18) | (w[i-15] << 14)) ^ (w[i-15] >> 3);
            uint32_t s1 = ((w[i-2] >> 17) | (w[i-2] << 15)) ^ ((w[i-2] >> 19) | (w[i-2] << 13)) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
        
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ((e >> 6) | (e << 26)) ^ ((e >> 11) | (e << 21)) ^ ((e >> 25) | (e << 7));
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t temp1 = k + S1 + ch + sha256_k[i] + w[i];
            uint32_t S0 = ((a >> 2) | (a << 30)) ^ ((a >> 13) | (a << 19)) ^ ((a >> 22) | (a << 10));
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            
            k = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += k;
    }
    free(msg);
    
    for (int i = 0; i < 8; i++) {
        digest[i*4]   = (uint8_t)(h[i] >> 24);
        digest[i*4+1] = (uint8_t)(h[i] >> 16);
        digest[i*4+2] = (uint8_t)(h[i] >> 8);
        digest[i*4+3] = (uint8_t)h[i];
    }
}

// Helper to duplicate string safely
static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
}

// ─────────────────────────────────────────────────────────────────────────────
// SQLITE DYNAMIC LINKER & MOCK ENGINE
// ─────────────────────────────────────────────────────────────────────────────
#ifdef VSS_SQLITE_STATIC
#include "../third_party/sqlite3/sqlite3.h"
#else
typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
#endif

typedef int (*fn_sqlite3_open)(const char *filename, sqlite3 **ppDb);
typedef int (*fn_sqlite3_close)(sqlite3*);
typedef int (*fn_sqlite3_exec)(sqlite3*, const char *sql, int (*callback)(void*,int,char**,char**), void*, char **errmsg);
typedef int (*fn_sqlite3_prepare_v2)(sqlite3 *db, const char *zSql, int nByte, sqlite3_stmt **ppStmt, const char **pzTail);
typedef int (*fn_sqlite3_step)(sqlite3_stmt*);
typedef int (*fn_sqlite3_finalize)(sqlite3_stmt*);
typedef int (*fn_sqlite3_column_count)(sqlite3_stmt *pStmt);
typedef const char *(*fn_sqlite3_column_name)(sqlite3_stmt*, int N);
typedef const unsigned char *(*fn_sqlite3_column_text)(sqlite3_stmt*, int iCol);
typedef int (*fn_sqlite3_bind_text)(sqlite3_stmt*, int, const char*, int n, void(*)(void*));
typedef int (*fn_sqlite3_bind_int64)(sqlite3_stmt*, int, long long);
typedef int (*fn_sqlite3_bind_double)(sqlite3_stmt*, int, double);
typedef int (*fn_sqlite3_bind_null)(sqlite3_stmt*, int);
typedef int (*fn_sqlite3_bind_parameter_count)(sqlite3_stmt*);

static fn_sqlite3_open p_sqlite3_open = NULL;
static fn_sqlite3_close p_sqlite3_close = NULL;
static fn_sqlite3_exec p_sqlite3_exec = NULL;
static fn_sqlite3_prepare_v2 p_sqlite3_prepare_v2 = NULL;
static fn_sqlite3_step p_sqlite3_step = NULL;
static fn_sqlite3_finalize p_sqlite3_finalize = NULL;
static fn_sqlite3_column_count p_sqlite3_column_count = NULL;
static fn_sqlite3_column_name p_sqlite3_column_name = NULL;
static fn_sqlite3_column_text p_sqlite3_column_text = NULL;
static fn_sqlite3_bind_text p_sqlite3_bind_text = NULL;
static fn_sqlite3_bind_int64 p_sqlite3_bind_int64 = NULL;
static fn_sqlite3_bind_double p_sqlite3_bind_double = NULL;
static fn_sqlite3_bind_null p_sqlite3_bind_null = NULL;
static fn_sqlite3_bind_parameter_count p_sqlite3_bind_parameter_count = NULL;

static bool sqlite_loaded = false;
static void *sqlite_lib = NULL;

static void load_sqlite(void) {
    if (sqlite_loaded) return;
#ifdef VSS_SQLITE_STATIC
    p_sqlite3_open = sqlite3_open;
    p_sqlite3_close = sqlite3_close;
    p_sqlite3_exec = sqlite3_exec;
    p_sqlite3_prepare_v2 = sqlite3_prepare_v2;
    p_sqlite3_step = sqlite3_step;
    p_sqlite3_finalize = sqlite3_finalize;
    p_sqlite3_column_count = sqlite3_column_count;
    p_sqlite3_column_name = sqlite3_column_name;
    p_sqlite3_column_text = sqlite3_column_text;
    p_sqlite3_bind_text = sqlite3_bind_text;
    p_sqlite3_bind_int64 = sqlite3_bind_int64;
    p_sqlite3_bind_double = sqlite3_bind_double;
    p_sqlite3_bind_null = sqlite3_bind_null;
    p_sqlite3_bind_parameter_count = sqlite3_bind_parameter_count;
    sqlite_loaded = true;
    return;
#endif
#if !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
#ifdef _WIN32
#define VSS_WIN32_PROC_ASSIGN(dst, handle, sym_name) do { \
    FARPROC vss_proc_ = GetProcAddress((handle), (sym_name)); \
    memcpy(&(dst), &vss_proc_, sizeof(dst)); \
} while (0)
    sqlite_lib = LoadLibraryA("sqlite3.dll");
    if (sqlite_lib) {
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_open, sqlite_lib, "sqlite3_open");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_close, sqlite_lib, "sqlite3_close");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_exec, sqlite_lib, "sqlite3_exec");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_prepare_v2, sqlite_lib, "sqlite3_prepare_v2");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_step, sqlite_lib, "sqlite3_step");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_finalize, sqlite_lib, "sqlite3_finalize");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_column_count, sqlite_lib, "sqlite3_column_count");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_column_name, sqlite_lib, "sqlite3_column_name");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_column_text, sqlite_lib, "sqlite3_column_text");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_bind_text, sqlite_lib, "sqlite3_bind_text");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_bind_int64, sqlite_lib, "sqlite3_bind_int64");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_bind_double, sqlite_lib, "sqlite3_bind_double");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_bind_null, sqlite_lib, "sqlite3_bind_null");
        VSS_WIN32_PROC_ASSIGN(p_sqlite3_bind_parameter_count, sqlite_lib, "sqlite3_bind_parameter_count");
    }
#undef VSS_WIN32_PROC_ASSIGN
#else
#define VSS_DLSYM_ASSIGN(dst, handle, sym_name) do { \
    void *vss_sym_ = dlsym((handle), (sym_name)); \
    memcpy(&(dst), &vss_sym_, sizeof(dst)); \
} while (0)
    const char *libs[] = {"libsqlite3.dylib", "libsqlite3.so", "libsqlite3.so.0", "libsqlite3.so.3", NULL};
    for (int i = 0; libs[i]; i++) {
        sqlite_lib = dlopen(libs[i], RTLD_LAZY);
        if (sqlite_lib) {
            VSS_DLSYM_ASSIGN(p_sqlite3_open, sqlite_lib, "sqlite3_open");
            VSS_DLSYM_ASSIGN(p_sqlite3_close, sqlite_lib, "sqlite3_close");
            VSS_DLSYM_ASSIGN(p_sqlite3_exec, sqlite_lib, "sqlite3_exec");
            VSS_DLSYM_ASSIGN(p_sqlite3_prepare_v2, sqlite_lib, "sqlite3_prepare_v2");
            VSS_DLSYM_ASSIGN(p_sqlite3_step, sqlite_lib, "sqlite3_step");
            VSS_DLSYM_ASSIGN(p_sqlite3_finalize, sqlite_lib, "sqlite3_finalize");
            VSS_DLSYM_ASSIGN(p_sqlite3_column_count, sqlite_lib, "sqlite3_column_count");
            VSS_DLSYM_ASSIGN(p_sqlite3_column_name, sqlite_lib, "sqlite3_column_name");
            VSS_DLSYM_ASSIGN(p_sqlite3_column_text, sqlite_lib, "sqlite3_column_text");
            VSS_DLSYM_ASSIGN(p_sqlite3_bind_text, sqlite_lib, "sqlite3_bind_text");
            VSS_DLSYM_ASSIGN(p_sqlite3_bind_int64, sqlite_lib, "sqlite3_bind_int64");
            VSS_DLSYM_ASSIGN(p_sqlite3_bind_double, sqlite_lib, "sqlite3_bind_double");
            VSS_DLSYM_ASSIGN(p_sqlite3_bind_null, sqlite_lib, "sqlite3_bind_null");
            VSS_DLSYM_ASSIGN(p_sqlite3_bind_parameter_count, sqlite_lib, "sqlite3_bind_parameter_count");
            break;
        }
    }
#undef VSS_DLSYM_ASSIGN
#endif
#endif
    if (p_sqlite3_open && p_sqlite3_close && p_sqlite3_prepare_v2 && p_sqlite3_step && p_sqlite3_finalize) {
        sqlite_loaded = true;
    }
}

typedef struct {
    bool is_mock;
    char *filepath;
    sqlite3 *real_db;
} VssDatabase;

/* Opaque DB handle table (SRC-03: never expose raw pointers to VSS userland) */
#define VSS_MAX_DBS 256
static VssDatabase *g_db_table[VSS_MAX_DBS] = {0};
static uint32_t g_db_gen[VSS_MAX_DBS] = {0};

static double vss_db_register(VssDatabase *db) {
    for (int i = 0; i < VSS_MAX_DBS; i++) {
        if (!g_db_table[i]) {
            g_db_table[i] = db;
            g_db_gen[i]++;
            if (g_db_gen[i] == 0) g_db_gen[i] = 1;
            uint64_t token = ((uint64_t)(uint32_t)(i + 1)) | (((uint64_t)g_db_gen[i]) << 16);
            return (double)token;
        }
    }
    return 0.0;
}

static VssDatabase *vss_db_lookup(VSS_Value handle_val, int *out_slot, bool *out_error, char **out_error_msg) {
    if (handle_val.type != VSS_VAL_LIST || handle_val.as.list->count < 3 ||
        handle_val.as.list->items[2].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("Database handle is closed or invalid");
        return NULL;
    }
    double d = handle_val.as.list->items[2].as.number;
    if (!isfinite(d) || d <= 0.0 || d > 9007199254740991.0) {
        *out_error = true; *out_error_msg = safe_strdup("Database handle is closed or invalid");
        return NULL;
    }
    uint64_t token = (uint64_t)d;
    int slot = (int)(token & 0xFFFFULL) - 1;
    uint32_t gen = (uint32_t)(token >> 16);
    if (slot < 0 || slot >= VSS_MAX_DBS || !g_db_table[slot] || g_db_gen[slot] != gen) {
        *out_error = true; *out_error_msg = safe_strdup("Database handle is closed or invalid");
        return NULL;
    }
    if (out_slot) *out_slot = slot;
    return g_db_table[slot];
}

static void mock_extract_ident(const char *src, char *out, size_t cap);

static VSS_Value mock_db_execute(VssDatabase *db, const char *sql, char **out_error_msg) {
    (void)out_error_msg;
    FILE *f = fopen(db->filepath, "rb");
    VSS_Value db_state = vss_value_new_empty();
    bool need_init = true;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        rewind(f);
        if (sz >= 0 && sz <= 67108864L) {
            char *buf = malloc((size_t)sz + 1);
            if (buf) {
                size_t rb = fread(buf, 1, (size_t)sz, f);
                buf[rb] = '\0';
                bool parse_err = false;
                char *parse_err_msg = NULL;
                db_state = vss_json_parse(buf, &parse_err, &parse_err_msg);
                free(buf);
                if (parse_err_msg) free(parse_err_msg);
                if (!parse_err && db_state.type == VSS_VAL_MAP) {
                    need_init = false;
                } else {
                    vss_value_release(db_state);
                }
            }
        }
        fclose(f);
    }
    if (need_init) {
        db_state = vss_value_new_map();
        VSS_Value tables = vss_value_new_map();
        VSS_ValMap *m = db_state.as.map;
        m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry));
        m->entries[0].key = safe_strdup("tables");
        m->entries[0].value = tables;
        vss_value_retain(tables);
        m->count = 1;
        vss_value_release(tables);
    }

    VSS_ValMap *state_map = db_state.as.map;
    VSS_ValMap *tables_map = NULL;
    for (size_t i = 0; i < state_map->count; i++) {
        if (strcmp(state_map->entries[i].key, "tables") == 0 &&
            state_map->entries[i].value.type == VSS_VAL_MAP) {
            tables_map = state_map->entries[i].value.as.map;
            break;
        }
    }
    if (!tables_map) {
        vss_value_release(db_state);
        return vss_value_new_bool(false);
    }

    char sql_lower[512];
    strncpy(sql_lower, sql, sizeof(sql_lower)-1);
    sql_lower[sizeof(sql_lower)-1] = '\0';
    for (int i = 0; sql_lower[i]; i++) sql_lower[i] = tolower((unsigned char)sql_lower[i]);

    if (strstr(sql_lower, "create table")) {
        // extract table name (skipping optional IF NOT EXISTS)
        char tablename[128] = {0};
        const char *after_ct = sql + (strstr(sql_lower, "create table") - sql_lower) + 12;
        const char *after_ct_lower = strstr(sql_lower, "create table") + 12;
        while (*after_ct_lower && isspace((unsigned char)*after_ct_lower)) {
            after_ct++;
            after_ct_lower++;
        }
        if (strncmp(after_ct_lower, "if not exists", 13) == 0 &&
            (isspace((unsigned char)after_ct_lower[13]) || after_ct_lower[13] == '\0')) {
            after_ct += 13;
        }
        mock_extract_ident(after_ct, tablename, sizeof(tablename));

        // Only add if table doesn't already exist
        bool exists = false;
        for (size_t i = 0; i < tables_map->count; i++) {
            if (strcmp(tables_map->entries[i].key, tablename) == 0) {
                exists = true;
                break;
            }
        }
        if (!exists && tablename[0] != '\0') {
            VSS_Value empty_list = vss_value_new_list();
            tables_map->entries = realloc(tables_map->entries, sizeof(VSS_ValMapEntry) * (tables_map->count + 1));
            tables_map->entries[tables_map->count].key = safe_strdup(tablename);
            tables_map->entries[tables_map->count].value = empty_list;
            vss_value_retain(empty_list);
            tables_map->count++;
            vss_value_release(empty_list);
        }

    } else if (strstr(sql_lower, "insert into")) {
        char tablename[128] = {0};
        sscanf(sql, "%*s %*s %127s", tablename);
        char *values_ptr = strstr(sql_lower, "values");
        if (values_ptr) {
            // Find corresponding array in tables
            VSS_ValList *table_rows = NULL;
            for (size_t i = 0; i < tables_map->count; i++) {
                if (strcmp(tables_map->entries[i].key, tablename) == 0) {
                    table_rows = tables_map->entries[i].value.as.list;
                    break;
                }
            }
            if (table_rows) {
                // simple parser for values (e.g. values ('Asha', 22))
                VSS_Value row = vss_value_new_map();
                VSS_ValMap *row_map = row.as.map;
                
                // We'll just parse strings and numbers in parenthesis
                const char *val_str = sql + (values_ptr - sql_lower) + 6;
                while (*val_str && *val_str != '(') val_str++;
                if (*val_str == '(') val_str++;
                
                int col_idx = 0;
                while (*val_str && *val_str != ')') {
                    while (*val_str && (isspace((unsigned char)*val_str) || *val_str == ',')) val_str++;
                    if (*val_str == '\'') {
                        val_str++;
                        char val_buf[256] = {0};
                        int v_len = 0;
                        while (*val_str && *val_str != '\'') {
                            if (v_len < (int)sizeof(val_buf) - 1) {
                                val_buf[v_len++] = *val_str;
                            }
                            val_str++;
                        }
                        if (*val_str == '\'') val_str++;
                        
                        char key_name[32];
                        snprintf(key_name, sizeof(key_name), "col%d", col_idx++);
                        VSS_Value v_val = vss_value_new_string(val_buf);
                        row_map->entries = realloc(row_map->entries, sizeof(VSS_ValMapEntry) * (row_map->count + 1));
                        row_map->entries[row_map->count].key = safe_strdup(key_name);
                        row_map->entries[row_map->count].value = v_val;
                        vss_value_retain(v_val);
                        row_map->count++;
                        vss_value_release(v_val);
                    } else if (isdigit((unsigned char)*val_str) || *val_str == '-') {
                        char num_buf[32] = {0};
                        int n_len = 0;
                        while (*val_str && (isdigit((unsigned char)*val_str) || *val_str == '.' || *val_str == '-')) {
                            if (n_len < (int)sizeof(num_buf) - 1) {
                                num_buf[n_len++] = *val_str;
                            }
                            val_str++;
                        }
                        double d = atof(num_buf);
                        char key_name[32];
                        snprintf(key_name, sizeof(key_name), "col%d", col_idx++);
                        VSS_Value v_val = vss_value_new_number(d);
                        row_map->entries = realloc(row_map->entries, sizeof(VSS_ValMapEntry) * (row_map->count + 1));
                        row_map->entries[row_map->count].key = safe_strdup(key_name);
                        row_map->entries[row_map->count].value = v_val;
                        vss_value_retain(v_val);
                        row_map->count++;
                        vss_value_release(v_val);
                    } else {
                        val_str++;
                    }
                }
                
                // Add row to table
                if (table_rows->count >= table_rows->capacity) {
                    table_rows->capacity = table_rows->capacity == 0 ? 8 : table_rows->capacity * 2;
                    table_rows->items = realloc(table_rows->items, sizeof(VSS_Value) * table_rows->capacity);
                }
                table_rows->items[table_rows->count++] = row;
                vss_value_retain(row);
                vss_value_release(row);
            }
        }
    }

    // Write back
    char *serialized = vss_json_serialize(db_state);
    f = fopen(db->filepath, "wb");
    if (f) {
        fwrite(serialized, 1, strlen(serialized), f);
        fclose(f);
    }
    free(serialized);
    vss_value_release(db_state);
    return vss_value_new_bool(true);
}

static VSS_Value mock_db_query(VssDatabase *db, const char *sql, char **out_error_msg) {
    (void)out_error_msg;
    // Simple mock select: select * from <table> returns the table array
    char sql_lower[512];
    strncpy(sql_lower, sql, sizeof(sql_lower)-1);
    sql_lower[sizeof(sql_lower)-1] = '\0';
    for (int i = 0; sql_lower[i]; i++) sql_lower[i] = tolower((unsigned char)sql_lower[i]);

    char tablename[128] = {0};
    char *from_ptr = strstr(sql_lower, "from");
    if (from_ptr) {
        sscanf(sql + (from_ptr - sql_lower) + 4, "%127s", tablename);
    }
    
    FILE *f = fopen(db->filepath, "rb");
    if (!f) return vss_value_new_list();

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    if (sz < 0 || sz > 67108864L) {
        fclose(f);
        return vss_value_new_list();
    }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return vss_value_new_list();
    }
    size_t rb = fread(buf, 1, (size_t)sz, f);
    buf[rb] = '\0';
    fclose(f);

    bool parse_err = false;
    char *parse_err_msg = NULL;
    VSS_Value db_state = vss_json_parse(buf, &parse_err, &parse_err_msg);
    free(buf);
    if (parse_err_msg) free(parse_err_msg);
    if (parse_err || db_state.type != VSS_VAL_MAP) {
        vss_value_release(db_state);
        return vss_value_new_list();
    }

    VSS_ValMap *state_map = db_state.as.map;
    VSS_ValMap *tables_map = NULL;
    for (size_t i = 0; i < state_map->count; i++) {
        if (strcmp(state_map->entries[i].key, "tables") == 0 &&
            state_map->entries[i].value.type == VSS_VAL_MAP) {
            tables_map = state_map->entries[i].value.as.map;
            break;
        }
    }

    VSS_Value result_list = vss_value_new_list();
    if (tables_map) {
        for (size_t i = 0; i < tables_map->count; i++) {
            if (strcmp(tables_map->entries[i].key, tablename) == 0) {
                // Copy list
                VSS_ValList *src = tables_map->entries[i].value.as.list;
                VSS_ValList *dest = result_list.as.list;
                dest->items = malloc(sizeof(VSS_Value) * src->count);
                dest->count = src->count;
                dest->capacity = src->count;
                for (size_t j = 0; j < src->count; j++) {
                    dest->items[j] = src->items[j];
                    vss_value_retain(src->items[j]);
                }
                break;
            }
        }
    }
    vss_value_release(db_state);
    return result_list;
}

// ─────────────────────────────────────────────────────────────────────────────
// BUILT-IN IMPLEMENTATIONS
// ─────────────────────────────────────────────────────────────────────────────

// Standard library file operations
static VSS_Value builtin_exists(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__exists expects a string path");
        return vss_value_new_empty();
    }
    return vss_value_new_bool(vss_file_exists(args[0].as.string->chars));
}

static VSS_Value builtin_read(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__read expects a string path");
        return vss_value_new_empty();
    }
    const char *path = args[0].as.string->chars;
    FILE *f = fopen(path, "rb");
    if (!f) {
        *out_error = true;
        *out_error_msg = malloc(strlen(path) + 32);
        sprintf(*out_error_msg, "Could not open file: %s", path);
        return vss_value_new_empty();
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    rewind(f);
    if (size < 0) {
        fclose(f);
        *out_error = true;
        *out_error_msg = safe_strdup("Could not determine file size");
        return vss_value_new_empty();
    }
    char *buf = malloc((size_t)size + 1);
    if (!buf) {
        fclose(f);
        *out_error = true;
        *out_error_msg = safe_strdup("Out of memory reading file");
        return vss_value_new_empty();
    }
    size_t rb = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[rb] = '\0';
    VSS_Value res = vss_value_new_string(buf);
    free(buf);
    return res;
}

static VSS_Value builtin_write(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__write expects content and path");
        return vss_value_new_empty();
    }
    const char *content = args[0].as.string->chars;
    const char *path = args[1].as.string->chars;
    FILE *f = fopen(path, "wb");
    if (!f) {
        *out_error = true;
        *out_error_msg = safe_strdup("Could not open file for writing");
        return vss_value_new_empty();
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    return vss_value_new_empty();
}

static VSS_Value builtin_read_bytes(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__read_bytes expects a string path");
        return vss_value_new_empty();
    }
    const char *path = args[0].as.string->chars;
    FILE *f = fopen(path, "rb");
    if (!f) {
        *out_error = true;
        *out_error_msg = malloc(strlen(path) + 32);
        sprintf(*out_error_msg, "Could not open file: %s", path);
        return vss_value_new_empty();
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        *out_error = true;
        *out_error_msg = safe_strdup("Failed to seek file");
        return vss_value_new_empty();
    }
    long size = ftell(f);
    if (size < 0) size = 0;
    rewind(f);
    if (size == 0) {
        fclose(f);
        return vss_value_new_buffer(0);
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)size);
    if (!buf) {
        fclose(f);
        *out_error = true;
        *out_error_msg = safe_strdup("Out of memory reading file");
        return vss_value_new_empty();
    }
    size_t rb = fread(buf, 1, (size_t)size, f);
    fclose(f);
    VSS_Value res = vss_value_new_buffer_from_data(buf, rb);
    free(buf);
    return res;
}

static VSS_Value builtin_write_bytes(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__write_bytes expects a buffer and a string path");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *out_error = true;
        *out_error_msg = safe_strdup("__write_bytes is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    const char *path = args[1].as.string->chars;
    FILE *f = fopen(path, "wb");
    if (!f) {
        *out_error = true;
        *out_error_msg = safe_strdup("Could not open file for writing");
        return vss_value_new_empty();
    }
    if (buf->size > 0 && buf->data) {
        size_t written = fwrite(buf->data, 1, buf->size, f);
        if (written != buf->size) {
            fclose(f);
            *out_error = true;
            *out_error_msg = safe_strdup("Failed to write all bytes to file");
            return vss_value_new_empty();
        }
    }
    fclose(f);
    return vss_value_new_empty();
}

static VSS_Value builtin_add(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__add expects content and path");
        return vss_value_new_empty();
    }
    const char *content = args[0].as.string->chars;
    const char *path = args[1].as.string->chars;
    FILE *f = fopen(path, "ab");
    if (!f) {
        *out_error = true;
        *out_error_msg = safe_strdup("Could not open file for appending");
        return vss_value_new_empty();
    }
    fwrite(content, 1, strlen(content), f);
    fclose(f);
    return vss_value_new_empty();
}

static VSS_Value builtin_erase(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__erase expects a string path");
        return vss_value_new_empty();
    }
    remove(args[0].as.string->chars);
    return vss_value_new_empty();
}

static VSS_Value builtin_file_list(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__file_list expects a directory path string");
        return vss_value_new_empty();
    }
    char **filenames = NULL;
    int count = vss_list_dir(args[0].as.string->chars, &filenames);
    VSS_Value list_val = vss_value_new_list();
    VSS_ValList *l = list_val.as.list;
    l->items = malloc(sizeof(VSS_Value) * count);
    l->count = count;
    l->capacity = count;
    for (int i = 0; i < count; i++) {
        l->items[i] = vss_value_new_string(filenames[i]);
        free(filenames[i]);
    }
    free(filenames);
    return list_val;
}

static VSS_Value builtin_mkdir(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true;
        *out_error_msg = safe_strdup("__mkdir expects a directory path string");
        return vss_value_new_empty();
    }
    const char *path = args[0].as.string->chars;
    if (!path || !path[0]) {
        *out_error = true;
        *out_error_msg = safe_strdup("__mkdir requires a non-empty path");
        return vss_value_new_empty();
    }
    return vss_value_new_bool(vss_make_dir(path));
}

// Math Builtins
static VSS_Value builtin_math_sin(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("sin expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(sin(args[0].as.number));
}
static VSS_Value builtin_math_cos(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("cos expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(cos(args[0].as.number));
}
static VSS_Value builtin_math_tan(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("tan expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(tan(args[0].as.number));
}
static VSS_Value builtin_math_sqrt(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("sqrt expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(sqrt(args[0].as.number));
}
static VSS_Value builtin_math_log(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("log expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(log(args[0].as.number));
}
static VSS_Value builtin_math_ceil(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("ceil expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(ceil(args[0].as.number));
}
static VSS_Value builtin_math_floor(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("floor expects a number"); return vss_value_new_empty();
    }
    return vss_value_new_number(floor(args[0].as.number));
}
static VSS_Value builtin_math_pow(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("pow expects base and exponent numbers"); return vss_value_new_empty();
    }
    return vss_value_new_number(pow(args[0].as.number, args[1].as.number));
}

// String Builtins
static VSS_Value builtin_string_length(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("length expects string"); return vss_value_new_empty();
    }
    return vss_value_new_number(strlen(args[0].as.string->chars));
}

static VSS_Value builtin_string_lower(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("lower expects string"); return vss_value_new_empty();
    }
    char *copy = safe_strdup(args[0].as.string->chars);
    for (int i = 0; copy[i]; i++) copy[i] = tolower((unsigned char)copy[i]);
    VSS_Value res = vss_value_new_string(copy);
    free(copy);
    return res;
}

static VSS_Value builtin_string_upper(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("upper expects string"); return vss_value_new_empty();
    }
    char *copy = safe_strdup(args[0].as.string->chars);
    for (int i = 0; copy[i]; i++) copy[i] = toupper((unsigned char)copy[i]);
    VSS_Value res = vss_value_new_string(copy);
    free(copy);
    return res;
}

static VSS_Value builtin_string_trim(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("trim expects string"); return vss_value_new_empty();
    }
    const char *start = args[0].as.string->chars;
    while (*start && isspace((unsigned char)*start)) start++;
    const char *end = start + strlen(start);
    while (end > start && isspace((unsigned char)*(end - 1))) end--;
    
    size_t len = end - start;
    char *trimmed = malloc(len + 1);
    memcpy(trimmed, start, len);
    trimmed[len] = '\0';
    VSS_Value res = vss_value_new_string(trimmed);
    free(trimmed);
    return res;
}

static VSS_Value builtin_string_substring(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("substring expects string, start, and end index"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    int len = (int)strlen(s);
    int start = (int)args[1].as.number;
    int end = (int)args[2].as.number;
    if (start < 0) start = 0;
    if (end > len) end = len;
    if (start > end) start = end;
    
    int sublen = end - start;
    char *sub = malloc(sublen + 1);
    memcpy(sub, s + start, sublen);
    sub[sublen] = '\0';
    VSS_Value res = vss_value_new_string(sub);
    free(sub);
    return res;
}

static VSS_Value builtin_string_find(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("find expects string and search-sub"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    const char *sub = args[1].as.string->chars;
    const char *found = strstr(s, sub);
    if (!found) return vss_value_new_number(-1);
    return vss_value_new_number(found - s);
}

static VSS_Value builtin_string_replace(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("replace expects string, old, and new substring"); return vss_value_new_empty();
    }
    const char *orig = args[0].as.string->chars;
    const char *rep = args[1].as.string->chars;
    const char *with = args[2].as.string->chars;
    
    size_t rep_len = strlen(rep);
    size_t with_len = strlen(with);
    if (rep_len == 0) return vss_value_new_string(orig);

    size_t count = 0;
    const char *tmp = orig;
    while ((tmp = strstr(tmp, rep))) {
        count++;
        tmp += rep_len;
    }
    
    size_t new_len = strlen(orig) + (with_len - rep_len) * count;
    char *result = malloc(new_len + 1);
    char *dst = result;
    const char *src = orig;
    while ((tmp = strstr(src, rep))) {
        size_t skip = tmp - src;
        memcpy(dst, src, skip);
        dst += skip;
        memcpy(dst, with, with_len);
        dst += with_len;
        src = tmp + rep_len;
    }
    strcpy(dst, src);
    VSS_Value res = vss_value_new_string(result);
    free(result);
    return res;
}

static VSS_Value builtin_string_split(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("split expects string and delimiter"); return vss_value_new_empty();
    }
    const char *orig = args[0].as.string->chars;
    const char *sep = args[1].as.string->chars;
    VSS_Value list = vss_value_new_list();
    VSS_ValList *l = list.as.list;
    
    size_t sep_len = strlen(sep);
    if (sep_len == 0) {
        // split into chars
        for (int i = 0; orig[i]; i++) {
            char ch[2] = {orig[i], '\0'};
            VSS_Value str_val = vss_value_new_string(ch);
            if (l->count >= l->capacity) {
                l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
                l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
            }
            l->items[l->count++] = str_val;
            vss_value_retain(str_val);
            vss_value_release(str_val);
        }
        return list;
    }

    const char *src = orig;
    const char *tmp;
    while ((tmp = strstr(src, sep))) {
        size_t part_len = tmp - src;
        char *part = malloc(part_len + 1);
        memcpy(part, src, part_len);
        part[part_len] = '\0';
        
        VSS_Value str_val = vss_value_new_string(part);
        free(part);
        if (l->count >= l->capacity) {
            l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
            l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
        }
        l->items[l->count++] = str_val;
        vss_value_retain(str_val);
        vss_value_release(str_val);
        src = tmp + sep_len;
    }
    VSS_Value str_val = vss_value_new_string(src);
    if (l->count >= l->capacity) {
        l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
        l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
    }
    l->items[l->count++] = str_val;
    vss_value_retain(str_val);
    vss_value_release(str_val);
    
    return list;
}

static void append_str(char **buf, size_t *len, size_t *cap, const char *s) {
    size_t slen = strlen(s);
    while (*len + slen >= *cap) {
        *cap = *cap == 0 ? 64 : *cap * 2;
        *buf = realloc(*buf, *cap);
    }
    strcpy(*buf + *len, s);
    *len += slen;
}

static VSS_Value builtin_string_join(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("join expects list and separator string"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    const char *sep = args[1].as.string->chars;
    
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    for (size_t i = 0; i < l->count; i++) {
        if (i > 0) append_str(&buf, &len, &cap, sep);
        char *item_str = vss_value_to_string(l->items[i]);
        append_str(&buf, &len, &cap, item_str);
        free(item_str);
    }
    VSS_Value res = vss_value_new_string(buf ? buf : "");
    if (buf) free(buf);
    return res;
}

// JSON Builtins
static VSS_Value builtin_json_read(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("json.read expects file path string"); return vss_value_new_empty();
    }
    VSS_Value content = builtin_read(1, args, out_error, out_error_msg);
    if (*out_error) return vss_value_new_empty();
    
    VSS_Value val = vss_json_parse(content.as.string->chars, out_error, out_error_msg);
    vss_value_release(content);
    return val;
}

static VSS_Value builtin_json_write(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("json.write expects file path and value"); return vss_value_new_empty();
    }
    char *serialized = vss_json_serialize(args[1]);
    VSS_Value write_args[2] = { vss_value_new_string(serialized), args[0] };
    free(serialized);
    VSS_Value res = builtin_write(2, write_args, out_error, out_error_msg);
    vss_value_release(write_args[0]);
    return res;
}

static VSS_Value builtin_json_parse(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("json.parse expects string"); return vss_value_new_empty();
    }
    return vss_json_parse(args[0].as.string->chars, out_error, out_error_msg);
}

static VSS_Value builtin_json_stringify(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1) {
        *out_error = true; *out_error_msg = safe_strdup("json.stringify expects value"); return vss_value_new_empty();
    }
    char *serialized = vss_json_serialize(args[0]);
    VSS_Value res = vss_value_new_string(serialized);
    free(serialized);
    return res;
}

// HTTP Subprocess curl Builtin
static VSS_Value builtin_http_request(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    (void)arg_count; (void)args;
    *out_error = true; *out_error_msg = safe_strdup("HTTP requests are unavailable in explorer/WebAssembly mode");
    return vss_value_new_empty();
#else
    // args: [method, url, headers_map, body]
    if (arg_count != 4 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING ||
        args[2].type != VSS_VAL_MAP || args[3].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("http_request expects method, url, headers, and body"); return vss_value_new_empty();
    }
    
    const char *method = args[0].as.string->chars;
    const char *url = args[1].as.string->chars;
    VSS_ValMap *headers = args[2].as.map;
    const char *body = args[3].as.string->chars;
    
    // Write body to a temporary file
    FILE *f_body = fopen("vss_temp_req_body.txt", "wb");
    if (f_body) {
        fwrite(body, 1, strlen(body), f_body);
        fclose(f_body);
    }
    
    // Construct command
    char cmd[4096];
    sprintf(cmd, "curl -s -i -X %s --data-binary @vss_temp_req_body.txt ", method);
    
    // Append headers
    for (size_t i = 0; i < headers->count; i++) {
        char *val_str = vss_value_to_string(headers->entries[i].value);
        char header_flag[512];
        snprintf(header_flag, sizeof(header_flag), "-H \"%s: %s\" ", headers->entries[i].key, val_str);
        strcat(cmd, header_flag);
        free(val_str);
    }
    
    // output body and header files
    strcat(cmd, "-o vss_temp_res_body.txt -D vss_temp_res_headers.txt ");
    // Append URL
    strcat(cmd, "\"");
    strcat(cmd, url);
    strcat(cmd, "\"");
    
    vss_execute_cmd(cmd);
    
    remove("vss_temp_req_body.txt");
    
    // Read status code and headers
    int status_code = 500;
    VSS_Value headers_map = vss_value_new_map();
    FILE *f_h = fopen("vss_temp_res_headers.txt", "r");
    if (f_h) {
        char line[512];
        if (fgets(line, sizeof(line), f_h)) {
            // Read HTTP/1.1 200 OK
            sscanf(line, "%*s %d", &status_code);
        }
        while (fgets(line, sizeof(line), f_h)) {
            char *colon = strchr(line, ':');
            if (colon) {
                *colon = '\0';
                char *val = colon + 1;
                while (*val && isspace((unsigned char)*val)) val++;
                int v_len = strlen(val);
                while (v_len > 0 && isspace((unsigned char)val[v_len-1])) {
                    val[v_len-1] = '\0';
                    v_len--;
                }
                
                VSS_Value v_val = vss_value_new_string(val);
                VSS_ValMap *m = headers_map.as.map;
                m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                m->entries[m->count].key = safe_strdup(line);
                m->entries[m->count].value = v_val;
                vss_value_retain(v_val);
                m->count++;
                vss_value_release(v_val);
            }
        }
        fclose(f_h);
    }
    remove("vss_temp_res_headers.txt");
    
    // Read body
    char *res_body_str = "";
    FILE *f_b = fopen("vss_temp_res_body.txt", "rb");
    if (f_b) {
        fseek(f_b, 0, SEEK_END);
        long sz = ftell(f_b);
        rewind(f_b);
        char *buf = malloc(sz + 1);
        size_t rb = fread(buf, 1, sz, f_b);
        buf[rb] = '\0';
        fclose(f_b);
        res_body_str = buf;
    }
    remove("vss_temp_res_body.txt");
    
    VSS_Value response = vss_value_new_map();
    VSS_ValMap *resp_m = response.as.map;
    
    VSS_Value status_val = vss_value_new_number(status_code);
    VSS_Value body_val = vss_value_new_string(res_body_str);
    if (strlen(res_body_str) > 0) free(res_body_str);
    
    resp_m->entries = realloc(resp_m->entries, sizeof(VSS_ValMapEntry) * 3);
    resp_m->entries[0].key = safe_strdup("status");
    resp_m->entries[0].value = status_val;
    vss_value_retain(status_val);
    resp_m->entries[1].key = safe_strdup("body");
    resp_m->entries[1].value = body_val;
    vss_value_retain(body_val);
    resp_m->entries[2].key = safe_strdup("headers");
    resp_m->entries[2].value = headers_map;
    vss_value_retain(headers_map);
    resp_m->count = 3;
    
    vss_value_release(status_val);
    vss_value_release(body_val);
    vss_value_release(headers_map);
    
    return response;
#endif
}

// Database SQLite dynamic loader Builtins
static VSS_Value builtin_db_open(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("database.open expects file path string"); return vss_value_new_empty();
    }
    load_sqlite();
    VssDatabase *db = malloc(sizeof(VssDatabase));
    db->filepath = safe_strdup(args[0].as.string->chars);
    db->real_db = NULL;
    db->is_mock = !sqlite_loaded;
    
    if (!db->is_mock) {
        int rc = p_sqlite3_open(db->filepath, &db->real_db);
        if (rc != 0) {
            *out_error = true;
            *out_error_msg = safe_strdup("Could not open real SQLite database");
            free(db->filepath);
            free(db);
            return vss_value_new_empty();
        }
    }
    
    double token = vss_db_register(db);
    if (token == 0.0) {
        if (!db->is_mock && db->real_db && p_sqlite3_close) p_sqlite3_close(db->real_db);
        free(db->filepath);
        free(db);
        *out_error = true; *out_error_msg = safe_strdup("Maximum open databases exceeded");
        return vss_value_new_empty();
    }
    VSS_Value db_val = vss_value_new_list();
    VSS_ValList *l = db_val.as.list;
    l->items = malloc(sizeof(VSS_Value) * 3);
    l->items[0] = vss_value_new_bool(db->is_mock);
    l->items[1] = vss_value_new_string(db->filepath);
    l->items[2] = vss_value_new_number(token);
    l->count = 3;
    l->capacity = 3;
    return db_val;
}

static VSS_Value builtin_db_execute(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("__db_execute expects db_handle and sql"); return vss_value_new_empty();
    }
    VssDatabase *db = vss_db_lookup(args[0], NULL, out_error, out_error_msg);
    if (!db) return vss_value_new_empty();
    const char *sql = args[1].as.string->chars;
    
    if (db->is_mock) {
        return mock_db_execute(db, sql, out_error_msg);
    } else {
        char *errmsg = NULL;
        int rc = p_sqlite3_exec(db->real_db, sql, NULL, NULL, &errmsg);
        if (rc != 0) {
            *out_error = true;
            *out_error_msg = safe_strdup(errmsg ? errmsg : "SQLite exec failed");
            return vss_value_new_empty();
        }
        return vss_value_new_bool(true);
    }
}

static VSS_Value builtin_db_query(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("__db_query expects db_handle and sql"); return vss_value_new_empty();
    }
    VssDatabase *db = vss_db_lookup(args[0], NULL, out_error, out_error_msg);
    if (!db) return vss_value_new_empty();
    const char *sql = args[1].as.string->chars;
    
    if (db->is_mock) {
        return mock_db_query(db, sql, out_error_msg);
    } else {
        sqlite3_stmt *stmt = NULL;
        int rc = p_sqlite3_prepare_v2(db->real_db, sql, -1, &stmt, NULL);
        if (rc != 0) {
            *out_error = true;
            *out_error_msg = safe_strdup("SQLite query preparation failed");
            return vss_value_new_empty();
        }
        
        VSS_Value list = vss_value_new_list();
        VSS_ValList *dest = list.as.list;
        
        int col_count = p_sqlite3_column_count(stmt);
        while (p_sqlite3_step(stmt) == 100) { // SQLITE_ROW
            VSS_Value row = vss_value_new_map();
            VSS_ValMap *m = row.as.map;
            for (int i = 0; i < col_count; i++) {
                const char *name = p_sqlite3_column_name(stmt, i);
                const char *text = (const char*)p_sqlite3_column_text(stmt, i);
                
                VSS_Value text_val = vss_value_new_string(text ? text : "");
                m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
                m->entries[m->count].key = safe_strdup(name);
                m->entries[m->count].value = text_val;
                vss_value_retain(text_val);
                m->count++;
                vss_value_release(text_val);
            }
            if (dest->count >= dest->capacity) {
                dest->capacity = dest->capacity == 0 ? 8 : dest->capacity * 2;
                dest->items = realloc(dest->items, sizeof(VSS_Value) * dest->capacity);
            }
            dest->items[dest->count++] = row;
            vss_value_retain(row);
            vss_value_release(row);
        }
        p_sqlite3_finalize(stmt);
        return list;
    }
}

/* Parameterized SQL helpers (SQLite3 + safe parameterized mock DB fallback) */
static bool bind_sqlite_params(sqlite3_stmt *stmt, VSS_ValList *params, char **out_error_msg) {
    if (p_sqlite3_bind_parameter_count) {
        int expected = p_sqlite3_bind_parameter_count(stmt);
        if ((size_t)expected != params->count) {
            *out_error_msg = safe_strdup("SQL parameter count mismatch");
            return false;
        }
    }
    for (size_t i = 0; i < params->count; i++) {
        int idx = (int)(i + 1);
        VSS_Value v = params->items[i];
        int rc = 0;
        if (v.type == VSS_VAL_STRING && p_sqlite3_bind_text) {
            rc = p_sqlite3_bind_text(stmt, idx, v.as.string->chars, (int)strlen(v.as.string->chars), (void(*)(void*))(-1));
        } else if (v.type == VSS_VAL_NUMBER && p_sqlite3_bind_double && p_sqlite3_bind_int64) {
            double d = v.as.number;
            if (isfinite(d) && d >= -9007199254740991.0 && d <= 9007199254740991.0 && d == (double)(int64_t)d) {
                rc = p_sqlite3_bind_int64(stmt, idx, (int64_t)d);
            } else {
                rc = p_sqlite3_bind_double(stmt, idx, d);
            }
        } else if (v.type == VSS_VAL_BOOL && p_sqlite3_bind_int64) {
            rc = p_sqlite3_bind_int64(stmt, idx, v.as.boolean ? 1 : 0);
        } else if (v.type == VSS_VAL_EMPTY && p_sqlite3_bind_null) {
            rc = p_sqlite3_bind_null(stmt, idx);
        } else {
            char *s = vss_value_to_string(v);
            rc = p_sqlite3_bind_text ? p_sqlite3_bind_text(stmt, idx, s, (int)strlen(s), (void(*)(void*))(-1)) : -1;
            free(s);
        }
        if (rc != 0) {
            *out_error_msg = safe_strdup("SQLite parameter binding failed");
            return false;
        }
    }
    return true;
}

static void mock_extract_ident(const char *src, char *out, size_t cap) {
    size_t i = 0;
    while (*src && (isspace((unsigned char)*src))) src++;
    while (*src && (isalnum((unsigned char)*src) || *src == '_') && i + 1 < cap) {
        out[i++] = *src++;
    }
    out[i] = '\0';
}

static VSS_Value mock_load_state(VssDatabase *db) {
    FILE *f = fopen(db->filepath, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        rewind(f);
        if (sz >= 0 && sz <= 67108864L) {
            char *buf = malloc((size_t)sz + 1);
            if (buf) {
                size_t rb = fread(buf, 1, (size_t)sz, f);
                buf[rb] = '\0';
                bool parse_err = false;
                char *parse_err_msg = NULL;
                VSS_Value st = vss_json_parse(buf, &parse_err, &parse_err_msg);
                free(buf);
                if (parse_err_msg) free(parse_err_msg);
                if (!parse_err && st.type == VSS_VAL_MAP) {
                    fclose(f);
                    return st;
                }
                vss_value_release(st);
            }
        }
        fclose(f);
    }
    VSS_Value st = vss_value_new_map();
    VSS_Value tables = vss_value_new_map();
    VSS_ValMap *m = st.as.map;
    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry));
    m->entries[0].key = safe_strdup("tables");
    m->entries[0].value = tables;
    vss_value_retain(tables);
    m->count = 1;
    vss_value_release(tables);
    return st;
}

static void mock_save_state(VssDatabase *db, VSS_Value db_state) {
    char *serialized = vss_json_serialize(db_state);
    FILE *f = fopen(db->filepath, "wb");
    if (f) {
        fwrite(serialized, 1, strlen(serialized), f);
        fclose(f);
    }
    free(serialized);
}

static VSS_ValMap *mock_get_tables_map(VSS_Value db_state) {
    VSS_ValMap *m = db_state.as.map;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, "tables") == 0 && m->entries[i].value.type == VSS_VAL_MAP) {
            return m->entries[i].value.as.map;
        }
    }
    return NULL;
}

static VSS_ValList *mock_find_table(VSS_ValMap *tables_map, const char *tablename) {
    if (!tables_map) return NULL;
    for (size_t i = 0; i < tables_map->count; i++) {
        if (strcmp(tables_map->entries[i].key, tablename) == 0 && tables_map->entries[i].value.type == VSS_VAL_LIST) {
            return tables_map->entries[i].value.as.list;
        }
    }
    return NULL;
}

static void mock_map_set(VSS_ValMap *m, const char *key, VSS_Value val) {
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            vss_value_release(m->entries[i].value);
            m->entries[i].value = val;
            vss_value_retain(val);
            return;
        }
    }
    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
    m->entries[m->count].key = safe_strdup(key);
    m->entries[m->count].value = val;
    vss_value_retain(val);
    m->count++;
}

static bool mock_row_matches(VSS_ValMap *row, const char *col, VSS_Value param) {
    for (size_t i = 0; i < row->count; i++) {
        if (strcmp(row->entries[i].key, col) == 0) {
            char *a = vss_value_to_string(row->entries[i].value);
            char *b = vss_value_to_string(param);
            bool eq = (strcmp(a, b) == 0);
            free(a);
            free(b);
            return eq;
        }
    }
    return false;
}

static VSS_Value mock_db_execute_params(VssDatabase *db, const char *sql, VSS_ValList *params, bool *out_error, char **out_error_msg) {
    char sql_lower[1024];
    strncpy(sql_lower, sql, sizeof(sql_lower) - 1);
    sql_lower[sizeof(sql_lower) - 1] = '\0';
    for (int i = 0; sql_lower[i]; i++) sql_lower[i] = (char)tolower((unsigned char)sql_lower[i]);

    VSS_Value db_state = mock_load_state(db);
    VSS_ValMap *tables_map = mock_get_tables_map(db_state);

    if (strstr(sql_lower, "insert into")) {
        const char *into_p = strstr(sql_lower, "into");
        char tablename[128] = {0};
        mock_extract_ident(sql + (into_p - sql_lower) + 4, tablename, sizeof(tablename));
        VSS_ValList *table_rows = mock_find_table(tables_map, tablename);
        if (!table_rows) {
            vss_value_release(db_state);
            *out_error = true; *out_error_msg = safe_strdup("Table not found");
            return vss_value_new_empty();
        }
        const char *lparen = strchr(sql + (into_p - sql_lower) + 4, '(');
        const char *rparen = lparen ? strchr(lparen + 1, ')') : NULL;
        if (!lparen || !rparen) {
            vss_value_release(db_state);
            *out_error = true; *out_error_msg = safe_strdup("Malformed INSERT");
            return vss_value_new_empty();
        }
        VSS_Value row = vss_value_new_map();
        const char *cur = lparen + 1;
        size_t pidx = 0;
        while (cur < rparen && pidx < params->count) {
            while (cur < rparen && (isspace((unsigned char)*cur) || *cur == ',')) cur++;
            char col[128] = {0};
            size_t ci = 0;
            while (cur < rparen && (isalnum((unsigned char)*cur) || *cur == '_') && ci + 1 < sizeof(col)) {
                col[ci++] = *cur++;
            }
            if (ci > 0) {
                char *vstr = vss_value_to_string(params->items[pidx]);
                VSS_Value sv = vss_value_new_string(vstr);
                free(vstr);
                mock_map_set(row.as.map, col, sv);
                vss_value_release(sv);
                pidx++;
            } else {
                cur++;
            }
        }
        if (table_rows->count >= table_rows->capacity) {
            table_rows->capacity = table_rows->capacity == 0 ? 8 : table_rows->capacity * 2;
            table_rows->items = realloc(table_rows->items, sizeof(VSS_Value) * table_rows->capacity);
        }
        table_rows->items[table_rows->count++] = row;
        vss_value_retain(row);
        vss_value_release(row);
    } else if (strstr(sql_lower, "update ") && strstr(sql_lower, " set ") && strstr(sql_lower, " where ")) {
        const char *upd_p = strstr(sql_lower, "update ") + 7;
        const char *set_p = strstr(sql_lower, " set ");
        const char *whr_p = strstr(sql_lower, " where ");
        char tablename[128] = {0};
        mock_extract_ident(sql + (upd_p - sql_lower), tablename, sizeof(tablename));
        VSS_ValList *table_rows = mock_find_table(tables_map, tablename);
        char set_col[128] = {0}, whr_col1[128] = {0}, whr_col2[128] = {0};
        mock_extract_ident(sql + (set_p - sql_lower) + 5, set_col, sizeof(set_col));
        mock_extract_ident(sql + (whr_p - sql_lower) + 7, whr_col1, sizeof(whr_col1));
        const char *and_p = strstr(whr_p + 7, " and ");
        if (and_p) mock_extract_ident(sql + (and_p - sql_lower) + 5, whr_col2, sizeof(whr_col2));
        size_t need = whr_col2[0] ? 3 : 2;
        if (table_rows && params->count >= need && set_col[0] && whr_col1[0]) {
            char *new_s = vss_value_to_string(params->items[0]);
            VSS_Value new_v = vss_value_new_string(new_s);
            free(new_s);
            for (size_t i = 0; i < table_rows->count; i++) {
                VSS_ValMap *rm = table_rows->items[i].as.map;
                bool ok = mock_row_matches(rm, whr_col1, params->items[1]);
                if (ok && whr_col2[0]) ok = mock_row_matches(rm, whr_col2, params->items[2]);
                if (ok) {
                    mock_map_set(rm, set_col, new_v);
                }
            }
            vss_value_release(new_v);
        }
    } else if (strstr(sql_lower, "delete from ") && strstr(sql_lower, " where ")) {
        const char *from_p = strstr(sql_lower, "from ") + 5;
        const char *whr_p = strstr(sql_lower, " where ");
        char tablename[128] = {0}, whr_col[128] = {0};
        mock_extract_ident(sql + (from_p - sql_lower), tablename, sizeof(tablename));
        mock_extract_ident(sql + (whr_p - sql_lower) + 7, whr_col, sizeof(whr_col));
        VSS_ValList *table_rows = mock_find_table(tables_map, tablename);
        if (table_rows && params->count >= 1 && whr_col[0]) {
            size_t write_idx = 0;
            for (size_t i = 0; i < table_rows->count; i++) {
                if (mock_row_matches(table_rows->items[i].as.map, whr_col, params->items[0])) {
                    vss_value_release(table_rows->items[i]);
                } else {
                    table_rows->items[write_idx++] = table_rows->items[i];
                }
            }
            table_rows->count = write_idx;
        }
    }

    mock_save_state(db, db_state);
    vss_value_release(db_state);
    return vss_value_new_bool(true);
}

static VSS_Value mock_db_query_params(VssDatabase *db, const char *sql, VSS_ValList *params) {
    char sql_lower[1024];
    strncpy(sql_lower, sql, sizeof(sql_lower) - 1);
    sql_lower[sizeof(sql_lower) - 1] = '\0';
    for (int i = 0; sql_lower[i]; i++) sql_lower[i] = (char)tolower((unsigned char)sql_lower[i]);

    const char *from_p = strstr(sql_lower, "from ");
    if (!from_p) return vss_value_new_list();
    char tablename[128] = {0};
    mock_extract_ident(sql + (from_p - sql_lower) + 5, tablename, sizeof(tablename));

    VSS_Value db_state = mock_load_state(db);
    VSS_ValMap *tables_map = mock_get_tables_map(db_state);
    VSS_ValList *table_rows = mock_find_table(tables_map, tablename);
    VSS_Value result_list = vss_value_new_list();
    if (!table_rows) {
        vss_value_release(db_state);
        return result_list;
    }

    const char *whr_p = strstr(sql_lower, " where ");
    char wcol1[128] = {0}, wcol2[128] = {0};
    if (whr_p) {
        mock_extract_ident(sql + (whr_p - sql_lower) + 7, wcol1, sizeof(wcol1));
        const char *and_p = strstr(whr_p + 7, " and ");
        if (and_p) mock_extract_ident(sql + (and_p - sql_lower) + 5, wcol2, sizeof(wcol2));
    }

    for (size_t i = 0; i < table_rows->count; i++) {
        VSS_ValMap *rm = table_rows->items[i].as.map;
        bool ok = true;
        if (wcol1[0] && params->count >= 1) ok = mock_row_matches(rm, wcol1, params->items[0]);
        if (ok && wcol2[0] && params->count >= 2) ok = mock_row_matches(rm, wcol2, params->items[1]);
        if (ok) {
            vss_val_list_append(result_list.as.list, table_rows->items[i]);
            vss_value_retain(table_rows->items[i]);
        }
    }
    vss_value_release(db_state);
    return result_list;
}

static VSS_Value builtin_db_execute_params(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_LIST) {
        *out_error = true; *out_error_msg = safe_strdup("__db_execute_params expects db_handle, sql, and params list");
        return vss_value_new_empty();
    }
    VssDatabase *db = vss_db_lookup(args[0], NULL, out_error, out_error_msg);
    if (!db) return vss_value_new_empty();
    const char *sql = args[1].as.string->chars;
    VSS_ValList *params = args[2].as.list;

    if (db->is_mock) {
        return mock_db_execute_params(db, sql, params, out_error, out_error_msg);
    }
    sqlite3_stmt *stmt = NULL;
    int rc = p_sqlite3_prepare_v2(db->real_db, sql, -1, &stmt, NULL);
    if (rc != 0) {
        *out_error = true; *out_error_msg = safe_strdup("SQLite prepare failed");
        return vss_value_new_empty();
    }
    if (!bind_sqlite_params(stmt, params, out_error_msg)) {
        p_sqlite3_finalize(stmt);
        *out_error = true;
        return vss_value_new_empty();
    }
    rc = p_sqlite3_step(stmt);
    p_sqlite3_finalize(stmt);
    if (rc != 101 && rc != 100) {
        *out_error = true; *out_error_msg = safe_strdup("SQLite parameterized execute failed");
        return vss_value_new_empty();
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_db_query_params(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_LIST) {
        *out_error = true; *out_error_msg = safe_strdup("__db_query_params expects db_handle, sql, and params list");
        return vss_value_new_empty();
    }
    VssDatabase *db = vss_db_lookup(args[0], NULL, out_error, out_error_msg);
    if (!db) return vss_value_new_empty();
    const char *sql = args[1].as.string->chars;
    VSS_ValList *params = args[2].as.list;

    if (db->is_mock) {
        return mock_db_query_params(db, sql, params);
    }
    sqlite3_stmt *stmt = NULL;
    int rc = p_sqlite3_prepare_v2(db->real_db, sql, -1, &stmt, NULL);
    if (rc != 0) {
        *out_error = true; *out_error_msg = safe_strdup("SQLite query preparation failed");
        return vss_value_new_empty();
    }
    if (!bind_sqlite_params(stmt, params, out_error_msg)) {
        p_sqlite3_finalize(stmt);
        *out_error = true;
        return vss_value_new_empty();
    }
    VSS_Value list = vss_value_new_list();
    VSS_ValList *dest = list.as.list;
    int col_count = p_sqlite3_column_count(stmt);
    while (p_sqlite3_step(stmt) == 100) {
        VSS_Value row = vss_value_new_map();
        VSS_ValMap *m = row.as.map;
        for (int i = 0; i < col_count; i++) {
            const char *name = p_sqlite3_column_name(stmt, i);
            const char *text = (const char*)p_sqlite3_column_text(stmt, i);
            VSS_Value text_val = vss_value_new_string(text ? text : "");
            m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
            m->entries[m->count].key = safe_strdup(name);
            m->entries[m->count].value = text_val;
            vss_value_retain(text_val);
            m->count++;
            vss_value_release(text_val);
        }
        vss_val_list_append(dest, row);
        vss_value_retain(row);
        vss_value_release(row);
    }
    p_sqlite3_finalize(stmt);
    return list;
}

static VSS_Value builtin_db_close(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST || args[0].as.list->count < 3) {
        *out_error = true; *out_error_msg = safe_strdup("__db_close expects db_handle"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    if (l->items[2].type == VSS_VAL_NUMBER && l->items[2].as.number == 0.0) {
        return vss_value_new_bool(false);
    }
    int slot = -1;
    bool tmp_err = false;
    char *tmp_msg = NULL;
    VssDatabase *db = vss_db_lookup(args[0], &slot, &tmp_err, &tmp_msg);
    if (tmp_msg) free(tmp_msg);
    if (!db || slot < 0) return vss_value_new_bool(false);
    g_db_table[slot] = NULL;
    if (!db->is_mock && db->real_db && p_sqlite3_close) {
        p_sqlite3_close(db->real_db);
        db->real_db = NULL;
    }
    free(db->filepath);
    free(db);
    l->items[2] = vss_value_new_number(0);
    return vss_value_new_bool(true);
}

// Time Builtins
static VSS_Value builtin_time_now(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)args; (void)arg_count; (void)out_error; (void)out_error_msg;
    return vss_value_new_number((double)time(NULL));
}

static VSS_Value builtin_time_ms(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)args; (void)arg_count; (void)out_error; (void)out_error_msg;
    return vss_value_new_number(vss_time_ms());
}

static VSS_Value builtin_time_sleep(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *out_error = true; *out_error_msg = safe_strdup("sleep expects seconds number"); return vss_value_new_empty();
    }
    double sec = args[0].as.number;
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    (void)sec;
#elif defined(_WIN32)
    Sleep((DWORD)(sec * 1000.0));
#else
    usleep((unsigned int)(sec * 1000000.0));
#endif
    return vss_value_new_empty();
}

static VSS_Value builtin_time_format(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("time.format expects timestamp and format string"); return vss_value_new_empty();
    }
    time_t ts = (time_t)args[0].as.number;
    const char *fmt = args[1].as.string->chars;
    struct tm *tm_info = localtime(&ts);
    char buf[128];
    strftime(buf, sizeof(buf), fmt, tm_info);
    return vss_value_new_string(buf);
}

// Random Builtins
static VSS_Value builtin_random_number(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)args; (void)arg_count; (void)out_error; (void)out_error_msg;
    static bool seeded = false;
    if (!seeded) { srand((unsigned int)time(NULL)); seeded = true; }
    double r = (double)rand() / (double)RAND_MAX;
    return vss_value_new_number(r);
}

// System Builtins
static int global_argc = 0;
static char **global_argv = NULL;

void vss_set_args(int argc, char **argv) {
    global_argc = argc;
    global_argv = argv;
}

static VSS_Value builtin_system_args(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)args; (void)arg_count; (void)out_error; (void)out_error_msg;
    VSS_Value list = vss_value_new_list();
    VSS_ValList *l = list.as.list;
    l->items = malloc(sizeof(VSS_Value) * global_argc);
    l->count = global_argc;
    l->capacity = global_argc;
    for (int i = 0; i < global_argc; i++) {
        l->items[i] = vss_value_new_string(global_argv[i]);
    }
    return list;
}

static VSS_Value builtin_system_env(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("env expects environment variable name string"); return vss_value_new_empty();
    }
    const char *val = getenv(args[0].as.string->chars);
    return vss_value_new_string(val ? val : "");
}

static VSS_Value builtin_system_exit(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)out_error;
    (void)out_error_msg;
    int code = 0;
    if (arg_count == 1 && args[0].type == VSS_VAL_NUMBER) {
        code = (int)args[0].as.number;
    }
    if (vss_explorer_is_active()) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Program called system.exit(%d)", code);
        vss_explorer_vm_abort(VSS_STAGE_VM_ERROR, 0, 0, msg);
        return vss_value_new_empty();
    }
    exit(code);
    return vss_value_new_empty();
}

static VSS_Value builtin_system_platform(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)args; (void)arg_count; (void)out_error; (void)out_error_msg;
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    return vss_value_new_string("web");
#elif defined(_WIN32)
    return vss_value_new_string("windows");
#elif __APPLE__
    return vss_value_new_string("macos");
#else
    return vss_value_new_string("linux");
#endif
}

static VSS_Value builtin_system_run(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("system.run expects shell command string"); return vss_value_new_empty();
    }
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    *out_error = true; *out_error_msg = safe_strdup("system.run is unavailable in explorer/WebAssembly mode");
    return vss_value_new_empty();
#else
    // Runs shell command, capture stdout in a string and return it
    const char *cmd = args[0].as.string->chars;
    FILE *pf = popen(cmd, "r");
    if (!pf) {
        *out_error = true; *out_error_msg = safe_strdup("Failed to run shell command"); return vss_value_new_empty();
    }
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    char line[512];
    while (fgets(line, sizeof(line), pf)) {
        append_str(&buf, &len, &cap, line);
    }
    pclose(pf);
    VSS_Value res = vss_value_new_string(buf ? buf : "");
    if (buf) free(buf);
    return res;
#endif
}

// Crypto Builtins
static VSS_Value builtin_crypto_md5(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("md5 expects text string"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t digest[16];
    md5((const uint8_t*)text, strlen(text), digest);
    
    char hex[33];
    for (int i = 0; i < 16; i++) {
        sprintf(hex + i*2, "%02x", digest[i]);
    }
    return vss_value_new_string(hex);
}

static VSS_Value builtin_crypto_sha256(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("sha256 expects text string"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t digest[32];
    sha256((const uint8_t*)text, strlen(text), digest);
    
    char hex[65];
    for (int i = 0; i < 32; i++) {
        sprintf(hex + i*2, "%02x", digest[i]);
    }
    return vss_value_new_string(hex);
}

// Network Builtins
static VSS_Value builtin_network_resolve(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("resolve expects hostname string"); return vss_value_new_empty();
    }
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    (void)args;
    return vss_value_new_string("");
#else
    const char *host = args[0].as.string->chars;
    struct addrinfo hints, *infoptr;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    
    int result = getaddrinfo(host, NULL, &hints, &infoptr);
    if (result != 0) {
        return vss_value_new_string("");
    }
    
    char ip[64] = {0};
    getnameinfo(infoptr->ai_addr, infoptr->ai_addrlen, ip, sizeof(ip), NULL, 0, NI_NUMERICHOST);
    freeaddrinfo(infoptr);
    return vss_value_new_string(ip);
#endif
}

static VSS_Value builtin_network_ping(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *out_error = true; *out_error_msg = safe_strdup("ping expects host string"); return vss_value_new_empty();
    }
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    (void)args;
    return vss_value_new_bool(false);
#else
    // Runs shell ping command based on platform
    const char *host = args[0].as.string->chars;
    char cmd[512];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "ping -n 1 -w 1000 %s >nul 2>&1", host);
#else
    snprintf(cmd, sizeof(cmd), "ping -c 1 -W 1 %s >/dev/null 2>&1", host);
#endif
    int res = vss_execute_cmd(cmd);
    return vss_value_new_bool(res == 0);
#endif
}

// VSS Size built-in (generic list/map/string length helper)
static VSS_Value builtin_size(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count != 1) {
        *out_error = true; *out_error_msg = safe_strdup("size of expects exactly 1 argument"); return vss_value_new_empty();
    }
    VSS_Value val = args[0];
    if (val.type == VSS_VAL_LIST) {
        return vss_value_new_number((double)val.as.list->count);
    } else if (val.type == VSS_VAL_MAP) {
        return vss_value_new_number((double)val.as.map->count);
    } else if (val.type == VSS_VAL_STRING) {
        return vss_value_new_number((double)strlen(val.as.string->chars));
    } else if (val.type == VSS_VAL_BUFFER) {
        return vss_value_new_number((double)val.as.buffer->size);
    } else {
        *out_error = true; *out_error_msg = safe_strdup("size of expects a list, map, string, or buffer"); return vss_value_new_empty();
    }
}

extern VSS_THREAD_LOCAL VSS_VM *current_vm_instance;
extern VSS_THREAD_LOCAL VSS_VM *vss_resume_vm;
extern VSS_THREAD_LOCAL VSS_VM *vss_yield_target;

/* Generation-tagged opaque handle table for active coroutine/generator VMs */
typedef struct {
    VSS_VM *vm;
    uint32_t generation;
    bool active;
} VssGeneratorSlot;

static VSS_THREAD_LOCAL VssGeneratorSlot *g_gen_table = NULL;
static VSS_THREAD_LOCAL size_t g_gen_capacity = 0;

static double gen_register(VSS_VM *gen_vm) {
    size_t idx = (size_t)-1;
    for (size_t i = 0; i < g_gen_capacity; i++) {
        if (!g_gen_table[i].active) {
            idx = i;
            break;
        }
    }
    if (idx == (size_t)-1) {
        if (g_gen_capacity >= 0xFFFFFFU) {
            return 0.0;
        }
        size_t new_cap = (g_gen_capacity == 0) ? 16 : g_gen_capacity * 2;
        if (new_cap > 0xFFFFFFU) new_cap = 0xFFFFFFU;
        VssGeneratorSlot *grown = (VssGeneratorSlot *)realloc(g_gen_table, new_cap * sizeof(VssGeneratorSlot));
        if (!grown) return 0.0;
        for (size_t i = g_gen_capacity; i < new_cap; i++) {
            grown[i].vm = NULL;
            grown[i].generation = 1;
            grown[i].active = false;
        }
        g_gen_table = grown;
        idx = g_gen_capacity;
        g_gen_capacity = new_cap;
    }
    if (g_gen_table[idx].generation == 0 || g_gen_table[idx].generation > 0x0FFFFFFFU) {
        g_gen_table[idx].generation = 1;
    }
    g_gen_table[idx].vm = gen_vm;
    g_gen_table[idx].active = true;
    uint64_t tok = (((uint64_t)g_gen_table[idx].generation) << 24) | (uint64_t)(idx + 1);
    return (double)tok;
}

static VSS_VM *gen_lookup(double token_val, size_t *out_idx) {
    if (!isfinite(token_val) || token_val < 1.0 || token_val > 9007199254740991.0) {
        return NULL;
    }
    uint64_t tok = (uint64_t)token_val;
    if ((double)tok != token_val) {
        return NULL;
    }
    uint64_t raw_idx = tok & 0xFFFFFFULL;
    uint32_t gen = (uint32_t)(tok >> 24);
    if (raw_idx == 0 || gen == 0) {
        return NULL;
    }
    size_t idx = (size_t)(raw_idx - 1);
    if (idx >= g_gen_capacity || !g_gen_table[idx].active ||
        g_gen_table[idx].generation != gen || g_gen_table[idx].vm == NULL) {
        return NULL;
    }
    if (out_idx) *out_idx = idx;
    return g_gen_table[idx].vm;
}

static void gen_release_slot(size_t idx) {
    if (idx >= g_gen_capacity || !g_gen_table[idx].active) return;
    VSS_VM *vm = g_gen_table[idx].vm;
    g_gen_table[idx].vm = NULL;
    g_gen_table[idx].active = false;
    g_gen_table[idx].generation++;
    if (g_gen_table[idx].generation == 0 || g_gen_table[idx].generation > 0x0FFFFFFFU) {
        g_gen_table[idx].generation = 1;
    }
    if (vm) {
        vm->prev_vm_instance = current_vm_instance;
        vss_vm_free(vm);
        free(vm);
    }
}

static VSS_Value *gen_map_get(VSS_ValMap *m, const char *key) {
    if (!m) return NULL;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            return &m->entries[i].value;
        }
    }
    return NULL;
}

static void gen_map_set(VSS_ValMap *m, const char *key, VSS_Value val) {
    if (!m) return;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            vss_value_retain(val);
            vss_value_release(m->entries[i].value);
            m->entries[i].value = val;
            return;
        }
    }
    if (m->count >= m->capacity) {
        size_t new_cap = m->capacity == 0 ? 4 : m->capacity * 2;
        VSS_ValMapEntry *grown = (VSS_ValMapEntry *)realloc(m->entries, sizeof(VSS_ValMapEntry) * new_cap);
        if (!grown) return;
        m->entries = grown;
        m->capacity = new_cap;
    }
    m->entries[m->count].key = safe_strdup(key);
    vss_value_retain(val);
    m->entries[m->count].value = val;
    m->count++;
}

static bool gen_step_vm(VSS_VM *gen_vm, bool *out_yielded, VSS_Value *out_val, char **out_err_msg) {
    if (!gen_vm || gen_vm->frame_count == 0) {
        *out_yielded = false;
        *out_val = vss_value_new_empty();
        return true;
    }

    VSS_VM *prev_vm = current_vm_instance;
    VSS_VM *prev_yield = vss_yield_target;

    gen_vm->prev_vm_instance = prev_vm;
    gen_vm->yielded = false;
    free(gen_vm->last_error);
    gen_vm->last_error = NULL;
    vss_resume_vm = gen_vm;
    vss_yield_target = gen_vm;

    bool ok = vss_vm_run(NULL, NULL);

    current_vm_instance = prev_vm;
    vss_yield_target = prev_yield;

    if (!ok) {
        *out_yielded = false;
        *out_val = vss_value_new_empty();
        if (out_err_msg) {
            *out_err_msg = safe_strdup(gen_vm->last_error ? gen_vm->last_error : "Generator runtime error");
        }
        return false;
    }

    if (gen_vm->yielded) {
        gen_vm->yielded = false;
        *out_yielded = true;
        *out_val = (gen_vm->stack_top > gen_vm->stack) ? *(--gen_vm->stack_top) : vss_value_new_empty();
        return true;
    }

    *out_yielded = false;
    *out_val = (gen_vm->stack_top > gen_vm->stack) ? *(--gen_vm->stack_top) : vss_value_new_empty();
    return true;
}

bool vss_is_generator_instance(VSS_Value v) {
    return v.type == VSS_VAL_INSTANCE && v.as.instance != NULL &&
           v.as.instance->klass != NULL && v.as.instance->klass->name != NULL &&
           strcmp(v.as.instance->klass->name, "Generator") == 0;
}

bool vss_generator_step_instance(VSS_Value gen_instance, bool *out_has_value, VSS_Value *out_value, char **out_err_msg) {
    *out_has_value = false;
    *out_value = vss_value_new_empty();
    if (!vss_is_generator_instance(gen_instance)) {
        if (out_err_msg) *out_err_msg = safe_strdup("Expected a Generator instance.");
        return false;
    }

    VSS_ValMap *fields = gen_instance.as.instance->fields;
    VSS_Value *done_val = gen_map_get(fields, "_done");
    if (done_val && done_val->type == VSS_VAL_BOOL && done_val->as.boolean) {
        return true;
    }

    VSS_Value *state_val = gen_map_get(fields, "_state");
    size_t slot_idx = 0;
    VSS_VM *gen_vm = (state_val && state_val->type == VSS_VAL_NUMBER)
                     ? gen_lookup(state_val->as.number, &slot_idx)
                     : NULL;
    if (!gen_vm) {
        gen_map_set(fields, "_done", vss_value_new_bool(true));
        gen_map_set(fields, "_state", vss_value_new_number(0.0));
        return true;
    }

    bool yielded = false;
    VSS_Value step_val = vss_value_new_empty();
    if (!gen_step_vm(gen_vm, &yielded, &step_val, out_err_msg)) {
        gen_release_slot(slot_idx);
        gen_map_set(fields, "_done", vss_value_new_bool(true));
        gen_map_set(fields, "_state", vss_value_new_number(0.0));
        vss_value_release(step_val);
        return false;
    }

    if (yielded) {
        *out_has_value = true;
        *out_value = step_val;
        return true;
    }

    gen_release_slot(slot_idx);
    gen_map_set(fields, "_done", vss_value_new_bool(true));
    gen_map_set(fields, "_result", step_val);
    gen_map_set(fields, "_state", vss_value_new_number(0.0));
    vss_value_release(step_val);
    return true;
}

bool vss_generator_is_done_instance(VSS_Value gen_instance) {
    if (!vss_is_generator_instance(gen_instance)) return true;
    VSS_ValMap *fields = gen_instance.as.instance->fields;
    VSS_Value *done_val = gen_map_get(fields, "_done");
    if (done_val && done_val->type == VSS_VAL_BOOL && done_val->as.boolean) {
        return true;
    }
    VSS_Value *state_val = gen_map_get(fields, "_state");
    if (!state_val || state_val->type != VSS_VAL_NUMBER) return true;
    return gen_lookup(state_val->as.number, NULL) == NULL;
}

void vss_generator_close_instance(VSS_Value gen_instance) {
    if (!vss_is_generator_instance(gen_instance)) return;
    VSS_ValMap *fields = gen_instance.as.instance->fields;
    VSS_Value *state_val = gen_map_get(fields, "_state");
    size_t slot_idx = 0;
    if (state_val && state_val->type == VSS_VAL_NUMBER &&
        gen_lookup(state_val->as.number, &slot_idx) != NULL) {
        gen_release_slot(slot_idx);
    }
    gen_map_set(fields, "_done", vss_value_new_bool(true));
    gen_map_set(fields, "_state", vss_value_new_number(0.0));
}

void vss_generator_cleanup_thread(void) {
    if (!g_gen_table) return;
    for (size_t i = 0; i < g_gen_capacity; i++) {
        if (g_gen_table[i].active && g_gen_table[i].vm != NULL) {
            VSS_VM *vm = g_gen_table[i].vm;
            g_gen_table[i].vm = NULL;
            g_gen_table[i].active = false;
            vm->prev_vm_instance = current_vm_instance;
            vss_vm_free(vm);
            free(vm);
        }
    }
    free(g_gen_table);
    g_gen_table = NULL;
    g_gen_capacity = 0;
}

static VSS_Value builtin_generator_create(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_CLOSURE) {
        *out_error = true;
        *out_error_msg = safe_strdup("generator_create expects a closure.");
        return vss_value_new_empty();
    }

    VSS_ObjClosure *closure = args[0].as.closure;
    VSS_ObjFunction *fn = closure->function;
    size_t passed = arg_count - 1;

    if (passed < fn->min_param_count) {
        *out_error = true;
        *out_error_msg = safe_strdup("Too few arguments passed to generator.");
        return vss_value_new_empty();
    }
    if (!fn->has_gather && passed > fn->param_count) {
        *out_error = true;
        *out_error_msg = safe_strdup("Too many arguments passed to generator.");
        return vss_value_new_empty();
    }
    if (1 + fn->param_count >= VSS_STACK_MAX) {
        *out_error = true;
        *out_error_msg = safe_strdup("Generator argument stack overflow.");
        return vss_value_new_empty();
    }

    VSS_VM *calling_vm = current_vm_instance;
    VSS_VM *gen_vm = (VSS_VM *)malloc(sizeof(VSS_VM));
    if (!gen_vm) {
        *out_error = true;
        *out_error_msg = safe_strdup("Out of memory creating generator.");
        return vss_value_new_empty();
    }
    VSS_Env *globals = calling_vm ? calling_vm->globals : NULL;
    vss_vm_init(gen_vm, globals);
    gen_vm->prev_vm_instance = NULL;
    gen_vm->suppress_error_print = true;

    gen_vm->stack[0] = args[0];
    vss_value_retain(args[0]);
    gen_vm->stack_top = gen_vm->stack + 1;

    if (fn->has_gather) {
        size_t fixed_count = fn->param_count - 1;
        size_t copy_fixed = passed < fixed_count ? passed : fixed_count;
        for (size_t i = 0; i < copy_fixed; i++) {
            *gen_vm->stack_top = args[1 + i];
            vss_value_retain(args[1 + i]);
            gen_vm->stack_top++;
        }
        for (size_t i = copy_fixed; i < fixed_count; i++) {
            *gen_vm->stack_top++ = vss_value_new_empty();
        }
        VSS_Value gather_val = vss_value_new_list();
        for (size_t i = fixed_count; i < passed; i++) {
            VSS_Value gv = args[1 + i];
            vss_value_retain(gv);
            vss_val_list_append(gather_val.as.list, gv);
        }
        *gen_vm->stack_top++ = gather_val;
    } else {
        for (size_t i = 0; i < passed; i++) {
            *gen_vm->stack_top = args[1 + i];
            vss_value_retain(args[1 + i]);
            gen_vm->stack_top++;
        }
        for (size_t i = passed; i < fn->param_count; i++) {
            *gen_vm->stack_top++ = vss_value_new_empty();
        }
    }

    VSS_CallFrame *frame = &gen_vm->frames[gen_vm->frame_count++];
    frame->closure = closure;
    frame->ip = fn->chunk.code;
    frame->slots = gen_vm->stack;
    frame->prof_start_ms = 0.0;

    current_vm_instance = calling_vm;

    double handle = gen_register(gen_vm);
    if (handle == 0.0) {
        gen_vm->prev_vm_instance = calling_vm;
        vss_vm_free(gen_vm);
        free(gen_vm);
        *out_error = true;
        *out_error_msg = safe_strdup("Maximum active generator handles exceeded.");
        return vss_value_new_empty();
    }
    return vss_value_new_number(handle);
}

static VSS_Value builtin_generator_next(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count < 1) {
        *out_error = true;
        *out_error_msg = safe_strdup("generator_next expects a Generator or generator handle.");
        return vss_value_new_empty();
    }

    if (vss_is_generator_instance(args[0])) {
        VSS_ValMap *fields = args[0].as.instance->fields;
        VSS_Value *done_val = gen_map_get(fields, "_done");
        if (done_val && done_val->type == VSS_VAL_BOOL && done_val->as.boolean) {
            return vss_value_new_empty();
        }
        VSS_Value *state_val = gen_map_get(fields, "_state");
        size_t slot_idx = 0;
        VSS_VM *gen_vm = (state_val && state_val->type == VSS_VAL_NUMBER)
                         ? gen_lookup(state_val->as.number, &slot_idx)
                         : NULL;
        if (!gen_vm) {
            gen_map_set(fields, "_done", vss_value_new_bool(true));
            gen_map_set(fields, "_state", vss_value_new_number(0.0));
            return vss_value_new_empty();
        }
        bool yielded = false;
        VSS_Value ret_val = vss_value_new_empty();
        if (!gen_step_vm(gen_vm, &yielded, &ret_val, out_error_msg)) {
            gen_release_slot(slot_idx);
            gen_map_set(fields, "_done", vss_value_new_bool(true));
            gen_map_set(fields, "_state", vss_value_new_number(0.0));
            vss_value_release(ret_val);
            *out_error = true;
            return vss_value_new_empty();
        }
        if (!yielded) {
            gen_release_slot(slot_idx);
            gen_map_set(fields, "_done", vss_value_new_bool(true));
            gen_map_set(fields, "_result", ret_val);
            gen_map_set(fields, "_state", vss_value_new_number(0.0));
        }
        return ret_val;
    }

    if (args[0].type != VSS_VAL_NUMBER) {
        *out_error = true;
        *out_error_msg = safe_strdup("generator_next expects a Generator or generator handle.");
        return vss_value_new_empty();
    }

    size_t slot_idx = 0;
    VSS_VM *gen_vm = gen_lookup(args[0].as.number, &slot_idx);
    if (!gen_vm) {
        return vss_value_new_empty();
    }

    bool yielded = false;
    VSS_Value ret_val = vss_value_new_empty();
    if (!gen_step_vm(gen_vm, &yielded, &ret_val, out_error_msg)) {
        gen_release_slot(slot_idx);
        vss_value_release(ret_val);
        *out_error = true;
        return vss_value_new_empty();
    }
    if (!yielded) {
        gen_release_slot(slot_idx);
    }
    return ret_val;
}

static VSS_Value builtin_generator_is_done(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count < 1) {
        *out_error = true;
        *out_error_msg = safe_strdup("__generator_is_done expects a Generator or generator handle.");
        return vss_value_new_bool(true);
    }
    if (vss_is_generator_instance(args[0])) {
        return vss_value_new_bool(vss_generator_is_done_instance(args[0]));
    }
    if (args[0].type == VSS_VAL_NUMBER) {
        return vss_value_new_bool(gen_lookup(args[0].as.number, NULL) == NULL);
    }
    return vss_value_new_bool(true);
}

static VSS_Value builtin_generator_close(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count < 1) {
        *out_error = true;
        *out_error_msg = safe_strdup("__generator_close expects a Generator or generator handle.");
        return vss_value_new_empty();
    }
    if (vss_is_generator_instance(args[0])) {
        vss_generator_close_instance(args[0]);
    } else if (args[0].type == VSS_VAL_NUMBER) {
        size_t slot_idx = 0;
        if (gen_lookup(args[0].as.number, &slot_idx) != NULL) {
            gen_release_slot(slot_idx);
        }
    }
    return vss_value_new_empty();
}

static VSS_Value builtin_await(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count < 1) {
        *out_error = true;
        *out_error_msg = safe_strdup("await expects an argument.");
        return vss_value_new_empty();
    }
    VSS_Value target = args[0];
    if (!vss_is_generator_instance(target)) {
        vss_value_retain(target);
        return target;
    }

    VSS_ValMap *fields = target.as.instance->fields;
    VSS_Value *done_val = gen_map_get(fields, "_done");
    if (done_val && done_val->type == VSS_VAL_BOOL && done_val->as.boolean) {
        VSS_Value *res_val = gen_map_get(fields, "_result");
        if (res_val) {
            vss_value_retain(*res_val);
            return *res_val;
        }
        return vss_value_new_empty();
    }

    VSS_Value *state_val = gen_map_get(fields, "_state");
    size_t slot_idx = 0;
    VSS_VM *gen_vm = (state_val && state_val->type == VSS_VAL_NUMBER)
                     ? gen_lookup(state_val->as.number, &slot_idx)
                     : NULL;
    if (!gen_vm) {
        gen_map_set(fields, "_done", vss_value_new_bool(true));
        gen_map_set(fields, "_state", vss_value_new_number(0.0));
        VSS_Value *res_val = gen_map_get(fields, "_result");
        if (res_val) {
            vss_value_retain(*res_val);
            return *res_val;
        }
        return vss_value_new_empty();
    }

    for (;;) {
        bool yielded = false;
        VSS_Value step_val = vss_value_new_empty();
        if (!gen_step_vm(gen_vm, &yielded, &step_val, out_error_msg)) {
            gen_release_slot(slot_idx);
            gen_map_set(fields, "_done", vss_value_new_bool(true));
            gen_map_set(fields, "_state", vss_value_new_number(0.0));
            vss_value_release(step_val);
            *out_error = true;
            return vss_value_new_empty();
        }
        if (yielded) {
            vss_value_release(step_val);
            continue;
        }
        gen_release_slot(slot_idx);
        gen_map_set(fields, "_done", vss_value_new_bool(true));
        gen_map_set(fields, "_result", step_val);
        gen_map_set(fields, "_state", vss_value_new_number(0.0));
        return step_val;
    }
}

static VSS_Value builtin_async_gather(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_LIST) {
        *out_error = true;
        *out_error_msg = safe_strdup("async_gather expects a list of async tasks.");
        return vss_value_new_empty();
    }
    VSS_ValList *tasks = args[0].as.list;
    size_t n = tasks->count;
    VSS_Value res_list = vss_value_new_list();
    if (n == 0) return res_list;

    bool *done = (bool *)calloc(n, sizeof(bool));
    VSS_Value *results = (VSS_Value *)malloc(sizeof(VSS_Value) * n);
    if (!done || !results) {
        free(done);
        free(results);
        vss_value_release(res_list);
        *out_error = true;
        *out_error_msg = safe_strdup("Out of memory in async_gather.");
        return vss_value_new_empty();
    }
    for (size_t i = 0; i < n; i++) {
        results[i] = vss_value_new_empty();
    }

    size_t remaining = n;
    for (size_t i = 0; i < n; i++) {
        VSS_Value t = tasks->items[i];
        if (!vss_is_generator_instance(t)) {
            vss_value_retain(t);
            results[i] = t;
            done[i] = true;
            remaining--;
            continue;
        }
        VSS_Value *d = gen_map_get(t.as.instance->fields, "_done");
        if (d && d->type == VSS_VAL_BOOL && d->as.boolean) {
            VSS_Value *r = gen_map_get(t.as.instance->fields, "_result");
            if (r) {
                vss_value_retain(*r);
                results[i] = *r;
            }
            done[i] = true;
            remaining--;
        }
    }

    while (remaining > 0) {
        for (size_t i = 0; i < n; i++) {
            if (done[i]) continue;
            VSS_ValMap *fields = tasks->items[i].as.instance->fields;
            VSS_Value *state_val = gen_map_get(fields, "_state");
            size_t slot_idx = 0;
            VSS_VM *gen_vm = (state_val && state_val->type == VSS_VAL_NUMBER)
                             ? gen_lookup(state_val->as.number, &slot_idx)
                             : NULL;
            if (!gen_vm) {
                gen_map_set(fields, "_done", vss_value_new_bool(true));
                gen_map_set(fields, "_state", vss_value_new_number(0.0));
                done[i] = true;
                remaining--;
                continue;
            }

            bool yielded = false;
            VSS_Value step_val = vss_value_new_empty();
            if (!gen_step_vm(gen_vm, &yielded, &step_val, out_error_msg)) {
                gen_release_slot(slot_idx);
                gen_map_set(fields, "_done", vss_value_new_bool(true));
                gen_map_set(fields, "_state", vss_value_new_number(0.0));
                vss_value_release(step_val);
                for (size_t j = 0; j < n; j++) {
                    vss_value_release(results[j]);
                }
                free(done);
                free(results);
                vss_value_release(res_list);
                *out_error = true;
                return vss_value_new_empty();
            }

            if (yielded) {
                vss_value_release(step_val);
            } else {
                gen_release_slot(slot_idx);
                gen_map_set(fields, "_done", vss_value_new_bool(true));
                gen_map_set(fields, "_result", step_val);
                gen_map_set(fields, "_state", vss_value_new_number(0.0));
                results[i] = step_val;
                done[i] = true;
                remaining--;
            }
        }
    }

    for (size_t i = 0; i < n; i++) {
        vss_val_list_append(res_list.as.list, results[i]);
        vss_value_release(results[i]);
    }
    free(done);
    free(results);
    return res_list;
}


// ─────────────────────────────────────────────────────────────────────────────
// CONTIGUOUS MEMORY BUFFERS
// ─────────────────────────────────────────────────────────────────────────────
static VSS_Value builtin_buffer_alloc(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_alloc expects a size number.");
        return vss_value_new_empty();
    }
    size_t size = (size_t)args[0].as.number;
    return vss_value_new_buffer(size);
}

static VSS_Value builtin_buffer_from_string(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__buffer_from_string expects a string.");
        return vss_value_new_empty();
    }
    const char *str = args[0].as.string->chars;
    size_t len = strlen(str);
    return vss_value_new_buffer_from_data((const uint8_t*)str, len);
}

static VSS_Value builtin_buffer_to_string(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_BUFFER) {
        *err = true; *msg = safe_strdup("__buffer_to_string expects a buffer.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_to_string is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    char *str = malloc(buf->size + 1);
    if (!str) {
        *err = true; *msg = safe_strdup("Out of memory converting buffer to string.");
        return vss_value_new_empty();
    }
    if (buf->size > 0 && buf->data) {
        memcpy(str, buf->data, buf->size);
    }
    str[buf->size] = '\0';
    VSS_Value res = vss_value_new_string(str);
    free(str);
    return res;
}

static bool parse_buffer_offset(double raw, size_t width, size_t buf_size, size_t *out_offset,
                                bool *err, char **msg, const char *err_label) {
    if (!isfinite(raw) || raw < 0.0 || raw > 9007199254740991.0) {
        *err = true;
        *msg = safe_strdup(err_label);
        return false;
    }
    long long off_ll = (long long)raw;
    if (off_ll < 0 || (uint64_t)off_ll > (uint64_t)buf_size || width > buf_size - (size_t)off_ll) {
        *err = true;
        *msg = safe_strdup(err_label);
        return false;
    }
    *out_offset = (size_t)off_ll;
    return true;
}

static VSS_Value builtin_buffer_size(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_BUFFER) {
        *err = true; *msg = safe_strdup("__buffer_size expects a buffer.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)args[0].as.buffer->size);
}

static VSS_Value builtin_buffer_get_u8(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_get_u8 expects buffer and offset.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_get_u8 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t offset = 0;
    if (!parse_buffer_offset(args[1].as.number, 1, buf->size, &offset, err, msg, "Buffer offset out of bounds.")) {
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)buf->data[offset]);
}

static VSS_Value builtin_buffer_set_u8(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 3 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_set_u8 expects buffer, offset, and byte value.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_set_u8 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t offset = 0;
    if (!parse_buffer_offset(args[1].as.number, 1, buf->size, &offset, err, msg, "Buffer offset out of bounds.")) {
        return vss_value_new_empty();
    }
    buf->data[offset] = (uint8_t)((int)args[2].as.number & 0xFF);
    return vss_value_new_bool(true);
}

static VSS_Value builtin_buffer_get_u32(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_get_u32 expects buffer and offset.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_get_u32 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t offset = 0;
    if (!parse_buffer_offset(args[1].as.number, 4, buf->size, &offset, err, msg, "Buffer offset out of bounds for u32 read.")) {
        return vss_value_new_empty();
    }
    uint32_t val = 0;
    memcpy(&val, buf->data + offset, 4);
    return vss_value_new_number((double)val);
}

static VSS_Value builtin_buffer_set_u32(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 3 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_set_u32 expects buffer, offset, and u32 value.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_set_u32 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t offset = 0;
    if (!parse_buffer_offset(args[1].as.number, 4, buf->size, &offset, err, msg, "Buffer offset out of bounds for u32 write.")) {
        return vss_value_new_empty();
    }
    uint32_t val = (uint32_t)args[2].as.number;
    memcpy(buf->data + offset, &val, 4);
    return vss_value_new_bool(true);
}

static VSS_Value builtin_buffer_get_f64(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_get_f64 expects buffer and offset.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_get_f64 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t offset = 0;
    if (!parse_buffer_offset(args[1].as.number, sizeof(double), buf->size, &offset, err, msg, "Buffer offset out of bounds for f64 read.")) {
        return vss_value_new_empty();
    }
    double val = 0.0;
    memcpy(&val, buf->data + offset, sizeof(double));
    return vss_value_new_number(val);
}

static VSS_Value builtin_buffer_set_f64(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 3 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_set_f64 expects buffer, offset, and f64 value.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_set_f64 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t offset = 0;
    if (!parse_buffer_offset(args[1].as.number, sizeof(double), buf->size, &offset, err, msg, "Buffer offset out of bounds for f64 write.")) {
        return vss_value_new_empty();
    }
    double val = args[2].as.number;
    memcpy(buf->data + offset, &val, sizeof(double));
    return vss_value_new_bool(true);
}

static VSS_Value builtin_buffer_slice(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 3 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__buffer_slice expects buffer, start, and length.");
        return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__buffer_slice is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    if (!isfinite(args[1].as.number) || !isfinite(args[2].as.number) ||
        args[1].as.number > 9007199254740991.0 || args[2].as.number > 9007199254740991.0) {
        *err = true; *msg = safe_strdup("Buffer slice start and length must be finite numbers.");
        return vss_value_new_empty();
    }
    size_t start = (args[1].as.number <= 0.0) ? 0 : (size_t)args[1].as.number;
    size_t len = (args[2].as.number <= 0.0) ? 0 : (size_t)args[2].as.number;
    if (start > buf->size) start = buf->size;
    if (len > buf->size - start) len = buf->size - start;
    return vss_value_new_buffer_from_data(buf->data + start, len);
}

// ─────────────────────────────────────────────────────────────────────────────
// DYNAMIC FOREIGN FUNCTION INTERFACE (FFI)
// ─────────────────────────────────────────────────────────────────────────────
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
static VSS_Value builtin_ffi_load(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("FFI is unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_ffi_find(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("FFI is unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_ffi_call(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("FFI is unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_ffi_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("FFI is unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
#else
static VSS_Value builtin_ffi_load(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__ffi_load expects library path string.");
        return vss_value_new_empty();
    }
    const char *path = args[0].as.string->chars;
    void *handle = NULL;
#ifdef _WIN32
    handle = (void*)LoadLibraryA(path);
#else
    handle = dlopen(path, RTLD_LAZY);
#endif
    if (!handle) {
        *err = true; *msg = safe_strdup("Could not load dynamic library.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)(uintptr_t)handle);
}

static VSS_Value builtin_ffi_find(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__ffi_find expects library handle and symbol name string.");
        return vss_value_new_empty();
    }
    uintptr_t raw_handle = (uintptr_t)args[0].as.number;
    if (raw_handle == 0) {
        *err = true; *msg = safe_strdup("__ffi_find received null library handle.");
        return vss_value_new_empty();
    }
    void *handle = (void*)raw_handle;
    const char *sym = args[1].as.string->chars;
    void *func_ptr = NULL;
#ifdef _WIN32
    func_ptr = (void*)GetProcAddress((HMODULE)handle, sym);
#else
    func_ptr = dlsym(handle, sym);
#endif
    if (!func_ptr) {
        *err = true; *msg = safe_strdup("Symbol not found in library.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)(uintptr_t)func_ptr);
}

typedef union {
    uintptr_t u;
    double d;
} VssFfiArg;

#define VSS_FFI_T_0 uintptr_t
#define VSS_FFI_T_1 double
#define VSS_FFI_V_0(a, i) (a)[i].u
#define VSS_FFI_V_1(a, i) (a)[i].d

#define VSS_FFI_CASE_EX(ret_t, fn, a, b0, b1, b2, b3, b4, b5) \
    case ((b0) | ((b1)<<1) | ((b2)<<2) | ((b3)<<3) | ((b4)<<4) | ((b5)<<5)): { \
        typedef ret_t (*fn_t)(VSS_FFI_T_##b0, VSS_FFI_T_##b1, VSS_FFI_T_##b2, VSS_FFI_T_##b3, VSS_FFI_T_##b4, VSS_FFI_T_##b5); \
        fn_t f_ = NULL; memcpy(&f_, &(fn), sizeof(f_)); \
        return f_(VSS_FFI_V_##b0(a,0), VSS_FFI_V_##b1(a,1), VSS_FFI_V_##b2(a,2), VSS_FFI_V_##b3(a,3), VSS_FFI_V_##b4(a,4), VSS_FFI_V_##b5(a,5)); \
    }

#define VSS_FFI_16(ret_t, fn, a, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,0,0,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,0,0,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,1,0,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,1,0,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,0,1,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,0,1,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,1,1,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,1,1,0, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,0,0,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,0,0,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,1,0,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,1,0,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,0,1,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,0,1,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 0,1,1,1, b4, b5) \
    VSS_FFI_CASE_EX(ret_t, fn, a, 1,1,1,1, b4, b5)

#define VSS_FFI_64(ret_t, fn, a) \
    VSS_FFI_16(ret_t, fn, a, 0, 0) \
    VSS_FFI_16(ret_t, fn, a, 1, 0) \
    VSS_FFI_16(ret_t, fn, a, 0, 1) \
    VSS_FFI_16(ret_t, fn, a, 1, 1)

static uintptr_t ffi_call_int_mask(void *fn, int mask, const VssFfiArg *a) {
    switch (mask & 0x3F) {
        VSS_FFI_64(uintptr_t, fn, a)
    }
    return 0;
}

static double ffi_call_double_mask(void *fn, int mask, const VssFfiArg *a) {
    switch (mask & 0x3F) {
        VSS_FFI_64(double, fn, a)
    }
    return 0.0;
}

#undef VSS_FFI_64
#undef VSS_FFI_16
#undef VSS_FFI_CASE_EX
#undef VSS_FFI_V_1
#undef VSS_FFI_V_0
#undef VSS_FFI_T_1
#undef VSS_FFI_T_0

static VSS_Value builtin_ffi_call(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__ffi_call expects function pointer, return type ('void'|'int'|'double'|'string'|'pointer'), optional args list, and optional arg types list.");
        return vss_value_new_empty();
    }
    uintptr_t raw_fn = (uintptr_t)args[0].as.number;
    if (raw_fn == 0) {
        *err = true; *msg = safe_strdup("__ffi_call received null function pointer.");
        return vss_value_new_empty();
    }
    void *fn = (void*)raw_fn;
    const char *ret_type = args[1].as.string->chars;

    VSS_ValList *arg_types = NULL;
    if (arg_count >= 4 && args[3].type == VSS_VAL_LIST) {
        arg_types = args[3].as.list;
    }

    VssFfiArg c_args[6];
    memset(c_args, 0, sizeof(c_args));
    int double_mask = 0;

    if (arg_count >= 3 && args[2].type == VSS_VAL_LIST) {
        VSS_ValList *list = args[2].as.list;
        if (list->count > 6) {
            *err = true; *msg = safe_strdup("__ffi_call supports at most 6 arguments.");
            return vss_value_new_empty();
        }
        int num_c_args = (int)list->count;
        for (int i = 0; i < num_c_args; i++) {
            VSS_Value item = list->items[i];
            const char *tname = (arg_types && (size_t)i < arg_types->count && arg_types->items[i].type == VSS_VAL_STRING)
                                    ? arg_types->items[i].as.string->chars
                                    : NULL;
            if (tname && (strcmp(tname, "double") == 0 || strcmp(tname, "f64") == 0)) {
                double_mask |= (1 << i);
                c_args[i].d = (item.type == VSS_VAL_NUMBER) ? item.as.number : 0.0;
            } else if (item.type == VSS_VAL_NUMBER) {
                c_args[i].u = (uintptr_t)(intptr_t)item.as.number;
            } else if (item.type == VSS_VAL_STRING) {
                c_args[i].u = (uintptr_t)item.as.string->chars;
            } else if (item.type == VSS_VAL_BUFFER) {
                if (item.as.buffer->is_secret) {
                    *err = true; *msg = safe_strdup("__ffi_call is not permitted with SecretBuffer.");
                    return vss_value_new_empty();
                }
                c_args[i].u = (uintptr_t)item.as.buffer->data;
            } else if (item.type == VSS_VAL_BOOL) {
                c_args[i].u = item.as.boolean ? 1 : 0;
            } else {
                c_args[i].u = 0;
            }
        }
    }

    if (strcmp(ret_type, "double") == 0) {
        double d_res = ffi_call_double_mask(fn, double_mask, c_args);
        return vss_value_new_number(d_res);
    } else if (strcmp(ret_type, "string") == 0) {
        uintptr_t ptr_res = ffi_call_int_mask(fn, double_mask, c_args);
        if (!ptr_res) return vss_value_new_empty();
        return vss_value_new_string((const char*)ptr_res);
    } else if (strcmp(ret_type, "void") == 0) {
        ffi_call_int_mask(fn, double_mask, c_args);
        return vss_value_new_empty();
    } else {
        uintptr_t int_res = ffi_call_int_mask(fn, double_mask, c_args);
        return vss_value_new_number((double)(intptr_t)int_res);
    }
}

static VSS_Value builtin_ffi_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__ffi_close expects library handle.");
        return vss_value_new_empty();
    }
    uintptr_t raw_handle = (uintptr_t)args[0].as.number;
    if (raw_handle == 0) {
        *err = true; *msg = safe_strdup("__ffi_close received null library handle.");
        return vss_value_new_empty();
    }
    void *handle = (void*)raw_handle;
#ifdef _WIN32
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
    return vss_value_new_bool(true);
}
#endif

// ─────────────────────────────────────────────────────────────────────────────
// OS PROCESS & IPC PIPES
// ─────────────────────────────────────────────────────────────────────────────
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
static VSS_Value builtin_process_spawn(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("Process spawning is unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_process_wait(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("Process waiting is unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_pipe_create(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("Pipes are unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_pipe_write(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("Pipes are unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_pipe_read(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("Pipes are unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
static VSS_Value builtin_pipe_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    *err = true; *msg = safe_strdup("Pipes are unavailable in explorer/WebAssembly mode.");
    return vss_value_new_empty();
}
#else
static VSS_Value builtin_process_spawn(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__process_spawn expects command string.");
        return vss_value_new_empty();
    }
    const char *cmd = args[0].as.string->chars;
#ifdef _WIN32
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    char cmd_buf[1024];
    strncpy(cmd_buf, cmd, sizeof(cmd_buf) - 1);
    cmd_buf[sizeof(cmd_buf) - 1] = '\0';
    if (!CreateProcessA(NULL, cmd_buf, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        *err = true; *msg = safe_strdup("Failed to spawn process.");
        return vss_value_new_empty();
    }
    CloseHandle(pi.hThread);
    return vss_value_new_number((double)(uintptr_t)pi.hProcess);
#else
    pid_t pid = fork();
    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", cmd, (char*)NULL);
        _exit(127);
    } else if (pid < 0) {
        *err = true; *msg = safe_strdup("Failed to fork process.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)pid);
#endif
}

static VSS_Value builtin_process_wait(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__process_wait expects process handle.");
        return vss_value_new_empty();
    }
#ifdef _WIN32
    HANDLE hProc = (HANDLE)(uintptr_t)args[0].as.number;
    WaitForSingleObject(hProc, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(hProc, &exit_code);
    CloseHandle(hProc);
    return vss_value_new_number((double)exit_code);
#else
    pid_t pid = (pid_t)args[0].as.number;
    int status = 0;
    waitpid(pid, &status, 0);
    int exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return vss_value_new_number((double)exit_code);
#endif
}

static VSS_Value builtin_pipe_create(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args; (void)err; (void)msg;
#ifdef _WIN32
    HANDLE hRead, hWrite;
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        *err = true; *msg = safe_strdup("Failed to create pipe.");
        return vss_value_new_empty();
    }
    VSS_Value res = vss_value_new_list();
    vss_val_list_append(res.as.list, vss_value_new_number((double)(uintptr_t)hRead));
    vss_val_list_append(res.as.list, vss_value_new_number((double)(uintptr_t)hWrite));
    return res;
#else
    int fds[2];
    if (pipe(fds) != 0) {
        *err = true; *msg = safe_strdup("Failed to create pipe.");
        return vss_value_new_empty();
    }
    VSS_Value res = vss_value_new_list();
    vss_val_list_append(res.as.list, vss_value_new_number((double)fds[0]));
    vss_val_list_append(res.as.list, vss_value_new_number((double)fds[1]));
    return res;
#endif
}

static VSS_Value builtin_pipe_write(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__pipe_write expects pipe handle and data (string or buffer).");
        return vss_value_new_empty();
    }
    const uint8_t *data = NULL;
    size_t len = 0;
    if (args[1].type == VSS_VAL_STRING) {
        data = (const uint8_t*)args[1].as.string->chars;
        len = strlen(args[1].as.string->chars);
    } else if (args[1].type == VSS_VAL_BUFFER) {
        if (args[1].as.buffer->is_secret) {
            *err = true; *msg = safe_strdup("__pipe_write is not permitted on SecretBuffer.");
            return vss_value_new_empty();
        }
        data = args[1].as.buffer->data;
        len = args[1].as.buffer->size;
    } else {
        *err = true; *msg = safe_strdup("__pipe_write data must be string or buffer.");
        return vss_value_new_empty();
    }
#ifdef _WIN32
    HANDLE hWrite = (HANDLE)(uintptr_t)args[0].as.number;
    DWORD written = 0;
    if (!WriteFile(hWrite, data, (DWORD)len, &written, NULL)) {
        *err = true; *msg = safe_strdup("Pipe write failed.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)written);
#else
    int fd = (int)args[0].as.number;
    ssize_t written = write(fd, data, len);
    if (written < 0) {
        *err = true; *msg = safe_strdup("Pipe write failed.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)written);
#endif
}

static VSS_Value builtin_pipe_read(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__pipe_read expects pipe handle and max bytes number.");
        return vss_value_new_empty();
    }
    size_t max_bytes = (size_t)args[1].as.number;
    if (max_bytes == 0) max_bytes = 4096;
    VSS_Value buf = vss_value_new_buffer(max_bytes);
#ifdef _WIN32
    HANDLE hRead = (HANDLE)(uintptr_t)args[0].as.number;
    DWORD read_bytes = 0;
    if (!ReadFile(hRead, buf.as.buffer->data, (DWORD)max_bytes, &read_bytes, NULL)) {
        vss_value_release(buf);
        return vss_value_new_empty();
    }
    buf.as.buffer->size = read_bytes;
    return buf;
#else
    int fd = (int)args[0].as.number;
    ssize_t read_bytes = read(fd, buf.as.buffer->data, max_bytes);
    if (read_bytes <= 0) {
        vss_value_release(buf);
        return vss_value_new_empty();
    }
    buf.as.buffer->size = (size_t)read_bytes;
    return buf;
#endif
}

static VSS_Value builtin_pipe_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__pipe_close expects pipe handle.");
        return vss_value_new_empty();
    }
#ifdef _WIN32
    HANDLE h = (HANDLE)(uintptr_t)args[0].as.number;
    CloseHandle(h);
#else
    int fd = (int)args[0].as.number;
    close(fd);
#endif
    return vss_value_new_bool(true);
}
#endif


static VSS_Value builtin_gc_collect(size_t arg_count, VSS_Value *args, bool *out_error, char **out_error_msg) {
    (void)arg_count; (void)args; (void)out_error; (void)out_error_msg;
    size_t collected = vss_gc_collect();
    return vss_value_new_number((double)collected);
}

static VSS_Value builtin_bit_and(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_and expects 2 numbers"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    uint32_t b = (uint32_t)(int64_t)args[1].as.number;
    return vss_value_new_number((double)(a & b));
}

static VSS_Value builtin_bit_or(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_or expects 2 numbers"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    uint32_t b = (uint32_t)(int64_t)args[1].as.number;
    return vss_value_new_number((double)(a | b));
}

static VSS_Value builtin_bit_xor(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_xor expects 2 numbers"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    uint32_t b = (uint32_t)(int64_t)args[1].as.number;
    return vss_value_new_number((double)(a ^ b));
}

static VSS_Value builtin_bit_shl(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_shl expects 2 numbers"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    uint32_t s = (uint32_t)args[1].as.number & 31u;
    return vss_value_new_number((double)(a << s));
}

static VSS_Value builtin_bit_shr(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_shr expects 2 numbers"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    uint32_t s = (uint32_t)args[1].as.number & 31u;
    return vss_value_new_number((double)(a >> s));
}

static VSS_Value builtin_bit_not(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || arg_count > 2 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_not expects (number [, width])"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    uint32_t width = 32u;
    if (arg_count == 2) {
        if (args[1].type != VSS_VAL_NUMBER) {
            *err = true; *msg = safe_strdup("__bit_not width must be a number"); return vss_value_new_empty();
        }
        int w = (int)args[1].as.number;
        if (w <= 0) return vss_value_new_number(0.0);
        width = (w >= 32) ? 32u : (uint32_t)w;
    }
    uint32_t mask = (width >= 32) ? 0xFFFFFFFFu : ((1u << width) - 1u);
    return vss_value_new_number((double)((~a) & mask));
}

static VSS_Value builtin_bit_slice(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_NUMBER || args[2].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_slice expects (val, msb, lsb)"); return vss_value_new_empty();
    }
    uint32_t val = (uint32_t)(int64_t)args[0].as.number;
    int msb = (int)args[1].as.number;
    int lsb = (int)args[2].as.number;
    if (lsb < 0 || msb < lsb || msb >= 32) {
        *err = true; *msg = safe_strdup("__bit_slice requires 0 <= lsb <= msb < 32"); return vss_value_new_empty();
    }
    int width = msb - lsb + 1;
    uint32_t mask = (width >= 32) ? 0xFFFFFFFFu : ((1u << width) - 1u);
    return vss_value_new_number((double)((val >> (uint32_t)lsb) & mask));
}

static VSS_Value builtin_bit_popcount(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__bit_popcount expects 1 number"); return vss_value_new_empty();
    }
    uint32_t a = (uint32_t)(int64_t)args[0].as.number;
    int count = 0;
    while (a) {
        a &= (a - 1u);
        count++;
    }
    return vss_value_new_number((double)count);
}

static VSS_Value builtin_crc32(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_BUFFER) {
        *err = true; *msg = safe_strdup("__crc32 expects buffer [, start, len]"); return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("__crc32 is not permitted on SecretBuffer.");
        return vss_value_new_empty();
    }
    size_t start = (arg_count >= 2 && args[1].type == VSS_VAL_NUMBER) ? (size_t)args[1].as.number : 0;
    size_t len = (arg_count >= 3 && args[2].type == VSS_VAL_NUMBER) ? (size_t)args[2].as.number : (buf->size > start ? buf->size - start : 0);
    if (start > buf->size) start = buf->size;
    if (start + len > buf->size) len = buf->size - start;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf->data[start + i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return vss_value_new_number((double)(crc ^ 0xFFFFFFFFu));
}

// ─────────────────────────────────────────────────────────────────────────────
// OS WORKER THREADS & THREAD-SAFE SYNCHRONIZED CHANNELS
// ─────────────────────────────────────────────────────────────────────────────
static VSS_Mutex g_compile_mutex;
static VSS_Mutex g_chan_table_mutex;
static bool g_threading_init = false;

static void ensure_threading_init(void) {
    if (!g_threading_init) {
        vss_mutex_init(&g_compile_mutex);
        vss_mutex_init(&g_chan_table_mutex);
        g_threading_init = true;
    }
}

#define VSS_MAX_SYNC_CHANNELS 256

typedef struct {
    bool active;
    VSS_Mutex lock;
    char **items;
    size_t head;
    size_t tail;
    size_t count;
    size_t capacity;
} VssSyncChannel;

static VssSyncChannel g_sync_channels[VSS_MAX_SYNC_CHANNELS];

static VssSyncChannel *get_sync_channel(int id) {
    if (id < 0 || id >= VSS_MAX_SYNC_CHANNELS) return NULL;
    if (!g_sync_channels[id].active) return NULL;
    return &g_sync_channels[id];
}

static VSS_Value builtin_sync_channel_create(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    ensure_threading_init();
    vss_mutex_lock(&g_chan_table_mutex);
    int found = -1;
    for (int i = 0; i < VSS_MAX_SYNC_CHANNELS; i++) {
        if (!g_sync_channels[i].active) {
            VssSyncChannel *ch = &g_sync_channels[i];
            ch->active = true;
            vss_mutex_init(&ch->lock);
            ch->capacity = 16;
            ch->items = (char **)malloc(sizeof(char *) * ch->capacity);
            ch->head = 0;
            ch->tail = 0;
            ch->count = 0;
            found = i;
            break;
        }
    }
    vss_mutex_unlock(&g_chan_table_mutex);
    if (found < 0) {
        *err = true; *msg = safe_strdup("Maximum number of sync channels reached.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)found);
}

static VSS_Value builtin_sync_channel_send(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__sync_channel_send expects channel id and value.");
        return vss_value_new_empty();
    }
    int id = (int)args[0].as.number;
    VssSyncChannel *ch = get_sync_channel(id);
    if (!ch) {
        *err = true; *msg = safe_strdup("Invalid or closed sync channel id.");
        return vss_value_new_empty();
    }
    char *str = vss_value_to_string(args[1]);
    vss_mutex_lock(&ch->lock);
    if (ch->count >= ch->capacity) {
        size_t new_cap = ch->capacity * 2;
        char **new_items = (char **)malloc(sizeof(char *) * new_cap);
        for (size_t i = 0; i < ch->count; i++) {
            new_items[i] = ch->items[(ch->head + i) % ch->capacity];
        }
        free(ch->items);
        ch->items = new_items;
        ch->head = 0;
        ch->tail = ch->count;
        ch->capacity = new_cap;
    }
    ch->items[ch->tail] = str ? str : safe_strdup("");
    ch->tail = (ch->tail + 1) % ch->capacity;
    ch->count++;
    vss_mutex_unlock(&ch->lock);
    return vss_value_new_bool(true);
}

static VSS_Value builtin_sync_channel_recv(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__sync_channel_recv expects channel id.");
        return vss_value_new_empty();
    }
    int id = (int)args[0].as.number;
    VssSyncChannel *ch = get_sync_channel(id);
    if (!ch) {
        *err = true; *msg = safe_strdup("Invalid or closed sync channel id.");
        return vss_value_new_empty();
    }
    char *popped = NULL;
    vss_mutex_lock(&ch->lock);
    if (ch->count > 0) {
        popped = ch->items[ch->head];
        ch->items[ch->head] = NULL;
        ch->head = (ch->head + 1) % ch->capacity;
        ch->count--;
    }
    vss_mutex_unlock(&ch->lock);
    if (!popped) return vss_value_new_empty();
    VSS_Value res = vss_value_new_string(popped);
    free(popped);
    return res;
}

static VSS_Value builtin_sync_channel_count(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__sync_channel_count expects channel id.");
        return vss_value_new_empty();
    }
    int id = (int)args[0].as.number;
    VssSyncChannel *ch = get_sync_channel(id);
    if (!ch) {
        *err = true; *msg = safe_strdup("Invalid or closed sync channel id.");
        return vss_value_new_empty();
    }
    vss_mutex_lock(&ch->lock);
    size_t c = ch->count;
    vss_mutex_unlock(&ch->lock);
    return vss_value_new_number((double)c);
}

static VSS_Value builtin_sync_channel_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__sync_channel_close expects channel id.");
        return vss_value_new_empty();
    }
    int id = (int)args[0].as.number;
    vss_mutex_lock(&g_chan_table_mutex);
    VssSyncChannel *ch = get_sync_channel(id);
    if (!ch) {
        vss_mutex_unlock(&g_chan_table_mutex);
        *err = true; *msg = safe_strdup("Invalid or already closed sync channel id.");
        return vss_value_new_empty();
    }
    vss_mutex_lock(&ch->lock);
    for (size_t i = 0; i < ch->count; i++) {
        free(ch->items[(ch->head + i) % ch->capacity]);
    }
    free(ch->items);
    ch->items = NULL;
    ch->count = 0;
    ch->active = false;
    vss_mutex_unlock(&ch->lock);
    vss_mutex_destroy(&ch->lock);
    vss_mutex_unlock(&g_chan_table_mutex);
    return vss_value_new_bool(true);
}

typedef struct {
    char *source;
    char *arg_str;
    VSS_Thread thread;
    bool success;
} VssWorkerCtx;

void vss_register_builtins(VSS_Env *env);

static void vss_worker_thread_fn(void *param) {
    VssWorkerCtx *ctx = (VssWorkerCtx *)param;
    ctx->success = false;

    vss_compile_lock();
    VSS_Env *worker_env = vss_env_new(NULL);
    vss_register_builtins(worker_env);
    VSS_Value arg_val = vss_value_new_string(ctx->arg_str ? ctx->arg_str : "");
    vss_env_define(worker_env, "THREAD_ARG", arg_val);
    vss_value_release(arg_val);

    vss_current_source = ctx->source;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, ctx->source);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    VSS_ObjFunction *fn = NULL;
    if (!parser.had_error && vss_semantic_analyze(ast)) {
        fn = vss_compile_program(ast);
    }
    vss_block_free(ast);
    vss_current_source = NULL;
    vss_compile_unlock();

    if (fn) {
        ctx->success = vss_vm_run(fn, worker_env);
        vss_function_release(fn);
    }
    vss_env_release(worker_env);
    vss_gc_thread_cleanup();
}

static VSS_Value builtin_thread_spawn(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__thread_spawn expects source code string and optional arg string.");
        return vss_value_new_empty();
    }
    ensure_threading_init();
    VssWorkerCtx *ctx = (VssWorkerCtx *)malloc(sizeof(VssWorkerCtx));
    if (!ctx) {
        *err = true; *msg = safe_strdup("Out of memory allocating worker thread context.");
        return vss_value_new_empty();
    }
    ctx->source = safe_strdup(args[0].as.string->chars);
    ctx->arg_str = (arg_count >= 2) ? vss_value_to_string(args[1]) : safe_strdup("");
    ctx->success = false;

    if (!vss_thread_create(&ctx->thread, vss_worker_thread_fn, ctx)) {
        free(ctx->source);
        free(ctx->arg_str);
        free(ctx);
        *err = true; *msg = safe_strdup("Failed to spawn OS worker thread.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)(uintptr_t)ctx);
}

static VSS_Value builtin_thread_join(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__thread_join expects thread handle.");
        return vss_value_new_empty();
    }
    uintptr_t raw = (uintptr_t)args[0].as.number;
    if (raw == 0) {
        *err = true; *msg = safe_strdup("__thread_join received null thread handle.");
        return vss_value_new_empty();
    }
    VssWorkerCtx *ctx = (VssWorkerCtx *)raw;
    bool joined = vss_thread_join(ctx->thread);
    bool ok = joined && ctx->success;
    free(ctx->source);
    free(ctx->arg_str);
    free(ctx);
    return vss_value_new_bool(ok);
}

// ─────────────────────────────────────────────────────────────────────────────
// NATIVE TCP SOCKETS
// ─────────────────────────────────────────────────────────────────────────────
static bool g_net_initialized = false;
static void ensure_net_init(void) {
    if (!g_net_initialized) {
        vss_network_init();
        g_net_initialized = true;
    }
}

static VSS_Value builtin_socket_listen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__socket_listen expects port number and optional backlog.");
        return vss_value_new_empty();
    }
    int port = (int)args[0].as.number;
    int backlog = (arg_count >= 2 && args[1].type == VSS_VAL_NUMBER) ? (int)args[1].as.number : 64;
    ensure_net_init();
    VSS_Socket sock = vss_socket_create();
    if (sock == VSS_INVALID_SOCKET) {
        *err = true; *msg = safe_strdup("Failed to create TCP socket.");
        return vss_value_new_empty();
    }
    if (!vss_socket_bind(sock, port) || !vss_socket_listen(sock, backlog)) {
        vss_socket_close(sock);
        *err = true; *msg = safe_strdup("Failed to bind or listen on TCP port.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)(uintptr_t)sock);
}

static VSS_Value builtin_socket_accept(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__socket_accept expects server socket handle.");
        return vss_value_new_empty();
    }
    VSS_Socket srv = (VSS_Socket)(uintptr_t)args[0].as.number;
    VSS_Socket cli = vss_socket_accept(srv);
    if (cli == VSS_INVALID_SOCKET) return vss_value_new_number(-1);
    return vss_value_new_number((double)(uintptr_t)cli);
}

static VSS_Value builtin_socket_connect(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__socket_connect expects host string and port number.");
        return vss_value_new_empty();
    }
    ensure_net_init();
    VSS_Socket sock = vss_socket_connect(args[0].as.string->chars, (int)args[1].as.number);
    if (sock == VSS_INVALID_SOCKET) {
        *err = true; *msg = safe_strdup("Failed to connect to TCP host.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)(uintptr_t)sock);
}

static VSS_Value builtin_socket_send(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__socket_send expects socket handle and string/buffer.");
        return vss_value_new_empty();
    }
    VSS_Socket sock = (VSS_Socket)(uintptr_t)args[0].as.number;
    const char *data = NULL;
    int len = 0;
    if (args[1].type == VSS_VAL_STRING) {
        data = args[1].as.string->chars;
        len = (int)strlen(data);
    } else if (args[1].type == VSS_VAL_BUFFER) {
        if (args[1].as.buffer->is_secret) {
            *err = true; *msg = safe_strdup("__socket_send is not permitted on SecretBuffer.");
            return vss_value_new_empty();
        }
        data = (const char *)args[1].as.buffer->data;
        len = (int)args[1].as.buffer->size;
    } else {
        *err = true; *msg = safe_strdup("__socket_send expects string or buffer payload.");
        return vss_value_new_empty();
    }
    int sent = vss_socket_send(sock, data, len);
    return vss_value_new_number((double)sent);
}

static VSS_Value builtin_socket_recv(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__socket_recv expects socket handle and optional max bytes.");
        return vss_value_new_empty();
    }
    VSS_Socket sock = (VSS_Socket)(uintptr_t)args[0].as.number;
    int max_bytes = (arg_count >= 2 && args[1].type == VSS_VAL_NUMBER) ? (int)args[1].as.number : 8192;
    if (max_bytes <= 0) max_bytes = 8192;
    if (max_bytes > 1048576) max_bytes = 1048576;
    char *buf = (char *)malloc((size_t)max_bytes + 1);
    if (!buf) {
        *err = true; *msg = safe_strdup("Out of memory in __socket_recv.");
        return vss_value_new_empty();
    }
    int n = vss_socket_recv(sock, buf, max_bytes);
    if (n <= 0) {
        free(buf);
        return vss_value_new_string("");
    }
    buf[n] = '\0';
    VSS_Value res = vss_value_new_string(buf);
    free(buf);
    return res;
}

static VSS_Value builtin_socket_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__socket_close expects socket handle.");
        return vss_value_new_empty();
    }
    VSS_Socket sock = (VSS_Socket)(uintptr_t)args[0].as.number;
    vss_socket_close(sock);
    return vss_value_new_bool(true);
}

// ─────────────────────────────────────────────────────────────────────────────
// STREAMING FILE HANDLES (THREAD-SAFE SLOT TABLE)
// ─────────────────────────────────────────────────────────────────────────────
#define VSS_MAX_FILE_HANDLES 256
static FILE *g_file_handles[VSS_MAX_FILE_HANDLES] = {0};
static VSS_Mutex g_file_table_mutex;
static bool g_file_table_init = false;

static void ensure_file_table_init(void) {
    if (!g_file_table_init) {
        vss_mutex_init(&g_file_table_mutex);
        g_file_table_init = true;
    }
}

static VSS_Value builtin_file_open(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__file_open expects path and mode ('r', 'w', 'a').");
        return vss_value_new_empty();
    }
    ensure_file_table_init();
    const char *path = args[0].as.string->chars;
    const char *mode = args[1].as.string->chars;
    FILE *fp = fopen(path, mode);
    if (!fp) {
        *err = true; *msg = safe_strdup("Could not open file stream.");
        return vss_value_new_empty();
    }
    vss_mutex_lock(&g_file_table_mutex);
    int slot = -1;
    for (int i = 0; i < VSS_MAX_FILE_HANDLES; i++) {
        if (!g_file_handles[i]) {
            g_file_handles[i] = fp;
            slot = i;
            break;
        }
    }
    vss_mutex_unlock(&g_file_table_mutex);
    if (slot < 0) {
        fclose(fp);
        *err = true; *msg = safe_strdup("Maximum open file streams reached.");
        return vss_value_new_empty();
    }
    return vss_value_new_number((double)slot);
}

static VSS_Value builtin_file_read_line(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__file_read_line expects file handle.");
        return vss_value_new_empty();
    }
    int slot = (int)args[0].as.number;
    if (slot < 0 || slot >= VSS_MAX_FILE_HANDLES || !g_file_handles[slot]) {
        *err = true; *msg = safe_strdup("Invalid or closed file handle.");
        return vss_value_new_empty();
    }
    FILE *fp = g_file_handles[slot];
    size_t cap = 256, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { *err = true; *msg = safe_strdup("Out of memory."); return vss_value_new_empty(); }
    int ch;
    while ((ch = fgetc(fp)) != EOF) {
        if (ch == '\n') break;
        if (ch == '\r') continue;
        if (len + 2 >= cap) {
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); *err = true; *msg = safe_strdup("Out of memory."); return vss_value_new_empty(); }
            buf = nb;
        }
        buf[len++] = (char)ch;
    }
    if (len == 0 && ch == EOF) {
        free(buf);
        return vss_value_new_empty();
    }
    buf[len] = '\0';
    VSS_Value res = vss_value_new_string(buf);
    free(buf);
    return res;
}

static VSS_Value builtin_file_write_str(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__file_write_str expects file handle and string.");
        return vss_value_new_empty();
    }
    int slot = (int)args[0].as.number;
    if (slot < 0 || slot >= VSS_MAX_FILE_HANDLES || !g_file_handles[slot]) {
        *err = true; *msg = safe_strdup("Invalid or closed file handle.");
        return vss_value_new_empty();
    }
    const char *s = args[1].as.string->chars;
    size_t len = strlen(s);
    size_t written = fwrite(s, 1, len, g_file_handles[slot]);
    return vss_value_new_number((double)written);
}

static VSS_Value builtin_file_close(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__file_close expects file handle.");
        return vss_value_new_empty();
    }
    int slot = (int)args[0].as.number;
    ensure_file_table_init();
    vss_mutex_lock(&g_file_table_mutex);
    if (slot < 0 || slot >= VSS_MAX_FILE_HANDLES || !g_file_handles[slot]) {
        vss_mutex_unlock(&g_file_table_mutex);
        return vss_value_new_bool(false);
    }
    fclose(g_file_handles[slot]);
    g_file_handles[slot] = NULL;
    vss_mutex_unlock(&g_file_table_mutex);
    return vss_value_new_bool(true);
}

// ─────────────────────────────────────────────────────────────────────────────
// POST-QUANTUM CRYPTOGRAPHY (FIPS 202 / FIPS 203 ML-KEM-768 / PQ-SIG / PQ-AEAD)
// ─────────────────────────────────────────────────────────────────────────────
static void pqc_map_set_str(VSS_ValMap *m, const char *key, const char *val_str) {
    VSS_Value v = vss_value_new_string(val_str);
    m->entries = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
    m->entries[m->count].key = safe_strdup(key);
    m->entries[m->count].value = v;
    vss_value_retain(v);
    m->count++;
    vss_value_release(v);
}

static VSS_Value builtin_crypto_sha3_256(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("sha3_256 expects text string"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t digest[32];
    char hex[65];
    vss_sha3_256((const uint8_t *)text, strlen(text), digest);
    vss_hex_encode(digest, 32, hex);
    return vss_value_new_string(hex);
}

static VSS_Value builtin_crypto_sha3_512(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("sha3_512 expects text string"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t digest[64];
    char hex[129];
    vss_sha3_512((const uint8_t *)text, strlen(text), digest);
    vss_hex_encode(digest, 64, hex);
    return vss_value_new_string(hex);
}

static VSS_Value builtin_crypto_random_hex(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("random_hex expects byte count"); return vss_value_new_empty();
    }
    int n = (int)args[0].as.number;
    if (n <= 0 || n > 4096) {
        *err = true; *msg = safe_strdup("random_hex byte count must be 1..4096"); return vss_value_new_empty();
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)n);
    char *hex = (char *)malloc((size_t)n * 2 + 1);
    if (!buf || !hex || !vss_csprng(buf, (size_t)n)) {
        free(buf); free(hex);
        *err = true; *msg = safe_strdup("CSPRNG failure"); return vss_value_new_empty();
    }
    vss_hex_encode(buf, (size_t)n, hex);
    VSS_Value res = vss_value_new_string(hex);
    vss_secure_zero(buf, (size_t)n);
    vss_secure_zero(hex, (size_t)n * 2 + 1);
    free(buf); free(hex);
    return res;
}

static VSS_Value builtin_crypto_argon2id_hash(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 4 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER ||
        args[2].type != VSS_VAL_NUMBER || args[3].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__crypto_argon2id_hash expects password, m_cost, t_cost, p_cost");
        return vss_value_new_empty();
    }
    const char *pwd = args[0].as.string->chars;
    double m_d = args[1].as.number, t_d = args[2].as.number, p_d = args[3].as.number;
    if (m_d < 8 || m_d > 1048576 || t_d < 1 || t_d > 100 || p_d < 1 || p_d > 64) {
        *err = true; *msg = safe_strdup("Invalid Argon2id work factors");
        return vss_value_new_empty();
    }
    char phc[VSS_ARGON2ID_PHC_MAX_LEN];
    if (!vss_argon2id_hash_password(pwd, strlen(pwd), (uint32_t)m_d, (uint32_t)t_d, (uint32_t)p_d, phc, sizeof(phc))) {
        vss_secure_zero(phc, sizeof(phc));
        *err = true; *msg = safe_strdup("Argon2id hashing failed");
        return vss_value_new_empty();
    }
    VSS_Value res = vss_value_new_string(phc);
    vss_secure_zero(phc, sizeof(phc));
    return res;
}

static VSS_Value builtin_crypto_argon2id_verify(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__crypto_argon2id_verify expects password and phc_hash");
        return vss_value_new_empty();
    }
    const char *pwd = args[0].as.string->chars;
    const char *phc = args[1].as.string->chars;
    return vss_value_new_bool(vss_argon2id_verify_password(pwd, strlen(pwd), phc));
}

static VSS_Value builtin_crypto_ct_equal(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__crypto_ct_equal expects two strings");
        return vss_value_new_empty();
    }
    const char *a = args[0].as.string->chars;
    const char *b = args[1].as.string->chars;
    size_t la = strlen(a), lb = strlen(b);
    if (la != lb) return vss_value_new_bool(false);
    return vss_value_new_bool(vss_ct_memeq((const uint8_t *)a, (const uint8_t *)b, la));
}

/* SecretBuffer Builtins (Phase 12 Priority 6) */
static VSS_Value builtin_secret_new(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__secret_new expects byte length"); return vss_value_new_empty();
    }
    double sz_d = args[0].as.number;
    if (!isfinite(sz_d) || sz_d < 0 || sz_d > 1048576) {
        *err = true; *msg = safe_strdup("__secret_new size out of range (0..1048576)"); return vss_value_new_empty();
    }
    VSS_Value sb = vss_value_new_secret_buffer((size_t)sz_d);
    if (!sb.as.buffer || !sb.as.buffer->data) {
        vss_value_release(sb);
        *err = true; *msg = safe_strdup("Out of memory in __secret_new"); return vss_value_new_empty();
    }
    return sb;
}

static VSS_Value builtin_secret_random(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__secret_random expects byte length"); return vss_value_new_empty();
    }
    double sz_d = args[0].as.number;
    if (!isfinite(sz_d) || sz_d <= 0 || sz_d > 65536) {
        *err = true; *msg = safe_strdup("__secret_random size out of range (1..65536)"); return vss_value_new_empty();
    }
    size_t sz = (size_t)sz_d;
    VSS_Value sb = vss_value_new_secret_buffer(sz);
    if (!sb.as.buffer || !sb.as.buffer->data || !vss_csprng(sb.as.buffer->data, sz)) {
        vss_value_release(sb);
        *err = true; *msg = safe_strdup("CSPRNG failure in __secret_random"); return vss_value_new_empty();
    }
    return sb;
}

static VSS_Value builtin_secret_from_hex(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__secret_from_hex expects hex string"); return vss_value_new_empty();
    }
    const char *hex = args[0].as.string->chars;
    if (!hex) {
        *err = true; *msg = safe_strdup("Invalid NULL hex string in __secret_from_hex"); return vss_value_new_empty();
    }
    size_t hlen = strlen(hex);
    if (hlen % 2 != 0 || hlen > 2097152) {
        *err = true; *msg = safe_strdup("Invalid hex length for __secret_from_hex"); return vss_value_new_empty();
    }
    size_t blen = hlen / 2;
    VSS_Value sb = vss_value_new_secret_buffer(blen);
    if (blen > 0 && !vss_hex_decode(hex, sb.as.buffer->data, blen)) {
        vss_value_release(sb);
        *err = true; *msg = safe_strdup("Invalid hex characters in __secret_from_hex"); return vss_value_new_empty();
    }
    return sb;
}

static VSS_Value builtin_secret_to_hex(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_BUFFER || !args[0].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__secret_to_hex expects SecretBuffer"); return vss_value_new_empty();
    }
    VSS_ValBuffer *b = args[0].as.buffer;
    if (b->size == 0) return vss_value_new_string("");
    char *hex = (char *)malloc(b->size * 2 + 1);
    if (!hex) {
        *err = true; *msg = safe_strdup("OOM in __secret_to_hex"); return vss_value_new_empty();
    }
    vss_hex_encode(b->data, b->size, hex);
    VSS_Value res = vss_value_new_string(hex);
    vss_secure_zero(hex, b->size * 2 + 1);
    free(hex);
    return res;
}

static VSS_Value builtin_secret_wipe(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_BUFFER || !args[0].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__secret_wipe expects SecretBuffer"); return vss_value_new_empty();
    }
    VSS_ValBuffer *b = args[0].as.buffer;
    if (b->data && b->capacity > 0) {
        vss_secure_zero(b->data, b->capacity);
    }
    b->size = 0;
    return vss_value_new_bool(true);
}

static VSS_Value builtin_secret_len(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_BUFFER || !args[0].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__secret_len expects SecretBuffer"); return vss_value_new_empty();
    }
    return vss_value_new_number((double)args[0].as.buffer->size);
}

static VSS_Value builtin_secret_ct_equal(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_BUFFER || args[1].type != VSS_VAL_BUFFER ||
        !args[0].as.buffer->is_secret || !args[1].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__secret_ct_equal expects two SecretBuffers"); return vss_value_new_empty();
    }
    VSS_ValBuffer *a = args[0].as.buffer;
    VSS_ValBuffer *b = args[1].as.buffer;
    if (a->size != b->size) return vss_value_new_bool(false);
    return vss_value_new_bool(vss_ct_memeq(a->data, b->data, a->size));
}

static VSS_Value builtin_pqc_kem_keygen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    uint8_t pk[VSS_MLKEM768_PK_BYTES], sk[VSS_MLKEM768_SK_BYTES];
    if (!vss_mlkem768_keygen(pk, sk)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("ML-KEM-768 keygen failed"); return vss_value_new_empty();
    }
    char *pk_hex = (char *)malloc(VSS_MLKEM768_PK_BYTES * 2 + 1);
    char *sk_hex = (char *)malloc(VSS_MLKEM768_SK_BYTES * 2 + 1);
    if (!pk_hex || !sk_hex) {
        free(pk_hex); free(sk_hex);
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("OOM in ML-KEM-768 keygen"); return vss_value_new_empty();
    }
    vss_hex_encode(pk, VSS_MLKEM768_PK_BYTES, pk_hex);
    vss_hex_encode(sk, VSS_MLKEM768_SK_BYTES, sk_hex);
    vss_secure_zero(sk, sizeof(sk));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    pqc_map_set_str(m.as.map, "secret_key", sk_hex);
    vss_secure_zero(sk_hex, VSS_MLKEM768_SK_BYTES * 2 + 1);
    free(pk_hex); free(sk_hex);
    return m;
}

static VSS_Value builtin_pqc_kem_encaps(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_kem_encaps expects public_key hex"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLKEM768_PK_BYTES], ct[VSS_MLKEM768_CT_BYTES], ss[VSS_MLKEM768_SS_BYTES];
    if (!vss_hex_decode(args[0].as.string->chars, pk, VSS_MLKEM768_PK_BYTES)) {
        *err = true; *msg = safe_strdup("Invalid ML-KEM-768 public_key hex"); return vss_value_new_empty();
    }
    if (!vss_mlkem768_encaps(ct, ss, pk)) {
        vss_secure_zero(ss, sizeof(ss));
        *err = true; *msg = safe_strdup("ML-KEM-768 encaps failed"); return vss_value_new_empty();
    }
    char *ct_hex = (char *)malloc(VSS_MLKEM768_CT_BYTES * 2 + 1);
    if (!ct_hex) {
        vss_secure_zero(ss, sizeof(ss));
        *err = true; *msg = safe_strdup("OOM in ML-KEM-768 encaps"); return vss_value_new_empty();
    }
    char ss_hex[VSS_MLKEM768_SS_BYTES * 2 + 1];
    vss_hex_encode(ct, VSS_MLKEM768_CT_BYTES, ct_hex);
    vss_hex_encode(ss, VSS_MLKEM768_SS_BYTES, ss_hex);
    vss_secure_zero(ss, sizeof(ss));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "ciphertext", ct_hex);
    pqc_map_set_str(m.as.map, "shared_secret", ss_hex);
    vss_secure_zero(ss_hex, sizeof(ss_hex));
    free(ct_hex);
    return m;
}

static VSS_Value builtin_pqc_kem_decaps(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_kem_decaps expects ciphertext hex and secret_key hex"); return vss_value_new_empty();
    }
    uint8_t ct[VSS_MLKEM768_CT_BYTES], sk[VSS_MLKEM768_SK_BYTES], ss[VSS_MLKEM768_SS_BYTES];
    if (!vss_hex_decode(args[0].as.string->chars, ct, VSS_MLKEM768_CT_BYTES) ||
        !vss_hex_decode(args[1].as.string->chars, sk, VSS_MLKEM768_SK_BYTES)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Invalid ML-KEM-768 ciphertext or secret_key hex"); return vss_value_new_empty();
    }
    bool ok = vss_mlkem768_decaps(ss, ct, sk);
    vss_secure_zero(sk, sizeof(sk));
    if (!ok) {
        vss_secure_zero(ss, sizeof(ss));
        *err = true; *msg = safe_strdup("ML-KEM-768 decaps failed"); return vss_value_new_empty();
    }
    char ss_hex[VSS_MLKEM768_SS_BYTES * 2 + 1];
    vss_hex_encode(ss, VSS_MLKEM768_SS_BYTES, ss_hex);
    vss_secure_zero(ss, sizeof(ss));
    VSS_Value res = vss_value_new_string(ss_hex);
    vss_secure_zero(ss_hex, sizeof(ss_hex));
    return res;
}

static VSS_Value builtin_pqc_sign_keygen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    uint8_t pk[VSS_PQSIG_PK_BYTES], sk[VSS_PQSIG_SK_BYTES];
    if (!vss_pqsig_keygen(pk, sk)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("PQ signature keygen failed"); return vss_value_new_empty();
    }
    char pk_hex[VSS_PQSIG_PK_BYTES * 2 + 1], sk_hex[VSS_PQSIG_SK_BYTES * 2 + 1];
    vss_hex_encode(pk, VSS_PQSIG_PK_BYTES, pk_hex);
    vss_hex_encode(sk, VSS_PQSIG_SK_BYTES, sk_hex);
    vss_secure_zero(sk, sizeof(sk));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    pqc_map_set_str(m.as.map, "secret_key", sk_hex);
    vss_secure_zero(sk_hex, sizeof(sk_hex));
    return m;
}

static VSS_Value builtin_pqc_sign(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_sign expects message string and secret_key hex"); return vss_value_new_empty();
    }
    uint8_t sk[VSS_PQSIG_SK_BYTES];
    if (!vss_hex_decode(args[1].as.string->chars, sk, VSS_PQSIG_SK_BYTES)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Invalid PQ signing secret_key hex"); return vss_value_new_empty();
    }
    uint8_t *sig = (uint8_t *)malloc(VSS_PQSIG_SIG_BYTES);
    char *sig_hex = (char *)malloc(VSS_PQSIG_SIG_BYTES * 2 + 1);
    if (!sig || !sig_hex) {
        free(sig); free(sig_hex); vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }
    const char *m = args[0].as.string->chars;
    bool ok = vss_pqsig_sign(sig, (const uint8_t *)m, strlen(m), sk);
    vss_secure_zero(sk, sizeof(sk));
    if (!ok) {
        free(sig); free(sig_hex); *err = true; *msg = safe_strdup("PQ sign failed"); return vss_value_new_empty();
    }
    vss_hex_encode(sig, VSS_PQSIG_SIG_BYTES, sig_hex);
    VSS_Value res = vss_value_new_string(sig_hex);
    free(sig); free(sig_hex);
    return res;
}

static VSS_Value builtin_pqc_verify(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_verify expects message, signature hex, and public_key hex"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_PQSIG_PK_BYTES];
    if (!vss_hex_decode(args[2].as.string->chars, pk, VSS_PQSIG_PK_BYTES)) {
        return vss_value_new_bool(false);
    }
    uint8_t *sig = (uint8_t *)malloc(VSS_PQSIG_SIG_BYTES);
    if (!sig) return vss_value_new_bool(false);
    if (!vss_hex_decode(args[1].as.string->chars, sig, VSS_PQSIG_SIG_BYTES)) {
        free(sig);
        return vss_value_new_bool(false);
    }
    const char *m = args[0].as.string->chars;
    bool ok = vss_pqsig_verify(sig, (const uint8_t *)m, strlen(m), pk);
    free(sig);
    return vss_value_new_bool(ok);
}

static VSS_Value builtin_pqc_encrypt(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_encrypt expects 32-byte key hex, plaintext, and optional aad"); return vss_value_new_empty();
    }
    uint8_t key[32], nonce[24], tag[32];
    if (!vss_hex_decode(args[0].as.string->chars, key, 32) || !vss_csprng(nonce, 24)) {
        *err = true; *msg = safe_strdup("Invalid key hex (expected 64 hex chars) or CSPRNG error"); return vss_value_new_empty();
    }
    const char *pt = args[1].as.string->chars;
    size_t pt_len = strlen(pt);
    const char *aad = (arg_count >= 3 && args[2].type == VSS_VAL_STRING) ? args[2].as.string->chars : "";
    uint8_t *ct = pt_len ? (uint8_t *)malloc(pt_len) : NULL;
    char *ct_hex = (char *)malloc(pt_len * 2 + 1);
    if ((pt_len && !ct) || !ct_hex || !vss_pqaead_encrypt(key, nonce, (const uint8_t *)pt, pt_len, (const uint8_t *)aad, strlen(aad), ct, tag)) {
        free(ct); free(ct_hex); *err = true; *msg = safe_strdup("PQ AEAD encrypt failed"); return vss_value_new_empty();
    }
    vss_hex_encode(ct, pt_len, ct_hex);
    char nonce_hex[49], tag_hex[65];
    vss_hex_encode(nonce, 24, nonce_hex);
    vss_hex_encode(tag, 32, tag_hex);
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "nonce", nonce_hex);
    pqc_map_set_str(m.as.map, "ciphertext", ct_hex);
    pqc_map_set_str(m.as.map, "tag", tag_hex);
    free(ct); free(ct_hex);
    return m;
}

static VSS_Value builtin_pqc_decrypt(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 4 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING ||
        args[2].type != VSS_VAL_STRING || args[3].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_decrypt expects key_hex, nonce_hex, ct_hex, tag_hex [, aad]"); return vss_value_new_empty();
    }
    uint8_t key[32], nonce[24], tag[32];
    if (!vss_hex_decode(args[0].as.string->chars, key, 32) ||
        !vss_hex_decode(args[1].as.string->chars, nonce, 24) ||
        !vss_hex_decode(args[3].as.string->chars, tag, 32)) {
        *err = true; *msg = safe_strdup("Invalid key, nonce, or tag hex"); return vss_value_new_empty();
    }
    const char *ct_hex = args[2].as.string->chars;
    size_t ct_hex_len = strlen(ct_hex);
    if (ct_hex_len % 2 != 0) {
        *err = true; *msg = safe_strdup("Invalid ciphertext hex length"); return vss_value_new_empty();
    }
    size_t ct_len = ct_hex_len / 2;
    uint8_t *ct = ct_len ? (uint8_t *)malloc(ct_len) : NULL;
    char *pt = (char *)malloc(ct_len + 1);
    if ((ct_len && !ct) || !pt || (ct_len && !vss_hex_decode(ct_hex, ct, ct_len))) {
        free(ct); free(pt); *err = true; *msg = safe_strdup("Invalid ciphertext hex"); return vss_value_new_empty();
    }
    const char *aad = (arg_count >= 5 && args[4].type == VSS_VAL_STRING) ? args[4].as.string->chars : "";
    bool ok = vss_pqaead_decrypt(key, nonce, ct, ct_len, (const uint8_t *)aad, strlen(aad), tag, (uint8_t *)pt);
    vss_secure_zero(key, sizeof(key));
    free(ct);
    if (!ok) {
        vss_secure_zero(pt, ct_len + 1);
        free(pt);
        *err = true; *msg = safe_strdup("PQ AEAD authentication tag verification failed");
        return vss_value_new_empty();
    }
    pt[ct_len] = '\0';
    VSS_Value res = vss_value_new_string(pt);
    vss_secure_zero(pt, ct_len + 1);
    free(pt);
    return res;
}

static VSS_Value builtin_crypto_sha384(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("sha384 expects text string"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t digest[48];
    char hex[97];
    vss_sha384((const uint8_t *)text, strlen(text), digest);
    vss_hex_encode(digest, 48, hex);
    return vss_value_new_string(hex);
}

static VSS_Value builtin_crypto_sha512(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("sha512 expects text string"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t digest[64];
    char hex[129];
    vss_sha512((const uint8_t *)text, strlen(text), digest);
    vss_hex_encode(digest, 64, hex);
    return vss_value_new_string(hex);
}

static VSS_Value builtin_crypto_shake128(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("shake128 expects (text, out_bytes)"); return vss_value_new_empty();
    }
    int out_len = (int)args[1].as.number;
    if (out_len <= 0 || out_len > 4096) {
        *err = true; *msg = safe_strdup("shake128 out_bytes must be 1..4096"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t *out = (uint8_t *)malloc((size_t)out_len);
    char *hex = (char *)malloc((size_t)out_len * 2 + 1);
    if (!out || !hex) { free(out); free(hex); *err = true; *msg = safe_strdup("OOM"); return vss_value_new_empty(); }
    vss_shake128((const uint8_t *)text, strlen(text), out, (size_t)out_len);
    vss_hex_encode(out, (size_t)out_len, hex);
    VSS_Value res = vss_value_new_string(hex);
    free(out); free(hex);
    return res;
}

static VSS_Value builtin_crypto_shake256(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("shake256 expects (text, out_bytes)"); return vss_value_new_empty();
    }
    int out_len = (int)args[1].as.number;
    if (out_len <= 0 || out_len > 4096) {
        *err = true; *msg = safe_strdup("shake256 out_bytes must be 1..4096"); return vss_value_new_empty();
    }
    const char *text = args[0].as.string->chars;
    uint8_t *out = (uint8_t *)malloc((size_t)out_len);
    char *hex = (char *)malloc((size_t)out_len * 2 + 1);
    if (!out || !hex) { free(out); free(hex); *err = true; *msg = safe_strdup("OOM"); return vss_value_new_empty(); }
    vss_shake256((const uint8_t *)text, strlen(text), out, (size_t)out_len);
    vss_hex_encode(out, (size_t)out_len, hex);
    VSS_Value res = vss_value_new_string(hex);
    free(out); free(hex);
    return res;
}

static bool mlkem_sizes(int level, size_t *pk, size_t *sk, size_t *ct) {
    if (level == 512) { *pk = VSS_MLKEM512_PK_BYTES; *sk = VSS_MLKEM512_SK_BYTES; *ct = VSS_MLKEM512_CT_BYTES; return true; }
    if (level == 768) { *pk = VSS_MLKEM768_PK_BYTES; *sk = VSS_MLKEM768_SK_BYTES; *ct = VSS_MLKEM768_CT_BYTES; return true; }
    if (level == 1024) { *pk = VSS_MLKEM1024_PK_BYTES; *sk = VSS_MLKEM1024_SK_BYTES; *ct = VSS_MLKEM1024_CT_BYTES; return true; }
    return false;
}

static VSS_Value builtin_pqc_mlkem_keygen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__pqc_mlkem_keygen expects level (512, 768, or 1024)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, ct_len;
    if (!mlkem_sizes(level, &pk_len, &sk_len, &ct_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-KEM level (use 512, 768, or 1024)"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLKEM1024_PK_BYTES], sk[VSS_MLKEM1024_SK_BYTES];
    if (!vss_mlkem_keygen(level, pk, sk)) {
        *err = true; *msg = safe_strdup("ML-KEM keygen failed"); return vss_value_new_empty();
    }
    char *pk_hex = (char *)malloc(pk_len * 2 + 1);
    char *sk_hex = (char *)malloc(sk_len * 2 + 1);
    vss_hex_encode(pk, pk_len, pk_hex);
    vss_hex_encode(sk, sk_len, sk_hex);
    vss_secure_zero(sk, sizeof(sk));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    pqc_map_set_str(m.as.map, "secret_key", sk_hex);
    vss_secure_zero(sk_hex, sk_len * 2 + 1);
    free(pk_hex); free(sk_hex);
    return m;
}

static VSS_Value builtin_pqc_mlkem_encaps(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_mlkem_encaps expects (level, public_key_hex)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, ct_len;
    if (!mlkem_sizes(level, &pk_len, &sk_len, &ct_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-KEM level"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLKEM1024_PK_BYTES], ct[VSS_MLKEM1024_CT_BYTES], ss[32];
    if (!vss_hex_decode(args[1].as.string->chars, pk, pk_len)) {
        *err = true; *msg = safe_strdup("Invalid ML-KEM public_key hex"); return vss_value_new_empty();
    }
    if (!vss_mlkem_encaps(level, ct, ss, pk)) {
        *err = true; *msg = safe_strdup("ML-KEM encapsulation failed (invalid encapsulation key modulus)"); return vss_value_new_empty();
    }
    char *ct_hex = (char *)malloc(ct_len * 2 + 1);
    char ss_hex[65];
    vss_hex_encode(ct, ct_len, ct_hex);
    vss_hex_encode(ss, 32, ss_hex);
    vss_secure_zero(ss, sizeof(ss));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "ciphertext", ct_hex);
    pqc_map_set_str(m.as.map, "shared_secret", ss_hex);
    vss_secure_zero(ss_hex, sizeof(ss_hex));
    free(ct_hex);
    return m;
}

static VSS_Value builtin_pqc_mlkem_decaps(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_mlkem_decaps expects (level, ct_hex, sk_hex)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, ct_len;
    if (!mlkem_sizes(level, &pk_len, &sk_len, &ct_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-KEM level"); return vss_value_new_empty();
    }
    uint8_t ct[VSS_MLKEM1024_CT_BYTES], sk[VSS_MLKEM1024_SK_BYTES], ss[32];
    if (!vss_hex_decode(args[1].as.string->chars, ct, ct_len) ||
        !vss_hex_decode(args[2].as.string->chars, sk, sk_len)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Invalid ML-KEM ciphertext or secret_key hex"); return vss_value_new_empty();
    }
    bool ok = vss_mlkem_decaps(level, ss, ct, sk);
    vss_secure_zero(sk, sizeof(sk));
    if (!ok) {
        *err = true; *msg = safe_strdup("ML-KEM decapsulation failed (invalid decapsulation key)"); return vss_value_new_empty();
    }
    char ss_hex[65];
    vss_hex_encode(ss, 32, ss_hex);
    vss_secure_zero(ss, sizeof(ss));
    VSS_Value res = vss_value_new_string(ss_hex);
    vss_secure_zero(ss_hex, sizeof(ss_hex));
    return res;
}

static bool mldsa_sizes(int level, size_t *pk, size_t *sk, size_t *sig) {
    if (level == 44) { *pk = VSS_MLDSA44_PK_BYTES; *sk = VSS_MLDSA44_SK_BYTES; *sig = VSS_MLDSA44_SIG_BYTES; return true; }
    if (level == 65) { *pk = VSS_MLDSA65_PK_BYTES; *sk = VSS_MLDSA65_SK_BYTES; *sig = VSS_MLDSA65_SIG_BYTES; return true; }
    if (level == 87) { *pk = VSS_MLDSA87_PK_BYTES; *sk = VSS_MLDSA87_SK_BYTES; *sig = VSS_MLDSA87_SIG_BYTES; return true; }
    return false;
}

static VSS_Value builtin_pqc_mldsa_keygen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__pqc_mldsa_keygen expects level (44, 65, or 87)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, sig_len;
    if (!mldsa_sizes(level, &pk_len, &sk_len, &sig_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-DSA level (use 44, 65, or 87)"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLDSA87_PK_BYTES], sk[VSS_MLDSA87_SK_BYTES];
    if (!vss_mldsa_keygen(level, pk, sk)) {
        *err = true; *msg = safe_strdup("ML-DSA keygen failed"); return vss_value_new_empty();
    }
    char *pk_hex = (char *)malloc(pk_len * 2 + 1);
    char *sk_hex = (char *)malloc(sk_len * 2 + 1);
    vss_hex_encode(pk, pk_len, pk_hex);
    vss_hex_encode(sk, sk_len, sk_hex);
    vss_secure_zero(sk, sizeof(sk));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    pqc_map_set_str(m.as.map, "secret_key", sk_hex);
    vss_secure_zero(sk_hex, sk_len * 2 + 1);
    free(pk_hex); free(sk_hex);
    return m;
}

static VSS_Value builtin_pqc_mldsa_sign(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 3 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_mldsa_sign expects (level, message, secret_key_hex, [ctx])"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, sig_max;
    if (!mldsa_sizes(level, &pk_len, &sk_len, &sig_max)) {
        *err = true; *msg = safe_strdup("Unsupported ML-DSA level"); return vss_value_new_empty();
    }
    uint8_t sk[VSS_MLDSA87_SK_BYTES], sig[VSS_MLDSA87_SIG_BYTES], rnd[32];
    if (!vss_hex_decode(args[2].as.string->chars, sk, sk_len)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Invalid ML-DSA secret_key hex"); return vss_value_new_empty();
    }
    const char *ctx = (arg_count >= 4 && args[3].type == VSS_VAL_STRING) ? args[3].as.string->chars : "";
    size_t sig_len = 0;
    if (!vss_csprng(rnd, 32) ||
        !vss_mldsa_sign_internal(level, sig, &sig_len,
                                 (const uint8_t *)args[1].as.string->chars, strlen(args[1].as.string->chars),
                                 (const uint8_t *)ctx, strlen(ctx), rnd, sk)) {
        vss_secure_zero(sk, sizeof(sk)); vss_secure_zero(rnd, sizeof(rnd));
        *err = true; *msg = safe_strdup("ML-DSA sign failed"); return vss_value_new_empty();
    }
    vss_secure_zero(sk, sizeof(sk)); vss_secure_zero(rnd, sizeof(rnd));
    char *sig_hex = (char *)malloc(sig_len * 2 + 1);
    if (!sig_hex) {
        *err = true; *msg = safe_strdup("OOM in ML-DSA sign"); return vss_value_new_empty();
    }
    vss_hex_encode(sig, sig_len, sig_hex);
    VSS_Value res = vss_value_new_string(sig_hex);
    free(sig_hex);
    return res;
}

static VSS_Value builtin_pqc_mldsa_verify(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 4 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING ||
        args[2].type != VSS_VAL_STRING || args[3].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_mldsa_verify expects (level, message, sig_hex, pk_hex, [ctx])"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, sig_len;
    if (!mldsa_sizes(level, &pk_len, &sk_len, &sig_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-DSA level"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLDSA87_PK_BYTES], sig[VSS_MLDSA87_SIG_BYTES];
    if (!vss_hex_decode(args[2].as.string->chars, sig, sig_len) ||
        !vss_hex_decode(args[3].as.string->chars, pk, pk_len)) {
        return vss_value_new_bool(false);
    }
    const char *ctx = (arg_count >= 5 && args[4].type == VSS_VAL_STRING) ? args[4].as.string->chars : "";
    bool ok = vss_mldsa_verify(level, sig, sig_len,
                               (const uint8_t *)args[1].as.string->chars, strlen(args[1].as.string->chars),
                               (const uint8_t *)ctx, strlen(ctx), pk);
    return vss_value_new_bool(ok);
}

static bool slhdsa_parse_param(const char *name, VSS_SlhDsaParam *out, size_t *sig_len) {
    if (!name) return false;
    if (strcmp(name, "shake-128s") == 0) { *out = VSS_SLHDSA_SHAKE_128S; *sig_len = VSS_SLHDSA_SHAKE_128S_SIG_BYTES; return true; }
    if (strcmp(name, "shake-128f") == 0) { *out = VSS_SLHDSA_SHAKE_128F; *sig_len = VSS_SLHDSA_SHAKE_128F_SIG_BYTES; return true; }
    if (strcmp(name, "sha2-128s") == 0)  { *out = VSS_SLHDSA_SHA2_128S;  *sig_len = VSS_SLHDSA_SHAKE_128S_SIG_BYTES; return true; }
    if (strcmp(name, "sha2-128f") == 0)  { *out = VSS_SLHDSA_SHA2_128F;  *sig_len = VSS_SLHDSA_SHAKE_128F_SIG_BYTES; return true; }
    return false;
}

static VSS_Value builtin_pqc_slhdsa_keygen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_slhdsa_keygen expects param name (shake-128s/128f, sha2-128s/128f)"); return vss_value_new_empty();
    }
    VSS_SlhDsaParam param; size_t sig_len;
    if (!slhdsa_parse_param(args[0].as.string->chars, &param, &sig_len)) {
        *err = true; *msg = safe_strdup("Unsupported SLH-DSA parameter set"); return vss_value_new_empty();
    }
    uint8_t pk[32], sk[64];
    if (!vss_slhdsa_keygen(param, pk, sk)) {
        *err = true; *msg = safe_strdup("SLH-DSA keygen failed"); return vss_value_new_empty();
    }
    char pk_hex[65], sk_hex[129];
    vss_hex_encode(pk, 32, pk_hex);
    vss_hex_encode(sk, 64, sk_hex);
    vss_secure_zero(sk, sizeof(sk));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    pqc_map_set_str(m.as.map, "secret_key", sk_hex);
    vss_secure_zero(sk_hex, sizeof(sk_hex));
    return m;
}

static VSS_Value builtin_pqc_slhdsa_sign(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 3 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_slhdsa_sign expects (param, message, sk_hex, [ctx])"); return vss_value_new_empty();
    }
    VSS_SlhDsaParam param; size_t sig_max;
    if (!slhdsa_parse_param(args[0].as.string->chars, &param, &sig_max)) {
        *err = true; *msg = safe_strdup("Unsupported SLH-DSA parameter set"); return vss_value_new_empty();
    }
    uint8_t sk[64], addrnd[16];
    if (!vss_hex_decode(args[2].as.string->chars, sk, 64)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Invalid SLH-DSA secret_key hex"); return vss_value_new_empty();
    }
    uint8_t *sig = (uint8_t *)malloc(sig_max);
    if (!sig) { vss_secure_zero(sk, 64); *err = true; *msg = safe_strdup("OOM"); return vss_value_new_empty(); }
    const char *ctx = (arg_count >= 4 && args[3].type == VSS_VAL_STRING) ? args[3].as.string->chars : "";
    size_t sig_len = 0;
    if (!vss_csprng(addrnd, 16) ||
        !vss_slhdsa_sign_internal(param, sig, &sig_len,
                                  (const uint8_t *)args[1].as.string->chars, strlen(args[1].as.string->chars),
                                  (const uint8_t *)ctx, strlen(ctx), addrnd, sk)) {
        free(sig); vss_secure_zero(sk, 64); vss_secure_zero(addrnd, 16);
        *err = true; *msg = safe_strdup("SLH-DSA sign failed"); return vss_value_new_empty();
    }
    vss_secure_zero(sk, 64); vss_secure_zero(addrnd, 16);
    char *sig_hex = (char *)malloc(sig_len * 2 + 1);
    if (!sig_hex) {
        free(sig);
        *err = true; *msg = safe_strdup("OOM in SLH-DSA sign"); return vss_value_new_empty();
    }
    vss_hex_encode(sig, sig_len, sig_hex);
    free(sig);
    VSS_Value res = vss_value_new_string(sig_hex);
    free(sig_hex);
    return res;
}

static VSS_Value builtin_pqc_slhdsa_verify(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 4 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING ||
        args[2].type != VSS_VAL_STRING || args[3].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_slhdsa_verify expects (param, message, sig_hex, pk_hex, [ctx])"); return vss_value_new_empty();
    }
    VSS_SlhDsaParam param; size_t sig_len;
    if (!slhdsa_parse_param(args[0].as.string->chars, &param, &sig_len)) {
        *err = true; *msg = safe_strdup("Unsupported SLH-DSA parameter set"); return vss_value_new_empty();
    }
    uint8_t pk[32];
    uint8_t *sig = (uint8_t *)malloc(sig_len);
    if (!sig) { *err = true; *msg = safe_strdup("OOM"); return vss_value_new_empty(); }
    if (!vss_hex_decode(args[2].as.string->chars, sig, sig_len) ||
        !vss_hex_decode(args[3].as.string->chars, pk, 32)) {
        free(sig);
        return vss_value_new_bool(false);
    }
    const char *ctx = (arg_count >= 5 && args[4].type == VSS_VAL_STRING) ? args[4].as.string->chars : "";
    bool ok = vss_slhdsa_verify(param, sig, sig_len,
                                (const uint8_t *)args[1].as.string->chars, strlen(args[1].as.string->chars),
                                (const uint8_t *)ctx, strlen(ctx), pk);
    free(sig);
    return vss_value_new_bool(ok);
}

static VSS_Value builtin_pqc_hybrid_keygen(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)arg_count; (void)args;
    uint8_t pk[VSS_HYBRID_PK_BYTES], sk[VSS_HYBRID_SK_BYTES];
    if (!vss_hybrid_kem_keygen(pk, sk)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Hybrid KEM keygen failed"); return vss_value_new_empty();
    }
    char *pk_hex = (char *)malloc(VSS_HYBRID_PK_BYTES * 2 + 1);
    char *sk_hex = (char *)malloc(VSS_HYBRID_SK_BYTES * 2 + 1);
    if (!pk_hex || !sk_hex) {
        free(pk_hex); free(sk_hex);
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("OOM in Hybrid KEM keygen"); return vss_value_new_empty();
    }
    vss_hex_encode(pk, VSS_HYBRID_PK_BYTES, pk_hex);
    vss_hex_encode(sk, VSS_HYBRID_SK_BYTES, sk_hex);
    vss_secure_zero(sk, sizeof(sk));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    pqc_map_set_str(m.as.map, "secret_key", sk_hex);
    vss_secure_zero(sk_hex, VSS_HYBRID_SK_BYTES * 2 + 1);
    free(pk_hex); free(sk_hex);
    return m;
}

static VSS_Value builtin_pqc_hybrid_encaps(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_hybrid_encaps expects public_key_hex"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_HYBRID_PK_BYTES], ct[VSS_HYBRID_CT_BYTES], ss[32];
    if (!vss_hex_decode(args[0].as.string->chars, pk, VSS_HYBRID_PK_BYTES)) {
        *err = true; *msg = safe_strdup("Invalid Hybrid public_key hex"); return vss_value_new_empty();
    }
    if (!vss_hybrid_kem_encaps(ct, ss, pk)) {
        vss_secure_zero(ss, sizeof(ss));
        *err = true; *msg = safe_strdup("Hybrid KEM encapsulation failed"); return vss_value_new_empty();
    }
    char *ct_hex = (char *)malloc(VSS_HYBRID_CT_BYTES * 2 + 1);
    if (!ct_hex) {
        vss_secure_zero(ss, sizeof(ss));
        *err = true; *msg = safe_strdup("OOM in Hybrid KEM encaps"); return vss_value_new_empty();
    }
    char ss_hex[65];
    vss_hex_encode(ct, VSS_HYBRID_CT_BYTES, ct_hex);
    vss_hex_encode(ss, 32, ss_hex);
    vss_secure_zero(ss, sizeof(ss));
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "ciphertext", ct_hex);
    pqc_map_set_str(m.as.map, "shared_secret", ss_hex);
    vss_secure_zero(ss_hex, sizeof(ss_hex));
    free(ct_hex);
    return m;
}

static VSS_Value builtin_pqc_hybrid_decaps(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_hybrid_decaps expects (ct_hex, sk_hex)"); return vss_value_new_empty();
    }
    uint8_t ct[VSS_HYBRID_CT_BYTES], sk[VSS_HYBRID_SK_BYTES], ss[32];
    if (!vss_hex_decode(args[0].as.string->chars, ct, VSS_HYBRID_CT_BYTES) ||
        !vss_hex_decode(args[1].as.string->chars, sk, VSS_HYBRID_SK_BYTES)) {
        vss_secure_zero(sk, sizeof(sk));
        *err = true; *msg = safe_strdup("Invalid Hybrid ciphertext or secret_key hex"); return vss_value_new_empty();
    }
    bool ok = vss_hybrid_kem_decaps(ss, ct, sk);
    vss_secure_zero(sk, sizeof(sk));
    if (!ok) {
        vss_secure_zero(ss, sizeof(ss));
        *err = true; *msg = safe_strdup("Hybrid KEM decapsulation failed"); return vss_value_new_empty();
    }
    char ss_hex[65];
    vss_hex_encode(ss, 32, ss_hex);
    vss_secure_zero(ss, sizeof(ss));
    VSS_Value res = vss_value_new_string(ss_hex);
    vss_secure_zero(ss_hex, sizeof(ss_hex));
    return res;
}

/* SecretBuffer-native ML-KEM APIs (SB-01/SB-02: never materialize VSS_ValString secrets) */
static VSS_Value builtin_pqc_mlkem_keygen_secret(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("__pqc_mlkem_keygen_secret expects level (512, 768, or 1024)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, ct_len;
    if (!mlkem_sizes(level, &pk_len, &sk_len, &ct_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-KEM level"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLKEM1024_PK_BYTES];
    VSS_Value sk_sb = vss_value_new_secret_buffer(sk_len);
    if (!sk_sb.as.buffer || !sk_sb.as.buffer->data || !vss_mlkem_keygen(level, pk, sk_sb.as.buffer->data)) {
        vss_value_release(sk_sb);
        *err = true; *msg = safe_strdup("ML-KEM secret keygen failed"); return vss_value_new_empty();
    }
    char *pk_hex = (char *)malloc(pk_len * 2 + 1);
    if (!pk_hex) {
        vss_value_release(sk_sb);
        *err = true; *msg = safe_strdup("OOM"); return vss_value_new_empty();
    }
    vss_hex_encode(pk, pk_len, pk_hex);
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "public_key", pk_hex);
    free(pk_hex);
    VSS_ValMap *mm = m.as.map;
    mm->entries = realloc(mm->entries, sizeof(VSS_ValMapEntry) * (mm->count + 1));
    mm->entries[mm->count].key = safe_strdup("secret_key");
    mm->entries[mm->count].value = sk_sb;
    vss_value_retain(sk_sb);
    mm->count++;
    vss_value_release(sk_sb);
    return m;
}

static VSS_Value builtin_pqc_mlkem_encaps_secret(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__pqc_mlkem_encaps_secret expects (level, public_key_hex)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, ct_len;
    if (!mlkem_sizes(level, &pk_len, &sk_len, &ct_len)) {
        *err = true; *msg = safe_strdup("Unsupported ML-KEM level"); return vss_value_new_empty();
    }
    uint8_t pk[VSS_MLKEM1024_PK_BYTES], ct[VSS_MLKEM1024_CT_BYTES];
    if (!vss_hex_decode(args[1].as.string->chars, pk, pk_len)) {
        *err = true; *msg = safe_strdup("Invalid ML-KEM public_key hex"); return vss_value_new_empty();
    }
    VSS_Value ss_sb = vss_value_new_secret_buffer(32);
    if (!ss_sb.as.buffer || !ss_sb.as.buffer->data || !vss_mlkem_encaps(level, ct, ss_sb.as.buffer->data, pk)) {
        vss_value_release(ss_sb);
        *err = true; *msg = safe_strdup("ML-KEM encaps_secret failed"); return vss_value_new_empty();
    }
    char *ct_hex = (char *)malloc(ct_len * 2 + 1);
    if (!ct_hex) {
        vss_value_release(ss_sb);
        *err = true; *msg = safe_strdup("OOM"); return vss_value_new_empty();
    }
    vss_hex_encode(ct, ct_len, ct_hex);
    VSS_Value m = vss_value_new_map();
    pqc_map_set_str(m.as.map, "ciphertext", ct_hex);
    free(ct_hex);
    VSS_ValMap *mm = m.as.map;
    mm->entries = realloc(mm->entries, sizeof(VSS_ValMapEntry) * (mm->count + 1));
    mm->entries[mm->count].key = safe_strdup("shared_secret");
    mm->entries[mm->count].value = ss_sb;
    vss_value_retain(ss_sb);
    mm->count++;
    vss_value_release(ss_sb);
    return m;
}

static VSS_Value builtin_pqc_mlkem_decaps_secret(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_NUMBER || args[1].type != VSS_VAL_STRING ||
        args[2].type != VSS_VAL_BUFFER || !args[2].as.buffer->is_secret) {
        *err = true; *msg = safe_strdup("__pqc_mlkem_decaps_secret expects (level, ct_hex, sk_secret_buf)"); return vss_value_new_empty();
    }
    int level = (int)args[0].as.number;
    size_t pk_len, sk_len, ct_len;
    if (!mlkem_sizes(level, &pk_len, &sk_len, &ct_len) || args[2].as.buffer->size != sk_len) {
        *err = true; *msg = safe_strdup("Unsupported ML-KEM level or secret_key size mismatch"); return vss_value_new_empty();
    }
    uint8_t ct[VSS_MLKEM1024_CT_BYTES];
    if (!vss_hex_decode(args[1].as.string->chars, ct, ct_len)) {
        *err = true; *msg = safe_strdup("Invalid ML-KEM ciphertext hex"); return vss_value_new_empty();
    }
    VSS_Value ss_sb = vss_value_new_secret_buffer(32);
    if (!ss_sb.as.buffer || !ss_sb.as.buffer->data ||
        !vss_mlkem_decaps(level, ss_sb.as.buffer->data, ct, args[2].as.buffer->data)) {
        vss_value_release(ss_sb);
        *err = true; *msg = safe_strdup("ML-KEM decaps_secret failed"); return vss_value_new_empty();
    }
    return ss_sb;
}

static VSS_Value builtin_type(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1) {
        *err = true; *msg = safe_strdup("__type expects 1 argument"); return vss_value_new_empty();
    }
    switch (args[0].type) {
        case VSS_VAL_NUMBER: return vss_value_new_string("number");
        case VSS_VAL_STRING: return vss_value_new_string("string");
        case VSS_VAL_BOOL: return vss_value_new_string("bool");
        case VSS_VAL_EMPTY: return vss_value_new_string("empty");
        case VSS_VAL_LIST: return vss_value_new_string("list");
        case VSS_VAL_MAP: return vss_value_new_string("map");
        case VSS_VAL_BUFFER: return vss_value_new_string("buffer");
        case VSS_VAL_INSTANCE: return vss_value_new_string("object");
        case VSS_VAL_TASK:
        case VSS_VAL_NATIVE:
        case VSS_VAL_BOUND_NATIVE:
        case VSS_VAL_CLOSURE:
        case VSS_VAL_FUNCTION: return vss_value_new_string("task");
        default: return vss_value_new_string("unknown");
    }
}

static VSS_Value builtin_type_of(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1) {
        *err = true; *msg = safe_strdup("__type_of expects 1 argument"); return vss_value_new_empty();
    }
    switch (args[0].type) {
        case VSS_VAL_NUMBER: return vss_value_new_string("number");
        case VSS_VAL_STRING: return vss_value_new_string("text");
        case VSS_VAL_BOOL: return vss_value_new_string("boolean");
        case VSS_VAL_EMPTY: return vss_value_new_string("empty");
        case VSS_VAL_LIST: return vss_value_new_string("list");
        case VSS_VAL_MAP: return vss_value_new_string("map");
        case VSS_VAL_BUFFER: return vss_value_new_string("buffer");
        case VSS_VAL_INSTANCE: return vss_value_new_string("object");
        case VSS_VAL_TASK:
        case VSS_VAL_NATIVE:
        case VSS_VAL_BOUND_NATIVE:
        case VSS_VAL_CLOSURE:
        case VSS_VAL_FUNCTION: return vss_value_new_string("task");
        default: return vss_value_new_string("unknown");
    }
}

static VSS_Value builtin_map_keys(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("__map_keys expects a map"); return vss_value_new_empty();
    }
    VSS_Value list = vss_value_new_list();
    VSS_ValMap *m = args[0].as.map;
    for (size_t i = 0; i < m->count; i++) {
        VSS_Value k = vss_value_new_string(m->entries[i].key);
        vss_val_list_append(list.as.list, k);
    }
    return list;
}

static VSS_Value builtin_to_number(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1) {
        *err = true; *msg = safe_strdup("__to_number expects 1 argument"); return vss_value_new_empty();
    }
    if (args[0].type == VSS_VAL_NUMBER) return args[0];
    if (args[0].type == VSS_VAL_BOOL) return vss_value_new_number(args[0].as.boolean ? 1.0 : 0.0);
    if (args[0].type == VSS_VAL_STRING) {
        char *endp = NULL;
        double val = strtod(args[0].as.string->chars, &endp);
        if (endp == args[0].as.string->chars) return vss_value_new_number(0.0);
        return vss_value_new_number(val);
    }
    return vss_value_new_number(0.0);
}

// ─────────────────────────────────────────────────────────────────────────────
// BUILT-IN VALUE METHODS (string, list, map, buffer)
// ─────────────────────────────────────────────────────────────────────────────

static bool is_valid_int_index(double num, long long *out) {
    if (!isfinite(num) || num < -9007199254740991.0 || num > 9007199254740991.0) {
        return false;
    }
    *out = (long long)num;
    return true;
}

static size_t clamp_slice_index(long long idx, size_t len) {
    long long eff = (idx < 0) ? ((long long)len + idx) : idx;
    if (eff < 0) eff = 0;
    if ((size_t)eff > len) eff = (long long)len;
    return (size_t)eff;
}

static bool map_set_entry(VSS_ValMap *m, const char *key, VSS_Value val) {
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            vss_value_retain(val);
            vss_value_release(m->entries[i].value);
            m->entries[i].value = val;
            return true;
        }
    }
    VSS_ValMapEntry *ne = realloc(m->entries, sizeof(VSS_ValMapEntry) * (m->count + 1));
    if (!ne) return false;
    m->entries = ne;
    char *kcopy = safe_strdup(key);
    if (!kcopy) return false;
    m->entries[m->count].key = kcopy;
    m->entries[m->count].value = val;
    vss_value_retain(val);
    m->count++;
    return true;
}

// --- String Methods ---

static VSS_Value method_str_is_empty(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("is_empty expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_bool(args[0].as.string->chars[0] == '\0');
}

static VSS_Value method_str_trim_edge(size_t arg_count, VSS_Value *args, bool trim_left, bool trim_right, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("trim method expects no arguments"); return vss_value_new_empty();
    }
    const char *start = args[0].as.string->chars;
    const char *end = start + strlen(start);
    if (trim_left) {
        while (start < end && isspace((unsigned char)*start)) start++;
    }
    if (trim_right) {
        while (end > start && isspace((unsigned char)*(end - 1))) end--;
    }
    size_t len = (size_t)(end - start);
    char *out = (char *)malloc(len + 1);
    if (!out) {
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }
    if (len > 0) memcpy(out, start, len);
    out[len] = '\0';
    VSS_Value res = vss_value_new_string(out);
    free(out);
    return res;
}

static VSS_Value method_str_trim_start(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return method_str_trim_edge(arg_count, args, true, false, err, msg);
}

static VSS_Value method_str_trim_end(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return method_str_trim_edge(arg_count, args, false, true, err, msg);
}

static VSS_Value method_str_split(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count == 2) {
        return builtin_string_split(arg_count, args, err, msg);
    }
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("split expects 0 or 1 string separator"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    VSS_Value list = vss_value_new_list();
    while (*s) {
        while (*s && isspace((unsigned char)*s)) s++;
        if (!*s) break;
        const char *start = s;
        while (*s && !isspace((unsigned char)*s)) s++;
        size_t len = (size_t)(s - start);
        char *part = (char *)malloc(len + 1);
        memcpy(part, start, len);
        part[len] = '\0';
        vss_val_list_append(list.as.list, vss_value_new_string(part));
        free(part);
    }
    return list;
}

static VSS_Value method_str_find(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count == 2) {
        return builtin_string_find(arg_count, args, err, msg);
    }
    if (arg_count != 3 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING || args[2].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("find expects (substring) or (substring, start)"); return vss_value_new_empty();
    }
    long long start_raw = 0;
    if (!is_valid_int_index(args[2].as.number, &start_raw)) {
        *err = true; *msg = safe_strdup("find start index must be a finite integer"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    size_t slen = strlen(s);
    size_t start = clamp_slice_index(start_raw, slen);
    const char *found = strstr(s + start, args[1].as.string->chars);
    if (!found) return vss_value_new_number(-1);
    return vss_value_new_number((double)(found - s));
}

static VSS_Value method_str_contains(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("contains expects a string argument"); return vss_value_new_empty();
    }
    return vss_value_new_bool(strstr(args[0].as.string->chars, args[1].as.string->chars) != NULL);
}

static VSS_Value method_str_starts_with(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("starts_with expects a prefix string"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    const char *pre = args[1].as.string->chars;
    size_t plen = strlen(pre);
    return vss_value_new_bool(strncmp(s, pre, plen) == 0);
}

static VSS_Value method_str_ends_with(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("ends_with expects a suffix string"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    const char *suf = args[1].as.string->chars;
    size_t slen = strlen(s);
    size_t plen = strlen(suf);
    if (plen > slen) return vss_value_new_bool(false);
    return vss_value_new_bool(strcmp(s + slen - plen, suf) == 0);
}

static VSS_Value method_str_substring(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count == 2 && args[0].type == VSS_VAL_STRING && args[1].type == VSS_VAL_NUMBER) {
        VSS_Value full_args[3] = { args[0], args[1], vss_value_new_number((double)strlen(args[0].as.string->chars)) };
        return builtin_string_substring(3, full_args, err, msg);
    }
    return builtin_string_substring(arg_count, args, err, msg);
}

static VSS_Value method_str_slice(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if ((arg_count != 2 && arg_count != 3) || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER ||
        (arg_count == 3 && args[2].type != VSS_VAL_NUMBER)) {
        *err = true; *msg = safe_strdup("slice expects (start) or (start, end)"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    size_t len = strlen(s);
    long long s_raw = 0, e_raw = (long long)len;
    if (!is_valid_int_index(args[1].as.number, &s_raw) ||
        (arg_count == 3 && !is_valid_int_index(args[2].as.number, &e_raw))) {
        *err = true; *msg = safe_strdup("slice indices must be finite integers"); return vss_value_new_empty();
    }
    size_t start = clamp_slice_index(s_raw, len);
    size_t end = (arg_count == 3) ? clamp_slice_index(e_raw, len) : len;
    if (end < start) end = start;
    size_t sub_len = end - start;
    char *buf = (char *)malloc(sub_len + 1);
    if (!buf) {
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }
    if (sub_len > 0) memcpy(buf, s + start, sub_len);
    buf[sub_len] = '\0';
    VSS_Value res = vss_value_new_string(buf);
    free(buf);
    return res;
}

static VSS_Value method_str_repeat(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("repeat expects a numeric count"); return vss_value_new_empty();
    }
    long long n = 0;
    if (!is_valid_int_index(args[1].as.number, &n) || n < 0) {
        *err = true; *msg = safe_strdup("repeat count must be a non-negative integer"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    size_t slen = strlen(s);
    if (n == 0 || slen == 0) return vss_value_new_string("");
    if ((size_t)n > (16u * 1024u * 1024u) / slen) {
        *err = true; *msg = safe_strdup("repeat result exceeds maximum allowed size"); return vss_value_new_empty();
    }
    size_t total = slen * (size_t)n;
    char *buf = (char *)malloc(total + 1);
    if (!buf) {
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }
    for (long long i = 0; i < n; i++) {
        memcpy(buf + (size_t)i * slen, s, slen);
    }
    buf[total] = '\0';
    VSS_Value res = vss_value_new_string(buf);
    free(buf);
    return res;
}

static VSS_Value method_str_chars(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("chars expects no arguments"); return vss_value_new_empty();
    }
    VSS_Value empty_sep = vss_value_new_string("");
    VSS_Value split_args[2] = { args[0], empty_sep };
    VSS_Value res = builtin_string_split(2, split_args, err, msg);
    vss_value_release(empty_sep);
    return res;
}

static VSS_Value method_str_pad_impl(size_t arg_count, VSS_Value *args, bool pad_left, bool *err, char **msg) {
    if ((arg_count != 2 && arg_count != 3) || args[0].type != VSS_VAL_STRING || args[1].type != VSS_VAL_NUMBER ||
        (arg_count == 3 && args[2].type != VSS_VAL_STRING)) {
        *err = true; *msg = safe_strdup("pad expects (width) or (width, fill_string)"); return vss_value_new_empty();
    }
    long long width_raw = 0;
    if (!is_valid_int_index(args[1].as.number, &width_raw)) {
        *err = true; *msg = safe_strdup("pad width must be a finite integer"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    size_t slen = strlen(s);
    if (width_raw <= 0 || (size_t)width_raw <= slen) {
        return vss_value_new_string(s);
    }
    size_t target_len = (size_t)width_raw;
    if (target_len > 16u * 1024u * 1024u) {
        *err = true; *msg = safe_strdup("pad width exceeds maximum allowed size"); return vss_value_new_empty();
    }
    const char *fill = (arg_count == 3) ? args[2].as.string->chars : " ";
    size_t flen = strlen(fill);
    if (flen == 0) return vss_value_new_string(s);

    size_t pad_len = target_len - slen;
    char *buf = (char *)malloc(target_len + 1);
    if (!buf) {
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }
    if (pad_left) {
        for (size_t i = 0; i < pad_len; i++) buf[i] = fill[i % flen];
        memcpy(buf + pad_len, s, slen);
    } else {
        memcpy(buf, s, slen);
        for (size_t i = 0; i < pad_len; i++) buf[slen + i] = fill[i % flen];
    }
    buf[target_len] = '\0';
    VSS_Value res = vss_value_new_string(buf);
    free(buf);
    return res;
}

static VSS_Value method_str_pad_left(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return method_str_pad_impl(arg_count, args, true, err, msg);
}

static VSS_Value method_str_pad_right(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return method_str_pad_impl(arg_count, args, false, err, msg);
}

static VSS_Value method_str_to_number(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("to_number expects no arguments"); return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '\0') {
        *err = true; *msg = safe_strdup("Cannot convert empty string to number"); return vss_value_new_empty();
    }
    char *endp = NULL;
    double val = strtod(s, &endp);
    while (endp && *endp && isspace((unsigned char)*endp)) endp++;
    if (!endp || *endp != '\0') {
        *err = true; *msg = safe_strdup("Invalid numeric string in to_number()"); return vss_value_new_empty();
    }
    return vss_value_new_number(val);
}

// --- List Methods ---

static VSS_Value method_list_length(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("length expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_number((double)args[0].as.list->count);
}

static VSS_Value method_list_is_empty(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("is_empty expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_bool(args[0].as.list->count == 0);
}

static VSS_Value method_list_push(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("push expects 1 argument"); return vss_value_new_empty();
    }
    vss_value_retain(args[1]);
    vss_val_list_append(args[0].as.list, args[1]);
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value method_list_pop(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("pop expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    if (l->count == 0) {
        *err = true; *msg = safe_strdup("Cannot pop from empty list"); return vss_value_new_empty();
    }
    VSS_Value item = l->items[--l->count];
    return item; // ownership transferred directly from list
}

static VSS_Value method_list_insert(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("insert expects (index, value)"); return vss_value_new_empty();
    }
    long long raw_idx = 0;
    if (!is_valid_int_index(args[1].as.number, &raw_idx)) {
        *err = true; *msg = safe_strdup("insert index must be a finite integer"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    size_t idx = clamp_slice_index(raw_idx, l->count);
    if (l->count >= l->capacity) {
        l->capacity = l->capacity == 0 ? 8 : l->capacity * 2;
        l->items = realloc(l->items, sizeof(VSS_Value) * l->capacity);
    }
    for (size_t i = l->count; i > idx; i--) {
        l->items[i] = l->items[i - 1];
    }
    vss_value_retain(args[2]);
    l->items[idx] = args[2];
    l->count++;
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value method_list_remove_at(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_NUMBER) {
        *err = true; *msg = safe_strdup("remove_at expects a numeric index"); return vss_value_new_empty();
    }
    long long raw_idx = 0;
    if (!is_valid_int_index(args[1].as.number, &raw_idx)) {
        *err = true; *msg = safe_strdup("remove_at index must be a finite integer"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    long long eff = (raw_idx < 0) ? ((long long)l->count + raw_idx) : raw_idx;
    if (eff < 0 || (size_t)eff >= l->count) {
        *err = true; *msg = safe_strdup("List index out of bounds"); return vss_value_new_empty();
    }
    size_t idx = (size_t)eff;
    VSS_Value removed = l->items[idx];
    for (size_t i = idx; i + 1 < l->count; i++) {
        l->items[i] = l->items[i + 1];
    }
    l->count--;
    return removed;
}

static VSS_Value method_list_clear(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("clear expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    for (size_t i = 0; i < l->count; i++) {
        vss_value_release(l->items[i]);
    }
    l->count = 0;
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value method_list_contains(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("contains expects 1 argument"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    for (size_t i = 0; i < l->count; i++) {
        if (vss_value_same_as(l->items[i], args[1])) return vss_value_new_bool(true);
    }
    return vss_value_new_bool(false);
}

static VSS_Value method_list_index_of(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("index_of expects 1 argument"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    for (size_t i = 0; i < l->count; i++) {
        if (vss_value_same_as(l->items[i], args[1])) return vss_value_new_number((double)i);
    }
    return vss_value_new_number(-1);
}

static VSS_Value method_list_count(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("count expects 1 argument"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    size_t matches = 0;
    for (size_t i = 0; i < l->count; i++) {
        if (vss_value_same_as(l->items[i], args[1])) matches++;
    }
    return vss_value_new_number((double)matches);
}

static VSS_Value method_list_first(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("first expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    if (l->count == 0) {
        *err = true; *msg = safe_strdup("List is empty in first()"); return vss_value_new_empty();
    }
    vss_value_retain(l->items[0]);
    return l->items[0];
}

static VSS_Value method_list_last(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("last expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    if (l->count == 0) {
        *err = true; *msg = safe_strdup("List is empty in last()"); return vss_value_new_empty();
    }
    vss_value_retain(l->items[l->count - 1]);
    return l->items[l->count - 1];
}

static VSS_Value method_list_reverse(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("reverse expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    for (size_t i = 0; i < l->count / 2; i++) {
        VSS_Value tmp = l->items[i];
        l->items[i] = l->items[l->count - 1 - i];
        l->items[l->count - 1 - i] = tmp;
    }
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value builtin_list_reverse(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1) {
        *err = true; *msg = safe_strdup("__list_reverse expects 1 argument"); return vss_value_new_empty();
    }
    if (args[0].type == VSS_VAL_LIST) {
        VSS_ValList *l = args[0].as.list;
        VSS_Value out = vss_value_new_list();
        for (size_t i = l->count; i > 0; i--) {
            vss_value_retain(l->items[i - 1]);
            vss_val_list_append(out.as.list, l->items[i - 1]);
        }
        return out;
    }
    if (args[0].type == VSS_VAL_STRING) {
        const char *s = args[0].as.string->chars;
        size_t len = strlen(s);
        char *buf = (char *)malloc(len + 1);
        if (!buf) { *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty(); }
        for (size_t i = 0; i < len; i++) {
            buf[i] = s[len - 1 - i];
        }
        buf[len] = '\0';
        VSS_Value out = vss_value_new_string(buf);
        free(buf);
        return out;
    }
    *err = true; *msg = safe_strdup("__list_reverse expects a list or string");
    return vss_value_new_empty();
}

static int cmp_list_numbers(const void *a, const void *b) {
    const VSS_Value *va = (const VSS_Value *)a;
    const VSS_Value *vb = (const VSS_Value *)b;
    if (va->as.number < vb->as.number) return -1;
    if (va->as.number > vb->as.number) return 1;
    return 0;
}

static int cmp_list_strings(const void *a, const void *b) {
    const VSS_Value *va = (const VSS_Value *)a;
    const VSS_Value *vb = (const VSS_Value *)b;
    return strcmp(va->as.string->chars, vb->as.string->chars);
}

static VSS_Value method_list_sort(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("sort expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    if (l->count > 1) {
        VSS_ValueType first_type = l->items[0].type;
        if (first_type != VSS_VAL_NUMBER && first_type != VSS_VAL_STRING) {
            *err = true; *msg = safe_strdup("sort() supports lists of numbers or strings"); return vss_value_new_empty();
        }
        for (size_t i = 0; i < l->count; i++) {
            if (l->items[i].type != first_type) {
                *err = true; *msg = safe_strdup("sort() cannot compare mixed element types"); return vss_value_new_empty();
            }
            if (first_type == VSS_VAL_NUMBER && isnan(l->items[i].as.number)) {
                *err = true; *msg = safe_strdup("sort() cannot compare NaN values"); return vss_value_new_empty();
            }
        }
        qsort(l->items, l->count, sizeof(VSS_Value),
              first_type == VSS_VAL_NUMBER ? cmp_list_numbers : cmp_list_strings);
    }
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value builtin_list_sort(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if ((arg_count != 1 && arg_count != 2) || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("__list_sort expects (list) or (list, descending)");
        return vss_value_new_empty();
    }
    VSS_Value sorted = method_list_sort(1, args, err, msg);
    if (*err) return sorted;
    bool desc = (arg_count == 2) &&
        ((args[1].type == VSS_VAL_BOOL && args[1].as.boolean) ||
         (args[1].type == VSS_VAL_NUMBER && args[1].as.number != 0.0));
    if (desc) {
        VSS_Value rev = method_list_reverse(1, &sorted, err, msg);
        vss_value_release(sorted);
        return rev;
    }
    return sorted;
}

static VSS_Value builtin_range(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || arg_count > 3) {
        *err = true; *msg = safe_strdup("__range expects 1 to 3 numeric arguments");
        return vss_value_new_empty();
    }
    for (size_t i = 0; i < arg_count; i++) {
        if (args[i].type != VSS_VAL_NUMBER || !isfinite(args[i].as.number)) {
            *err = true; *msg = safe_strdup("__range arguments must be finite numbers");
            return vss_value_new_empty();
        }
    }
    double start = 0.0, stop = 0.0, step = 1.0;
    if (arg_count == 1) {
        stop = args[0].as.number;
    } else {
        start = args[0].as.number;
        stop = args[1].as.number;
        if (arg_count == 3) step = args[2].as.number;
    }
    if (step == 0.0) {
        *err = true; *msg = safe_strdup("__range step cannot be zero");
        return vss_value_new_empty();
    }
    VSS_Value list = vss_value_new_list();
    size_t guard = 0;
    const size_t max_items = 10000000;
    if (step > 0.0) {
        for (double v = start; v < stop && guard < max_items; v += step, guard++) {
            vss_val_list_append(list.as.list, vss_value_new_number(v));
        }
    } else {
        for (double v = start; v > stop && guard < max_items; v += step, guard++) {
            vss_val_list_append(list.as.list, vss_value_new_number(v));
        }
    }
    return list;
}

static VSS_Value method_list_slice(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if ((arg_count != 2 && arg_count != 3) || args[0].type != VSS_VAL_LIST || args[1].type != VSS_VAL_NUMBER ||
        (arg_count == 3 && args[2].type != VSS_VAL_NUMBER)) {
        *err = true; *msg = safe_strdup("slice expects (start) or (start, end)"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    long long s_raw = 0, e_raw = (long long)l->count;
    if (!is_valid_int_index(args[1].as.number, &s_raw) ||
        (arg_count == 3 && !is_valid_int_index(args[2].as.number, &e_raw))) {
        *err = true; *msg = safe_strdup("slice indices must be finite integers"); return vss_value_new_empty();
    }
    size_t start = clamp_slice_index(s_raw, l->count);
    size_t end = (arg_count == 3) ? clamp_slice_index(e_raw, l->count) : l->count;
    if (end < start) end = start;
    VSS_Value res = vss_value_new_list();
    for (size_t i = start; i < end; i++) {
        vss_value_retain(l->items[i]);
        vss_val_list_append(res.as.list, l->items[i]);
    }
    return res;
}

static VSS_Value method_list_join(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count == 1 && args[0].type == VSS_VAL_LIST) {
        VSS_Value empty_sep = vss_value_new_string("");
        VSS_Value jargs[2] = { args[0], empty_sep };
        VSS_Value res = builtin_string_join(2, jargs, err, msg);
        vss_value_release(empty_sep);
        return res;
    }
    return builtin_string_join(arg_count, args, err, msg);
}

static VSS_Value method_list_copy(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("copy expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    VSS_Value res = vss_value_new_list();
    for (size_t i = 0; i < l->count; i++) {
        vss_value_retain(l->items[i]);
        vss_val_list_append(res.as.list, l->items[i]);
    }
    return res;
}

static VSS_Value method_list_map(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("map expects 1 callback argument"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    VSS_Value fn = args[1];
    VSS_Value res = vss_value_new_list();
    size_t limit = l->count;
    for (size_t i = 0; i < limit && i < l->count; i++) {
        VSS_Value item = l->items[i];
        vss_value_retain(item);
        VSS_Value mapped = vss_vm_invoke_value(fn, 1, &item, err, msg);
        vss_value_release(item);
        if (*err) {
            vss_value_release(res);
            return vss_value_new_empty();
        }
        vss_val_list_append(res.as.list, mapped);
    }
    return res;
}

static VSS_Value method_list_filter(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("filter expects 1 predicate callback"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    VSS_Value fn = args[1];
    VSS_Value res = vss_value_new_list();
    size_t limit = l->count;
    for (size_t i = 0; i < limit && i < l->count; i++) {
        VSS_Value item = l->items[i];
        vss_value_retain(item);
        VSS_Value pred = vss_vm_invoke_value(fn, 1, &item, err, msg);
        if (*err) {
            vss_value_release(item);
            vss_value_release(res);
            return vss_value_new_empty();
        }
        bool keep = vss_value_truthy(pred);
        vss_value_release(pred);
        if (keep) {
            vss_val_list_append(res.as.list, item);
        } else {
            vss_value_release(item);
        }
    }
    return res;
}

static VSS_Value method_list_reduce(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if ((arg_count != 2 && arg_count != 3) || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("reduce expects (fn) or (initial, fn)"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    size_t start_idx = 0;
    VSS_Value acc;
    VSS_Value fn;
    if (arg_count == 2) {
        if (l->count == 0) {
            *err = true; *msg = safe_strdup("reduce() of empty list with no initial value"); return vss_value_new_empty();
        }
        acc = l->items[0];
        vss_value_retain(acc);
        fn = args[1];
        start_idx = 1;
    } else {
        acc = args[1];
        vss_value_retain(acc);
        fn = args[2];
        start_idx = 0;
    }
    size_t limit = l->count;
    for (size_t i = start_idx; i < limit && i < l->count; i++) {
        VSS_Value item = l->items[i];
        vss_value_retain(item);
        VSS_Value pair[2] = { acc, item };
        VSS_Value next_acc = vss_vm_invoke_value(fn, 2, pair, err, msg);
        vss_value_release(acc);
        vss_value_release(item);
        if (*err) return vss_value_new_empty();
        acc = next_acc;
    }
    return acc;
}

static VSS_Value method_list_quantifier(size_t arg_count, VSS_Value *args, bool is_all, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("predicate method expects 1 callback argument"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    VSS_Value fn = args[1];
    size_t limit = l->count;
    for (size_t i = 0; i < limit && i < l->count; i++) {
        VSS_Value item = l->items[i];
        vss_value_retain(item);
        VSS_Value pred = vss_vm_invoke_value(fn, 1, &item, err, msg);
        vss_value_release(item);
        if (*err) return vss_value_new_empty();
        bool ok = vss_value_truthy(pred);
        vss_value_release(pred);
        if (is_all && !ok) return vss_value_new_bool(false);
        if (!is_all && ok) return vss_value_new_bool(true);
    }
    return vss_value_new_bool(is_all);
}

static VSS_Value method_list_any(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return method_list_quantifier(arg_count, args, false, err, msg);
}

static VSS_Value method_list_all(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return method_list_quantifier(arg_count, args, true, err, msg);
}

static VSS_Value method_list_each(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_LIST) {
        *err = true; *msg = safe_strdup("each expects 1 callback argument"); return vss_value_new_empty();
    }
    VSS_ValList *l = args[0].as.list;
    VSS_Value fn = args[1];
    size_t limit = l->count;
    for (size_t i = 0; i < limit && i < l->count; i++) {
        VSS_Value item = l->items[i];
        vss_value_retain(item);
        VSS_Value res = vss_vm_invoke_value(fn, 1, &item, err, msg);
        vss_value_release(item);
        if (*err) return vss_value_new_empty();
        vss_value_release(res);
    }
    return vss_value_new_empty();
}

// --- Map Methods ---

static VSS_Value method_map_length(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("length expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_number((double)args[0].as.map->count);
}

static VSS_Value method_map_is_empty(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("is_empty expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_bool(args[0].as.map->count == 0);
}

static VSS_Value method_map_values(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("values expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    VSS_Value list = vss_value_new_list();
    for (size_t i = 0; i < m->count; i++) {
        vss_value_retain(m->entries[i].value);
        vss_val_list_append(list.as.list, m->entries[i].value);
    }
    return list;
}

static VSS_Value method_map_entries(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("entries expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    VSS_Value list = vss_value_new_list();
    for (size_t i = 0; i < m->count; i++) {
        VSS_Value pair = vss_value_new_list();
        vss_val_list_append(pair.as.list, vss_value_new_string(m->entries[i].key));
        vss_value_retain(m->entries[i].value);
        vss_val_list_append(pair.as.list, m->entries[i].value);
        vss_val_list_append(list.as.list, pair);
    }
    return list;
}

static VSS_Value method_map_has(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_MAP || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("has expects a string key"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    const char *key = args[1].as.string->chars;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) return vss_value_new_bool(true);
    }
    return vss_value_new_bool(false);
}

static VSS_Value method_map_get(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if ((arg_count != 2 && arg_count != 3) || args[0].type != VSS_VAL_MAP || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("get expects (key) or (key, fallback)"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    const char *key = args[1].as.string->chars;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            vss_value_retain(m->entries[i].value);
            return m->entries[i].value;
        }
    }
    if (arg_count == 3) {
        vss_value_retain(args[2]);
        return args[2];
    }
    return vss_value_new_empty();
}

static VSS_Value method_map_set(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 3 || args[0].type != VSS_VAL_MAP || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("set expects (key, value)"); return vss_value_new_empty();
    }
    if (!map_set_entry(args[0].as.map, args[1].as.string->chars, args[2])) {
        *err = true; *msg = safe_strdup("Out of memory in map set()"); return vss_value_new_empty();
    }
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value builtin_map_remove(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_MAP || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__map_remove expects (map, key)"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    const char *key = args[1].as.string->chars;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            vss_value_release(m->entries[i].value);
            free(m->entries[i].key);
            for (size_t j = i; j + 1 < m->count; j++) {
                m->entries[j] = m->entries[j + 1];
            }
            m->count--;
            return vss_value_new_bool(true);
        }
    }
    return vss_value_new_bool(false);
}

static VSS_Value method_map_remove(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_MAP || args[1].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("remove expects a string key"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    const char *key = args[1].as.string->chars;
    for (size_t i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) {
            VSS_Value removed = m->entries[i].value;
            free(m->entries[i].key);
            for (size_t j = i; j + 1 < m->count; j++) {
                m->entries[j] = m->entries[j + 1];
            }
            m->count--;
            return removed;
        }
    }
    return vss_value_new_empty();
}

static VSS_Value method_map_merge(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 2 || args[0].type != VSS_VAL_MAP || args[1].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("merge expects a map argument"); return vss_value_new_empty();
    }
    VSS_Value merged = vss_value_new_map();
    VSS_ValMap *a = args[0].as.map;
    VSS_ValMap *b = args[1].as.map;
    for (size_t i = 0; i < a->count; i++) {
        if (!map_set_entry(merged.as.map, a->entries[i].key, a->entries[i].value)) {
            vss_value_release(merged);
            *err = true; *msg = safe_strdup("Out of memory in map merge()"); return vss_value_new_empty();
        }
    }
    for (size_t i = 0; i < b->count; i++) {
        if (!map_set_entry(merged.as.map, b->entries[i].key, b->entries[i].value)) {
            vss_value_release(merged);
            *err = true; *msg = safe_strdup("Out of memory in map merge()"); return vss_value_new_empty();
        }
    }
    return merged;
}

static VSS_Value method_map_clear(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("clear expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    for (size_t i = 0; i < m->count; i++) {
        free(m->entries[i].key);
        vss_value_release(m->entries[i].value);
    }
    m->count = 0;
    vss_value_retain(args[0]);
    return args[0];
}

static VSS_Value method_map_copy(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_MAP) {
        *err = true; *msg = safe_strdup("copy expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValMap *m = args[0].as.map;
    VSS_Value cp = vss_value_new_map();
    for (size_t i = 0; i < m->count; i++) {
        if (!map_set_entry(cp.as.map, m->entries[i].key, m->entries[i].value)) {
            vss_value_release(cp);
            *err = true; *msg = safe_strdup("Out of memory in map copy()"); return vss_value_new_empty();
        }
    }
    return cp;
}

// --- Buffer Methods ---

static VSS_Value method_buf_is_empty(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_BUFFER) {
        *err = true; *msg = safe_strdup("is_empty expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_bool(args[0].as.buffer->size == 0);
}

static VSS_Value method_buf_is_secret(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_BUFFER) {
        *err = true; *msg = safe_strdup("is_secret expects no arguments"); return vss_value_new_empty();
    }
    return vss_value_new_bool(args[0].as.buffer->is_secret);
}

static VSS_Value method_buf_to_hex(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_BUFFER) {
        *err = true; *msg = safe_strdup("to_hex expects no arguments"); return vss_value_new_empty();
    }
    VSS_ValBuffer *buf = args[0].as.buffer;
    if (buf->is_secret) {
        *err = true; *msg = safe_strdup("to_hex is not permitted on SecretBuffer."); return vss_value_new_empty();
    }
    static const char hex_digits[] = "0123456789abcdef";
    char *out = (char *)malloc(buf->size * 2 + 1);
    if (!out) {
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }
    for (size_t i = 0; i < buf->size; i++) {
        out[i * 2] = hex_digits[(buf->data[i] >> 4) & 0x0F];
        out[i * 2 + 1] = hex_digits[buf->data[i] & 0x0F];
    }
    out[buf->size * 2] = '\0';
    VSS_Value res = vss_value_new_string(out);
    free(out);
    return res;
}

static VSS_Value method_buf_slice(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count == 2 && args[0].type == VSS_VAL_BUFFER && args[1].type == VSS_VAL_NUMBER) {
        VSS_ValBuffer *buf = args[0].as.buffer;
        if (!isfinite(args[1].as.number) || args[1].as.number > 9007199254740991.0) {
            *err = true; *msg = safe_strdup("Buffer slice start must be a finite number.");
            return vss_value_new_empty();
        }
        size_t start = (args[1].as.number <= 0.0) ? 0 : (size_t)args[1].as.number;
        size_t len = (start < buf->size) ? (buf->size - start) : 0;
        VSS_Value sargs[3] = { args[0], args[1], vss_value_new_number((double)len) };
        return builtin_buffer_slice(3, sargs, err, msg);
    }
    return builtin_buffer_slice(arg_count, args, err, msg);
}

typedef struct {
    const char *name;
    VSS_NativeFnPtr fn;
} VssMethodEntry;

static const VssMethodEntry k_string_methods[] = {
    {"length", builtin_string_length},
    {"is_empty", method_str_is_empty},
    {"upper", builtin_string_upper},
    {"lower", builtin_string_lower},
    {"trim", builtin_string_trim},
    {"trim_start", method_str_trim_start},
    {"trim_end", method_str_trim_end},
    {"split", method_str_split},
    {"replace", builtin_string_replace},
    {"find", method_str_find},
    {"contains", method_str_contains},
    {"starts_with", method_str_starts_with},
    {"ends_with", method_str_ends_with},
    {"substring", method_str_substring},
    {"slice", method_str_slice},
    {"repeat", method_str_repeat},
    {"chars", method_str_chars},
    {"pad_left", method_str_pad_left},
    {"pad_right", method_str_pad_right},
    {"to_number", method_str_to_number},
};

static const VssMethodEntry k_list_methods[] = {
    {"length", method_list_length},
    {"is_empty", method_list_is_empty},
    {"push", method_list_push},
    {"pop", method_list_pop},
    {"insert", method_list_insert},
    {"remove_at", method_list_remove_at},
    {"clear", method_list_clear},
    {"contains", method_list_contains},
    {"index_of", method_list_index_of},
    {"count", method_list_count},
    {"first", method_list_first},
    {"last", method_list_last},
    {"reverse", method_list_reverse},
    {"sort", method_list_sort},
    {"slice", method_list_slice},
    {"join", method_list_join},
    {"copy", method_list_copy},
    {"map", method_list_map},
    {"filter", method_list_filter},
    {"reduce", method_list_reduce},
    {"any", method_list_any},
    {"all", method_list_all},
    {"each", method_list_each},
};

static const VssMethodEntry k_map_methods[] = {
    {"length", method_map_length},
    {"is_empty", method_map_is_empty},
    {"keys", builtin_map_keys},
    {"values", method_map_values},
    {"entries", method_map_entries},
    {"has", method_map_has},
    {"get", method_map_get},
    {"set", method_map_set},
    {"remove", method_map_remove},
    {"merge", method_map_merge},
    {"clear", method_map_clear},
    {"copy", method_map_copy},
};

static const VssMethodEntry k_buffer_methods[] = {
    {"length", builtin_buffer_size},
    {"is_empty", method_buf_is_empty},
    {"is_secret", method_buf_is_secret},
    {"to_string", builtin_buffer_to_string},
    {"to_hex", method_buf_to_hex},
    {"slice", method_buf_slice},
    {"get_u8", builtin_buffer_get_u8},
    {"set_u8", builtin_buffer_set_u8},
    {"get_u32", builtin_buffer_get_u32},
    {"set_u32", builtin_buffer_set_u32},
    {"get_f64", builtin_buffer_get_f64},
    {"set_f64", builtin_buffer_set_f64},
};

static bool lookup_method_in_table(VSS_Value receiver, const char *name,
                                   const VssMethodEntry *table, size_t count,
                                   VSS_Value *out_bound) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(table[i].name, name) == 0) {
            *out_bound = vss_value_new_bound_native(receiver, table[i].fn, name);
            return out_bound->type == VSS_VAL_BOUND_NATIVE;
        }
    }
    return false;
}

bool vss_lookup_builtin_method(VSS_Value receiver, const char *name, VSS_Value *out_bound) {
    if (!name || !out_bound) return false;
    switch (receiver.type) {
        case VSS_VAL_STRING:
            return lookup_method_in_table(receiver, name, k_string_methods,
                                          sizeof(k_string_methods) / sizeof(k_string_methods[0]), out_bound);
        case VSS_VAL_LIST:
            return lookup_method_in_table(receiver, name, k_list_methods,
                                          sizeof(k_list_methods) / sizeof(k_list_methods[0]), out_bound);
        case VSS_VAL_MAP:
            return lookup_method_in_table(receiver, name, k_map_methods,
                                          sizeof(k_map_methods) / sizeof(k_map_methods[0]), out_bound);
        case VSS_VAL_BUFFER:
            return lookup_method_in_table(receiver, name, k_buffer_methods,
                                          sizeof(k_buffer_methods) / sizeof(k_buffer_methods[0]), out_bound);
        default:
            return false;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// REGULAR EXPRESSIONS (Pure C99 Regex Engine)
// ─────────────────────────────────────────────────────────────────────────────
static bool regex_map_set(VSS_ValMap *m, const char *key, VSS_Value val) {
    if (!m || !key) {
        vss_value_release(val);
        return false;
    }
    if (m->count >= m->capacity) {
        size_t new_cap = m->capacity == 0 ? 8 : m->capacity * 2;
        VSS_ValMapEntry *next = (VSS_ValMapEntry *)realloc(m->entries, sizeof(VSS_ValMapEntry) * new_cap);
        if (!next) {
            vss_value_release(val);
            return false;
        }
        m->entries = next;
        m->capacity = new_cap;
    }
    char *kcopy = safe_strdup(key);
    if (!kcopy) {
        vss_value_release(val);
        return false;
    }
    m->entries[m->count].key = kcopy;
    m->entries[m->count].value = val;
    m->count++;
    return true;
}

static VSS_Value regex_substr_val(const char *text, size_t start, size_t end) {
    size_t len = (end >= start) ? (end - start) : 0;
    char *buf = (char *)malloc(len + 1);
    if (!buf) return vss_value_new_empty();
    if (len > 0) memcpy(buf, text + start, len);
    buf[len] = '\0';
    VSS_Value v = vss_value_new_string(buf);
    free(buf);
    return v;
}

static VSS_Value regex_build_match_map(const char *text, const VssRegexMatch *m, bool *oom) {
    *oom = false;
    VSS_Value map_val = vss_value_new_map();
    if (!map_val.as.map) { *oom = true; return vss_value_new_empty(); }

    VSS_Value full_str = regex_substr_val(text, m->groups[0].start, m->groups[0].end);
    if (full_str.type == VSS_VAL_EMPTY) { vss_value_release(map_val); *oom = true; return vss_value_new_empty(); }

    VSS_Value groups_list = vss_value_new_list();
    if (!groups_list.as.list) {
        vss_value_release(full_str);
        vss_value_release(map_val);
        *oom = true;
        return vss_value_new_empty();
    }
    for (size_t g = 1; g < m->group_count; g++) {
        if (m->groups[g].matched) {
            VSS_Value gs = regex_substr_val(text, m->groups[g].start, m->groups[g].end);
            if (gs.type == VSS_VAL_EMPTY) {
                vss_value_release(groups_list);
                vss_value_release(full_str);
                vss_value_release(map_val);
                *oom = true;
                return vss_value_new_empty();
            }
            vss_val_list_append(groups_list.as.list, gs);
        } else {
            vss_val_list_append(groups_list.as.list, vss_value_new_empty());
        }
    }

    if (!regex_map_set(map_val.as.map, "match", full_str) ||
        !regex_map_set(map_val.as.map, "start", vss_value_new_number((double)m->groups[0].start)) ||
        !regex_map_set(map_val.as.map, "end", vss_value_new_number((double)m->groups[0].end)) ||
        !regex_map_set(map_val.as.map, "groups", groups_list)) {
        vss_value_release(map_val);
        *oom = true;
        return vss_value_new_empty();
    }
    return map_val;
}

static bool regex_compile_args(size_t arg_count, VSS_Value *args, size_t expected_min, size_t expected_max,
                               size_t flags_idx, const char *fn_name, VssRegex **out_re, bool *err, char **msg) {
    if (arg_count < expected_min || arg_count > expected_max) {
        *err = true;
        char buf[160];
        snprintf(buf, sizeof(buf), "%s expects %zu..%zu arguments", fn_name, expected_min, expected_max);
        *msg = safe_strdup(buf);
        return false;
    }
    for (size_t i = 0; i < arg_count; i++) {
        if (args[i].type != VSS_VAL_STRING) {
            *err = true;
            char buf[160];
            snprintf(buf, sizeof(buf), "%s expects string arguments", fn_name);
            *msg = safe_strdup(buf);
            return false;
        }
    }
    const char *flags = (arg_count > flags_idx) ? args[flags_idx].as.string->chars : "";
    char err_buf[256];
    if (!vss_regex_compile(args[0].as.string->chars, flags, out_re, err_buf, sizeof(err_buf))) {
        *err = true;
        *msg = safe_strdup(err_buf);
        return false;
    }
    return true;
}

static VSS_Value builtin_regex_is_valid(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count < 1 || arg_count > 2 || args[0].type != VSS_VAL_STRING ||
        (arg_count == 2 && args[1].type != VSS_VAL_STRING)) {
        *err = true; *msg = safe_strdup("__regex_is_valid expects pattern string [, flags]");
        return vss_value_new_empty();
    }
    const char *flags = (arg_count == 2) ? args[1].as.string->chars : "";
    VssRegex *re = NULL;
    char err_buf[256];
    bool ok = vss_regex_compile(args[0].as.string->chars, flags, &re, err_buf, sizeof(err_buf));
    vss_regex_free(re);
    return vss_value_new_bool(ok);
}

static VSS_Value builtin_regex_is_match(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    VssRegex *re = NULL;
    if (!regex_compile_args(arg_count, args, 2, 3, 2, "__regex_is_match", &re, err, msg)) {
        return vss_value_new_empty();
    }
    const char *text = args[1].as.string->chars;
    char err_buf[256];
    int rc = vss_regex_exec(re, text, strlen(text), 0, false, NULL, err_buf, sizeof(err_buf));
    vss_regex_free(re);
    if (rc < 0) {
        *err = true; *msg = safe_strdup(err_buf); return vss_value_new_empty();
    }
    return vss_value_new_bool(rc == 1);
}

static VSS_Value builtin_regex_match_impl(size_t arg_count, VSS_Value *args, int mode, const char *fn_name, bool *err, char **msg) {
    /* mode: 0 = match at start, 1 = search anywhere, 2 = full_match */
    VssRegex *re = NULL;
    if (!regex_compile_args(arg_count, args, 2, 3, 2, fn_name, &re, err, msg)) {
        return vss_value_new_empty();
    }
    const char *text = args[1].as.string->chars;
    size_t text_len = strlen(text);
    VssRegexMatch m;
    char err_buf[256];
    int rc = (mode == 2)
        ? vss_regex_full_match(re, text, text_len, &m, err_buf, sizeof(err_buf))
        : vss_regex_exec(re, text, text_len, 0, (mode == 0), &m, err_buf, sizeof(err_buf));
    vss_regex_free(re);
    if (rc < 0) {
        *err = true; *msg = safe_strdup(err_buf); return vss_value_new_empty();
    }
    if (rc == 0) return vss_value_new_empty();
    bool oom = false;
    VSS_Value res = regex_build_match_map(text, &m, &oom);
    if (oom) {
        *err = true; *msg = safe_strdup("Out of memory building regex match"); return vss_value_new_empty();
    }
    return res;
}

static VSS_Value builtin_regex_match(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_match_impl(arg_count, args, 0, "__regex_match", err, msg);
}

static VSS_Value builtin_regex_search(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_match_impl(arg_count, args, 1, "__regex_search", err, msg);
}

static VSS_Value builtin_regex_full_match(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_match_impl(arg_count, args, 2, "__regex_full_match", err, msg);
}

static VSS_Value builtin_regex_find_all_impl(size_t arg_count, VSS_Value *args, bool return_maps, const char *fn_name, bool *err, char **msg) {
    VssRegex *re = NULL;
    if (!regex_compile_args(arg_count, args, 2, 3, 2, fn_name, &re, err, msg)) {
        return vss_value_new_empty();
    }
    const char *text = args[1].as.string->chars;
    size_t text_len = strlen(text);
    VSS_Value list = vss_value_new_list();
    if (!list.as.list) {
        vss_regex_free(re);
        *err = true; *msg = safe_strdup("Out of memory"); return vss_value_new_empty();
    }

    size_t pos = 0;
    char err_buf[256];
    while (pos <= text_len) {
        VssRegexMatch m;
        int rc = vss_regex_exec(re, text, text_len, pos, false, &m, err_buf, sizeof(err_buf));
        if (rc < 0) {
            vss_regex_free(re);
            vss_value_release(list);
            *err = true; *msg = safe_strdup(err_buf);
            return vss_value_new_empty();
        }
        if (rc == 0) break;

        size_t ms = m.groups[0].start;
        size_t me = m.groups[0].end;
        bool oom = false;
        VSS_Value item = return_maps
            ? regex_build_match_map(text, &m, &oom)
            : regex_substr_val(text, ms, me);
        if (oom || item.type == VSS_VAL_EMPTY) {
            vss_regex_free(re);
            vss_value_release(list);
            *err = true; *msg = safe_strdup("Out of memory");
            return vss_value_new_empty();
        }
        vss_val_list_append(list.as.list, item);

        if (me > ms) {
            pos = me;
        } else {
            if (ms >= text_len) break;
            pos = ms + 1;
        }
    }

    vss_regex_free(re);
    return list;
}

static VSS_Value builtin_regex_find_all(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_find_all_impl(arg_count, args, false, "__regex_find_all", err, msg);
}

static VSS_Value builtin_regex_find_all_matches(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_find_all_impl(arg_count, args, true, "__regex_find_all_matches", err, msg);
}

static VSS_Value builtin_regex_replace_impl(size_t arg_count, VSS_Value *args, bool replace_all, const char *fn_name, bool *err, char **msg) {
    VssRegex *re = NULL;
    if (!regex_compile_args(arg_count, args, 3, 4, 3, fn_name, &re, err, msg)) {
        return vss_value_new_empty();
    }
    const char *text = args[1].as.string->chars;
    const char *rep = args[2].as.string->chars;
    size_t out_len = 0;
    char err_buf[256];
    char *replaced = vss_regex_replace(re, text, strlen(text), rep, strlen(rep), replace_all, &out_len, err_buf, sizeof(err_buf));
    vss_regex_free(re);
    if (!replaced) {
        *err = true; *msg = safe_strdup(err_buf);
        return vss_value_new_empty();
    }
    VSS_Value res = vss_value_new_string(replaced);
    free(replaced);
    return res;
}

static VSS_Value builtin_regex_replace(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_replace_impl(arg_count, args, false, "__regex_replace", err, msg);
}

static VSS_Value builtin_regex_replace_all(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    return builtin_regex_replace_impl(arg_count, args, true, "__regex_replace_all", err, msg);
}

static VSS_Value builtin_regex_split(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    VssRegex *re = NULL;
    if (!regex_compile_args(arg_count, args, 2, 3, 2, "__regex_split", &re, err, msg)) {
        return vss_value_new_empty();
    }
    const char *text = args[1].as.string->chars;
    size_t text_len = strlen(text);
    VSS_Value list = vss_value_new_list();
    if (!list.as.list) {
        vss_regex_free(re);
        *err = true; *msg = safe_strdup("Out of memory");
        return vss_value_new_empty();
    }

    size_t last_end = 0;
    size_t pos = 0;
    char err_buf[256];
    while (pos <= text_len) {
        VssRegexMatch m;
        int rc = vss_regex_exec(re, text, text_len, pos, false, &m, err_buf, sizeof(err_buf));
        if (rc < 0) {
            vss_regex_free(re);
            vss_value_release(list);
            *err = true; *msg = safe_strdup(err_buf);
            return vss_value_new_empty();
        }
        if (rc == 0) break;

        size_t ms = m.groups[0].start;
        size_t me = m.groups[0].end;
        VSS_Value piece = regex_substr_val(text, last_end, ms);
        if (piece.type == VSS_VAL_EMPTY) {
            vss_regex_free(re);
            vss_value_release(list);
            *err = true; *msg = safe_strdup("Out of memory");
            return vss_value_new_empty();
        }
        vss_val_list_append(list.as.list, piece);
        last_end = me;

        if (me > ms) {
            pos = me;
        } else {
            if (ms >= text_len) break;
            pos = ms + 1;
        }
    }

    VSS_Value tail = regex_substr_val(text, last_end, text_len);
    if (tail.type == VSS_VAL_EMPTY) {
        vss_regex_free(re);
        vss_value_release(list);
        *err = true; *msg = safe_strdup("Out of memory");
        return vss_value_new_empty();
    }
    vss_val_list_append(list.as.list, tail);
    vss_regex_free(re);
    return list;
}

static VSS_Value builtin_regex_escape(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    if (arg_count != 1 || args[0].type != VSS_VAL_STRING) {
        *err = true; *msg = safe_strdup("__regex_escape expects a string");
        return vss_value_new_empty();
    }
    const char *s = args[0].as.string->chars;
    char *esc = vss_regex_escape(s, strlen(s));
    if (!esc) {
        *err = true; *msg = safe_strdup("Out of memory");
        return vss_value_new_empty();
    }
    VSS_Value res = vss_value_new_string(esc);
    free(esc);
    return res;
}

// ─────────────────────────────────────────────────────────────────────────────
// REGISTRATION
// ─────────────────────────────────────────────────────────────────────────────
void vss_register_builtins(VSS_Env *env) {
    ensure_threading_init();
    vss_env_define(env, "__size", vss_value_new_native(builtin_size));
    vss_env_define(env, "__type", vss_value_new_native(builtin_type));
    vss_env_define(env, "__type_of", vss_value_new_native(builtin_type_of));
    vss_env_define(env, "__map_keys", vss_value_new_native(builtin_map_keys));
    vss_env_define(env, "__map_values", vss_value_new_native(method_map_values));
    vss_env_define(env, "__map_entries", vss_value_new_native(method_map_entries));
    vss_env_define(env, "__map_has", vss_value_new_native(method_map_has));
    vss_env_define(env, "__map_remove", vss_value_new_native(builtin_map_remove));
    vss_env_define(env, "__map_merge", vss_value_new_native(method_map_merge));
    vss_env_define(env, "__range", vss_value_new_native(builtin_range));
    vss_env_define(env, "__list_reverse", vss_value_new_native(builtin_list_reverse));
    vss_env_define(env, "__list_sort", vss_value_new_native(builtin_list_sort));
    vss_env_define(env, "__list_remove_at", vss_value_new_native(method_list_remove_at));
    vss_env_define(env, "__to_number", vss_value_new_native(builtin_to_number));
    vss_env_define(env, "__exists", vss_value_new_native(builtin_exists));
    vss_env_define(env, "__read", vss_value_new_native(builtin_read));
    vss_env_define(env, "__write", vss_value_new_native(builtin_write));
    vss_env_define(env, "__read_bytes", vss_value_new_native(builtin_read_bytes));
    vss_env_define(env, "__write_bytes", vss_value_new_native(builtin_write_bytes));
    vss_env_define(env, "__add", vss_value_new_native(builtin_add));
    vss_env_define(env, "__erase", vss_value_new_native(builtin_erase));
    vss_env_define(env, "__file_list", vss_value_new_native(builtin_file_list));
    vss_env_define(env, "__mkdir", vss_value_new_native(builtin_mkdir));

    // Math
    vss_env_define(env, "__math_sin", vss_value_new_native(builtin_math_sin));
    vss_env_define(env, "__math_cos", vss_value_new_native(builtin_math_cos));
    vss_env_define(env, "__math_tan", vss_value_new_native(builtin_math_tan));
    vss_env_define(env, "__math_sqrt", vss_value_new_native(builtin_math_sqrt));
    vss_env_define(env, "__math_log", vss_value_new_native(builtin_math_log));
    vss_env_define(env, "__math_ceil", vss_value_new_native(builtin_math_ceil));
    vss_env_define(env, "__math_floor", vss_value_new_native(builtin_math_floor));
    vss_env_define(env, "__math_pow", vss_value_new_native(builtin_math_pow));

    // String
    vss_env_define(env, "__string_length", vss_value_new_native(builtin_string_length));
    vss_env_define(env, "__string_lower", vss_value_new_native(builtin_string_lower));
    vss_env_define(env, "__string_upper", vss_value_new_native(builtin_string_upper));
    vss_env_define(env, "__string_trim", vss_value_new_native(builtin_string_trim));
    vss_env_define(env, "__string_substring", vss_value_new_native(builtin_string_substring));
    vss_env_define(env, "__string_find", vss_value_new_native(builtin_string_find));
    vss_env_define(env, "__string_replace", vss_value_new_native(builtin_string_replace));
    vss_env_define(env, "__string_split", vss_value_new_native(builtin_string_split));
    vss_env_define(env, "__string_join", vss_value_new_native(builtin_string_join));

    // JSON
    vss_env_define(env, "__json_read", vss_value_new_native(builtin_json_read));
    vss_env_define(env, "__json_write", vss_value_new_native(builtin_json_write));
    vss_env_define(env, "__json_parse", vss_value_new_native(builtin_json_parse));
    vss_env_define(env, "__json_stringify", vss_value_new_native(builtin_json_stringify));

    // HTTP
    vss_env_define(env, "__http_request", vss_value_new_native(builtin_http_request));

    // Database
    vss_env_define(env, "__db_open", vss_value_new_native(builtin_db_open));
    vss_env_define(env, "__db_execute", vss_value_new_native(builtin_db_execute));
    vss_env_define(env, "__db_query", vss_value_new_native(builtin_db_query));
    vss_env_define(env, "__db_execute_params", vss_value_new_native(builtin_db_execute_params));
    vss_env_define(env, "__db_query_params", vss_value_new_native(builtin_db_query_params));

    // Time
    vss_env_define(env, "__time_now", vss_value_new_native(builtin_time_now));
    vss_env_define(env, "__time_sleep", vss_value_new_native(builtin_time_sleep));
    vss_env_define(env, "__time_format", vss_value_new_native(builtin_time_format));

    // Random
    vss_env_define(env, "__random_number", vss_value_new_native(builtin_random_number));

    // System
    vss_env_define(env, "__system_args", vss_value_new_native(builtin_system_args));
    vss_env_define(env, "__system_env", vss_value_new_native(builtin_system_env));
    vss_env_define(env, "__system_exit", vss_value_new_native(builtin_system_exit));
    vss_env_define(env, "__system_platform", vss_value_new_native(builtin_system_platform));
    vss_env_define(env, "__system_run", vss_value_new_native(builtin_system_run));

    // Crypto
    vss_env_define(env, "__crypto_md5", vss_value_new_native(builtin_crypto_md5));
    vss_env_define(env, "__crypto_sha256", vss_value_new_native(builtin_crypto_sha256));

    // Network
    vss_env_define(env, "__network_resolve", vss_value_new_native(builtin_network_resolve));
    vss_env_define(env, "__network_ping", vss_value_new_native(builtin_network_ping));

    // Generators & Async/Await Event Loop
    vss_env_define(env, "__generator_create", vss_value_new_native(builtin_generator_create));
    vss_env_define(env, "__generator_next", vss_value_new_native(builtin_generator_next));
    vss_env_define(env, "__generator_is_done", vss_value_new_native(builtin_generator_is_done));
    vss_env_define(env, "__generator_close", vss_value_new_native(builtin_generator_close));
    vss_env_define(env, "__await", vss_value_new_native(builtin_await));
    vss_env_define(env, "async_gather", vss_value_new_native(builtin_async_gather));

    // Contiguous Memory Buffers
    vss_env_define(env, "__buffer_alloc", vss_value_new_native(builtin_buffer_alloc));
    vss_env_define(env, "__buffer_from_string", vss_value_new_native(builtin_buffer_from_string));
    vss_env_define(env, "__buffer_to_string", vss_value_new_native(builtin_buffer_to_string));
    vss_env_define(env, "__buffer_size", vss_value_new_native(builtin_buffer_size));
    vss_env_define(env, "__buffer_get_u8", vss_value_new_native(builtin_buffer_get_u8));
    vss_env_define(env, "__buffer_set_u8", vss_value_new_native(builtin_buffer_set_u8));
    vss_env_define(env, "__buffer_get_u32", vss_value_new_native(builtin_buffer_get_u32));
    vss_env_define(env, "__buffer_set_u32", vss_value_new_native(builtin_buffer_set_u32));
    vss_env_define(env, "__buffer_get_f64", vss_value_new_native(builtin_buffer_get_f64));
    vss_env_define(env, "__buffer_set_f64", vss_value_new_native(builtin_buffer_set_f64));
    vss_env_define(env, "__buffer_slice", vss_value_new_native(builtin_buffer_slice));

    // Dynamic FFI
    vss_env_define(env, "__ffi_load", vss_value_new_native(builtin_ffi_load));
    vss_env_define(env, "__ffi_find", vss_value_new_native(builtin_ffi_find));
    vss_env_define(env, "__ffi_call", vss_value_new_native(builtin_ffi_call));
    vss_env_define(env, "__ffi_close", vss_value_new_native(builtin_ffi_close));

    // OS Process & IPC Pipes
    vss_env_define(env, "__process_spawn", vss_value_new_native(builtin_process_spawn));
    vss_env_define(env, "__process_wait", vss_value_new_native(builtin_process_wait));
    vss_env_define(env, "__pipe_create", vss_value_new_native(builtin_pipe_create));
    vss_env_define(env, "__pipe_write", vss_value_new_native(builtin_pipe_write));
    vss_env_define(env, "__pipe_read", vss_value_new_native(builtin_pipe_read));
    vss_env_define(env, "__pipe_close", vss_value_new_native(builtin_pipe_close));

    // Cycle-Detecting GC
    vss_env_define(env, "__gc_collect", vss_value_new_native(builtin_gc_collect));

    // Bitwise & CRC32 Primitives
    vss_env_define(env, "__bit_and", vss_value_new_native(builtin_bit_and));
    vss_env_define(env, "__bit_or", vss_value_new_native(builtin_bit_or));
    vss_env_define(env, "__bit_xor", vss_value_new_native(builtin_bit_xor));
    vss_env_define(env, "__bit_shl", vss_value_new_native(builtin_bit_shl));
    vss_env_define(env, "__bit_shr", vss_value_new_native(builtin_bit_shr));
    vss_env_define(env, "__bit_not", vss_value_new_native(builtin_bit_not));
    vss_env_define(env, "__bit_slice", vss_value_new_native(builtin_bit_slice));
    vss_env_define(env, "__bit_popcount", vss_value_new_native(builtin_bit_popcount));
    vss_env_define(env, "__crc32", vss_value_new_native(builtin_crc32));

    // OS Worker Threads & Synchronized Channels
    vss_env_define(env, "__thread_spawn", vss_value_new_native(builtin_thread_spawn));
    vss_env_define(env, "__thread_join", vss_value_new_native(builtin_thread_join));
    vss_env_define(env, "__sync_channel_create", vss_value_new_native(builtin_sync_channel_create));
    vss_env_define(env, "__sync_channel_send", vss_value_new_native(builtin_sync_channel_send));
    vss_env_define(env, "__sync_channel_recv", vss_value_new_native(builtin_sync_channel_recv));
    vss_env_define(env, "__sync_channel_count", vss_value_new_native(builtin_sync_channel_count));
    vss_env_define(env, "__sync_channel_close", vss_value_new_native(builtin_sync_channel_close));

    // Native TCP Sockets & DB Close & High-Res Time
    vss_env_define(env, "__socket_listen", vss_value_new_native(builtin_socket_listen));
    vss_env_define(env, "__socket_accept", vss_value_new_native(builtin_socket_accept));
    vss_env_define(env, "__socket_connect", vss_value_new_native(builtin_socket_connect));
    vss_env_define(env, "__socket_send", vss_value_new_native(builtin_socket_send));
    vss_env_define(env, "__socket_recv", vss_value_new_native(builtin_socket_recv));
    vss_env_define(env, "__socket_close", vss_value_new_native(builtin_socket_close));
    vss_env_define(env, "__db_close", vss_value_new_native(builtin_db_close));
    vss_env_define(env, "__time_ms", vss_value_new_native(builtin_time_ms));

    // Streaming File I/O
    vss_env_define(env, "__file_open", vss_value_new_native(builtin_file_open));
    vss_env_define(env, "__file_read_line", vss_value_new_native(builtin_file_read_line));
    vss_env_define(env, "__file_write_str", vss_value_new_native(builtin_file_write_str));
    vss_env_define(env, "__file_close", vss_value_new_native(builtin_file_close));

    // Post-Quantum Cryptography (FIPS 202 / FIPS 203 ML-KEM-768 / PQ Signatures / PQ AEAD)
    vss_env_define(env, "__crypto_sha3_256", vss_value_new_native(builtin_crypto_sha3_256));
    vss_env_define(env, "__crypto_sha3_512", vss_value_new_native(builtin_crypto_sha3_512));
    vss_env_define(env, "__crypto_random_hex", vss_value_new_native(builtin_crypto_random_hex));
    vss_env_define(env, "__crypto_argon2id_hash", vss_value_new_native(builtin_crypto_argon2id_hash));
    vss_env_define(env, "__crypto_argon2id_verify", vss_value_new_native(builtin_crypto_argon2id_verify));
    vss_env_define(env, "__crypto_ct_equal", vss_value_new_native(builtin_crypto_ct_equal));
    vss_env_define(env, "__secret_new", vss_value_new_native(builtin_secret_new));
    vss_env_define(env, "__secret_random", vss_value_new_native(builtin_secret_random));
    vss_env_define(env, "__secret_from_hex", vss_value_new_native(builtin_secret_from_hex));
    vss_env_define(env, "__secret_to_hex", vss_value_new_native(builtin_secret_to_hex));
    vss_env_define(env, "__secret_wipe", vss_value_new_native(builtin_secret_wipe));
    vss_env_define(env, "__secret_len", vss_value_new_native(builtin_secret_len));
    vss_env_define(env, "__secret_ct_equal", vss_value_new_native(builtin_secret_ct_equal));
    vss_env_define(env, "__pqc_kem_keygen", vss_value_new_native(builtin_pqc_kem_keygen));
    vss_env_define(env, "__pqc_kem_encaps", vss_value_new_native(builtin_pqc_kem_encaps));
    vss_env_define(env, "__pqc_kem_decaps", vss_value_new_native(builtin_pqc_kem_decaps));
    vss_env_define(env, "__pqc_sign_keygen", vss_value_new_native(builtin_pqc_sign_keygen));
    vss_env_define(env, "__pqc_sign", vss_value_new_native(builtin_pqc_sign));
    vss_env_define(env, "__pqc_verify", vss_value_new_native(builtin_pqc_verify));
    vss_env_define(env, "__pqc_encrypt", vss_value_new_native(builtin_pqc_encrypt));
    vss_env_define(env, "__pqc_decrypt", vss_value_new_native(builtin_pqc_decrypt));
    vss_env_define(env, "__crypto_sha384", vss_value_new_native(builtin_crypto_sha384));
    vss_env_define(env, "__crypto_sha512", vss_value_new_native(builtin_crypto_sha512));
    vss_env_define(env, "__crypto_shake128", vss_value_new_native(builtin_crypto_shake128));
    vss_env_define(env, "__crypto_shake256", vss_value_new_native(builtin_crypto_shake256));
    vss_env_define(env, "__pqc_mlkem_keygen", vss_value_new_native(builtin_pqc_mlkem_keygen));
    vss_env_define(env, "__pqc_mlkem_encaps", vss_value_new_native(builtin_pqc_mlkem_encaps));
    vss_env_define(env, "__pqc_mlkem_decaps", vss_value_new_native(builtin_pqc_mlkem_decaps));
    vss_env_define(env, "__pqc_mlkem_keygen_secret", vss_value_new_native(builtin_pqc_mlkem_keygen_secret));
    vss_env_define(env, "__pqc_mlkem_encaps_secret", vss_value_new_native(builtin_pqc_mlkem_encaps_secret));
    vss_env_define(env, "__pqc_mlkem_decaps_secret", vss_value_new_native(builtin_pqc_mlkem_decaps_secret));
    vss_env_define(env, "__pqc_mldsa_keygen", vss_value_new_native(builtin_pqc_mldsa_keygen));
    vss_env_define(env, "__pqc_mldsa_sign", vss_value_new_native(builtin_pqc_mldsa_sign));
    vss_env_define(env, "__pqc_mldsa_verify", vss_value_new_native(builtin_pqc_mldsa_verify));
    vss_env_define(env, "__pqc_slhdsa_keygen", vss_value_new_native(builtin_pqc_slhdsa_keygen));
    vss_env_define(env, "__pqc_slhdsa_sign", vss_value_new_native(builtin_pqc_slhdsa_sign));
    vss_env_define(env, "__pqc_slhdsa_verify", vss_value_new_native(builtin_pqc_slhdsa_verify));
    vss_env_define(env, "__pqc_hybrid_keygen", vss_value_new_native(builtin_pqc_hybrid_keygen));
    vss_env_define(env, "__pqc_hybrid_encaps", vss_value_new_native(builtin_pqc_hybrid_encaps));
    vss_env_define(env, "__pqc_hybrid_decaps", vss_value_new_native(builtin_pqc_hybrid_decaps));

    // Regular Expressions
    vss_env_define(env, "__regex_is_valid", vss_value_new_native(builtin_regex_is_valid));
    vss_env_define(env, "__regex_is_match", vss_value_new_native(builtin_regex_is_match));
    vss_env_define(env, "__regex_match", vss_value_new_native(builtin_regex_match));
    vss_env_define(env, "__regex_full_match", vss_value_new_native(builtin_regex_full_match));
    vss_env_define(env, "__regex_search", vss_value_new_native(builtin_regex_search));
    vss_env_define(env, "__regex_find_all", vss_value_new_native(builtin_regex_find_all));
    vss_env_define(env, "__regex_find_all_matches", vss_value_new_native(builtin_regex_find_all_matches));
    vss_env_define(env, "__regex_replace", vss_value_new_native(builtin_regex_replace));
    vss_env_define(env, "__regex_replace_all", vss_value_new_native(builtin_regex_replace_all));
    vss_env_define(env, "__regex_split", vss_value_new_native(builtin_regex_split));
    vss_env_define(env, "__regex_escape", vss_value_new_native(builtin_regex_escape));

    // Prism Native Graphics, TrueType Fonts, Image I/O & Audio Primitives
#if !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
    vss_register_prism_native_builtins(env);
#endif

    // Load VSS Standard Library
    static const char *stdlib_source =
        "object Generator\n"
        "    field _state\n"
        "    field _done\n"
        "    field _result\n"
        "    task create needs state\n"
        "        mine._state becomes state\n"
        "        mine._done becomes no\n"
        "        mine._result becomes empty\n"
        "    finish\n"
        "    task next needs\n"
        "        send __generator_next(mine)\n"
        "    finish\n"
        "    task is_done needs\n"
        "        send __generator_is_done(mine)\n"
        "    finish\n"
        "    task result needs\n"
        "        send mine._result\n"
        "    finish\n"
        "    task close needs\n"
        "        send __generator_close(mine)\n"
        "    finish\n"
        "    task collect needs\n"
        "        make res becomes []\n"
        "        repeat each v in mine\n"
        "            put v into res\n"
        "        finish\n"
        "        send res\n"
        "    finish\n"
        "    task take needs n\n"
        "        make res becomes []\n"
        "        make count becomes 0\n"
        "        when n at_most 0\n"
        "            send res\n"
        "        finish\n"
        "        repeat each v in mine\n"
        "            put v into res\n"
        "            count becomes count + 1\n"
        "            when count at_least n\n"
        "                leave\n"
        "            finish\n"
        "        finish\n"
        "        send res\n"
        "    finish\n"
        "finish\n"
        "\n"
        "task map_list needs list, fn\n"
        "    make res becomes []\n"
        "    repeat each x in list\n"
        "        put fn(x) into res\n"
        "    finish\n"
        "    send res\n"
        "finish\n"
        "\n"
        "task filter needs list, fn\n"
        "    make res becomes []\n"
        "    repeat each x in list\n"
        "        when fn(x) same_as yes\n"
        "            put x into res\n"
        "        finish\n"
        "    finish\n"
        "    send res\n"
        "finish\n"
        "\n"
        "task reduce needs list, initial, fn\n"
        "    make acc becomes initial\n"
        "    repeat each x in list\n"
        "        acc becomes fn(acc, x)\n"
        "    finish\n"
        "    send acc\n"
        "finish\n";

    VSS_Lexer lexer;
    vss_lexer_init(&lexer, stdlib_source);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    if (!parser.had_error) {
        VSS_ObjFunction *func = vss_compile_program(ast);
        if (func) {
            vss_vm_run(func, env);
            vss_function_release(func);
        }
        vss_block_free(ast);
    }
}
