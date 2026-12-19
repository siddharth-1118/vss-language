#ifndef vss_platform_h
#define vss_platform_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32) && !defined(VSS_EXPLORER_WASM) && !defined(__EMSCRIPTEN__)
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
  typedef SOCKET VSS_Socket;
  #define VSS_INVALID_SOCKET INVALID_SOCKET
  #define VSS_PATH_SEP '\\'
  #define VSS_PATH_SEP_STR "\\"
  typedef HANDLE VSS_Thread;
  typedef CRITICAL_SECTION VSS_Mutex;
#elif defined(VSS_EXPLORER_WASM) || defined(__EMSCRIPTEN__)
  typedef int VSS_Socket;
  #define VSS_INVALID_SOCKET (-1)
  #define VSS_PATH_SEP '/'
  #define VSS_PATH_SEP_STR "/"
  typedef int VSS_Thread;
  typedef int VSS_Mutex;
#else
  #include <pthread.h>
  typedef int VSS_Socket;
  #define VSS_INVALID_SOCKET (-1)
  #define VSS_PATH_SEP '/'
  #define VSS_PATH_SEP_STR "/"
  typedef pthread_t VSS_Thread;
  typedef pthread_mutex_t VSS_Mutex;
#endif

// Network Sockets API
bool vss_network_init(void);
void vss_network_cleanup(void);

VSS_Socket vss_socket_create(void);
VSS_Socket vss_socket_connect(const char *host, int port);
VSS_Socket vss_socket_connect_timeout(const char *host, int port, int timeout_ms);
bool vss_socket_set_timeout(VSS_Socket sock, int timeout_ms);
int vss_socket_local_port(VSS_Socket sock);
bool vss_socket_bind(VSS_Socket sock, int port);
bool vss_socket_listen(VSS_Socket sock, int backlog);
VSS_Socket vss_socket_accept(VSS_Socket sock);
int vss_socket_send(VSS_Socket sock, const char *buf, int len);
int vss_socket_recv(VSS_Socket sock, char *buf, int len);
void vss_socket_close(VSS_Socket sock);

// Filesystem API
bool vss_file_exists(const char *path);
bool vss_dir_exists(const char *path);
bool vss_make_dir(const char *path);
bool vss_list_dir_clean_vssc(const char *path);
int vss_scan_htmvss(const char *path, char ***filenames);
int vss_list_dir(const char *path, char ***filenames);

// Process and Environment API
void vss_launch_browser(int port, const char *filename);
int vss_execute_cmd(const char *cmd);
bool vss_exec_argv_capture(const char *const *argv,
                           const char *stdin_data,
                           size_t stdin_len,
                           char **out_stdout,
                           size_t *out_len,
                           int *out_exit_code);
char *vss_get_home_dir(void);
bool vss_get_exe_dir(char *buf, size_t size);
bool vss_path_canonical(const char *path, char *out, size_t out_size);
bool vss_resolve_module_path(const char *module_name, const char *importer_path,
                             char *out_filepath, size_t out_size,
                             char *out_canonical, size_t canon_size);
void vss_derive_module_binding_name(const char *module_name, char *out, size_t out_size);

// Threading & Synchronization API
typedef void (*VSS_ThreadFn)(void *arg);
bool vss_thread_create(VSS_Thread *thread, VSS_ThreadFn fn, void *arg);
bool vss_thread_join(VSS_Thread thread);
void vss_mutex_init(VSS_Mutex *mutex);
void vss_mutex_destroy(VSS_Mutex *mutex);
void vss_mutex_lock(VSS_Mutex *mutex);
void vss_mutex_unlock(VSS_Mutex *mutex);
void vss_compile_lock_init(void);
void vss_compile_lock(void);
void vss_compile_unlock(void);

double vss_time_ms(void);
uint64_t vss_file_mtime(const char *path);

#endif
