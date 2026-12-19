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
VSS_Socket vss_socket_connect_timeout(const char *host, int port, int timeout_ms) { (void)host; (void)port; (void)timeout_ms; return VSS_INVALID_SOCKET; }
bool vss_socket_set_timeout(VSS_Socket sock, int timeout_ms) { (void)sock; (void)timeout_ms; return false; }
int vss_socket_local_port(VSS_Socket sock) { (void)sock; return -1; }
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
bool vss_exec_argv_capture(const char *const *argv,
                           const char *stdin_data,
                           size_t stdin_len,
                           char **out_stdout,
                           size_t *out_len,
                           int *out_exit_code) {
    (void)argv; (void)stdin_data; (void)stdin_len;
    if (out_stdout) *out_stdout = NULL;
    if (out_len) *out_len = 0;
    if (out_exit_code) *out_exit_code = -1;
    return false;
}
char *vss_get_home_dir(void) { return platform_strdup(""); }
bool vss_get_exe_dir(char *buf, size_t size) { if (buf && size > 0) buf[0] = '\0'; return false; }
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

bool vss_socket_set_timeout(VSS_Socket sock, int timeout_ms) {
    if (sock == VSS_INVALID_SOCKET) return false;
    DWORD tv = (timeout_ms > 0) ? (DWORD)timeout_ms : 0;
    bool ok_r = (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv, sizeof(tv)) == 0);
    bool ok_s = (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv, sizeof(tv)) == 0);
    return ok_r && ok_s;
}

int vss_socket_local_port(VSS_Socket sock) {
    if (sock == VSS_INVALID_SOCKET) return -1;
    struct sockaddr_storage addr;
    int len = (int)sizeof(addr);
    if (getsockname(sock, (struct sockaddr *)&addr, &len) != 0) {
        return -1;
    }
    if (addr.ss_family == AF_INET) {
        return (int)ntohs(((struct sockaddr_in *)&addr)->sin_port);
    }
    if (addr.ss_family == AF_INET6) {
        return (int)ntohs(((struct sockaddr_in6 *)&addr)->sin6_port);
    }
    return -1;
}

VSS_Socket vss_socket_connect_timeout(const char *host, int port, int timeout_ms) {
    if (!host || port <= 0 || port > 65535) return VSS_INVALID_SOCKET;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        return VSS_INVALID_SOCKET;
    }

    VSS_Socket sock = VSS_INVALID_SOCKET;
    for (struct addrinfo *rp = res; rp != NULL; rp = rp->ai_next) {
        VSS_Socket cand = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (cand == INVALID_SOCKET) continue;

        if (timeout_ms <= 0) {
            if (connect(cand, rp->ai_addr, (int)rp->ai_addrlen) == 0) {
                sock = cand;
                break;
            }
            closesocket(cand);
            continue;
        }

        u_long nb = 1;
        if (ioctlsocket(cand, FIONBIO, &nb) != 0) {
            closesocket(cand);
            continue;
        }
        int rc = connect(cand, rp->ai_addr, (int)rp->ai_addrlen);
        bool connected = false;
        if (rc == 0) {
            connected = true;
        } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(cand, &wfds);
            FD_SET(cand, &efds);
            struct timeval tv;
            tv.tv_sec = timeout_ms / 1000;
            tv.tv_usec = (timeout_ms % 1000) * 1000;
            int sel = select(0, NULL, &wfds, &efds, &tv);
            if (sel > 0) {
                int so_err = 0;
                int slen = (int)sizeof(so_err);
                if (getsockopt(cand, SOL_SOCKET, SO_ERROR, (char *)&so_err, &slen) == 0 && so_err == 0) {
                    connected = true;
                }
            }
        }
        if (connected) {
            nb = 0;
            ioctlsocket(cand, FIONBIO, &nb);
            vss_socket_set_timeout(cand, timeout_ms);
            sock = cand;
            break;
        }
        closesocket(cand);
    }

    freeaddrinfo(res);
    return sock;
}

VSS_Socket vss_socket_connect(const char *host, int port) {
    return vss_socket_connect_timeout(host, port, 0);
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

typedef struct {
    HANDLE pipe_write;
    const char *data;
    size_t len;
} WinStdinFeedArgs;

static void win_stdin_feed_fn(void *arg) {
    WinStdinFeedArgs *fa = (WinStdinFeedArgs *)arg;
    size_t off = 0;
    while (off < fa->len) {
        DWORD chunk = (fa->len - off > 65536) ? 65536 : (DWORD)(fa->len - off);
        DWORD written = 0;
        if (!WriteFile(fa->pipe_write, fa->data + off, chunk, &written, NULL) || written == 0) {
            break;
        }
        off += (size_t)written;
    }
    CloseHandle(fa->pipe_write);
}

static bool win_append_quoted_arg(char **buf, size_t *len, size_t *cap, const char *arg, bool leading_space) {
    size_t alen = strlen(arg);
    bool needs_quotes = (alen == 0);
    for (size_t i = 0; i < alen && !needs_quotes; i++) {
        if (arg[i] == ' ' || arg[i] == '\t' || arg[i] == '"') {
            needs_quotes = true;
        }
    }
    size_t needed = *len + (leading_space ? 1 : 0) + alen * 2 + 4;
    if (needed > *cap) {
        size_t new_cap = (*cap == 0) ? 256 : *cap;
        while (new_cap < needed) new_cap *= 2;
        char *nb = (char *)realloc(*buf, new_cap);
        if (!nb) return false;
        *buf = nb;
        *cap = new_cap;
    }
    if (leading_space) (*buf)[(*len)++] = ' ';
    if (!needs_quotes) {
        memcpy(*buf + *len, arg, alen);
        *len += alen;
    } else {
        (*buf)[(*len)++] = '"';
        size_t bs = 0;
        for (size_t i = 0; i < alen; i++) {
            if (arg[i] == '\\') {
                bs++;
            } else if (arg[i] == '"') {
                for (size_t k = 0; k < bs * 2 + 1; k++) (*buf)[(*len)++] = '\\';
                bs = 0;
                (*buf)[(*len)++] = '"';
            } else {
                for (size_t k = 0; k < bs; k++) (*buf)[(*len)++] = '\\';
                bs = 0;
                (*buf)[(*len)++] = arg[i];
            }
        }
        for (size_t k = 0; k < bs * 2; k++) (*buf)[(*len)++] = '\\';
        (*buf)[(*len)++] = '"';
    }
    (*buf)[*len] = '\0';
    return true;
}

bool vss_exec_argv_capture(const char *const *argv,
                           const char *stdin_data,
                           size_t stdin_len,
                           char **out_stdout,
                           size_t *out_len,
                           int *out_exit_code) {
    if (out_stdout) *out_stdout = NULL;
    if (out_len) *out_len = 0;
    if (out_exit_code) *out_exit_code = -1;
    if (!argv || !argv[0]) return false;

    char *cmdline = NULL;
    size_t cmdlen = 0, cmdcap = 0;
    for (size_t i = 0; argv[i] != NULL; i++) {
        if (!win_append_quoted_arg(&cmdline, &cmdlen, &cmdcap, argv[i], i > 0)) {
            free(cmdline);
            return false;
        }
    }

    SECURITY_ATTRIBUTES sa;
    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = NULL;

    HANDLE hStdinRead = NULL, hStdinWrite = NULL;
    HANDLE hStdoutRead = NULL, hStdoutWrite = NULL;
    if (!CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0) ||
        !CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0)) {
        if (hStdinRead) CloseHandle(hStdinRead);
        if (hStdinWrite) CloseHandle(hStdinWrite);
        if (hStdoutRead) CloseHandle(hStdoutRead);
        if (hStdoutWrite) CloseHandle(hStdoutWrite);
        free(cmdline);
        return false;
    }
    SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNulErr = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &sa, OPEN_EXISTING, 0, NULL);

    STARTUPINFOA si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hStdinRead;
    si.hStdOutput = hStdoutWrite;
    si.hStdError = (hNulErr != INVALID_HANDLE_VALUE) ? hNulErr : hStdoutWrite;

    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    BOOL created = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE,
                                  CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    free(cmdline);
    CloseHandle(hStdinRead);
    CloseHandle(hStdoutWrite);
    if (hNulErr != INVALID_HANDLE_VALUE) CloseHandle(hNulErr);

    if (!created) {
        CloseHandle(hStdinWrite);
        CloseHandle(hStdoutRead);
        return false;
    }

    WinStdinFeedArgs feed_args;
    VSS_Thread feed_thread = NULL;
    bool has_feeder = false;
    if (stdin_data && stdin_len > 0) {
        feed_args.pipe_write = hStdinWrite;
        feed_args.data = stdin_data;
        feed_args.len = stdin_len;
        if (vss_thread_create(&feed_thread, win_stdin_feed_fn, &feed_args)) {
            has_feeder = true;
        } else {
            CloseHandle(hStdinWrite);
        }
    } else {
        CloseHandle(hStdinWrite);
    }

    size_t cap = 4096;
    size_t total = 0;
    char *buf = (char *)malloc(cap);
    if (buf) {
        for (;;) {
            if (total + 4096 + 1 > cap) {
                if (cap > (size_t)(64 * 1024 * 1024)) break;
                size_t next_cap = cap * 2;
                char *nb = (char *)realloc(buf, next_cap);
                if (!nb) break;
                buf = nb;
                cap = next_cap;
            }
            DWORD got = 0;
            if (!ReadFile(hStdoutRead, buf + total, 4096, &got, NULL) || got == 0) {
                break;
            }
            total += (size_t)got;
        }
        buf[total] = '\0';
    }
    CloseHandle(hStdoutRead);

    if (has_feeder) {
        vss_thread_join(feed_thread);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (!buf) return false;
    if (out_stdout) *out_stdout = buf;
    else free(buf);
    if (out_len) *out_len = total;
    if (out_exit_code) *out_exit_code = (int)exit_code;
    return true;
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

bool vss_get_exe_dir(char *buf, size_t size) {
    if (!buf || size == 0) return false;
    DWORD len = GetModuleFileNameA(NULL, buf, (DWORD)size);
    if (len == 0 || len >= size) return false;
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
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netdb.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>

bool vss_network_init(void) {
    signal(SIGPIPE, SIG_IGN);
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

bool vss_socket_set_timeout(VSS_Socket sock, int timeout_ms) {
    if (sock < 0) return false;
    struct timeval tv;
    if (timeout_ms > 0) {
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
    } else {
        tv.tv_sec = 0;
        tv.tv_usec = 0;
    }
    bool ok_r = (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) == 0);
    bool ok_s = (setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) == 0);
    return ok_r && ok_s;
}

int vss_socket_local_port(VSS_Socket sock) {
    if (sock < 0) return -1;
    struct sockaddr_storage addr;
    socklen_t len = (socklen_t)sizeof(addr);
    if (getsockname(sock, (struct sockaddr *)&addr, &len) != 0) {
        return -1;
    }
    if (addr.ss_family == AF_INET) {
        return (int)ntohs(((struct sockaddr_in *)&addr)->sin_port);
    }
    if (addr.ss_family == AF_INET6) {
        return (int)ntohs(((struct sockaddr_in6 *)&addr)->sin6_port);
    }
    return -1;
}

VSS_Socket vss_socket_connect_timeout(const char *host, int port, int timeout_ms) {
    if (!host || port <= 0 || port > 65535) return VSS_INVALID_SOCKET;
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%d", port);
    if (getaddrinfo(host, port_str, &hints, &res) != 0 || !res) {
        return VSS_INVALID_SOCKET;
    }

    int sock = VSS_INVALID_SOCKET;
    for (struct addrinfo *rp = res; rp != NULL; rp = rp->ai_next) {
        int cand = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (cand < 0) continue;

        if (timeout_ms <= 0) {
            if (connect(cand, rp->ai_addr, rp->ai_addrlen) == 0) {
                sock = cand;
                break;
            }
            close(cand);
            continue;
        }

        int flags = fcntl(cand, F_GETFL, 0);
        if (flags < 0 || fcntl(cand, F_SETFL, flags | O_NONBLOCK) < 0) {
            close(cand);
            continue;
        }
        int rc = connect(cand, rp->ai_addr, rp->ai_addrlen);
        bool connected = false;
        if (rc == 0) {
            connected = true;
        } else if (errno == EINPROGRESS) {
            struct pollfd pfd;
            pfd.fd = cand;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            int prc = poll(&pfd, 1, timeout_ms);
            if (prc > 0) {
                int so_err = 0;
                socklen_t slen = (socklen_t)sizeof(so_err);
                if (getsockopt(cand, SOL_SOCKET, SO_ERROR, &so_err, &slen) == 0 && so_err == 0) {
                    connected = true;
                }
            }
        }
        if (connected) {
            fcntl(cand, F_SETFL, flags);
            vss_socket_set_timeout(cand, timeout_ms);
            sock = cand;
            break;
        }
        close(cand);
    }

    freeaddrinfo(res);
    return sock;
}

VSS_Socket vss_socket_connect(const char *host, int port) {
    return vss_socket_connect_timeout(host, port, 0);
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

typedef struct {
    int fd_write;
    const char *data;
    size_t len;
} PosixStdinFeedArgs;

static void posix_stdin_feed_fn(void *arg) {
    PosixStdinFeedArgs *fa = (PosixStdinFeedArgs *)arg;
    size_t off = 0;
    while (off < fa->len) {
        ssize_t written = write(fa->fd_write, fa->data + off, fa->len - off);
        if (written < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (written == 0) break;
        off += (size_t)written;
    }
    close(fa->fd_write);
}

bool vss_exec_argv_capture(const char *const *argv,
                           const char *stdin_data,
                           size_t stdin_len,
                           char **out_stdout,
                           size_t *out_len,
                           int *out_exit_code) {
    if (out_stdout) *out_stdout = NULL;
    if (out_len) *out_len = 0;
    if (out_exit_code) *out_exit_code = -1;
    if (!argv || !argv[0]) return false;

    int in_pipe[2] = { -1, -1 };
    int out_pipe[2] = { -1, -1 };
    if (pipe(in_pipe) != 0 || pipe(out_pipe) != 0) {
        if (in_pipe[0] >= 0) close(in_pipe[0]);
        if (in_pipe[1] >= 0) close(in_pipe[1]);
        if (out_pipe[0] >= 0) close(out_pipe[0]);
        if (out_pipe[1] >= 0) close(out_pipe[1]);
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        return false;
    }
    if (pid == 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        dup2(out_pipe[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        close(in_pipe[0]); close(in_pipe[1]);
        close(out_pipe[0]); close(out_pipe[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }

    close(in_pipe[0]);
    close(out_pipe[1]);

    PosixStdinFeedArgs feed_args;
    VSS_Thread feed_thread;
    bool has_feeder = false;
    if (stdin_data && stdin_len > 0) {
        feed_args.fd_write = in_pipe[1];
        feed_args.data = stdin_data;
        feed_args.len = stdin_len;
        if (vss_thread_create(&feed_thread, posix_stdin_feed_fn, &feed_args)) {
            has_feeder = true;
        } else {
            close(in_pipe[1]);
        }
    } else {
        close(in_pipe[1]);
    }

    size_t cap = 4096;
    size_t total = 0;
    char *buf = (char *)malloc(cap);
    if (buf) {
        for (;;) {
            if (total + 4096 + 1 > cap) {
                if (cap > (size_t)(64 * 1024 * 1024)) break;
                size_t next_cap = cap * 2;
                char *nb = (char *)realloc(buf, next_cap);
                if (!nb) break;
                buf = nb;
                cap = next_cap;
            }
            ssize_t got = read(out_pipe[0], buf + total, 4096);
            if (got < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (got == 0) break;
            total += (size_t)got;
        }
        buf[total] = '\0';
    }
    close(out_pipe[0]);

    if (has_feeder) {
        vss_thread_join(feed_thread);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

    if (!buf) return false;
    if (out_stdout) *out_stdout = buf;
    else free(buf);
    if (out_len) *out_len = total;
    if (out_exit_code) *out_exit_code = code;
    return true;
}

char *vss_get_home_dir(void) {
    const char *home = getenv("HOME");
    return home ? platform_strdup(home) : NULL;
}

bool vss_get_exe_dir(char *buf, size_t size) {
    if (!buf || size == 0) return false;
#ifdef __linux__
    ssize_t len = readlink("/proc/self/exe", buf, size - 1);
    if (len > 0) {
        buf[len] = '\0';
        char *sep = strrchr(buf, '/');
        if (sep) *sep = '\0';
        return true;
    }
#endif
    buf[0] = '\0';
    return false;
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
