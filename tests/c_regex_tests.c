#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vss_regex.h"

static void test_basic_and_anchors(void) {
    char err[256];
    VssRegex *re = NULL;
    VssRegexMatch m;

    assert(vss_regex_compile("^hello\\s+world$", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "hello   world", 13, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 0 && m.groups[0].end == 13);
    assert(vss_regex_exec(re, "say hello world!", 16, 0, false, &m, err, sizeof(err)) == 0);
    vss_regex_free(re);

    /* Multiline anchors */
    assert(vss_regex_compile("^line\\d+$", "m", &re, err, sizeof(err)));
    const char *ml = "first\nline42\nlast";
    assert(vss_regex_exec(re, ml, strlen(ml), 0, false, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 6 && m.groups[0].end == 12);
    vss_regex_free(re);

    /* Word boundaries */
    assert(vss_regex_compile("\\bcat\\b", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "concatenate", 11, 0, false, &m, err, sizeof(err)) == 0);
    assert(vss_regex_exec(re, "a cat sat", 9, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 2 && m.groups[0].end == 5);
    vss_regex_free(re);

    /* Dotall */
    assert(vss_regex_compile("a.b", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "a\nb", 3, 0, false, NULL, err, sizeof(err)) == 0);
    vss_regex_free(re);
    assert(vss_regex_compile("a.b", "s", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "a\nb", 3, 0, false, NULL, err, sizeof(err)) == 1);
    vss_regex_free(re);
    printf("PASS: test_basic_and_anchors\n");
}

static void test_classes_and_flags(void) {
    char err[256];
    VssRegex *re = NULL;
    VssRegexMatch m;

    assert(vss_regex_compile("[a-f0-9]+", "i", &re, err, sizeof(err)));
    assert(vss_regex_full_match(re, "DeAdBeEf42", 10, &m, err, sizeof(err)) == 1);
    vss_regex_free(re);

    assert(vss_regex_compile("[^a]+", "i", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "A", 1, 0, false, NULL, err, sizeof(err)) == 0);
    assert(vss_regex_exec(re, "b", 1, 0, false, NULL, err, sizeof(err)) == 1);
    vss_regex_free(re);

    /* Literal ']' as first char in class and literal '-' */
    assert(vss_regex_compile("[]a-]+", "", &re, err, sizeof(err)));
    assert(vss_regex_full_match(re, "a]-a", 4, &m, err, sizeof(err)) == 1);
    vss_regex_free(re);

    /* Hex escape */
    assert(vss_regex_compile("\\x41\\x42", "", &re, err, sizeof(err)));
    assert(vss_regex_full_match(re, "AB", 2, NULL, err, sizeof(err)) == 1);
    vss_regex_free(re);
    printf("PASS: test_classes_and_flags\n");
}

static void test_quantifiers_and_groups(void) {
    char err[256];
    VssRegex *re = NULL;
    VssRegexMatch m;

    /* Greedy vs lazy */
    assert(vss_regex_compile("<.+>", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "<a><b>", 6, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 0 && m.groups[0].end == 6);
    vss_regex_free(re);

    assert(vss_regex_compile("<.+?>", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "<a><b>", 6, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 0 && m.groups[0].end == 3);
    vss_regex_free(re);

    /* Bounded {n,m} and nested groups */
    assert(vss_regex_compile("(\\w+)=(\\d{2,4})", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "port=8080 ok", 12, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.group_count == 3);
    assert(m.groups[1].matched && m.groups[1].start == 0 && m.groups[1].end == 4);
    assert(m.groups[2].matched && m.groups[2].start == 5 && m.groups[2].end == 9);
    vss_regex_free(re);

    /* Non-capturing & optional unmatched group */
    assert(vss_regex_compile("(?:foo|bar)-(baz)?-(\\d+)", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "bar--99", 7, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.group_count == 3);
    assert(!m.groups[1].matched);
    assert(m.groups[2].matched && m.groups[2].start == 5 && m.groups[2].end == 7);
    vss_regex_free(re);

    /* full_match backtracking across alternation */
    assert(vss_regex_compile("a|ab", "", &re, err, sizeof(err)));
    assert(vss_regex_full_match(re, "ab", 2, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 0 && m.groups[0].end == 2);
    vss_regex_free(re);
    printf("PASS: test_quantifiers_and_groups\n");
}

static void test_zero_width_and_redos_safety(void) {
    char err[256];
    VssRegex *re = NULL;
    VssRegexMatch m;

    /* Nested zero-width loop must terminate immediately */
    assert(vss_regex_compile("(a*)*", "", &re, err, sizeof(err)));
    assert(vss_regex_exec(re, "bbb", 3, 0, false, &m, err, sizeof(err)) == 1);
    assert(m.groups[0].start == 0 && m.groups[0].end == 0);
    vss_regex_free(re);

    /* Catastrophic backtracking bounded by step limit (returns -1, never hangs) */
    assert(vss_regex_compile("(a+)+b", "", &re, err, sizeof(err)));
    const char *evil = "aaaaaaaaaaaaaaaaaaaaaaaaaaaa!";
    int rc = vss_regex_exec(re, evil, strlen(evil), 0, true, &m, err, sizeof(err));
    assert(rc == -1 || rc == 0);
    vss_regex_free(re);
    printf("PASS: test_zero_width_and_redos_safety\n");
}

static void test_replace_and_escape(void) {
    char err[256];
    VssRegex *re = NULL;
    size_t out_len = 0;

    assert(vss_regex_compile("(\\w+):(\\d+)", "", &re, err, sizeof(err)));
    char *s1 = vss_regex_replace(re, "x:1 y:2", 7, "$2->$1($$)", 10, true, &out_len, err, sizeof(err));
    assert(s1 != NULL);
    assert(strcmp(s1, "1->x($) 2->y($)") == 0);
    free(s1);

    char *s2 = vss_regex_replace(re, "x:1 y:2", 7, "[$&]", 4, false, &out_len, err, sizeof(err));
    assert(s2 != NULL);
    assert(strcmp(s2, "[x:1] y:2") == 0);
    free(s2);
    vss_regex_free(re);

    /* Zero-width global replace */
    assert(vss_regex_compile("a*", "", &re, err, sizeof(err)));
    char *s3 = vss_regex_replace(re, "ba", 2, "-", 1, true, &out_len, err, sizeof(err));
    assert(s3 != NULL && strcmp(s3, "-b--") == 0);
    free(s3);
    vss_regex_free(re);

    char *esc = vss_regex_escape("a.b+c?(d)[e]{1}|^$\\", 19);
    assert(esc != NULL);
    assert(strcmp(esc, "a\\.b\\+c\\?\\(d\\)\\[e\\]\\{1\\}\\|\\^\\$\\\\") == 0);
    assert(vss_regex_compile(esc, "", &re, err, sizeof(err)));
    assert(vss_regex_full_match(re, "a.b+c?(d)[e]{1}|^$\\", 19, NULL, err, sizeof(err)) == 1);
    vss_regex_free(re);
    free(esc);
    printf("PASS: test_replace_and_escape\n");
}

static void test_invalid_patterns(void) {
    char err[256];
    VssRegex *re = NULL;
    const char *bad[] = {
        "[abc", "(abc", "abc)", "*abc", "[z-a]", "a{5,2}", "a**", "a\\", "^*"
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        assert(!vss_regex_compile(bad[i], "", &re, err, sizeof(err)));
        assert(re == NULL);
    }
    assert(!vss_regex_compile("abc", "z", &re, err, sizeof(err)));
    printf("PASS: test_invalid_patterns\n");
}

int main(void) {
    test_basic_and_anchors();
    test_classes_and_flags();
    test_quantifiers_and_groups();
    test_zero_width_and_redos_safety();
    test_replace_and_escape();
    test_invalid_patterns();
    printf("ALL C REGEX TESTS PASSED!\n");
    return 0;
}
