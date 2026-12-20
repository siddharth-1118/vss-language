#ifndef VSS_AST_H
#define VSS_AST_H

#include "common.h"
#include "token.h"

typedef struct VSS_Expr VSS_Expr;
typedef struct VSS_Stmt VSS_Stmt;

typedef struct {
    VSS_Stmt **statements;
    size_t count;
} VSS_Block;

typedef enum {
    VSS_EXPR_NUMBER,
    VSS_EXPR_STRING,
    VSS_EXPR_BOOL,
    VSS_EXPR_EMPTY,
    VSS_EXPR_NAME,
    VSS_EXPR_BINARY,
    VSS_EXPR_UNARY,
    VSS_EXPR_LIST,
    VSS_EXPR_MAP,
    VSS_EXPR_ITEM_ACCESS,
    VSS_EXPR_FIELD_ACCESS,
    VSS_EXPR_CALL,
    VSS_EXPR_MINE,
    VSS_EXPR_PARENT,
    VSS_EXPR_STRUCT_LITERAL,
    VSS_EXPR_CLOSURE,
    VSS_EXPR_PORTION,
    VSS_EXPR_REAR_ACCESS,
    VSS_EXPR_LIST_COMP,
    VSS_EXPR_MAP_COMP,
    VSS_EXPR_CAST,
    VSS_EXPR_TUPLE,
    VSS_EXPR_BORROW,
    VSS_EXPR_DEREF
} VSS_ExprKind;



struct VSS_Expr {
    VSS_ExprKind kind;
    int line;
    int column;
    int id;
    int token_id;
    int token_start_id;
    int token_end_id;
    bool is_float_literal;
    bool has_int_val;
    int64_t int_val;
    union {
        double number;
        char *string;
        bool boolean;
        char *name;
        struct {
            VSS_TokenType op;
            VSS_Expr *left;
            VSS_Expr *right;
        } binary;
        struct {
            VSS_TokenType op;
            VSS_Expr *operand;
        } unary;
        struct {
            VSS_Expr **elements;
            size_t count;
        } list;
        struct {
            char **keys;
            VSS_Expr **values;
            size_t count;
        } map;
        struct {
            VSS_Expr *list;
            VSS_Expr *index;
        } item_access;
        struct {
            VSS_Expr *map;
            VSS_Expr *field;
        } field_access;
        struct {
            VSS_Expr *callee;
            VSS_Expr **args;
            size_t count;
        } call;
        struct {
            char *name;
            char **keys;
            VSS_Expr **values;
            size_t count;
        } struct_literal;
        struct {
            char **params;
            size_t param_count;
            VSS_Block body;
        } closure;
        struct {
            VSS_Expr *sequence;
            VSS_Expr *start;
            VSS_Expr *stop;
            bool is_inclusive;
        } portion;
        struct {
            VSS_Expr *sequence;
            VSS_Expr *offset;
        } rear_access;
        struct {
            VSS_Expr *expr;
            char *var_name;
            char *val_var;
            VSS_Expr *collection;
            VSS_Expr *condition;
        } list_comp;
        struct {
            VSS_Expr *key_expr;
            VSS_Expr *value_expr;
            char *var_name;
            char *val_var;
            VSS_Expr *collection;
            VSS_Expr *condition;
        } map_comp;
        struct {
            VSS_Expr *expr;
            char *target_type;
        } cast;
        struct {
            VSS_Expr **elements;
            size_t count;
        } tuple;
        struct {
            bool is_mut;
            VSS_Expr *target;
        } borrow;
        struct {
            VSS_Expr *target;
        } deref;
    } as;
};

typedef enum {
    VSS_STMT_MAKE,
    VSS_STMT_KEEP,
    VSS_STMT_ASSIGN,
    VSS_STMT_SAY,
    VSS_STMT_WHEN,
    VSS_STMT_REPEAT_COUNT,
    VSS_STMT_REPEAT_RANGE,
    VSS_STMT_REPEAT_EACH,
    VSS_STMT_DURING,
    VSS_STMT_LEAVE,
    VSS_STMT_SKIP,
    VSS_STMT_TASK,
    VSS_STMT_SEND,
    VSS_STMT_GRAB,
    VSS_STMT_ATTEMPT,
    VSS_STMT_CHOOSE,
    VSS_STMT_PUT,
    VSS_STMT_SET_FIELD,
    VSS_STMT_SET_ITEM,
    VSS_STMT_HI_HTMVSS,
    VSS_STMT_BYE_HTMVSS,
    VSS_STMT_EXPR,
    VSS_STMT_OBJECT,
    VSS_STMT_INTERFACE,
    VSS_STMT_CHOICES,
    VSS_STMT_SHAPE,
    VSS_STMT_FIELD,
    VSS_STMT_YIELD,
    VSS_STMT_UNPACK,
    VSS_STMT_RAISE,
    VSS_STMT_DEREF_ASSIGN,
    VSS_STMT_MATCH,
    VSS_STMT_EMIT,
    VSS_STMT_CHECKPOINT,
    VSS_STMT_STEP,
    VSS_STMT_RETRY
} VSS_StmtKind;

typedef enum {
    VSS_PAT_WILDCARD,
    VSS_PAT_EXPR,
    VSS_PAT_BIND,
    VSS_PAT_TYPE,
    VSS_PAT_RANGE,
    VSS_PAT_LIST,
    VSS_PAT_MAP,
    VSS_PAT_OR
} VSS_MatchPatternKind;

typedef struct VSS_MatchPattern VSS_MatchPattern;

struct VSS_MatchPattern {
    VSS_MatchPatternKind kind;
    int line;
    int column;
    union {
        struct {
            VSS_Expr *expr;
        } expr_pat;
        struct {
            char *name;
        } bind_pat;
        struct {
            char *bind_name;
            char *type_name;
        } type_pat;
        struct {
            VSS_Expr *start;
            VSS_Expr *end;
            bool is_inclusive;
        } range_pat;
        struct {
            VSS_MatchPattern **elements;
            size_t count;
            bool has_gather;
            size_t gather_index;
            char *gather_name;
        } list_pat;
        struct {
            char **keys;
            VSS_MatchPattern **values;
            size_t count;
        } map_pat;
        struct {
            VSS_MatchPattern **alternatives;
            size_t count;
        } or_pat;
    } as;
};

typedef struct {
    VSS_MatchPattern *pattern;
    VSS_Expr *guard;
    VSS_Block block;
} VSS_MatchArm;

typedef struct {
    char **names;
    char **types;
    size_t count;
    size_t capacity;
} VSS_PatternBindings;



typedef struct {
    VSS_Expr *condition;
    VSS_Block block;
} VSS_WhenBranch;

typedef struct {
    VSS_Expr *expr;
    VSS_Block block;
} VSS_ChooseCase;

typedef struct {
    char *error_type;
    char *problem_var;
    VSS_Block body;
} VSS_RescueClause;

struct VSS_Stmt {
    VSS_StmtKind kind;
    int line;
    int column;
    int id;
    int token_id;
    int token_start_id;
    int token_end_id;
    bool is_float_literal;
    bool has_int_val;
    int64_t int_val;
    union {
        struct {
            char *name;
            char *type_name;
            VSS_Expr *initializer;
        } make;
        struct {
            char *name;
            char *type_name;
            VSS_Expr *initializer;
        } keep;
        struct {
            char *name;
            VSS_Expr *value;
        } assign;
        struct {
            VSS_Expr *expression;
        } say;
        struct {
            VSS_WhenBranch *branches;
            size_t branch_count;
            VSS_Block otherwise_branch;
        } when;
        struct {
            VSS_Expr *count_expr;
            VSS_Block body;
        } repeat_count;
        struct {
            char *var_name;
            VSS_Expr *start;
            VSS_Expr *end;
            VSS_Block body;
        } repeat_range;
        struct {
            char *var_name;
            char *val_var;
            VSS_Expr *collection;
            VSS_Block body;
        } repeat_each;
        struct {
            VSS_Expr *condition;
            VSS_Block body;
        } during;
        struct {
            char *name;
            char **params;
            char **param_types;
            char *return_type;
            char **lifetime_params;
            size_t lifetime_param_count;
            char **where_lhs;
            char **where_rhs;
            size_t where_count;
            VSS_Expr **defaults;
            size_t param_count;
            size_t min_param_count;
            bool has_gather;
            VSS_Block body;
            bool is_coroutine;
            bool is_async;
            bool is_durable;
        } task;
        struct {
            VSS_Expr *expression;
        } send;
        struct {
            char *module_name;
            char *alias;
        } grab;
        struct {
            VSS_Block try_body;
            VSS_RescueClause *rescues;
            size_t rescue_count;
            VSS_Block always_body;
        } attempt;
        struct {
            VSS_Expr *expr;
            VSS_ChooseCase *cases;
            size_t case_count;
            VSS_Block otherwise_branch;
        } choose;
        struct {
            VSS_Expr *expr;
            VSS_MatchArm *arms;
            size_t arm_count;
            VSS_Block otherwise_branch;
        } match_stmt;
        struct {
            VSS_Expr *value;
            VSS_Expr *list;
        } put;
        struct {
            VSS_Expr *map;
            VSS_Expr *field;
            VSS_Expr *value;
        } set_field;
        struct {
            VSS_Expr *list;
            VSS_Expr *index;
            VSS_Expr *value;
        } set_item;
        struct {
            VSS_Expr *expression;
        } expr_stmt;
        struct {
            char *name;
            char *parent_name;
            char **interfaces;
            size_t interface_count;
            struct VSS_Stmt **members;
            size_t member_count;
        } object_decl;
        struct {
            char *name;
            struct VSS_Stmt **task_decls;
            size_t task_count;
        } interface_decl;
        struct {
            char *name;
            char **members;
            size_t member_count;
        } choices_decl;
        struct {
            char *name;
            char **lifetime_params;
            size_t lifetime_param_count;
            struct VSS_Stmt **members;
            size_t member_count;
        } shape_decl;
        struct {
            char *name;
            char *type_name;
            VSS_Expr *default_value;
        } field_decl;
        struct {
            VSS_Expr *expression;
        } yield_stmt;
        struct {
            VSS_Expr *expression;
        } raise_stmt;
        struct {
            char **names;
            size_t name_count;
            VSS_Expr *initializer;
            bool is_declaration;
        } unpack;
        struct {
            VSS_Expr *target;
            VSS_Expr *value;
        } deref_assign;
        struct {
            VSS_Expr *key_expr;
            VSS_Expr *val_expr;
        } emit;
        struct {
            VSS_Expr *interval_expr;
        } checkpoint;
        struct {
            char *name;
            char *out_var;
            VSS_Block body;
        } step;
        struct {
            VSS_Expr *max_attempts_expr;
            VSS_Expr *delay_ms_expr;
            VSS_Block body;
        } retry;
    } as;
};

// Constructor helpers for Expressions
VSS_Expr *vss_expr_new_number(double value, int line, int column);
VSS_Expr *vss_expr_new_string(const char *value, int line, int column);
VSS_Expr *vss_expr_new_bool(bool value, int line, int column);
VSS_Expr *vss_expr_new_empty(int line, int column);
VSS_Expr *vss_expr_new_name(const char *name, int line, int column);
VSS_Expr *vss_expr_new_binary(VSS_TokenType op, VSS_Expr *left, VSS_Expr *right, int line, int column);
VSS_Expr *vss_expr_new_unary(VSS_TokenType op, VSS_Expr *operand, int line, int column);
VSS_Expr *vss_expr_new_list(VSS_Expr **elements, size_t count, int line, int column);
VSS_Expr *vss_expr_new_map(char **keys, VSS_Expr **values, size_t count, int line, int column);
VSS_Expr *vss_expr_new_item_access(VSS_Expr *list, VSS_Expr *index, int line, int column);
VSS_Expr *vss_expr_new_portion(VSS_Expr *sequence, VSS_Expr *start, VSS_Expr *stop, bool is_inclusive, int line, int column);
VSS_Expr *vss_expr_new_rear_access(VSS_Expr *sequence, VSS_Expr *offset, int line, int column);
VSS_Expr *vss_expr_new_field_access(VSS_Expr *map, VSS_Expr *field, int line, int column);
VSS_Expr *vss_expr_new_call(VSS_Expr *callee, VSS_Expr **args, size_t count, int line, int column);
VSS_Expr *vss_expr_new_mine(int line, int column);
VSS_Expr *vss_expr_new_parent(int line, int column);
VSS_Expr *vss_expr_new_struct_literal(const char *name, char **keys, VSS_Expr **values, size_t count, int line, int column);
VSS_Expr *vss_expr_new_closure(char **params, size_t param_count, VSS_Block body, int line, int column);
VSS_Expr *vss_expr_new_list_comp(VSS_Expr *expr, const char *var_name, VSS_Expr *collection, VSS_Expr *condition, int line, int column);
VSS_Expr *vss_expr_new_map_comp(VSS_Expr *key_expr, VSS_Expr *value_expr, const char *var_name, VSS_Expr *collection, VSS_Expr *condition, int line, int column);
VSS_Expr *vss_expr_new_cast(VSS_Expr *expr, const char *target_type, int line, int column);
VSS_Expr *vss_expr_new_tuple(VSS_Expr **elements, size_t count, int line, int column);
VSS_Expr *vss_expr_new_borrow(bool is_mut, VSS_Expr *target, int line, int column);
VSS_Expr *vss_expr_new_deref(VSS_Expr *target, int line, int column);

void vss_expr_free(VSS_Expr *expr);

// Constructor helpers for Statements
VSS_Stmt *vss_stmt_new_make(const char *name, const char *type_name, VSS_Expr *initializer, int line, int column);
VSS_Stmt *vss_stmt_new_keep(const char *name, const char *type_name, VSS_Expr *initializer, int line, int column);
VSS_Stmt *vss_stmt_new_assign(const char *name, VSS_Expr *value, int line, int column);
VSS_Stmt *vss_stmt_new_say(VSS_Expr *expression, int line, int column);
VSS_Stmt *vss_stmt_new_when(VSS_WhenBranch *branches, size_t branch_count, VSS_Block otherwise_branch, int line, int column);
VSS_Stmt *vss_stmt_new_repeat_count(VSS_Expr *count_expr, VSS_Block body, int line, int column);
VSS_Stmt *vss_stmt_new_repeat_range(const char *var_name, VSS_Expr *start, VSS_Expr *end, VSS_Block body, int line, int column);
VSS_Stmt *vss_stmt_new_repeat_each(const char *var_name, VSS_Expr *collection, VSS_Block body, int line, int column);
VSS_Stmt *vss_stmt_new_during(VSS_Expr *condition, VSS_Block body, int line, int column);
VSS_Stmt *vss_stmt_new_leave(int line, int column);
VSS_Stmt *vss_stmt_new_skip(int line, int column);
VSS_Stmt *vss_stmt_new_task(const char *name, char **params, VSS_Expr **defaults, size_t param_count, size_t min_param_count, bool has_gather, VSS_Block body, int line, int column);
VSS_Stmt *vss_stmt_new_send(VSS_Expr *expression, int line, int column);
VSS_Stmt *vss_stmt_new_grab(const char *module_name, int line, int column);
VSS_Stmt *vss_stmt_new_grab_aliased(const char *module_name, const char *alias, int line, int column);
VSS_Stmt *vss_stmt_new_attempt(VSS_Block try_body, const char *problem_var, VSS_Block rescue_body, int line, int column);
VSS_Stmt *vss_stmt_new_attempt_full(VSS_Block try_body, const char *error_type, const char *problem_var, VSS_Block rescue_body, VSS_Block always_body, int line, int column);
VSS_Stmt *vss_stmt_new_attempt_clauses(VSS_Block try_body, VSS_RescueClause *rescues, size_t rescue_count, VSS_Block always_body, int line, int column);
VSS_Stmt *vss_stmt_new_raise(VSS_Expr *expression, int line, int column);
VSS_Stmt *vss_stmt_new_choose(VSS_Expr *expr, VSS_ChooseCase *cases, size_t case_count, VSS_Block otherwise_branch, int line, int column);
VSS_Stmt *vss_stmt_new_match(VSS_Expr *expr, VSS_MatchArm *arms, size_t arm_count, VSS_Block otherwise_branch, int line, int column);

VSS_MatchPattern *vss_match_pattern_new_wildcard(int line, int column);
VSS_MatchPattern *vss_match_pattern_new_expr(VSS_Expr *expr, int line, int column);
VSS_MatchPattern *vss_match_pattern_new_bind(const char *name, int line, int column);
VSS_MatchPattern *vss_match_pattern_new_type(const char *bind_name, const char *type_name, int line, int column);
VSS_MatchPattern *vss_match_pattern_new_range(VSS_Expr *start, VSS_Expr *end, bool is_inclusive, int line, int column);
VSS_MatchPattern *vss_match_pattern_new_list(VSS_MatchPattern **elements, size_t count, bool has_gather, size_t gather_index, const char *gather_name, int line, int column);
VSS_MatchPattern *vss_match_pattern_new_map(char **keys, VSS_MatchPattern **values, size_t count, int line, int column);
VSS_MatchPattern *vss_match_pattern_new_or(VSS_MatchPattern **alternatives, size_t count, int line, int column);
void vss_match_pattern_free(VSS_MatchPattern *pattern);
void vss_match_pattern_collect_bindings(const VSS_MatchPattern *pattern, VSS_PatternBindings *out);
void vss_pattern_bindings_free(VSS_PatternBindings *bindings);
VSS_Stmt *vss_stmt_new_put(VSS_Expr *value, VSS_Expr *list, int line, int column);
VSS_Stmt *vss_stmt_new_set_field(VSS_Expr *map, VSS_Expr *field, VSS_Expr *value, int line, int column);
VSS_Stmt *vss_stmt_new_set_item(VSS_Expr *list, VSS_Expr *index, VSS_Expr *value, int line, int column);
VSS_Stmt *vss_stmt_new_hi_htmvss(int line, int column);
VSS_Stmt *vss_stmt_new_bye_htmvss(int line, int column);
VSS_Stmt *vss_stmt_new_expr(VSS_Expr *expression, int line, int column);
VSS_Stmt *vss_stmt_new_object(const char *name, const char *parent_name, char **interfaces, size_t interface_count, VSS_Stmt **members, size_t member_count, int line, int column);
VSS_Stmt *vss_stmt_new_interface(const char *name, VSS_Stmt **task_decls, size_t task_count, int line, int column);
VSS_Stmt *vss_stmt_new_choices(const char *name, char **members, size_t member_count, int line, int column);
VSS_Stmt *vss_stmt_new_shape(const char *name, VSS_Stmt **members, size_t member_count, int line, int column);
VSS_Stmt *vss_stmt_new_field(const char *name, const char *type_name, VSS_Expr *default_value, int line, int column);
VSS_Stmt *vss_stmt_new_yield(VSS_Expr *expression, int line, int column);
VSS_Stmt *vss_stmt_new_unpack(char **names, size_t name_count, VSS_Expr *initializer, bool is_declaration, int line, int column);
VSS_Stmt *vss_stmt_new_deref_assign(VSS_Expr *target, VSS_Expr *value, int line, int column);
VSS_Stmt *vss_stmt_new_emit(VSS_Expr *key_expr, VSS_Expr *val_expr, int line, int column);
VSS_Stmt *vss_stmt_new_checkpoint(VSS_Expr *interval_expr, int line, int column);
VSS_Stmt *vss_stmt_new_step(const char *name, const char *out_var, VSS_Block body, int line, int column);
VSS_Stmt *vss_stmt_new_retry(VSS_Expr *max_attempts_expr, VSS_Expr *delay_ms_expr, VSS_Block body, int line, int column);

void vss_stmt_free(VSS_Stmt *stmt);
void vss_block_free(VSS_Block block);

#endif
