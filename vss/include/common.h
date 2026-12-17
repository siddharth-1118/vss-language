#ifndef VSS_COMMON_H
#define VSS_COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

extern const char *vss_current_source;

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

