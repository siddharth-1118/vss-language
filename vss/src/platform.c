#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "common.h"
#include "platform.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VSS_THREAD_LOCAL const char *vss_current_source = NULL;
VSS_THREAD_LOCAL int vss_diag_last_line = 0;
VSS_THREAD_LOCAL int vss_diag_last_col = 0;
VSS_THREAD_LOCAL char vss_diag_last_msg[256] = {0};

static char *platform_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
}

#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
/* Pure ISO C99 stubs for WebAssembly / Explorer sandbox builds */
bool vss_network_init(void) { return false; }
void vss_network_cleanup(void) {}
VSS_Socket vss_socket_create(void) { return VSS_INVALID_SOCKET; }
VSS_Socket vss_socket_connect(const char *host, int port) { (void)host; (void)port; return VSS_INVALID_SOCKET; }
bool vss_socket_bind(VSS_Socket sock, int port) { (void)sock; (void)port; return false; }
bool vss_socket_listen(VSS_Socket sock, int backlog) { (void)sock; (void)backlog; return false; }
VSS_Socket vss_socket_accept(VSS_Socket sock) { (void)sock; return VSS_INVALID_SOCKET; }
int vss_socket_send(VSS_Socket sock, const char *buf, int len) { (void)sock; (void)buf; (void)len; return -1; }
int vss_socket_recv(VSS_Socket sock, char *buf, int len) { (void)sock; (void)buf; (void)len; return -1; }
void vss_socket_close(VSS_Socket sock) { (void)sock; }
bool vss_file_exists(const char *path) { (void)path; return false; }
bool vss_dir_exists(const char *path) { (void)path; return false; }
bool vss_make_dir(const char *path) { (void)path; return false; }
bool vss_list_dir_clean_vssc(const char *path) { (void)path; return false; }
int vss_scan_htmvss(const char *path, char ***filenames) { (void)path; *filenames = NULL; return 0; }
int vss_list_dir(const char *path, char ***filenames) { (void)path; *filenames = NULL; return 0; }
void vss_launch_browser(int port, const char *filename) { (void)port; (void)filename; }
int vss_execute_cmd(const char *cmd) { (void)cmd; return -1; }
char *vss_get_home_dir(void) { return platform_strdup(""); }
bool vss_get_exe_dir(char *buf, size_t size) { if (buf && size > 0) buf[0] = '\0'; return false; }
bool vss_get_executable_path(char *buf, size_t size) { if (buf && size > 0) buf[0] = '\0'; return false; }
bool vss_thread_create(VSS_Thread *thread, VSS_ThreadFn fn, void *arg) { (void)thread; (void)fn; (void)arg; return false; }
bool vss_thread_join(VSS_Thread thread) { (void)thread; return false; }
void vss_mutex_init(VSS_Mutex *mutex) { (void)mutex; }
void vss_mutex_destroy(VSS_Mutex *mutex) { (void)mutex; }
void vss_mutex_lock(VSS_Mutex *mutex) { (void)mutex; }
void vss_mutex_unlock(VSS_Mutex *mutex) { (void)mutex; }
void vss_compile_lock_init(void) {}
void vss_compile_lock(void) {}
void vss_compile_unlock(void) {}
double vss_time_ms(void) { return 0.0; }
uint64_t vss_file_mtime(const char *path) { (void)path; return 0; }

#elif defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <windows.h>
#include <shellapi.h>

bool vss_network_init(void) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2,2), &wsa) != 0) {
        return false;
    }
    return true;
}

void vss_network_cleanup(void) {
    WSACleanup();
}

VSS_Socket vss_socket_create(void) {
    VSS_Socket sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) return VSS_INVALID_SOCKET;
    
    // On Windows, SO_EXCLUSIVEADDRUSE prevents zombie processes from sharing the same port
    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&opt, sizeof(opt));
    return sock;
}

VSS_Socket vss_socket_connect(const char *host, int port) {
    if (!host || port <= 0) return VSS_INVALID_SOCKET;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        return VSS_INVALID_SOCKET;
    }
    VSS_Socket sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock != INVALID_SOCKET) {
        if (connect(sock, res->ai_addr, (int)res->ai_addrlen) == SOCKET_ERROR) {
            closesocket(sock);
            sock = VSS_INVALID_SOCKET;
        }
    }
    freeaddrinfo(res);
    return sock;
}

bool vss_socket_bind(VSS_Socket sock, int port) {
    struct sockaddr_in address;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);
    if (bind(sock, (struct sockaddr *)&address, sizeof(address)) == SOCKET_ERROR) {
        return false;
    }
    return true;
}

bool vss_socket_listen(VSS_Socket sock, int backlog) {
    if (listen(sock, backlog) == SOCKET_ERROR) {
        return false;
    }
    return true;
}

VSS_Socket vss_socket_accept(VSS_Socket sock) {
    VSS_Socket client = accept(sock, NULL, NULL);
    if (client == INVALID_SOCKET) return VSS_INVALID_SOCKET;
    return client;
}

int vss_socket_send(VSS_Socket sock, const char *buf, int len) {
    return send(sock, buf, len, 0);
}

int vss_socket_recv(VSS_Socket sock, char *buf, int len) {
    return recv(sock, buf, len, 0);
}

void vss_socket_close(VSS_Socket sock) {
    if (sock != INVALID_SOCKET) {
        shutdown(sock, SD_SEND);
        closesocket(sock);
    }
}

bool vss_file_exists(const char *path) {
    DWORD dwAttrib = GetFileAttributesA(path);
    return (dwAttrib != INVALID_FILE_ATTRIBUTES && !(dwAttrib & FILE_ATTRIBUTE_DIRECTORY));
}

bool vss_dir_exists(const char *path) {
    DWORD dwAttrib = GetFileAttributesA(path);
    return (dwAttrib != INVALID_FILE_ATTRIBUTES && (dwAttrib & FILE_ATTRIBUTE_DIRECTORY));
}

bool vss_make_dir(const char *path) {
    return CreateDirectoryA(path, NULL) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

bool vss_list_dir_clean_vssc(const char *path) {
    size_t path_len = strlen(path);
    size_t total_len = path_len + 8; // path + "\\*.vssc" + null
    char *search_path = malloc(total_len);
    if (!search_path) return false;
    snprintf(search_path, total_len, "%s\\*.vssc", path);
    
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(search_path, &fd);
    free(search_path);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            size_t file_len = strlen(fd.cFileName);
            size_t fp_len = path_len + 1 + file_len + 1; // path + "\\" + file + null
            char *filepath = malloc(fp_len);
            if (filepath) {
                snprintf(filepath, fp_len, "%s\\%s", path, fd.cFileName);
                DeleteFileA(filepath);
                free(filepath);
            }
            printf("  Removed: %s\n", fd.cFileName);
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }
    return true;
}

int vss_scan_htmvss(const char *path, char ***filenames) {
    size_t path_len = strlen(path);
    size_t total_len = path_len + 10; // path + "\\*.htmvss" + null
    char *search_path = malloc(total_len);
    if (!search_path) {
        *filenames = NULL;
        return 0;
    }
    snprintf(search_path, total_len, "%s\\*.htmvss", path);
    
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(search_path, &fd);
    free(search_path);
    if (hFind == INVALID_HANDLE_VALUE) {
        *filenames = NULL;
        return 0;
    }
    
    int count = 0;
    char **list = NULL;
    do {
        list = realloc(list, sizeof(char*) * (count + 1));
        list[count] = platform_strdup(fd.cFileName);
        count++;
    } while (FindNextFileA(hFind, &fd));
    
    FindClose(hFind);
    *filenames = list;
    return count;
}

int vss_list_dir(const char *path, char ***filenames) {
    size_t path_len = strlen(path);
    size_t total_len = path_len + 5; // path + "\\*" + null
    char *search_path = malloc(total_len);
    if (!search_path) {
        *filenames = NULL;
        return 0;
    }
    snprintf(search_path, total_len, "%s\\*", path);
    
    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(search_path, &fd);
    free(search_path);
    if (hFind == INVALID_HANDLE_VALUE) {
        *filenames = NULL;
        return 0;
    }
    
    int count = 0;
    char **list = NULL;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) {
            continue;
        }
        list = realloc(list, sizeof(char*) * (count + 1));
        list[count] = platform_strdup(fd.cFileName);
        count++;
    } while (FindNextFileA(hFind, &fd));
    
    FindClose(hFind);
    *filenames = list;
    return count;
}

void vss_launch_browser(int port, const char *filename) {
    char url[512];
    snprintf(url, sizeof(url), "http://localhost:%d/%s", port, filename);
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
}

int vss_execute_cmd(const char *cmd) {
    return system(cmd);
}

char *vss_get_home_dir(void) {
    const char *home = getenv("USERPROFILE");
    if (!home) {
        const char *drive = getenv("HOMEDRIVE");
        const char *path = getenv("HOMEPATH");
        if (drive && path) {
            char *buf = malloc(strlen(drive) + strlen(path) + 1);
            sprintf(buf, "%s%s", drive, path);
            return buf;
        }
    }
    return home ? platform_strdup(home) : NULL;
}

bool vss_get_executable_path(char *buf, size_t size) {
    if (!buf || size == 0) return false;
    DWORD len = GetModuleFileNameA(NULL, buf, (DWORD)size);
    if (len == 0 || len >= size) {
        buf[0] = '\0';
        return false;
    }
    buf[len] = '\0';
    return true;
}

bool vss_get_exe_dir(char *buf, size_t size) {
    if (!vss_get_executable_path(buf, size)) return false;
    char *sep1 = strrchr(buf, '\\');
    char *sep2 = strrchr(buf, '/');
    char *sep = (sep1 > sep2) ? sep1 : sep2;
    if (sep) *sep = '\0';
    return true;
}

typedef struct {
    VSS_ThreadFn fn;
    void *arg;
} WinThreadTrampoline;

static DWORD WINAPI win_thread_entry(LPVOID param) {
    WinThreadTrampoline *t = (WinThreadTrampoline *)param;
    VSS_ThreadFn fn = t->fn;
    void *arg = t->arg;
    free(t);
    fn(arg);
    return 0;
}

bool vss_thread_create(VSS_Thread *thread, VSS_ThreadFn fn, void *arg) {
    if (!thread || !fn) return false;
    WinThreadTrampoline *t = (WinThreadTrampoline *)malloc(sizeof(WinThreadTrampoline));
    if (!t) return false;
    t->fn = fn;
    t->arg = arg;
    HANDLE h = CreateThread(NULL, 0, win_thread_entry, t, 0, NULL);
    if (!h) {
        free(t);
        return false;
    }
    *thread = h;
    return true;
}

bool vss_thread_join(VSS_Thread thread) {
    if (!thread) return false;
    DWORD res = WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return res == WAIT_OBJECT_0;
}

void vss_mutex_init(VSS_Mutex *mutex) {
    if (mutex) InitializeCriticalSection(mutex);
}

void vss_mutex_destroy(VSS_Mutex *mutex) {
    if (mutex) DeleteCriticalSection(mutex);
}

void vss_mutex_lock(VSS_Mutex *mutex) {
    if (mutex) EnterCriticalSection(mutex);
}

void vss_mutex_unlock(VSS_Mutex *mutex) {
    if (mutex) LeaveCriticalSection(mutex);
}

static CRITICAL_SECTION g_vss_compile_cs;
static volatile LONG g_vss_compile_cs_init = 0;

void vss_compile_lock_init(void) {
    if (InterlockedCompareExchange(&g_vss_compile_cs_init, 1, 0) == 0) {
        InitializeCriticalSection(&g_vss_compile_cs);
    }
}

void vss_compile_lock(void) {
    vss_compile_lock_init();
    EnterCriticalSection(&g_vss_compile_cs);
}

void vss_compile_unlock(void) {
    LeaveCriticalSection(&g_vss_compile_cs);
}

double vss_time_ms(void) {
    static LARGE_INTEGER freq = {0};
    if (freq.QuadPart == 0) {
        QueryPerformanceFrequency(&freq);
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart * 1000.0 / (double)freq.QuadPart;
}

uint64_t vss_file_mtime(const char *path) {
    if (!path) return 0;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &fad)) {
        return 0;
    }
    ULARGE_INTEGER uli;
    uli.LowPart = fad.ftLastWriteTime.dwLowDateTime;
    uli.HighPart = fad.ftLastWriteTime.dwHighDateTime;
    return (uint64_t)uli.QuadPart;
}

#else
// POSIX Implementation (Linux/macOS)
#include <limits.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netdb.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

bool vss_network_init(void) {
    return true;
}

void vss_network_cleanup(void) {
    // No-op
}

VSS_Socket vss_socket_create(void) {
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0) return VSS_INVALID_SOCKET;
    
    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    return sock;
}

VSS_Socket vss_socket_connect(const char *host, int port) {
    if (!host || port <= 0) return VSS_INVALID_SOCKET;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        return VSS_INVALID_SOCKET;
    }
    int sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock >= 0) {
        if (connect(sock, res->ai_addr, res->ai_addrlen) < 0) {
            close(sock);
            sock = VSS_INVALID_SOCKET;
        }
    }
    freeaddrinfo(res);
    return sock;
}

bool vss_socket_bind(VSS_Socket sock, int port) {
    struct sockaddr_in address;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(port);
    if (bind(sock, (struct sockaddr *)&address, sizeof(address)) < 0) {
        return false;
    }
    return true;
}

bool vss_socket_listen(VSS_Socket sock, int backlog) {
    if (listen(sock, backlog) < 0) {
        return false;
    }
    return true;
}

VSS_Socket vss_socket_accept(VSS_Socket sock) {
    int client = accept(sock, NULL, NULL);
    if (client < 0) return VSS_INVALID_SOCKET;
    return client;
}

int vss_socket_send(VSS_Socket sock, const char *buf, int len) {
    return send(sock, buf, len, 0);
}

int vss_socket_recv(VSS_Socket sock, char *buf, int len) {
    return recv(sock, buf, len, 0);
}

void vss_socket_close(VSS_Socket sock) {
    if (sock >= 0) {
        shutdown(sock, SHUT_WR);
        close(sock);
    }
}

bool vss_file_exists(const char *path) {
    return access(path, F_OK) == 0;
}

bool vss_dir_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool vss_make_dir(const char *path) {
    return mkdir(path, 0777) == 0;
}

bool vss_list_dir_clean_vssc(const char *path) {
    DIR *d = opendir(path);
    if (d) {
        size_t path_len = strlen(path);
        struct dirent *dir;
        while ((dir = readdir(d)) != NULL) {
            char *ext = strrchr(dir->d_name, '.');
            if (ext && strcmp(ext, ".vssc") == 0) {
                size_t file_len = strlen(dir->d_name);
                size_t fp_len = path_len + 1 + file_len + 1; // path + "/" + file + null
                char *filepath = malloc(fp_len);
                if (filepath) {
                    snprintf(filepath, fp_len, "%s/%s", path, dir->d_name);
                    remove(filepath);
                    free(filepath);
                }
                printf("  Removed: %s\n", dir->d_name);
            }
        }
        closedir(d);
    }
    return true;
}

int vss_scan_htmvss(const char *path, char ***filenames) {
    DIR *d = opendir(path);
    if (!d) {
        *filenames = NULL;
        return 0;
    }
    
    int count = 0;
    char **list = NULL;
    struct dirent *dir;
    while ((dir = readdir(d)) != NULL) {
        char *ext = strrchr(dir->d_name, '.');
        if (ext && strcmp(ext, ".htmvss") == 0) {
            list = realloc(list, sizeof(char*) * (count + 1));
            list[count] = platform_strdup(dir->d_name);
            count++;
        }
    }
    closedir(d);
    *filenames = list;
    return count;
}

int vss_list_dir(const char *path, char ***filenames) {
    DIR *d = opendir(path);
    if (!d) {
        *filenames = NULL;
        return 0;
    }
    
    int count = 0;
    char **list = NULL;
    struct dirent *dir;
    while ((dir = readdir(d)) != NULL) {
        if (strcmp(dir->d_name, ".") == 0 || strcmp(dir->d_name, "..") == 0) {
            continue;
        }
        list = realloc(list, sizeof(char*) * (count + 1));
        list[count] = platform_strdup(dir->d_name);
        count++;
    }
    closedir(d);
    *filenames = list;
    return count;
}

void vss_launch_browser(int port, const char *filename) {
    char launch_cmd[512];
#ifdef __APPLE__
    snprintf(launch_cmd, sizeof(launch_cmd), "open http://localhost:%d/%s 2>/dev/null &", port, filename);
#else
    snprintf(launch_cmd, sizeof(launch_cmd), "xdg-open http://localhost:%d/%s 2>/dev/null &", port, filename);
#endif
    int rc = system(launch_cmd);
    (void)rc;
}

int vss_execute_cmd(const char *cmd) {
    return system(cmd);
}

char *vss_get_home_dir(void) {
    const char *home = getenv("HOME");
    return home ? platform_strdup(home) : NULL;
}

bool vss_get_executable_path(char *buf, size_t size) {
    if (!buf || size == 0) return false;
#ifdef __APPLE__
    uint32_t sz = (uint32_t)size;
    if (_NSGetExecutablePath(buf, &sz) == 0) {
        buf[size - 1] = '\0';
        return true;
    }
    buf[0] = '\0';
    return false;
#elif defined(__linux__)
    ssize_t len = readlink("/proc/self/exe", buf, size - 1);
    if (len > 0) {
        buf[len] = '\0';
        return true;
    }
    buf[0] = '\0';
    return false;
#else
    buf[0] = '\0';
    return false;
#endif
}

bool vss_get_exe_dir(char *buf, size_t size) {
    if (!vss_get_executable_path(buf, size)) return false;
    char *sep = strrchr(buf, '/');
    if (sep) *sep = '\0';
    return true;
}

typedef struct {
    VSS_ThreadFn fn;
    void *arg;
} PosixThreadTrampoline;

static void *posix_thread_entry(void *param) {
    PosixThreadTrampoline *t = (PosixThreadTrampoline *)param;
    VSS_ThreadFn fn = t->fn;
    void *arg = t->arg;
    free(t);
    fn(arg);
    return NULL;
}

bool vss_thread_create(VSS_Thread *thread, VSS_ThreadFn fn, void *arg) {
    if (!thread || !fn) return false;
    PosixThreadTrampoline *t = (PosixThreadTrampoline *)malloc(sizeof(PosixThreadTrampoline));
    if (!t) return false;
    t->fn = fn;
    t->arg = arg;
    if (pthread_create(thread, NULL, posix_thread_entry, t) != 0) {
        free(t);
        return false;
    }
    return true;
}

bool vss_thread_join(VSS_Thread thread) {
    return pthread_join(thread, NULL) == 0;
}

void vss_mutex_init(VSS_Mutex *mutex) {
    if (mutex) pthread_mutex_init(mutex, NULL);
}

void vss_mutex_destroy(VSS_Mutex *mutex) {
    if (mutex) pthread_mutex_destroy(mutex);
}

void vss_mutex_lock(VSS_Mutex *mutex) {
    if (mutex) pthread_mutex_lock(mutex);
}

void vss_mutex_unlock(VSS_Mutex *mutex) {
    if (mutex) pthread_mutex_unlock(mutex);
}

static pthread_mutex_t g_vss_compile_mtx = PTHREAD_MUTEX_INITIALIZER;

void vss_compile_lock_init(void) {
    /* Static initializer already ready */
}

void vss_compile_lock(void) {
    pthread_mutex_lock(&g_vss_compile_mtx);
}

void vss_compile_unlock(void) {
    pthread_mutex_unlock(&g_vss_compile_mtx);
}

double vss_time_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

uint64_t vss_file_mtime(const char *path) {
    if (!path) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (uint64_t)st.st_mtime;
}

#endif

static bool is_sep(char c) {
    return c == '/' || c == '\\';
}

static bool has_vss_extension(const char *path) {
    if (!path) return false;
    size_t len = strlen(path);
    return len >= 4 && strcmp(path + len - 4, ".vss") == 0;
}

static bool is_explicit_relative_mod(const char *m) {
    if (!m) return false;
    if (m[0] == '.' && (m[1] == '/' || m[1] == '\\' || m[1] == '\0')) return true;
    if (m[0] == '.' && m[1] == '.' && (m[2] == '/' || m[2] == '\\' || m[2] == '\0')) return true;
    return false;
}

static bool is_absolute_mod_path(const char *m) {
    if (!m || m[0] == '\0') return false;
    if (is_sep(m[0])) return true;
    if (isalpha((unsigned char)m[0]) && m[1] == ':' && is_sep(m[2])) return true;
    return false;
}

static void extract_parent_dir(const char *filepath, char *out_dir, size_t out_size) {
    if (!out_dir || out_size == 0) return;
    out_dir[0] = '\0';
    if (!filepath || filepath[0] == '\0') return;
    const char *last_fwd = strrchr(filepath, '/');
    const char *last_back = strrchr(filepath, '\\');
    const char *sep = (last_fwd > last_back) ? last_fwd : last_back;
    if (!sep) return;
    if (sep == filepath) {
        snprintf(out_dir, out_size, "/");
        return;
    }
    size_t len = (size_t)(sep - filepath);
    if (len >= out_size) len = out_size - 1;
    memcpy(out_dir, filepath, len);
    out_dir[len] = '\0';
}

bool vss_path_canonical(const char *path, char *out, size_t out_size) {
    if (!path || !out || out_size == 0) return false;
    out[0] = '\0';
#if defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
    snprintf(out, out_size, "%s", path);
    return path[0] != '\0';
#elif defined(_WIN32)
    char resolved[1024];
    if (_fullpath(resolved, path, sizeof(resolved)) == NULL) {
        snprintf(out, out_size, "%s", path);
        return false;
    }
    size_t i = 0;
    for (; resolved[i] != '\0' && i + 1 < out_size; i++) {
        char c = resolved[i];
        if (c == '\\') c = '/';
        else c = (char)tolower((unsigned char)c);
        out[i] = c;
    }
    out[i] = '\0';
    return true;
#else
    char resolved[PATH_MAX];
    if (realpath(path, resolved) == NULL) {
        snprintf(out, out_size, "%s", path);
        return false;
    }
    snprintf(out, out_size, "%s", resolved);
    return true;
#endif
}

static bool try_module_file(const char *candidate, char *out_filepath, size_t out_size,
                            char *out_canonical, size_t canon_size) {
    if (!candidate || candidate[0] == '\0') return false;
    if (!vss_file_exists(candidate) || vss_dir_exists(candidate)) return false;
    if (out_filepath && out_size > 0) {
        snprintf(out_filepath, out_size, "%s", candidate);
    }
    if (out_canonical && canon_size > 0) {
        if (!vss_path_canonical(candidate, out_canonical, canon_size)) {
            snprintf(out_canonical, canon_size, "%s", candidate);
        }
    }
    return true;
}

static bool try_module_base(const char *base, char *out_filepath, size_t out_size,
                            char *out_canonical, size_t canon_size) {
    if (!base || base[0] == '\0') return false;
    char cand[1024];
    if (has_vss_extension(base)) {
        return try_module_file(base, out_filepath, out_size, out_canonical, canon_size);
    }
    snprintf(cand, sizeof(cand), "%s.vss", base);
    if (try_module_file(cand, out_filepath, out_size, out_canonical, canon_size)) {
        return true;
    }
    snprintf(cand, sizeof(cand), "%s/index.vss", base);
    return try_module_file(cand, out_filepath, out_size, out_canonical, canon_size);
}

bool vss_resolve_module_path(const char *module_name, const char *importer_path,
                             char *out_filepath, size_t out_size,
                             char *out_canonical, size_t canon_size) {
    if (!module_name || module_name[0] == '\0') return false;
    if (out_filepath && out_size > 0) out_filepath[0] = '\0';
    if (out_canonical && canon_size > 0) out_canonical[0] = '\0';

    char importer_dir[512];
    extract_parent_dir(importer_path, importer_dir, sizeof(importer_dir));

    char base[1024];
    if (is_explicit_relative_mod(module_name)) {
        const char *rel = module_name;
        if (rel[0] == '.' && is_sep(rel[1])) rel += 2;
        if (importer_dir[0] != '\0') {
            snprintf(base, sizeof(base), "%s/%s", importer_dir, rel);
        } else {
            snprintf(base, sizeof(base), "%s", module_name);
        }
        return try_module_base(base, out_filepath, out_size, out_canonical, canon_size);
    }

    if (is_absolute_mod_path(module_name)) {
        return try_module_base(module_name, out_filepath, out_size, out_canonical, canon_size);
    }

    /* 1. Importing script directory & its local .vss_modules */
    if (importer_dir[0] != '\0') {
        snprintf(base, sizeof(base), "%s/%s", importer_dir, module_name);
        if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;
        snprintf(base, sizeof(base), "%s/.vss_modules/%s", importer_dir, module_name);
        if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;
    }

    /* 2. Current working directory & local .vss_modules */
    if (try_module_base(module_name, out_filepath, out_size, out_canonical, canon_size)) return true;
    snprintf(base, sizeof(base), ".vss_modules/%s", module_name);
    if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;

    /* 3. Standard repository package/example directories */
    snprintf(base, sizeof(base), "packages/%s", module_name);
    if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;
    snprintf(base, sizeof(base), "browser/%s", module_name);
    if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;
    snprintf(base, sizeof(base), "examples/%s", module_name);
    if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;

    /* 4. Executable-relative packages */
    char exe_dir[512] = {0};
    if (vss_get_exe_dir(exe_dir, sizeof(exe_dir)) && exe_dir[0] != '\0') {
        snprintf(base, sizeof(base), "%s/packages/%s", exe_dir, module_name);
        if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;
        snprintf(base, sizeof(base), "%s/../packages/%s", exe_dir, module_name);
        if (try_module_base(base, out_filepath, out_size, out_canonical, canon_size)) return true;
    }

    return false;
}

void vss_derive_module_binding_name(const char *module_name, char *out, size_t out_size) {
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!module_name || module_name[0] == '\0') return;

    char buf[512];
    snprintf(buf, sizeof(buf), "%s", module_name);
    size_t len = strlen(buf);
    while (len > 0 && is_sep(buf[len - 1])) {
        buf[--len] = '\0';
    }
    if (len >= 4 && strcmp(buf + len - 4, ".vss") == 0) {
        buf[len - 4] = '\0';
        len -= 4;
    }

    char *last_fwd = strrchr(buf, '/');
    char *last_back = strrchr(buf, '\\');
    char *sep = (last_fwd > last_back) ? last_fwd : last_back;
    const char *base = sep ? (sep + 1) : buf;

    if (strcmp(base, "index") == 0 && sep != NULL) {
        *sep = '\0';
        char *p_fwd = strrchr(buf, '/');
        char *p_back = strrchr(buf, '\\');
        char *p_sep = (p_fwd > p_back) ? p_fwd : p_back;
        const char *parent = p_sep ? (p_sep + 1) : buf;
        if (parent[0] != '\0' && strcmp(parent, ".") != 0 && strcmp(parent, "..") != 0) {
            base = parent;
        }
    }

    snprintf(out, out_size, "%s", base);
}
