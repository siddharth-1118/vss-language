#include "vss_regex.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VSS_REGEX_MAX_PARSE_DEPTH 128
#define VSS_REGEX_MAX_REPEAT_BOUND 1000000
#define VSS_REGEX_MAX_STEPS 1000000
#define VSS_REGEX_MAX_BT 65536

typedef enum {
    RX_OP_MATCH = 0,
    RX_OP_CHAR,
    RX_OP_ANY,
    RX_OP_CLASS,
    RX_OP_ANCHOR_BOL,
    RX_OP_ANCHOR_EOL,
    RX_OP_ANCHOR_WB,
    RX_OP_ANCHOR_NWB,
    RX_OP_SAVE,
    RX_OP_SPLIT,
    RX_OP_JMP,
    RX_OP_REP_INIT,
    RX_OP_REP_CHECK,
    RX_OP_REP_STEP
} RxOpcode;

typedef struct {
    RxOpcode op;
    uint8_t ch;
    bool greedy;
    size_t a;
    size_t b;
    size_t min_rep;
    size_t max_rep;
} RxInsn;

typedef struct {
    uint8_t bits[32];
    bool negated;
} RxCharClass;

struct VssRegex {
    RxInsn *code;
    size_t code_len;
    size_t code_cap;
    RxCharClass *classes;
    size_t class_len;
    size_t class_cap;
    size_t group_count;
    size_t rep_count;
    bool ignore_case;
    bool multiline;
    bool dotall;
};

static void set_err(char *err_buf, size_t err_sz, const char *msg) {
    if (err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "%s", msg ? msg : "Regex error");
    }
}

static bool rx_is_word_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static bool rx_is_space_char(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static bool rx_is_digit_char(unsigned char c) {
    return c >= '0' && c <= '9';
}

static unsigned char rx_fold_char(unsigned char c, bool ignore_case) {
    if (!ignore_case) return c;
    return (unsigned char)tolower((int)c);
}

static void cc_set(RxCharClass *cc, unsigned char c) {
    cc->bits[c >> 3] |= (uint8_t)(1u << (c & 7));
}

static bool cc_test(const RxCharClass *cc, unsigned char c) {
    return (cc->bits[c >> 3] & (uint8_t)(1u << (c & 7))) != 0;
}

static void cc_set_predicate(RxCharClass *cc, bool (*pred)(unsigned char), bool invert) {
    for (int i = 0; i < 256; i++) {
        bool hit = pred((unsigned char)i);
        if (invert ? !hit : hit) {
            cc_set(cc, (unsigned char)i);
        }
    }
}

static void cc_set_ci(RxCharClass *cc, unsigned char c, bool ignore_case) {
    if (!ignore_case) {
        cc_set(cc, c);
    } else {
        cc_set(cc, (unsigned char)tolower((int)c));
        cc_set(cc, (unsigned char)toupper((int)c));
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* ── Regex AST ───────────────────────────────────────────────────────────── */

typedef enum {
    RN_EMPTY = 0,
    RN_CHAR,
    RN_ANY,
    RN_CLASS,
    RN_ANCHOR_BOL,
    RN_ANCHOR_EOL,
    RN_ANCHOR_WB,
    RN_ANCHOR_NWB,
    RN_GROUP,
    RN_SEQ,
    RN_ALT,
    RN_REPEAT
} RxNodeKind;

typedef struct RxNode RxNode;

struct RxNode {
    RxNodeKind kind;
    union {
        struct { uint8_t ch; } ch;
        struct { size_t class_idx; } cls;
        struct { int group_idx; RxNode *child; } grp;
        struct { RxNode **items; size_t count; size_t cap; } list;
        struct { RxNode *child; size_t min_rep; size_t max_rep; bool greedy; } rep;
    } as;
};

static RxNode *rn_new(RxNodeKind kind) {
    RxNode *n = (RxNode *)calloc(1, sizeof(RxNode));
    if (n) n->kind = kind;
    return n;
}

static void rn_free(RxNode *n) {
    if (!n) return;
    switch (n->kind) {
        case RN_GROUP:
            rn_free(n->as.grp.child);
            break;
        case RN_SEQ:
        case RN_ALT:
            for (size_t i = 0; i < n->as.list.count; i++) {
                rn_free(n->as.list.items[i]);
            }
            free(n->as.list.items);
            break;
        case RN_REPEAT:
            rn_free(n->as.rep.child);
            break;
        default:
            break;
    }
    free(n);
}

static bool rn_list_push(RxNode *list_node, RxNode *child) {
    if (!list_node || !child) return false;
    if (list_node->as.list.count >= list_node->as.list.cap) {
        size_t new_cap = list_node->as.list.cap == 0 ? 4 : list_node->as.list.cap * 2;
        RxNode **next = (RxNode **)realloc(list_node->as.list.items, new_cap * sizeof(RxNode *));
        if (!next) return false;
        list_node->as.list.items = next;
        list_node->as.list.cap = new_cap;
    }
    list_node->as.list.items[list_node->as.list.count++] = child;
    return true;
}

typedef struct {
    const char *p;
    const char *start;
    VssRegex *re;
    char *err_buf;
    size_t err_sz;
    int depth;
    bool had_error;
} RxParser;

static void rx_fail(RxParser *ps, const char *msg) {
    if (!ps->had_error) {
        ps->had_error = true;
        set_err(ps->err_buf, ps->err_sz, msg);
    }
}

static bool rx_add_class(VssRegex *re, const RxCharClass *cc, size_t *out_idx) {
    if (re->class_len >= re->class_cap) {
        size_t new_cap = re->class_cap == 0 ? 8 : re->class_cap * 2;
        RxCharClass *next = (RxCharClass *)realloc(re->classes, new_cap * sizeof(RxCharClass));
        if (!next) return false;
        re->classes = next;
        re->class_cap = new_cap;
    }
    *out_idx = re->class_len;
    re->classes[re->class_len++] = *cc;
    return true;
}

static RxNode *rx_parse_alt(RxParser *ps);

static RxNode *rx_make_shorthand_node(RxParser *ps, char code) {
    RxCharClass cc;
    memset(&cc, 0, sizeof(cc));
    switch (code) {
        case 'd': cc_set_predicate(&cc, rx_is_digit_char, false); break;
        case 'D': cc_set_predicate(&cc, rx_is_digit_char, true); break;
        case 'w': cc_set_predicate(&cc, rx_is_word_char, false); break;
        case 'W': cc_set_predicate(&cc, rx_is_word_char, true); break;
        case 's': cc_set_predicate(&cc, rx_is_space_char, false); break;
        case 'S': cc_set_predicate(&cc, rx_is_space_char, true); break;
        default: return NULL;
    }
    size_t idx = 0;
    if (!rx_add_class(ps->re, &cc, &idx)) {
        rx_fail(ps, "Out of memory allocating character class");
        return NULL;
    }
    RxNode *n = rn_new(RN_CLASS);
    if (!n) {
        rx_fail(ps, "Out of memory");
        return NULL;
    }
    n->as.cls.class_idx = idx;
    return n;
}

static bool rx_parse_escape_byte(RxParser *ps, unsigned char *out_ch) {
    char c = *ps->p;
    if (c == '\0') {
        rx_fail(ps, "Trailing backslash in regex pattern");
        return false;
    }
    ps->p++;
    switch (c) {
        case 'n': *out_ch = '\n'; return true;
        case 'r': *out_ch = '\r'; return true;
        case 't': *out_ch = '\t'; return true;
        case 'f': *out_ch = '\f'; return true;
        case 'v': *out_ch = '\v'; return true;
        case 'x': {
            int h1 = ps->p[0] ? hex_val(ps->p[0]) : -1;
            int h2 = (h1 >= 0 && ps->p[1]) ? hex_val(ps->p[1]) : -1;
            if (h1 >= 0 && h2 >= 0) {
                ps->p += 2;
                *out_ch = (unsigned char)((h1 << 4) | h2);
                return true;
            }
            *out_ch = 'x';
            return true;
        }
        default:
            *out_ch = (unsigned char)c;
            return true;
    }
}

static RxNode *rx_parse_class(RxParser *ps) {
    ps->p++; /* consume '[' */
    RxCharClass cc;
    memset(&cc, 0, sizeof(cc));

    if (*ps->p == '^') {
        cc.negated = true;
        ps->p++;
    }

    bool first = true;
    bool has_prev_char = false;
    unsigned char prev_char = 0;

    while (*ps->p != '\0') {
        if (*ps->p == ']' && !first) {
            ps->p++;
            size_t idx = 0;
            if (!rx_add_class(ps->re, &cc, &idx)) {
                rx_fail(ps, "Out of memory allocating character class");
                return NULL;
            }
            RxNode *n = rn_new(RN_CLASS);
            if (!n) {
                rx_fail(ps, "Out of memory");
                return NULL;
            }
            n->as.cls.class_idx = idx;
            return n;
        }
        first = false;

        /* Range a-z */
        if (*ps->p == '-' && has_prev_char && ps->p[1] != '\0' && ps->p[1] != ']') {
            ps->p++; /* consume '-' */
            unsigned char end_ch = 0;
            if (*ps->p == '\\') {
                ps->p++;
                char esc = *ps->p;
                if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
                    rx_fail(ps, "Invalid character range with shorthand class");
                    return NULL;
                }
                if (!rx_parse_escape_byte(ps, &end_ch)) return NULL;
            } else {
                end_ch = (unsigned char)*ps->p++;
            }
            if (prev_char > end_ch) {
                rx_fail(ps, "Invalid character range in class");
                return NULL;
            }
            for (unsigned int c = prev_char; c <= end_ch; c++) {
                cc_set_ci(&cc, (unsigned char)c, ps->re->ignore_case);
            }
            has_prev_char = false;
            continue;
        }

        if (*ps->p == '\\') {
            ps->p++;
            char esc = *ps->p;
            if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
                ps->p++;
                bool inv = (esc == 'D' || esc == 'W' || esc == 'S');
                bool (*pred)(unsigned char) =
                    (esc == 'd' || esc == 'D') ? rx_is_digit_char :
                    (esc == 'w' || esc == 'W') ? rx_is_word_char : rx_is_space_char;
                cc_set_predicate(&cc, pred, inv);
                has_prev_char = false;
                continue;
            }
            unsigned char ch = 0;
            if (!rx_parse_escape_byte(ps, &ch)) return NULL;
            cc_set_ci(&cc, ch, ps->re->ignore_case);
            prev_char = ch;
            has_prev_char = true;
        } else {
            unsigned char ch = (unsigned char)*ps->p++;
            cc_set_ci(&cc, ch, ps->re->ignore_case);
            prev_char = ch;
            has_prev_char = true;
        }
    }

    rx_fail(ps, "Unclosed character class '['");
    return NULL;
}

static bool rx_try_parse_brace_quant(const char *p, size_t *out_min, size_t *out_max, const char **out_end, bool *out_invalid) {
    *out_invalid = false;
    if (*p != '{') return false;
    const char *q = p + 1;
    if (!isdigit((unsigned char)*q)) return false;

    size_t min_v = 0;
    while (isdigit((unsigned char)*q)) {
        if (min_v > VSS_REGEX_MAX_REPEAT_BOUND) {
            *out_invalid = true;
            return false;
        }
        min_v = min_v * 10 + (size_t)(*q - '0');
        q++;
    }
    if (min_v > VSS_REGEX_MAX_REPEAT_BOUND) {
        *out_invalid = true;
        return false;
    }

    if (*q == '}') {
        *out_min = min_v;
        *out_max = min_v;
        *out_end = q + 1;
        return true;
    }
    if (*q != ',') return false;
    q++;

    if (*q == '}') {
        *out_min = min_v;
        *out_max = VSS_REGEX_INF_REPEAT;
        *out_end = q + 1;
        return true;
    }
    if (!isdigit((unsigned char)*q)) return false;

    size_t max_v = 0;
    while (isdigit((unsigned char)*q)) {
        if (max_v > VSS_REGEX_MAX_REPEAT_BOUND) {
            *out_invalid = true;
            return false;
        }
        max_v = max_v * 10 + (size_t)(*q - '0');
        q++;
    }
    if (*q != '}') return false;
    if (max_v > VSS_REGEX_MAX_REPEAT_BOUND || max_v < min_v) {
        *out_invalid = true;
        return false;
    }
    *out_min = min_v;
    *out_max = max_v;
    *out_end = q + 1;
    return true;
}

static RxNode *rx_parse_atom(RxParser *ps) {
    char c = *ps->p;
    if (c == '\0' || c == '|' || c == ')') return NULL;

    if (c == '*' || c == '+' || c == '?') {
        rx_fail(ps, "Quantifier has nothing to repeat");
        return NULL;
    }

    if (c == '^') {
        ps->p++;
        return rn_new(RN_ANCHOR_BOL);
    }
    if (c == '$') {
        ps->p++;
        return rn_new(RN_ANCHOR_EOL);
    }
    if (c == '.') {
        ps->p++;
        return rn_new(RN_ANY);
    }
    if (c == '[') {
        return rx_parse_class(ps);
    }
    if (c == '(') {
        if (ps->depth >= VSS_REGEX_MAX_PARSE_DEPTH) {
            rx_fail(ps, "Pattern nesting too deep");
            return NULL;
        }
        ps->p++;
        int grp_idx = -1;
        if (ps->p[0] == '?' && ps->p[1] == ':') {
            ps->p += 2;
        } else {
            if (ps->re->group_count >= VSS_REGEX_MAX_GROUPS) {
                rx_fail(ps, "Too many capture groups in pattern");
                return NULL;
            }
            grp_idx = (int)ps->re->group_count++;
        }
        ps->depth++;
        RxNode *inner = rx_parse_alt(ps);
        ps->depth--;
        if (ps->had_error) {
            rn_free(inner);
            return NULL;
        }
        if (*ps->p != ')') {
            rn_free(inner);
            rx_fail(ps, "Unclosed group '(' in regex pattern");
            return NULL;
        }
        ps->p++;
        if (grp_idx < 0) {
            return inner;
        }
        RxNode *grp = rn_new(RN_GROUP);
        if (!grp) {
            rn_free(inner);
            rx_fail(ps, "Out of memory");
            return NULL;
        }
        grp->as.grp.group_idx = grp_idx;
        grp->as.grp.child = inner;
        return grp;
    }
    if (c == '\\') {
        ps->p++;
        char esc = *ps->p;
        if (esc == '\0') {
            rx_fail(ps, "Trailing backslash in regex pattern");
            return NULL;
        }
        if (esc == 'b') {
            ps->p++;
            return rn_new(RN_ANCHOR_WB);
        }
        if (esc == 'B') {
            ps->p++;
            return rn_new(RN_ANCHOR_NWB);
        }
        if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
            ps->p++;
            return rx_make_shorthand_node(ps, esc);
        }
        unsigned char ch = 0;
        if (!rx_parse_escape_byte(ps, &ch)) return NULL;
        RxNode *n = rn_new(RN_CHAR);
        if (!n) {
            rx_fail(ps, "Out of memory");
            return NULL;
        }
        n->as.ch.ch = (uint8_t)ch;
        return n;
    }

    /* Literal character (including unmatched '{' that isn't a quantifier) */
    ps->p++;
    RxNode *n = rn_new(RN_CHAR);
    if (!n) {
        rx_fail(ps, "Out of memory");
        return NULL;
    }
    n->as.ch.ch = (uint8_t)c;
    return n;
}

static RxNode *rx_parse_piece(RxParser *ps) {
    RxNode *atom = rx_parse_atom(ps);
    if (!atom || ps->had_error) return atom;

    size_t min_rep = 0, max_rep = 0;
    bool is_quant = false;
    char q = *ps->p;

    if (q == '*') {
        min_rep = 0;
        max_rep = VSS_REGEX_INF_REPEAT;
        ps->p++;
        is_quant = true;
    } else if (q == '+') {
        min_rep = 1;
        max_rep = VSS_REGEX_INF_REPEAT;
        ps->p++;
        is_quant = true;
    } else if (q == '?') {
        min_rep = 0;
        max_rep = 1;
        ps->p++;
        is_quant = true;
    } else if (q == '{') {
        const char *end_p = NULL;
        bool invalid = false;
        if (rx_try_parse_brace_quant(ps->p, &min_rep, &max_rep, &end_p, &invalid)) {
            ps->p = end_p;
            is_quant = true;
        } else if (invalid) {
            rn_free(atom);
            rx_fail(ps, "Invalid quantifier bounds in regex pattern");
            return NULL;
        }
    }

    if (!is_quant) return atom;

    if (atom->kind == RN_ANCHOR_BOL || atom->kind == RN_ANCHOR_EOL ||
        atom->kind == RN_ANCHOR_WB || atom->kind == RN_ANCHOR_NWB) {
        rn_free(atom);
        rx_fail(ps, "Anchor cannot be repeated");
        return NULL;
    }

    bool greedy = true;
    if (*ps->p == '?') {
        greedy = false;
        ps->p++;
    }

    /* Reject stacked quantifiers like a** or a+?+ */
    if (*ps->p == '*' || *ps->p == '+' || *ps->p == '?') {
        rn_free(atom);
        rx_fail(ps, "Multiple quantifiers without grouping");
        return NULL;
    }
    if (*ps->p == '{') {
        size_t d1 = 0, d2 = 0;
        const char *dp = NULL;
        bool inv = false;
        if (rx_try_parse_brace_quant(ps->p, &d1, &d2, &dp, &inv) || inv) {
            rn_free(atom);
            rx_fail(ps, "Multiple quantifiers without grouping");
            return NULL;
        }
    }

    RxNode *rep = rn_new(RN_REPEAT);
    if (!rep) {
        rn_free(atom);
        rx_fail(ps, "Out of memory");
        return NULL;
    }
    rep->as.rep.child = atom;
    rep->as.rep.min_rep = min_rep;
    rep->as.rep.max_rep = max_rep;
    rep->as.rep.greedy = greedy;
    return rep;
}

static RxNode *rx_parse_seq(RxParser *ps) {
    RxNode *seq = rn_new(RN_SEQ);
    if (!seq) {
        rx_fail(ps, "Out of memory");
        return NULL;
    }
    while (*ps->p != '\0' && *ps->p != '|' && *ps->p != ')') {
        RxNode *piece = rx_parse_piece(ps);
        if (ps->had_error || !piece) {
            rn_free(seq);
            return NULL;
        }
        if (!rn_list_push(seq, piece)) {
            rn_free(piece);
            rn_free(seq);
            rx_fail(ps, "Out of memory");
            return NULL;
        }
    }
    if (seq->as.list.count == 0) {
        rn_free(seq);
        return rn_new(RN_EMPTY);
    }
    if (seq->as.list.count == 1) {
        RxNode *only = seq->as.list.items[0];
        seq->as.list.items[0] = NULL;
        seq->as.list.count = 0;
        rn_free(seq);
        return only;
    }
    return seq;
}

static RxNode *rx_parse_alt(RxParser *ps) {
    RxNode *first = rx_parse_seq(ps);
    if (ps->had_error || !first) return NULL;
    if (*ps->p != '|') return first;

    RxNode *alt = rn_new(RN_ALT);
    if (!alt || !rn_list_push(alt, first)) {
        rn_free(first);
        rn_free(alt);
        rx_fail(ps, "Out of memory");
        return NULL;
    }
    while (*ps->p == '|') {
        ps->p++;
        RxNode *branch = rx_parse_seq(ps);
        if (ps->had_error || !branch) {
            rn_free(alt);
            return NULL;
        }
        if (!rn_list_push(alt, branch)) {
            rn_free(branch);
            rn_free(alt);
            rx_fail(ps, "Out of memory");
            return NULL;
        }
    }
    return alt;
}

/* ── Bytecode Emitter ────────────────────────────────────────────────────── */

static bool rx_emit(VssRegex *re, RxInsn insn, size_t *out_pc) {
    if (re->code_len >= re->code_cap) {
        size_t new_cap = re->code_cap == 0 ? 32 : re->code_cap * 2;
        RxInsn *next = (RxInsn *)realloc(re->code, new_cap * sizeof(RxInsn));
        if (!next) return false;
        re->code = next;
        re->code_cap = new_cap;
    }
    if (out_pc) *out_pc = re->code_len;
    re->code[re->code_len++] = insn;
    return true;
}

static bool rx_emit_node(VssRegex *re, const RxNode *n) {
    if (!n) return false;
    RxInsn ins;
    memset(&ins, 0, sizeof(ins));

    switch (n->kind) {
        case RN_EMPTY:
            return true;
        case RN_CHAR:
            ins.op = RX_OP_CHAR;
            ins.ch = n->as.ch.ch;
            return rx_emit(re, ins, NULL);
        case RN_ANY:
            ins.op = RX_OP_ANY;
            return rx_emit(re, ins, NULL);
        case RN_CLASS:
            ins.op = RX_OP_CLASS;
            ins.a = n->as.cls.class_idx;
            return rx_emit(re, ins, NULL);
        case RN_ANCHOR_BOL:
            ins.op = RX_OP_ANCHOR_BOL;
            return rx_emit(re, ins, NULL);
        case RN_ANCHOR_EOL:
            ins.op = RX_OP_ANCHOR_EOL;
            return rx_emit(re, ins, NULL);
        case RN_ANCHOR_WB:
            ins.op = RX_OP_ANCHOR_WB;
            return rx_emit(re, ins, NULL);
        case RN_ANCHOR_NWB:
            ins.op = RX_OP_ANCHOR_NWB;
            return rx_emit(re, ins, NULL);
        case RN_GROUP: {
            ins.op = RX_OP_SAVE;
            ins.a = (size_t)(n->as.grp.group_idx * 2);
            if (!rx_emit(re, ins, NULL)) return false;
            if (!rx_emit_node(re, n->as.grp.child)) return false;
            memset(&ins, 0, sizeof(ins));
            ins.op = RX_OP_SAVE;
            ins.a = (size_t)(n->as.grp.group_idx * 2 + 1);
            return rx_emit(re, ins, NULL);
        }
        case RN_SEQ:
            for (size_t i = 0; i < n->as.list.count; i++) {
                if (!rx_emit_node(re, n->as.list.items[i])) return false;
            }
            return true;
        case RN_ALT: {
            size_t cnt = n->as.list.count;
            size_t *jmp_pcs = (size_t *)malloc(cnt * sizeof(size_t));
            if (!jmp_pcs) return false;
            size_t jmp_count = 0;

            for (size_t i = 0; i < cnt; i++) {
                if (i + 1 < cnt) {
                    size_t split_pc = 0;
                    memset(&ins, 0, sizeof(ins));
                    ins.op = RX_OP_SPLIT;
                    if (!rx_emit(re, ins, &split_pc)) {
                        free(jmp_pcs);
                        return false;
                    }
                    re->code[split_pc].a = re->code_len;
                    if (!rx_emit_node(re, n->as.list.items[i])) {
                        free(jmp_pcs);
                        return false;
                    }
                    memset(&ins, 0, sizeof(ins));
                    ins.op = RX_OP_JMP;
                    if (!rx_emit(re, ins, &jmp_pcs[jmp_count++])) {
                        free(jmp_pcs);
                        return false;
                    }
                    re->code[split_pc].b = re->code_len;
                } else {
                    if (!rx_emit_node(re, n->as.list.items[i])) {
                        free(jmp_pcs);
                        return false;
                    }
                }
            }
            size_t end_pc = re->code_len;
            for (size_t i = 0; i < jmp_count; i++) {
                re->code[jmp_pcs[i]].a = end_pc;
            }
            free(jmp_pcs);
            return true;
        }
        case RN_REPEAT: {
            size_t rep_id = re->rep_count++;
            size_t check_pc = 0;
            size_t step_pc = 0;

            memset(&ins, 0, sizeof(ins));
            ins.op = RX_OP_REP_INIT;
            ins.a = rep_id;
            if (!rx_emit(re, ins, NULL)) return false;

            memset(&ins, 0, sizeof(ins));
            ins.op = RX_OP_REP_CHECK;
            ins.a = rep_id;
            ins.min_rep = n->as.rep.min_rep;
            ins.max_rep = n->as.rep.max_rep;
            ins.greedy = n->as.rep.greedy;
            if (!rx_emit(re, ins, &check_pc)) return false;

            memset(&ins, 0, sizeof(ins));
            ins.op = RX_OP_REP_STEP;
            ins.a = rep_id;
            if (!rx_emit(re, ins, &step_pc)) return false;

            if (!rx_emit_node(re, n->as.rep.child)) return false;

            memset(&ins, 0, sizeof(ins));
            ins.op = RX_OP_JMP;
            ins.a = check_pc;
            if (!rx_emit(re, ins, NULL)) return false;

            re->code[check_pc].b = re->code_len; /* after_pc */
            return true;
        }
    }
    return false;
}

/* ── Public Compile / Free ───────────────────────────────────────────────── */

bool vss_regex_compile(const char *pattern, const char *flags, VssRegex **out_re, char *err_buf, size_t err_sz) {
    if (!pattern || !out_re) {
        set_err(err_buf, err_sz, "Null pattern or output pointer");
        return false;
    }
    *out_re = NULL;

    VssRegex *re = (VssRegex *)calloc(1, sizeof(VssRegex));
    if (!re) {
        set_err(err_buf, err_sz, "Out of memory");
        return false;
    }
    re->group_count = 1; /* group 0 is full match */

    if (flags) {
        for (size_t i = 0; flags[i]; i++) {
            switch (flags[i]) {
                case 'i': re->ignore_case = true; break;
                case 'm': re->multiline = true; break;
                case 's': re->dotall = true; break;
                default: {
                    char msg[96];
                    snprintf(msg, sizeof(msg), "Unsupported regex flag '%c' (supported: i, m, s)", flags[i]);
                    set_err(err_buf, err_sz, msg);
                    vss_regex_free(re);
                    return false;
                }
            }
        }
    }

    RxParser ps;
    memset(&ps, 0, sizeof(ps));
    ps.p = pattern;
    ps.start = pattern;
    ps.re = re;
    ps.err_buf = err_buf;
    ps.err_sz = err_sz;

    RxNode *root = rx_parse_alt(&ps);
    if (!ps.had_error && *ps.p != '\0') {
        rx_fail(&ps, "Unmatched ')' in regex pattern");
    }
    if (ps.had_error || !root) {
        rn_free(root);
        vss_regex_free(re);
        return false;
    }

    RxInsn save0 = {0};
    save0.op = RX_OP_SAVE;
    save0.a = 0;
    RxInsn save1 = {0};
    save1.op = RX_OP_SAVE;
    save1.a = 1;
    RxInsn match_ins = {0};
    match_ins.op = RX_OP_MATCH;

    bool ok = rx_emit(re, save0, NULL) &&
              rx_emit_node(re, root) &&
              rx_emit(re, save1, NULL) &&
              rx_emit(re, match_ins, NULL);
    rn_free(root);

    if (!ok) {
        set_err(err_buf, err_sz, "Out of memory compiling regex bytecode");
        vss_regex_free(re);
        return false;
    }

    *out_re = re;
    return true;
}

void vss_regex_free(VssRegex *re) {
    if (!re) return;
    free(re->code);
    free(re->classes);
    free(re);
}

size_t vss_regex_group_count(const VssRegex *re) {
    return re ? re->group_count : 0;
}

/* ── Bounded Backtracking Bytecode VM ────────────────────────────────────── */

typedef struct {
    size_t pc;
    size_t sp;
    size_t save_top;
    size_t rep_top;
} RxBtFrame;

typedef struct {
    size_t slot;
    bool prev_set;
    size_t prev_pos;
} RxSaveTrail;

typedef struct {
    size_t rep_id;
    size_t prev_count;
    size_t prev_last_sp;
} RxRepTrail;

typedef struct {
    RxBtFrame *bt;
    size_t bt_len;
    size_t bt_cap;

    RxSaveTrail *save_trail;
    size_t save_len;
    size_t save_cap;

    RxRepTrail *rep_trail;
    size_t rep_len;
    size_t rep_cap;

    bool save_set[VSS_REGEX_MAX_GROUPS * 2];
    size_t save_pos[VSS_REGEX_MAX_GROUPS * 2];

    size_t *rep_counts;
    size_t *rep_last_sp;
} RxVmState;

static void rx_vm_free(RxVmState *vm) {
    free(vm->bt);
    free(vm->save_trail);
    free(vm->rep_trail);
    free(vm->rep_counts);
    free(vm->rep_last_sp);
}

static bool rx_push_bt(RxVmState *vm, size_t pc, size_t sp, char *err_buf, size_t err_sz) {
    if (vm->bt_len >= VSS_REGEX_MAX_BT) {
        set_err(err_buf, err_sz, "Regex backtrack stack limit exceeded");
        return false;
    }
    if (vm->bt_len >= vm->bt_cap) {
        size_t new_cap = vm->bt_cap == 0 ? 64 : vm->bt_cap * 2;
        if (new_cap > VSS_REGEX_MAX_BT) new_cap = VSS_REGEX_MAX_BT;
        RxBtFrame *next = (RxBtFrame *)realloc(vm->bt, new_cap * sizeof(RxBtFrame));
        if (!next) {
            set_err(err_buf, err_sz, "Out of memory in regex VM");
            return false;
        }
        vm->bt = next;
        vm->bt_cap = new_cap;
    }
    vm->bt[vm->bt_len].pc = pc;
    vm->bt[vm->bt_len].sp = sp;
    vm->bt[vm->bt_len].save_top = vm->save_len;
    vm->bt[vm->bt_len].rep_top = vm->rep_len;
    vm->bt_len++;
    return true;
}

static bool rx_record_save(RxVmState *vm, size_t slot, size_t sp) {
    if (vm->save_len >= vm->save_cap) {
        size_t new_cap = vm->save_cap == 0 ? 32 : vm->save_cap * 2;
        RxSaveTrail *next = (RxSaveTrail *)realloc(vm->save_trail, new_cap * sizeof(RxSaveTrail));
        if (!next) return false;
        vm->save_trail = next;
        vm->save_cap = new_cap;
    }
    vm->save_trail[vm->save_len].slot = slot;
    vm->save_trail[vm->save_len].prev_set = vm->save_set[slot];
    vm->save_trail[vm->save_len].prev_pos = vm->save_pos[slot];
    vm->save_len++;
    vm->save_set[slot] = true;
    vm->save_pos[slot] = sp;
    return true;
}

static bool rx_record_rep(RxVmState *vm, size_t rep_id, size_t new_count, size_t new_last_sp) {
    if (vm->rep_len >= vm->rep_cap) {
        size_t new_cap = vm->rep_cap == 0 ? 32 : vm->rep_cap * 2;
        RxRepTrail *next = (RxRepTrail *)realloc(vm->rep_trail, new_cap * sizeof(RxRepTrail));
        if (!next) return false;
        vm->rep_trail = next;
        vm->rep_cap = new_cap;
    }
    vm->rep_trail[vm->rep_len].rep_id = rep_id;
    vm->rep_trail[vm->rep_len].prev_count = vm->rep_counts[rep_id];
    vm->rep_trail[vm->rep_len].prev_last_sp = vm->rep_last_sp[rep_id];
    vm->rep_len++;
    vm->rep_counts[rep_id] = new_count;
    vm->rep_last_sp[rep_id] = new_last_sp;
    return true;
}

static void rx_rewind(RxVmState *vm, const RxBtFrame *f) {
    while (vm->save_len > f->save_top) {
        vm->save_len--;
        RxSaveTrail *t = &vm->save_trail[vm->save_len];
        vm->save_set[t->slot] = t->prev_set;
        vm->save_pos[t->slot] = t->prev_pos;
    }
    while (vm->rep_len > f->rep_top) {
        vm->rep_len--;
        RxRepTrail *t = &vm->rep_trail[vm->rep_len];
        vm->rep_counts[t->rep_id] = t->prev_count;
        vm->rep_last_sp[t->rep_id] = t->prev_last_sp;
    }
}

static int rx_run_at(const VssRegex *re,
                     const char *text,
                     size_t text_len,
                     size_t start_sp,
                     bool require_full_end,
                     RxVmState *vm,
                     VssRegexMatch *out_match,
                     char *err_buf,
                     size_t err_sz) {
    vm->bt_len = 0;
    vm->save_len = 0;
    vm->rep_len = 0;
    memset(vm->save_set, 0, sizeof(vm->save_set));
    memset(vm->save_pos, 0, sizeof(vm->save_pos));
    if (re->rep_count > 0) {
        memset(vm->rep_counts, 0, re->rep_count * sizeof(size_t));
        memset(vm->rep_last_sp, 0, re->rep_count * sizeof(size_t));
    }

    size_t pc = 0;
    size_t sp = start_sp;
    size_t steps = 0;

    for (;;) {
        if (++steps > VSS_REGEX_MAX_STEPS) {
            set_err(err_buf, err_sz, "Regex execution step limit exceeded");
            return -1;
        }
        const RxInsn *ins = &re->code[pc];
        bool fail = false;

        switch (ins->op) {
            case RX_OP_MATCH:
                if (require_full_end && sp != text_len) {
                    fail = true;
                    break;
                }
                if (out_match) {
                    out_match->found = true;
                    out_match->group_count = re->group_count;
                    for (size_t g = 0; g < re->group_count; g++) {
                        bool s_ok = vm->save_set[2 * g];
                        bool e_ok = vm->save_set[2 * g + 1];
                        if (s_ok && e_ok && vm->save_pos[2 * g] <= vm->save_pos[2 * g + 1]) {
                            out_match->groups[g].matched = true;
                            out_match->groups[g].start = vm->save_pos[2 * g];
                            out_match->groups[g].end = vm->save_pos[2 * g + 1];
                        } else {
                            out_match->groups[g].matched = false;
                            out_match->groups[g].start = 0;
                            out_match->groups[g].end = 0;
                        }
                    }
                }
                return 1;

            case RX_OP_CHAR:
                if (sp < text_len &&
                    rx_fold_char((unsigned char)text[sp], re->ignore_case) ==
                        rx_fold_char(ins->ch, re->ignore_case)) {
                    sp++;
                    pc++;
                } else {
                    fail = true;
                }
                break;

            case RX_OP_ANY:
                if (sp < text_len && (re->dotall || text[sp] != '\n')) {
                    sp++;
                    pc++;
                } else {
                    fail = true;
                }
                break;

            case RX_OP_CLASS: {
                if (sp < text_len) {
                    const RxCharClass *cc = &re->classes[ins->a];
                    bool hit = cc_test(cc, (unsigned char)text[sp]);
                    if (cc->negated) hit = !hit;
                    if (hit) {
                        sp++;
                        pc++;
                    } else {
                        fail = true;
                    }
                } else {
                    fail = true;
                }
                break;
            }

            case RX_OP_ANCHOR_BOL:
                if (sp == 0 || (re->multiline && text[sp - 1] == '\n')) {
                    pc++;
                } else {
                    fail = true;
                }
                break;

            case RX_OP_ANCHOR_EOL:
                if (sp == text_len || (re->multiline && text[sp] == '\n')) {
                    pc++;
                } else {
                    fail = true;
                }
                break;

            case RX_OP_ANCHOR_WB:
            case RX_OP_ANCHOR_NWB: {
                bool lw = (sp > 0) && rx_is_word_char((unsigned char)text[sp - 1]);
                bool rw = (sp < text_len) && rx_is_word_char((unsigned char)text[sp]);
                bool is_wb = (lw != rw);
                if ((ins->op == RX_OP_ANCHOR_WB) ? is_wb : !is_wb) {
                    pc++;
                } else {
                    fail = true;
                }
                break;
            }

            case RX_OP_SAVE:
                if (!rx_record_save(vm, ins->a, sp)) {
                    set_err(err_buf, err_sz, "Out of memory in regex VM");
                    return -1;
                }
                pc++;
                break;

            case RX_OP_SPLIT:
                if (!rx_push_bt(vm, ins->b, sp, err_buf, err_sz)) return -1;
                pc = ins->a;
                break;

            case RX_OP_JMP:
                pc = ins->a;
                break;

            case RX_OP_REP_INIT:
                if (!rx_record_rep(vm, ins->a, 0, sp)) {
                    set_err(err_buf, err_sz, "Out of memory in regex VM");
                    return -1;
                }
                pc++;
                break;

            case RX_OP_REP_CHECK: {
                size_t id = ins->a;
                size_t count = vm->rep_counts[id];
                size_t step_pc = pc + 1;
                size_t after_pc = ins->b;

                if (count < ins->min_rep) {
                    pc = step_pc;
                } else if (count > ins->min_rep && sp == vm->rep_last_sp[id]) {
                    /* Break zero-width repetition loops cleanly */
                    pc = after_pc;
                } else if (ins->max_rep != VSS_REGEX_INF_REPEAT && count >= ins->max_rep) {
                    pc = after_pc;
                } else if (ins->greedy) {
                    if (!rx_push_bt(vm, after_pc, sp, err_buf, err_sz)) return -1;
                    pc = step_pc;
                } else {
                    if (!rx_push_bt(vm, step_pc, sp, err_buf, err_sz)) return -1;
                    pc = after_pc;
                }
                break;
            }

            case RX_OP_REP_STEP:
                if (!rx_record_rep(vm, ins->a, vm->rep_counts[ins->a] + 1, sp)) {
                    set_err(err_buf, err_sz, "Out of memory in regex VM");
                    return -1;
                }
                pc++;
                break;
        }

        if (fail) {
            if (vm->bt_len == 0) {
                return 0;
            }
            RxBtFrame f = vm->bt[--vm->bt_len];
            rx_rewind(vm, &f);
            pc = f.pc;
            sp = f.sp;
        }
    }
}

int vss_regex_exec(const VssRegex *re,
                   const char *text,
                   size_t text_len,
                   size_t start_pos,
                   bool anchored_at_start,
                   VssRegexMatch *out_match,
                   char *err_buf,
                   size_t err_sz) {
    if (!re || !text) {
        set_err(err_buf, err_sz, "Null regex or text");
        return -1;
    }
    if (out_match) {
        memset(out_match, 0, sizeof(*out_match));
    }
    if (start_pos > text_len) {
        return 0;
    }

    RxVmState vm;
    memset(&vm, 0, sizeof(vm));
    if (re->rep_count > 0) {
        vm.rep_counts = (size_t *)calloc(re->rep_count, sizeof(size_t));
        vm.rep_last_sp = (size_t *)calloc(re->rep_count, sizeof(size_t));
        if (!vm.rep_counts || !vm.rep_last_sp) {
            rx_vm_free(&vm);
            set_err(err_buf, err_sz, "Out of memory allocating regex VM state");
            return -1;
        }
    }

    int rc = 0;
    if (anchored_at_start) {
        rc = rx_run_at(re, text, text_len, start_pos, false, &vm, out_match, err_buf, err_sz);
    } else {
        for (size_t pos = start_pos; pos <= text_len; pos++) {
            rc = rx_run_at(re, text, text_len, pos, false, &vm, out_match, err_buf, err_sz);
            if (rc != 0) break;
        }
    }

    rx_vm_free(&vm);
    return rc;
}

int vss_regex_full_match(const VssRegex *re,
                         const char *text,
                         size_t text_len,
                         VssRegexMatch *out_match,
                         char *err_buf,
                         size_t err_sz) {
    if (!re || !text) {
        set_err(err_buf, err_sz, "Null regex or text");
        return -1;
    }
    if (out_match) {
        memset(out_match, 0, sizeof(*out_match));
    }

    RxVmState vm;
    memset(&vm, 0, sizeof(vm));
    if (re->rep_count > 0) {
        vm.rep_counts = (size_t *)calloc(re->rep_count, sizeof(size_t));
        vm.rep_last_sp = (size_t *)calloc(re->rep_count, sizeof(size_t));
        if (!vm.rep_counts || !vm.rep_last_sp) {
            rx_vm_free(&vm);
            set_err(err_buf, err_sz, "Out of memory allocating regex VM state");
            return -1;
        }
    }

    int rc = rx_run_at(re, text, text_len, 0, true, &vm, out_match, err_buf, err_sz);
    rx_vm_free(&vm);
    return rc;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} RxBuf;

static bool rx_buf_append(RxBuf *b, const char *s, size_t n) {
    if (n == 0) return true;
    if (b->len + n + 1 > b->cap) {
        size_t new_cap = b->cap == 0 ? 64 : b->cap;
        while (new_cap < b->len + n + 1) {
            if (new_cap > (SIZE_MAX / 2)) return false;
            new_cap *= 2;
        }
        char *next = (char *)realloc(b->data, new_cap);
        if (!next) return false;
        b->data = next;
        b->cap = new_cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
    return true;
}

static bool rx_append_group(RxBuf *out, const char *text, const VssRegexMatch *m, size_t gidx) {
    if (!m || gidx >= m->group_count || !m->groups[gidx].matched) return true;
    size_t s = m->groups[gidx].start;
    size_t e = m->groups[gidx].end;
    return rx_buf_append(out, text + s, e - s);
}

static bool rx_append_replacement(RxBuf *out,
                                  const char *text,
                                  const VssRegexMatch *m,
                                  const char *rep,
                                  size_t rep_len) {
    for (size_t i = 0; i < rep_len; i++) {
        if (rep[i] == '$' && i + 1 < rep_len) {
            char nxt = rep[i + 1];
            if (nxt == '$') {
                if (!rx_buf_append(out, "$", 1)) return false;
                i++;
                continue;
            }
            if (nxt == '&') {
                if (!rx_append_group(out, text, m, 0)) return false;
                i++;
                continue;
            }
            if (nxt == '{') {
                size_t j = i + 2;
                size_t gidx = 0;
                bool has_digits = false;
                while (j < rep_len && isdigit((unsigned char)rep[j])) {
                    has_digits = true;
                    if (gidx < 1000) gidx = gidx * 10 + (size_t)(rep[j] - '0');
                    j++;
                }
                if (has_digits && j < rep_len && rep[j] == '}') {
                    if (!rx_append_group(out, text, m, gidx)) return false;
                    i = j;
                    continue;
                }
            }
            if (isdigit((unsigned char)nxt)) {
                size_t gidx = (size_t)(nxt - '0');
                if (i + 2 < rep_len && isdigit((unsigned char)rep[i + 2])) {
                    size_t two = gidx * 10 + (size_t)(rep[i + 2] - '0');
                    if (two < m->group_count) {
                        gidx = two;
                        i++;
                    }
                }
                if (!rx_append_group(out, text, m, gidx)) return false;
                i++;
                continue;
            }
        } else if (rep[i] == '\\' && i + 1 < rep_len) {
            char nxt = rep[i + 1];
            if (nxt == '\\') {
                if (!rx_buf_append(out, "\\", 1)) return false;
                i++;
                continue;
            }
            if (isdigit((unsigned char)nxt)) {
                size_t gidx = (size_t)(nxt - '0');
                if (!rx_append_group(out, text, m, gidx)) return false;
                i++;
                continue;
            }
        }
        if (!rx_buf_append(out, &rep[i], 1)) return false;
    }
    return true;
}

char *vss_regex_replace(const VssRegex *re,
                        const char *text,
                        size_t text_len,
                        const char *replacement,
                        size_t rep_len,
                        bool replace_all,
                        size_t *out_len,
                        char *err_buf,
                        size_t err_sz) {
    if (!re || !text || !replacement) {
        set_err(err_buf, err_sz, "Null argument to vss_regex_replace");
        return NULL;
    }

    RxBuf out = {NULL, 0, 0};
    out.data = (char *)malloc(1);
    if (!out.data) {
        set_err(err_buf, err_sz, "Out of memory");
        return NULL;
    }
    out.data[0] = '\0';
    out.cap = 1;

    RxVmState vm;
    memset(&vm, 0, sizeof(vm));
    if (re->rep_count > 0) {
        vm.rep_counts = (size_t *)calloc(re->rep_count, sizeof(size_t));
        vm.rep_last_sp = (size_t *)calloc(re->rep_count, sizeof(size_t));
        if (!vm.rep_counts || !vm.rep_last_sp) {
            rx_vm_free(&vm);
            free(out.data);
            set_err(err_buf, err_sz, "Out of memory");
            return NULL;
        }
    }

    size_t last_end = 0;
    size_t pos = 0;
    while (pos <= text_len) {
        VssRegexMatch m;
        memset(&m, 0, sizeof(m));
        int rc = 0;
        for (size_t p = pos; p <= text_len; p++) {
            rc = rx_run_at(re, text, text_len, p, false, &vm, &m, err_buf, err_sz);
            if (rc != 0) break;
        }
        if (rc < 0) {
            rx_vm_free(&vm);
            free(out.data);
            return NULL;
        }
        if (rc == 0) break;

        size_t ms = m.groups[0].start;
        size_t me = m.groups[0].end;

        if (!rx_buf_append(&out, text + last_end, ms - last_end) ||
            !rx_append_replacement(&out, text, &m, replacement, rep_len)) {
            rx_vm_free(&vm);
            free(out.data);
            set_err(err_buf, err_sz, "Out of memory");
            return NULL;
        }

        last_end = me;
        if (!replace_all) break;

        if (me > ms) {
            pos = me;
        } else {
            if (ms >= text_len) break;
            if (!rx_buf_append(&out, text + ms, 1)) {
                rx_vm_free(&vm);
                free(out.data);
                set_err(err_buf, err_sz, "Out of memory");
                return NULL;
            }
            last_end = ms + 1;
            pos = ms + 1;
        }
    }

    if (last_end < text_len) {
        if (!rx_buf_append(&out, text + last_end, text_len - last_end)) {
            rx_vm_free(&vm);
            free(out.data);
            set_err(err_buf, err_sz, "Out of memory");
            return NULL;
        }
    }

    rx_vm_free(&vm);
    if (out_len) *out_len = out.len;
    return out.data;
}

char *vss_regex_escape(const char *literal, size_t len) {
    if (!literal) return NULL;
    char *out = (char *)malloc(len * 2 + 1);
    if (!out) return NULL;
    size_t j = 0;
    for (size_t i = 0; i < len; i++) {
        char c = literal[i];
        switch (c) {
            case '\\': case '.': case '^': case '$':
            case '*': case '+': case '?': case '(':
            case ')': case '[': case ']': case '{':
            case '}': case '|':
                out[j++] = '\\';
                out[j++] = c;
                break;
            default:
                out[j++] = c;
                break;
        }
    }
    out[j] = '\0';
    return out;
}
