#include "systems/borrow_diag.h"

#include <stdio.h>
#include <string.h>

static void bfmt_append(char **p, size_t *rem, const char *s) {
    if (*rem <= 1 || !s) return;
    size_t n = strlen(s);
    if (n >= *rem) n = *rem - 1;
    memcpy(*p, s, n);
    *p += n;
    *rem -= n;
    **p = '\0';
}

const char *vss_borrow_format_place(const VSS_MirFunction *fn,
                                    const VSS_MirPlace *place,
                                    char *buf,
                                    size_t buf_size) {
    if (!buf || buf_size == 0) return "";
    buf[0] = '\0';
    if (!fn || !place || place->local >= fn->local_count) {
        snprintf(buf, buf_size, "<place>");
        return buf;
    }

    char *p = buf;
    size_t rem = buf_size;
    bfmt_append(&p, &rem, fn->locals[place->local].name);

    for (size_t i = 0; i < place->proj_count; i++) {
        const VSS_MirProjection *pr = &place->projections[i];
        if (pr->kind == VSS_MIR_PROJ_FIELD) {
            bfmt_append(&p, &rem, ".");
            bfmt_append(&p, &rem, pr->as.field.name);
        } else if (pr->kind == VSS_MIR_PROJ_INDEX) {
            bfmt_append(&p, &rem, "[..]");
        } else if (pr->kind == VSS_MIR_PROJ_DEREF) {
            bfmt_append(&p, &rem, ".*");
        }
    }
    return buf;
}

void vss_borrow_diag_conflict(VSS_TypeDiagList *diags,
                              const VSS_MirFunction *fn,
                              const char *code,
                              int conflict_line,
                              int conflict_col,
                              const VSS_MirPlace *place,
                              const char *op_desc,
                              bool loan_is_mut,
                              int loan_line,
                              int loan_col,
                              const char *hint) {
    char pbuf[128];
    vss_borrow_format_place(fn, place, pbuf, sizeof(pbuf));
    const char *loan_kind = loan_is_mut ? "edit" : "view";

    vss_type_diag_emit(diags, code, conflict_line, conflict_col, NULL, loan_kind,
                       "%s '%s' conflicts with active '%s' borrow at line %d, col %d.%s%s",
                       op_desc ? op_desc : "Operation on",
                       pbuf,
                       loan_kind,
                       loan_line,
                       loan_col,
                       hint ? " Hint: " : "",
                       hint ? hint : "");
}
