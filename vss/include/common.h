#ifndef VSS_COMMON_H
#define VSS_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#if defined(__EMSCRIPTEN__) || defined(VSS_EXPLORER_WASM)
  #define VSS_THREAD_LOCAL
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L && !defined(__STDC_NO_THREADS__)
  #define VSS_THREAD_LOCAL _Thread_local
#elif defined(_MSC_VER)
  #define VSS_THREAD_LOCAL __declspec(thread)
#elif defined(__GNUC__) || defined(__clang__)
  #define VSS_THREAD_LOCAL __thread
#else
  #define VSS_THREAD_LOCAL
#endif

extern VSS_THREAD_LOCAL const char *vss_current_source;
extern VSS_THREAD_LOCAL int vss_diag_last_line;
extern VSS_THREAD_LOCAL int vss_diag_last_col;
extern VSS_THREAD_LOCAL char vss_diag_last_msg[256];

typedef struct {
    int line;
    int column;
    int length;
    int severity; /* 1 = Error, 2 = Warning */
    char *message;
} VSS_Diagnostic;

typedef struct {
    VSS_Diagnostic *items;
    size_t count;
    size_t capacity;
} VSS_DiagList;

void vss_diag_list_init(VSS_DiagList *list);
void vss_diag_list_add(VSS_DiagList *list, int line, int column, int length, int severity, const char *message);
void vss_diag_list_free(VSS_DiagList *list);

#endif

