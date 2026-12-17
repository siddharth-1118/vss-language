#include "systems/type_diag.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *diag_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *d = (char *)malloc(len + 1);
    if (d) memcpy(d, s, len + 1);
    return d;
}

static char *extract_source_line(const char *src, int line) {
    if (!src || line <= 0) return NULL;
    const char *p = src;
    int curr = 1;
    while (*p && curr < line) {
        if (*p == '\n') curr++;
        p++;
    }
    if (!*p && curr < line) return NULL;
    const char *start = p;
    while (*p && *p != '\n' && *p != '\r') p++;
    size_t len = (size_t)(p - start);
    char *buf = (char *)malloc(len + 1);
    if (buf) {
        memcpy(buf, start, len);
        buf[len] = '\0';
    }
    return buf;
}

void vss_type_diag_init(VSS_TypeDiagList *list, const char *source_text) {
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
    list->source_text = source_text;
}

void vss_type_diag_free(VSS_TypeDiagList *list) {
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i].message);
        free(list->items[i].expected_type);
        free(list->items[i].actual_type);
        free(list->items[i].source_context);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
    list->source_text = NULL;
}

void vss_type_diag_emit(VSS_TypeDiagList *list,
                        const char *code,
                        int line,
                        int column,
                        const char *expected_type,
                        const char *actual_type,
                        const char *fmt,
                        ...) {
    if (!list) return;
    if (list->count >= list->capacity) {
        size_t new_cap = list->capacity == 0 ? 16 : list->capacity * 2;
        VSS_TypeDiag *arr = (VSS_TypeDiag *)realloc(list->items, new_cap * sizeof(VSS_TypeDiag));
        if (!arr) return;
        list->items = arr;
        list->capacity = new_cap;
    }

    VSS_TypeDiag *d = &list->items[list->count++];
    memset(d, 0, sizeof(*d));
    snprintf(d->code, sizeof(d->code), "%s", code ? code : "E0000");
    d->line = line;
    d->column = column;
    d->expected_type = diag_strdup(expected_type);
    d->actual_type = diag_strdup(actual_type);
    d->source_context = extract_source_line(list->source_text, line);

    char msg_buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg_buf, sizeof(msg_buf), fmt, args);
    va_end(args);
    d->message = diag_strdup(msg_buf);
}

bool vss_type_diag_has_errors(const VSS_TypeDiagList *list) {
    return list && list->count > 0;
}

bool vss_type_diag_has_code(const VSS_TypeDiagList *list, const char *code) {
    if (!list || !code) return false;
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].code, code) == 0) return true;
    }
    return false;
}

void vss_type_diag_print_all(const VSS_TypeDiagList *list) {
    if (!list) return;
    for (size_t i = 0; i < list->count; i++) {
        const VSS_TypeDiag *d = &list->items[i];
        fprintf(stderr, "error[%s]: line %d, col %d: %s\n",
                d->code, d->line, d->column, d->message ? d->message : "");
        if (d->expected_type || d->actual_type) {
            fprintf(stderr, "  expected: %s | actual: %s\n",
                    d->expected_type ? d->expected_type : "<any>",
                    d->actual_type ? d->actual_type : "<unknown>");
        }
        if (d->source_context) {
            fprintf(stderr, " %4d | %s\n", d->line, d->source_context);
        }
    }
}
