#ifndef VSS_REGEX_H
#define VSS_REGEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VSS_REGEX_MAX_GROUPS 32
#define VSS_REGEX_INF_REPEAT SIZE_MAX

typedef struct VssRegex VssRegex;

typedef struct {
    bool matched;
    size_t start;
    size_t end;
} VssRegexGroup;

typedef struct {
    bool found;
    size_t group_count; /* Includes group 0 (full match) */
    VssRegexGroup groups[VSS_REGEX_MAX_GROUPS];
} VssRegexMatch;

/* Compile a regex pattern with optional flags ("i" = ignore case, "m" = multiline, "s" = dotall).
 * Returns true on success and populates *out_re; on failure returns false and writes err_buf. */
bool vss_regex_compile(const char *pattern, const char *flags, VssRegex **out_re, char *err_buf, size_t err_sz);

/* Free a compiled regex object (safe to pass NULL). */
void vss_regex_free(VssRegex *re);

/* Number of capture groups including group 0 (always >= 1). */
size_t vss_regex_group_count(const VssRegex *re);

/* Try to match at exact offset start_pos (if anchored_at_start) or search forward from start_pos.
 * Returns 1 if matched, 0 if no match, -1 on runtime execution error (e.g. step limit/OOM). */
int vss_regex_exec(const VssRegex *re,
                   const char *text,
                   size_t text_len,
                   size_t start_pos,
                   bool anchored_at_start,
                   VssRegexMatch *out_match,
                   char *err_buf,
                   size_t err_sz);

/* Match anchored at start and spanning the full input text.
 * Returns 1 if matched, 0 if no match, -1 on runtime execution error. */
int vss_regex_full_match(const VssRegex *re,
                         const char *text,
                         size_t text_len,
                         VssRegexMatch *out_match,
                         char *err_buf,
                         size_t err_sz);

/* Replace first match (replace_all == false) or all non-overlapping matches (replace_all == true).
 * Supports $$, $0, $&, $1..$9, ${1}..${31}, \1..\9 capture group substitutions.
 * Returns heap-allocated NUL-terminated string (caller frees), or NULL on error. */
char *vss_regex_replace(const VssRegex *re,
                        const char *text,
                        size_t text_len,
                        const char *replacement,
                        size_t rep_len,
                        bool replace_all,
                        size_t *out_len,
                        char *err_buf,
                        size_t err_sz);

/* Escape all regex metacharacters in literal. Caller frees returned string. */
char *vss_regex_escape(const char *literal, size_t len);

#endif
