#ifndef VSS_SYSTEMS_TYPE_DIAG_H
#define VSS_SYSTEMS_TYPE_DIAG_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char code[16];          /* e.g. "E0201" */
    int line;
    int column;
    char *message;
    char *expected_type;    /* optional */
    char *actual_type;      /* optional */
    char *source_context;   /* optional source line snippet */
} VSS_TypeDiag;

typedef struct {
    VSS_TypeDiag *items;
    size_t count;
    size_t capacity;
    const char *source_text;
} VSS_TypeDiagList;

void vss_type_diag_init(VSS_TypeDiagList *list, const char *source_text);
void vss_type_diag_free(VSS_TypeDiagList *list);

void vss_type_diag_emit(VSS_TypeDiagList *list,
                        const char *code,
                        int line,
                        int column,
                        const char *expected_type,
                        const char *actual_type,
                        const char *fmt,
                        ...);

bool vss_type_diag_has_errors(const VSS_TypeDiagList *list);
bool vss_type_diag_has_code(const VSS_TypeDiagList *list, const char *code);
void vss_type_diag_print_all(const VSS_TypeDiagList *list);

#ifdef __cplusplus
}
#endif

#endif /* VSS_SYSTEMS_TYPE_DIAG_H */
