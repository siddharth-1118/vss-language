#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *vss_current_source = NULL;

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
bool vss_get_executable_path(char *buf, size_t size) { (void)buf; (void)size; return false; }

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
    
    // Set reuseaddr
    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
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
    if (len == 0 || len >= size) return false;
    buf[len] = '\0';
    return true;
}

#else
// POSIX Implementation (Linux/macOS)
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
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
    system(launch_cmd);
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
    return false;
#else
    ssize_t len = readlink("/proc/self/exe", buf, size - 1);
    if (len > 0) {
        buf[len] = '\0';
        return true;
    }
    return false;
#endif
}

#endif
