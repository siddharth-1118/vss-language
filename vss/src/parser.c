#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "parser.h"
#include "explorer.h"

/* Helper to tag an AST expression with its primary token ID and token ID span */
static VSS_Expr *tag_expr(VSS_Expr *expr, int tok_id, int start_id, int end_id) {
    if (!expr) return NULL;
    if (expr->token_id < 0) expr->token_id = tok_id;
    if (expr->token_start_id < 0 || (start_id >= 0 && start_id < expr->token_start_id)) {
        expr->token_start_id = start_id;
    }
    if (expr->token_end_id < 0 || end_id > expr->token_end_id) {
        expr->token_end_id = end_id;
    }
    return expr;
}

/* Fill missing token IDs recursively for inner interpolation sub-expressions */
static void fill_missing_expr_tokens(VSS_Expr *expr, int tok_id) {
    if (!expr || tok_id < 0) return;
    if (expr->token_id < 0) expr->token_id = tok_id;
    if (expr->token_start_id < 0) expr->token_start_id = tok_id;
    if (expr->token_end_id < 0) expr->token_end_id = tok_id;
    switch (expr->kind) {
        case VSS_EXPR_BINARY:
            fill_missing_expr_tokens(expr->as.binary.left, tok_id);
            fill_missing_expr_tokens(expr->as.binary.right, tok_id);
            break;
        case VSS_EXPR_UNARY:
            fill_missing_expr_tokens(expr->as.unary.operand, tok_id);
            break;
        case VSS_EXPR_LIST:
            for (size_t i = 0; i < expr->as.list.count; i++) {
                fill_missing_expr_tokens(expr->as.list.elements[i], tok_id);
            }
            break;
        case VSS_EXPR_MAP:
            for (size_t i = 0; i < expr->as.map.count; i++) {
                fill_missing_expr_tokens(expr->as.map.values[i], tok_id);
            }
            break;
        case VSS_EXPR_ITEM_ACCESS:
            fill_missing_expr_tokens(expr->as.item_access.list, tok_id);
            fill_missing_expr_tokens(expr->as.item_access.index, tok_id);
            break;
        case VSS_EXPR_FIELD_ACCESS:
            fill_missing_expr_tokens(expr->as.field_access.map, tok_id);
            fill_missing_expr_tokens(expr->as.field_access.field, tok_id);
            break;
        case VSS_EXPR_CALL:
            fill_missing_expr_tokens(expr->as.call.callee, tok_id);
            for (size_t i = 0; i < expr->as.call.count; i++) {
                fill_missing_expr_tokens(expr->as.call.args[i], tok_id);
            }
            break;
        case VSS_EXPR_LIST_COMP:
            fill_missing_expr_tokens(expr->as.list_comp.expr, tok_id);
            fill_missing_expr_tokens(expr->as.list_comp.collection, tok_id);
            if (expr->as.list_comp.condition) {
                fill_missing_expr_tokens(expr->as.list_comp.condition, tok_id);
            }
            break;
        case VSS_EXPR_MAP_COMP:
            fill_missing_expr_tokens(expr->as.map_comp.key_expr, tok_id);
            fill_missing_expr_tokens(expr->as.map_comp.value_expr, tok_id);
            fill_missing_expr_tokens(expr->as.map_comp.collection, tok_id);
            if (expr->as.map_comp.condition) {
                fill_missing_expr_tokens(expr->as.map_comp.condition, tok_id);
            }
            break;
        default:
            break;
    }
}

/* Peek the next token after parser->current without disturbing lexer or token IDs */
static VSS_Token peek_next_token(VSS_Parser *parser) {
    if (parser->tokens != NULL) {
        if (parser->token_pos < parser->token_count) {
            return parser->tokens[parser->token_pos];
        }
        return parser->tokens[parser->token_count - 1];
    }
    VSS_Lexer temp = *parser->lexer;
    return vss_lexer_next(&temp);
}

static const char *get_suggestion(VSS_Token *token) {
    if (token->type == VSS_TOKEN_IDENTIFIER) {
        if (strncmp(token->start, "return", token->length) == 0 && token->length == 6) {
            return "use 'send' instead of 'return'";
        }
        if (strncmp(token->start, "while", token->length) == 0 && token->length == 5) {
            return "use 'during' instead of 'while'";
        }
        if (strncmp(token->start, "import", token->length) == 0 && token->length == 6) {
            return "use 'grab' instead of 'import'";
        }
        if (strncmp(token->start, "print", token->length) == 0 && token->length == 5) {
            return "use 'say' instead of 'print'";
        }
        if (strncmp(token->start, "println", token->length) == 0 && token->length == 7) {
            return "use 'say' instead of 'println'";
        }
        if (strncmp(token->start, "true", token->length) == 0 && token->length == 4) {
            return "use 'yes' instead of 'true'";
        }
        if (strncmp(token->start, "false", token->length) == 0 && token->length == 5) {
            return "use 'no' instead of 'false'";
        }
        if (strncmp(token->start, "null", token->length) == 0 && token->length == 4) {
            return "use 'empty' instead of 'null'";
        }
        if (strncmp(token->start, "nil", token->length) == 0 && token->length == 3) {
            return "use 'empty' instead of 'nil'";
        }
        if (strncmp(token->start, "def", token->length) == 0 && token->length == 3) {
            return "use 'task' instead of 'def'";
        }
        if (strncmp(token->start, "func", token->length) == 0 && token->length == 4) {
            return "use 'task' instead of 'func'";
        }
        if (strncmp(token->start, "function", token->length) == 0 && token->length == 8) {
            return "use 'task' instead of 'function'";
        }
        if (strncmp(token->start, "elif", token->length) == 0 && token->length == 4) {
            return "use 'orwhen' instead of 'elif'";
        }
        if (strncmp(token->start, "else", token->length) == 0 && token->length == 4) {
            return "use 'otherwise' instead of 'else'";
        }
    }
    return NULL;
}

static void error_at(VSS_Parser *parser, VSS_Token *token, const char *message) {
    if (parser->panic_mode) return;
    parser->panic_mode = true;
    parser->had_error = true;

    vss_diag_last_line = token ? token->line : 1;
    vss_diag_last_col = token ? token->column : 1;
    snprintf(vss_diag_last_msg, sizeof(vss_diag_last_msg), "%s", message ? message : "Syntax error");

    if (vss_explorer_is_active()) {
        char msg_buf[512];
        const char *suggestion = get_suggestion(token);
        if (token->type == VSS_TOKEN_EOF) {
            if (suggestion) {
                snprintf(msg_buf, sizeof(msg_buf), "at end of file: %s (hint: %s)", message, suggestion);
            } else {
                snprintf(msg_buf, sizeof(msg_buf), "at end of file: %s", message);
            }
        } else if (token->type == VSS_TOKEN_ERROR) {
            snprintf(msg_buf, sizeof(msg_buf), "%s", message);
        } else {
            if (suggestion) {
                snprintf(msg_buf, sizeof(msg_buf), "at '%.*s': %s (hint: %s)", (int)token->length, token->start, message, suggestion);
            } else {
                snprintf(msg_buf, sizeof(msg_buf), "at '%.*s': %s", (int)token->length, token->start, message);
            }
        }
        vss_explorer_report_error(VSS_STAGE_PARSER, token->line, token->column, msg_buf);
        return;
    }

    fprintf(stderr, "\033[1;31merror:\033[0m line %d, col %d: ", token->line, token->column);
    if (token->type == VSS_TOKEN_EOF) {
        fprintf(stderr, "at end of file: ");
    } else if (token->type == VSS_TOKEN_ERROR) {
        // Already an error token from lexer
    } else {
        fprintf(stderr, "at '%.*s': ", (int)token->length, token->start);
    }
    fprintf(stderr, "%s\n", message);

    const char *line_start = NULL;
    bool is_in_source = (vss_current_source && token->start && 
                         token->start >= vss_current_source && 
                         token->start < vss_current_source + strlen(vss_current_source));
    if (is_in_source) {
        line_start = token->start;
        while (line_start > vss_current_source && *(line_start - 1) != '\n' && *(line_start - 1) != '\r') {
            line_start--;
        }
    } else if (vss_current_source && token->line > 0) {
        const char *p = vss_current_source;
        int curr_line = 1;
        while (*p && curr_line < token->line) {
            if (*p == '\n') curr_line++;
            p++;
        }
        line_start = p;
    }

    if (line_start && token->type != VSS_TOKEN_EOF) {
        const char *line_end = line_start;
        while (*line_end != '\0' && *line_end != '\n' && *line_end != '\r') {
            line_end++;
        }
        int line_len = (int)(line_end - line_start);
        fprintf(stderr, " %4d | %.*s\n", token->line, line_len, line_start);

        fprintf(stderr, "      | ");
        for (int i = 1; i < token->column; i++) {
            if (line_start[i - 1] == '\t') {
                fprintf(stderr, "    ");
            } else {
                fprintf(stderr, " ");
            }
        }
        int len = (is_in_source && token->length > 0) ? (int)token->length : 1;
        fprintf(stderr, "\033[1;31m");
        for (int i = 0; i < len; i++) {
            fprintf(stderr, "^");
        }
        fprintf(stderr, "\033[0m\n");
    }

    const char *suggestion = get_suggestion(token);
    if (suggestion) {
        fprintf(stderr, "      | \033[1;36mhint:\033[0m %s\n", suggestion);
    }
}

static void advance(VSS_Parser *parser) {
    parser->previous = parser->current;

    if (parser->tokens != NULL) {
        if (parser->token_pos < parser->token_count) {
            parser->current = parser->tokens[parser->token_pos++];
        } else if (parser->token_count > 0) {
            parser->current = parser->tokens[parser->token_count - 1];
        }
        return;
    }

    for (;;) {
        parser->current = vss_lexer_next(parser->lexer);
        if (parser->current.type != VSS_TOKEN_ERROR) break;
        error_at(parser, &parser->current, parser->current.start);
    }
}

static bool check(VSS_Parser *parser, VSS_TokenType type) {
    return parser->current.type == type;
}

static bool match(VSS_Parser *parser, VSS_TokenType type) {
    if (!check(parser, type)) return false;
    advance(parser);
    return true;
}

static void consume(VSS_Parser *parser, VSS_TokenType type, const char *message) {
    if (parser->current.type == type) {
        advance(parser);
        return;
    }
    error_at(parser, &parser->current, message);
}

static bool is_newline_or_eof(VSS_Parser *parser) {
    return check(parser, VSS_TOKEN_NEWLINE) || check(parser, VSS_TOKEN_EOF);
}

static bool can_start_unary(VSS_TokenType type) {
    switch (type) {
        case VSS_TOKEN_NUMBER:
        case VSS_TOKEN_STRING:
        case VSS_TOKEN_YES:
        case VSS_TOKEN_NO:
        case VSS_TOKEN_EMPTY:
        case VSS_TOKEN_IDENTIFIER:
        case VSS_TOKEN_LEFT_BRACKET:
        case VSS_TOKEN_MAP:
        case VSS_TOKEN_NOT:
        case VSS_TOKEN_MINUS:
        case VSS_TOKEN_SIZE:
        case VSS_TOKEN_EXISTS:
        case VSS_TOKEN_READ:
        case VSS_TOKEN_MINE:
        case VSS_TOKEN_PARENT:
            return true;
        default:
            return false;
    }
}

static bool match_becomes_or_equal(VSS_Parser *parser) {
    return match(parser, VSS_TOKEN_BECOMES) || match(parser, VSS_TOKEN_EQUAL);
}

static void consume_becomes_or_equal(VSS_Parser *parser, const char *message) {
    if (match_becomes_or_equal(parser)) return;
    error_at(parser, &parser->current, message);
}

// Forward declarations of expression parsers
static VSS_Expr *parse_expression(VSS_Parser *parser);
static char *parse_string_value(const char *start, size_t length);

static VSS_Expr *parse_interpolated_string(VSS_Parser *parser, const char *str, int line, int column) {
    const char *p = str;
    const char *start = str;
    VSS_Expr *expr = NULL;

    while (*p) {
        if (*p == '{') {
            size_t len = p - start;
            if (len > 0) {
                char *segment = malloc(len + 1);
                memcpy(segment, start, len);
                segment[len] = '\0';
                VSS_Expr *seg_expr = vss_expr_new_string(segment, line, column);
                free(segment);
                if (!expr) {
                    expr = seg_expr;
                } else {
                    expr = vss_expr_new_binary(VSS_TOKEN_PLUS, expr, seg_expr, line, column);
                }
            }
            
            p++;
            const char *expr_start = p;
            int braces = 1;
            while (*p && braces > 0) {
                if (*p == '{') braces++;
                else if (*p == '}') braces--;
                if (braces > 0) p++;
            }
            if (*p != '}') {
                error_at(parser, &parser->current, "Unterminated interpolation bracket.");
                break;
            }
            
            size_t expr_len = p - expr_start;
            char *expr_str = malloc(expr_len + 1);
            memcpy(expr_str, expr_start, expr_len);
            expr_str[expr_len] = '\0';
            
            VSS_Lexer temp_lexer;
            vss_lexer_init(&temp_lexer, expr_str);
            VSS_Parser temp_parser;
            vss_parser_init(&temp_parser, &temp_lexer);
            VSS_Expr *inner_expr = parse_expression(&temp_parser);
            
            bool is_valid = !temp_parser.had_error && (temp_parser.current.type == VSS_TOKEN_EOF);
            if (!is_valid) {
                if (inner_expr) {
                    vss_expr_free(inner_expr);
                }
                free(expr_str);
                p++;
                continue;
            }
            
            free(expr_str);
            if (!expr) {
                expr = inner_expr;
            } else {
                expr = vss_expr_new_binary(VSS_TOKEN_PLUS, expr, inner_expr, line, column);
            }
            
            p++;
            start = p;
        } else {
            p++;
        }
    }
    
    if (*start) {
        VSS_Expr *seg_expr = vss_expr_new_string(start, line, column);
        if (!expr) {
            expr = seg_expr;
        } else {
            expr = vss_expr_new_binary(VSS_TOKEN_PLUS, expr, seg_expr, line, column);
        }
    }
    
    if (!expr) {
        expr = vss_expr_new_string("", line, column);
    }
    return expr;
}

static VSS_Expr *parse_expression(VSS_Parser *parser);
static VSS_Expr *parse_or(VSS_Parser *parser);
static VSS_Expr *parse_and(VSS_Parser *parser);
static VSS_Expr *parse_equality(VSS_Parser *parser);
static VSS_Expr *parse_comparison(VSS_Parser *parser);
static VSS_Expr *parse_cast(VSS_Parser *parser);
static VSS_Expr *parse_term(VSS_Parser *parser);
static VSS_Expr *parse_factor(VSS_Parser *parser);
static VSS_Expr *parse_unary(VSS_Parser *parser);
static VSS_Expr *parse_postfix(VSS_Parser *parser);
static VSS_Expr *parse_primary(VSS_Parser *parser);

static VSS_Stmt *parse_statement(VSS_Parser *parser);
static VSS_Block parse_block(VSS_Parser *parser);
static VSS_MatchPattern *parse_single_pattern(VSS_Parser *parser);
static VSS_MatchPattern *parse_match_pattern(VSS_Parser *parser);

static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) strcpy(dup, s);
    return dup;
}

static bool check_ident_text(VSS_Parser *parser, const char *text) {
    if (parser->current.type != VSS_TOKEN_IDENTIFIER) return false;
    size_t len = strlen(text);
    return parser->current.length == len && strncmp(parser->current.start, text, len) == 0;
}

static char *str_append_dup(char *base, const char *suffix) {
    size_t blen = base ? strlen(base) : 0;
    size_t slen = suffix ? strlen(suffix) : 0;
    char *out = (char *)realloc(base, blen + slen + 1);
    if (!out) return base;
    if (suffix && slen > 0) memcpy(out + blen, suffix, slen);
    out[blen + slen] = '\0';
    return out;
}

static char *parse_type_annotation(VSS_Parser *parser) {
    if (check_ident_text(parser, "view") || check_ident_text(parser, "edit")) {
        bool is_edit = check_ident_text(parser, "edit");
        advance(parser);
        char *lt = NULL;
        if (match(parser, VSS_TOKEN_LIFETIME)) {
            lt = parse_string_value(parser->previous.start, parser->previous.length);
        }
        char *inner = parse_type_annotation(parser);
        char *res = safe_strdup(is_edit ? "edit " : "view ");
        if (lt) {
            res = str_append_dup(res, lt);
            res = str_append_dup(res, " ");
            free(lt);
        }
        res = str_append_dup(res, inner ? inner : "");
        free(inner);
        return res;
    }
    if (match(parser, VSS_TOKEN_EMPTY)) {
        return safe_strdup("Empty");
    }
    if (match(parser, VSS_TOKEN_LEFT_BRACKET)) {
        char *elem = parse_type_annotation(parser);
        consume(parser, VSS_TOKEN_SEMICOLON, "Expected ';' in array type '[T; N]'.");
        consume(parser, VSS_TOKEN_NUMBER, "Expected array length in '[T; N]'.");
        char *len_str = parse_string_value(parser->previous.start, parser->previous.length);
        consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' to close array type.");
        char *res = safe_strdup("[");
        res = str_append_dup(res, elem ? elem : "");
        res = str_append_dup(res, "; ");
        res = str_append_dup(res, len_str);
        res = str_append_dup(res, "]");
        free(elem);
        free(len_str);
        return res;
    }
    if (match(parser, VSS_TOKEN_LEFT_PAREN)) {
        if (match(parser, VSS_TOKEN_RIGHT_PAREN)) {
            return safe_strdup("Empty");
        }
        char *res = safe_strdup("(");
        char *first = parse_type_annotation(parser);
        res = str_append_dup(res, first ? first : "");
        free(first);
        while (match(parser, VSS_TOKEN_COMMA)) {
            res = str_append_dup(res, ", ");
            char *next_t = parse_type_annotation(parser);
            res = str_append_dup(res, next_t ? next_t : "");
            free(next_t);
        }
        consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' to close tuple type.");
        res = str_append_dup(res, ")");
        return res;
    }

    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected type name.");
    char *base = parse_string_value(parser->previous.start, parser->previous.length);
    if (match(parser, VSS_TOKEN_LEFT_BRACKET)) {
        base = str_append_dup(base, "[");
        char *arg0 = match(parser, VSS_TOKEN_LIFETIME)
                         ? parse_string_value(parser->previous.start, parser->previous.length)
                         : parse_type_annotation(parser);
        base = str_append_dup(base, arg0 ? arg0 : "");
        free(arg0);
        while (match(parser, VSS_TOKEN_COMMA)) {
            base = str_append_dup(base, ", ");
            char *argn = match(parser, VSS_TOKEN_LIFETIME)
                             ? parse_string_value(parser->previous.start, parser->previous.length)
                             : parse_type_annotation(parser);
            base = str_append_dup(base, argn ? argn : "");
            free(argn);
        }
        consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' to close generic type arguments.");
        base = str_append_dup(base, "]");
    }
    return base;
}

static VSS_Block parse_block(VSS_Parser *parser) {
    while (match(parser, VSS_TOKEN_NEWLINE));
    
    VSS_Stmt **statements = NULL;
    size_t count = 0;
    
    while (!check(parser, VSS_TOKEN_FINISH) && 
           !check(parser, VSS_TOKEN_ORWHEN) && 
           !check(parser, VSS_TOKEN_OTHERWISE) && 
           !check(parser, VSS_TOKEN_CASE) && 
           !check(parser, VSS_TOKEN_RESCUE) && 
           !check(parser, VSS_TOKEN_ALWAYS) && 
           !check(parser, VSS_TOKEN_FINALLY) && 
           !check(parser, VSS_TOKEN_EOF)) {
        VSS_Stmt *stmt = parse_statement(parser);
        if (stmt) {
            statements = realloc(statements, sizeof(VSS_Stmt*) * (count + 1));
            statements[count++] = stmt;
        }
        
        if (check(parser, VSS_TOKEN_EOF)) break;
        
        if (!match(parser, VSS_TOKEN_NEWLINE)) {
            error_at(parser, &parser->current, "Expected newline after statement in block.");
            while (!is_newline_or_eof(parser)) {
                advance(parser);
            }
            if (check(parser, VSS_TOKEN_NEWLINE)) advance(parser);
        }
        while (match(parser, VSS_TOKEN_NEWLINE));
        parser->panic_mode = false;
    }
    
    VSS_Block b;
    b.statements = statements;
    b.count = count;
    return b;
}

static VSS_Expr *parse_expression(VSS_Parser *parser) {
    return parse_or(parser);
}

static VSS_Expr *parse_or(VSS_Parser *parser) {
    VSS_Expr *expr = parse_and(parser);
    while (match(parser, VSS_TOKEN_OR)) {
        VSS_Token op = parser->previous;
        VSS_Expr *right = parse_and(parser);
        int start_id = expr ? expr->token_start_id : op.id;
        int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
        expr = tag_expr(vss_expr_new_binary(op.type, expr, right, op.line, op.column), op.id, start_id, end_id);
    }
    return expr;
}

static VSS_Expr *parse_and(VSS_Parser *parser) {
    VSS_Expr *expr = parse_equality(parser);
    while (match(parser, VSS_TOKEN_AND)) {
        VSS_Token op = parser->previous;
        VSS_Expr *right = parse_equality(parser);
        int start_id = expr ? expr->token_start_id : op.id;
        int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
        expr = tag_expr(vss_expr_new_binary(op.type, expr, right, op.line, op.column), op.id, start_id, end_id);
    }
    return expr;
}

static VSS_Expr *parse_equality(VSS_Parser *parser) {
    VSS_Expr *expr = parse_comparison(parser);
    while (match(parser, VSS_TOKEN_SAME_AS) || match(parser, VSS_TOKEN_NOT_SAME_AS)) {
        VSS_Token op = parser->previous;
        VSS_Expr *right = parse_comparison(parser);
        int start_id = expr ? expr->token_start_id : op.id;
        int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
        expr = tag_expr(vss_expr_new_binary(op.type, expr, right, op.line, op.column), op.id, start_id, end_id);
    }
    return expr;
}

static VSS_Expr *parse_comparison(VSS_Parser *parser) {
    VSS_Expr *expr = parse_cast(parser);
    for (;;) {
        if (match(parser, VSS_TOKEN_ABOVE) || match(parser, VSS_TOKEN_BELOW) ||
            match(parser, VSS_TOKEN_AT_LEAST) || match(parser, VSS_TOKEN_AT_MOST) ||
            match(parser, VSS_TOKEN_IN)) {
            VSS_Token op = parser->previous;
            VSS_Expr *right = parse_cast(parser);
            int start_id = expr ? expr->token_start_id : op.id;
            int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
            expr = tag_expr(vss_expr_new_binary(op.type, expr, right, op.line, op.column), op.id, start_id, end_id);
        } else if (check(parser, VSS_TOKEN_NOT) && peek_next_token(parser).type == VSS_TOKEN_IN) {
            VSS_Token not_tok = parser->current;
            advance(parser); // consume 'not'
            advance(parser); // consume 'in'
            VSS_Token in_tok = parser->previous;
            VSS_Expr *right = parse_cast(parser);
            int start_id = expr ? expr->token_start_id : not_tok.id;
            int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
            VSS_Expr *in_expr = tag_expr(vss_expr_new_binary(VSS_TOKEN_IN, expr, right, in_tok.line, in_tok.column),
                                         in_tok.id, start_id, end_id);
            expr = tag_expr(vss_expr_new_unary(VSS_TOKEN_NOT, in_expr, not_tok.line, not_tok.column),
                            not_tok.id, start_id, end_id);
        } else {
            break;
        }
    }
    return expr;
}

static VSS_Expr *parse_cast(VSS_Parser *parser) {
    VSS_Expr *expr = parse_term(parser);
    while (check_ident_text(parser, "as")) {
        VSS_Token as_tok = parser->current;
        advance(parser); // consume 'as'
        char *target_type = parse_type_annotation(parser);
        int start_id = expr ? expr->token_start_id : as_tok.id;
        expr = tag_expr(vss_expr_new_cast(expr, target_type, as_tok.line, as_tok.column),
                        as_tok.id, start_id, parser->previous.id);
        free(target_type);
    }
    return expr;
}

static VSS_Expr *parse_term(VSS_Parser *parser) {
    VSS_Expr *expr = parse_factor(parser);
    while (match(parser, VSS_TOKEN_PLUS) || match(parser, VSS_TOKEN_MINUS)) {
        VSS_Token op = parser->previous;
        VSS_Expr *right = parse_factor(parser);
        int start_id = expr ? expr->token_start_id : op.id;
        int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
        expr = tag_expr(vss_expr_new_binary(op.type, expr, right, op.line, op.column), op.id, start_id, end_id);
    }
    return expr;
}

static VSS_Expr *parse_factor(VSS_Parser *parser) {
    VSS_Expr *expr = parse_unary(parser);
    while (match(parser, VSS_TOKEN_STAR) || match(parser, VSS_TOKEN_SLASH) || match(parser, VSS_TOKEN_PERCENT)) {
        VSS_Token op = parser->previous;
        VSS_Expr *right = parse_unary(parser);
        int start_id = expr ? expr->token_start_id : op.id;
        int end_id = right && right->token_end_id >= 0 ? right->token_end_id : parser->previous.id;
        expr = tag_expr(vss_expr_new_binary(op.type, expr, right, op.line, op.column), op.id, start_id, end_id);
    }
    return expr;
}

static VSS_Expr *parse_unary(VSS_Parser *parser) {
    if (check_ident_text(parser, "view") || check_ident_text(parser, "edit")) {
        bool is_mut = check_ident_text(parser, "edit");
        VSS_Token op = parser->current;
        advance(parser);
        VSS_Expr *target = parse_unary(parser);
        int end_id = target && target->token_end_id >= 0 ? target->token_end_id : op.id;
        return tag_expr(vss_expr_new_borrow(is_mut, target, op.line, op.column), op.id, op.id, end_id);
    }
    if (match(parser, VSS_TOKEN_STAR)) {
        VSS_Token op = parser->previous;
        VSS_Expr *target = parse_unary(parser);
        int end_id = target && target->token_end_id >= 0 ? target->token_end_id : op.id;
        return tag_expr(vss_expr_new_deref(target, op.line, op.column), op.id, op.id, end_id);
    }
    if (match(parser, VSS_TOKEN_NOT) || match(parser, VSS_TOKEN_MINUS) || match(parser, VSS_TOKEN_AWAIT)) {
        VSS_Token op = parser->previous;
        VSS_Expr *operand = parse_unary(parser);
        int end_id = operand && operand->token_end_id >= 0 ? operand->token_end_id : op.id;
        return tag_expr(vss_expr_new_unary(op.type, operand, op.line, op.column), op.id, op.id, end_id);
    }
    return parse_postfix(parser);
}

static VSS_Expr *parse_postfix(VSS_Parser *parser) {
    VSS_Expr *expr = parse_primary(parser);
    if (!expr) return NULL;
    for (;;) {
        if (match(parser, VSS_TOKEN_ITEM)) {
            VSS_Token op = parser->previous;
            VSS_Expr *index = parse_unary(parser);
            expr = tag_expr(vss_expr_new_item_access(expr, index, op.line, op.column),
                            op.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (match(parser, VSS_TOKEN_PORTION)) {
            VSS_Token op = parser->previous;
            VSS_Expr *start = parse_unary(parser);
            VSS_Expr *stop = NULL;
            bool is_inclusive = false;
            if (match(parser, VSS_TOKEN_ONWARD)) {
                stop = NULL;
                is_inclusive = false;
            } else if (match(parser, VSS_TOKEN_THROUGH)) {
                stop = parse_unary(parser);
                is_inclusive = true;
            } else if (match(parser, VSS_TOKEN_TO)) {
                stop = parse_unary(parser);
                is_inclusive = false;
            } else {
                error_at(parser, &parser->current, "Expected 'to', 'through', or 'onward' after start index in portion expression.");
            }
            expr = tag_expr(vss_expr_new_portion(expr, start, stop, is_inclusive, op.line, op.column),
                            op.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (match(parser, VSS_TOKEN_REAR)) {
            VSS_Token op = parser->previous;
            VSS_Expr *offset = parse_unary(parser);
            expr = tag_expr(vss_expr_new_rear_access(expr, offset, op.line, op.column),
                            op.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (match(parser, VSS_TOKEN_FIELD)) {
            VSS_Token op = parser->previous;
            VSS_Expr *field = parse_unary(parser);
            expr = tag_expr(vss_expr_new_field_access(expr, field, op.line, op.column),
                            op.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (match(parser, VSS_TOKEN_DOT)) {
            VSS_Token op = parser->previous;
            VSS_TokenType type = parser->current.type;
            bool is_id = (type == VSS_TOKEN_IDENTIFIER) || 
                         (type >= VSS_TOKEN_SAY && type <= VSS_TOKEN_HTMVSS) ||
                         (type >= VSS_TOKEN_OBJECT && type <= VSS_TOKEN_PARENT);
            if (!is_id) {
                error_at(parser, &parser->current, "Expected field or method name after '.'.");
                return expr;
            }
            advance(parser);
            char *field_name = parse_string_value(parser->previous.start, parser->previous.length);
            VSS_Expr *field = tag_expr(vss_expr_new_string(field_name, parser->previous.line, parser->previous.column),
                                       parser->previous.id, parser->previous.id, parser->previous.id);
            free(field_name);
            expr = tag_expr(vss_expr_new_field_access(expr, field, op.line, op.column),
                            parser->previous.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (match(parser, VSS_TOKEN_LEFT_PAREN)) {
            VSS_Token op = parser->previous;
            VSS_Expr **args = NULL;
            size_t count = 0;
            while (match(parser, VSS_TOKEN_NEWLINE));
            if (!check(parser, VSS_TOKEN_RIGHT_PAREN)) {
                do {
                    while (match(parser, VSS_TOKEN_NEWLINE));
                    if (check(parser, VSS_TOKEN_RIGHT_PAREN)) break;
                    VSS_Expr *arg = parse_expression(parser);
                    args = realloc(args, sizeof(VSS_Expr*) * (count + 1));
                    args[count++] = arg;
                    while (match(parser, VSS_TOKEN_NEWLINE));
                } while (match(parser, VSS_TOKEN_COMMA));
            }
            while (match(parser, VSS_TOKEN_NEWLINE));
            consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' after arguments.");
            expr = tag_expr(vss_expr_new_call(expr, args, count, op.line, op.column),
                            expr ? expr->token_id : op.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (match(parser, VSS_TOKEN_WITH)) {
            VSS_Token op = parser->previous;
            VSS_Expr **args = NULL;
            size_t count = 0;
            // Parse arguments as space-separated unary expressions
            while (can_start_unary(parser->current.type) && !is_newline_or_eof(parser) &&
                   !(parser->current.type == VSS_TOKEN_NOT && peek_next_token(parser).type == VSS_TOKEN_IN)) {
                VSS_Expr *arg = parse_unary(parser);
                args = realloc(args, sizeof(VSS_Expr*) * (count + 1));
                args[count++] = arg;
            }
            expr = tag_expr(vss_expr_new_call(expr, args, count, op.line, op.column),
                            expr ? expr->token_id : op.id, expr ? expr->token_start_id : op.id, parser->previous.id);
        } else if (can_start_unary(parser->current.type) && !is_newline_or_eof(parser) &&
                   parser->current.type != VSS_TOKEN_MINUS &&
                   !check_ident_text(parser, "as") &&
                   !check_ident_text(parser, "view") &&
                   !check_ident_text(parser, "edit") &&
                   !(parser->current.type == VSS_TOKEN_NOT && peek_next_token(parser).type == VSS_TOKEN_IN) &&
                   (expr->kind == VSS_EXPR_NAME || expr->kind == VSS_EXPR_FIELD_ACCESS)) {
            VSS_Expr **args = NULL;
            size_t count = 0;
            int line = parser->current.line;
            int col = parser->current.column;
            while (can_start_unary(parser->current.type) && !is_newline_or_eof(parser) &&
                   !check_ident_text(parser, "as") &&
                   !check_ident_text(parser, "view") &&
                   !check_ident_text(parser, "edit") &&
                   !(parser->current.type == VSS_TOKEN_NOT && peek_next_token(parser).type == VSS_TOKEN_IN)) {
                VSS_Expr *arg = parse_unary(parser);
                args = realloc(args, sizeof(VSS_Expr*) * (count + 1));
                args[count++] = arg;
            }
            expr = tag_expr(vss_expr_new_call(expr, args, count, line, col),
                            expr ? expr->token_id : parser->previous.id, expr ? expr->token_start_id : parser->previous.id, parser->previous.id);
        } else {
            break;
        }
    }
    return expr;
}

// Parse string characters, handling escape sequences
static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static double parse_number_literal(const char *start, size_t length) {
    char buf[128];
    size_t j = 0;
    for (size_t i = 0; i < length && j < sizeof(buf) - 1; i++) {
        if (start[i] != '_') {
            buf[j++] = start[i];
        }
    }
    buf[j] = '\0';

    if (j >= 2 && buf[0] == '0') {
        if (buf[1] == 'x' || buf[1] == 'X') {
            return (double)strtoull(buf + 2, NULL, 16);
        }
        if (buf[1] == 'b' || buf[1] == 'B') {
            return (double)strtoull(buf + 2, NULL, 2);
        }
        if (buf[1] == 'o' || buf[1] == 'O') {
            return (double)strtoull(buf + 2, NULL, 8);
        }
    }
    return strtod(buf, NULL);
}

static char *parse_string_value(const char *start, size_t length) {
    // Strip double quotes
    if (length >= 2 && start[0] == '"' && start[length - 1] == '"') {
        start++;
        length -= 2;
    }
    char *result = malloc(length + 1);
    size_t r = 0;
    for (size_t i = 0; i < length; i++) {
        if (start[i] == '\\' && i + 1 < length) {
            i++;
            switch (start[i]) {
                case 'n': result[r++] = '\n'; break;
                case 'r': result[r++] = '\r'; break;
                case 't': result[r++] = '\t'; break;
                case '0': result[r++] = '\0'; break;
                case '"': result[r++] = '"'; break;
                case '\\': result[r++] = '\\'; break;
                case 'x': {
                    if (i + 2 < length) {
                        int h1 = hex_val(start[i + 1]);
                        int h2 = hex_val(start[i + 2]);
                        if (h1 >= 0 && h2 >= 0) {
                            result[r++] = (char)((h1 << 4) | h2);
                            i += 2;
                            break;
                        }
                    }
                    result[r++] = 'x';
                    break;
                }
                case 'u': {
                    if (i + 4 < length) {
                        int h1 = hex_val(start[i + 1]);
                        int h2 = hex_val(start[i + 2]);
                        int h3 = hex_val(start[i + 3]);
                        int h4 = hex_val(start[i + 4]);
                        if (h1 >= 0 && h2 >= 0 && h3 >= 0 && h4 >= 0) {
                            uint32_t cp = (uint32_t)((h1 << 12) | (h2 << 8) | (h3 << 4) | h4);
                            if (cp < 0x80) {
                                result[r++] = (char)cp;
                            } else if (cp < 0x800) {
                                result[r++] = (char)(0xC0 | (cp >> 6));
                                result[r++] = (char)(0x80 | (cp & 0x3F));
                            } else {
                                result[r++] = (char)(0xE0 | (cp >> 12));
                                result[r++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                                result[r++] = (char)(0x80 | (cp & 0x3F));
                            }
                            i += 4;
                            break;
                        }
                    }
                    result[r++] = 'u';
                    break;
                }
                default: result[r++] = start[i]; break;
            }
        } else {
            result[r++] = start[i];
        }
    }
    result[r] = '\0';
    return result;
}

static bool has_arrow_before_brace(VSS_Parser *parser) {
    int brace_depth = 1;
    if (parser->tokens != NULL) {
        size_t idx = parser->token_pos;
        while (idx < parser->token_count) {
            VSS_Token tok = parser->tokens[idx++];
            if (tok.type == VSS_TOKEN_EOF) break;
            if (tok.type == VSS_TOKEN_LEFT_BRACE) brace_depth++;
            if (tok.type == VSS_TOKEN_RIGHT_BRACE) {
                brace_depth--;
                if (brace_depth == 0) break;
            }
            if (tok.type == VSS_TOKEN_ARROW && brace_depth == 1) {
                return true;
            }
        }
        return false;
    }
    VSS_Lexer temp = *parser->lexer;
    for (;;) {
        VSS_Token tok = vss_lexer_next(&temp);
        if (tok.type == VSS_TOKEN_EOF) break;
        if (tok.type == VSS_TOKEN_LEFT_BRACE) brace_depth++;
        if (tok.type == VSS_TOKEN_RIGHT_BRACE) {
            brace_depth--;
            if (brace_depth == 0) break;
        }
        if (tok.type == VSS_TOKEN_ARROW && brace_depth == 1) {
            return true;
        }
    }
    return false;
}

static VSS_Block parse_closure_block(VSS_Parser *parser) {
    while (match(parser, VSS_TOKEN_NEWLINE));
    
    VSS_Stmt **statements = NULL;
    size_t count = 0;
    
    VSS_Block block;
    block.statements = NULL;
    block.count = 0;
    
    while (!check(parser, VSS_TOKEN_RIGHT_BRACE) && !check(parser, VSS_TOKEN_EOF)) {
        VSS_Stmt *stmt = parse_statement(parser);
        if (stmt) {
            statements = realloc(statements, sizeof(VSS_Stmt*) * (count + 1));
            statements[count++] = stmt;
        }
        
        if (check(parser, VSS_TOKEN_EOF)) break;
        
        if (!match(parser, VSS_TOKEN_NEWLINE) && !check(parser, VSS_TOKEN_RIGHT_BRACE)) {
            error_at(parser, &parser->current, "Expected newline after statement in closure block.");
            while (!is_newline_or_eof(parser)) {
                advance(parser);
            }
            if (check(parser, VSS_TOKEN_NEWLINE)) advance(parser);
        }
        while (match(parser, VSS_TOKEN_NEWLINE));
    }
    
    block.statements = statements;
    block.count = count;
    return block;
}

static VSS_Expr *parse_primary(VSS_Parser *parser) {
    if (match(parser, VSS_TOKEN_LEFT_BRACE)) {
        VSS_Token op = parser->previous;
        char **params = NULL;
        size_t param_count = 0;
        
        if (has_arrow_before_brace(parser)) {
            if (!check(parser, VSS_TOKEN_ARROW)) {
                do {
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected parameter name.");
                    char *param = parse_string_value(parser->previous.start, parser->previous.length);
                    params = realloc(params, sizeof(char*) * (param_count + 1));
                    params[param_count++] = param;
                } while (match(parser, VSS_TOKEN_COMMA));
            }
            consume(parser, VSS_TOKEN_ARROW, "Expected '->' after parameters.");
        }
        
        VSS_Block body = {0};
        // Check if there is a newline or statement keyword
        bool has_nl = false;
        while (match(parser, VSS_TOKEN_NEWLINE)) {
            has_nl = true;
        }
        
        if (check(parser, VSS_TOKEN_RIGHT_BRACE)) {
            body.statements = NULL;
            body.count = 0;
        } else {
            VSS_Token first = parser->current;
            bool is_stmt_kw = (first.type == VSS_TOKEN_SAY || first.type == VSS_TOKEN_MAKE || 
                               first.type == VSS_TOKEN_KEEP || first.type == VSS_TOKEN_DURING || 
                               first.type == VSS_TOKEN_REPEAT || first.type == VSS_TOKEN_WHEN || 
                               first.type == VSS_TOKEN_SEND);
            if (has_nl || is_stmt_kw) {
                body = parse_closure_block(parser);
            } else {
                VSS_Expr *expr = parse_expression(parser);
                VSS_Stmt *send_stmt = expr ? vss_stmt_new_send(expr, expr->line, expr->column) : NULL;
                if (send_stmt && expr) {
                    send_stmt->token_id = expr->token_id;
                    send_stmt->token_start_id = expr->token_start_id;
                    send_stmt->token_end_id = expr->token_end_id;
                }
                if (send_stmt) {
                    VSS_Stmt **stmts = malloc(sizeof(VSS_Stmt*));
                    stmts[0] = send_stmt;
                    body.statements = stmts;
                    body.count = 1;
                }
            }
        }
        consume(parser, VSS_TOKEN_RIGHT_BRACE, "Expected '}' to close closure.");
        return tag_expr(vss_expr_new_closure(params, param_count, body, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }

    if (check(parser, VSS_TOKEN_IDENTIFIER)) {
        VSS_Token next = peek_next_token(parser);
        if (next.type == VSS_TOKEN_LEFT_BRACE) {
            VSS_Token name_tok = parser->current;
            advance(parser); // Consume identifier
            advance(parser); // Consume '{'
            
            char *struct_name = parse_string_value(name_tok.start, name_tok.length);
            char **keys = NULL;
            VSS_Expr **values = NULL;
            size_t count = 0;
            
            while (!check(parser, VSS_TOKEN_RIGHT_BRACE) && !check(parser, VSS_TOKEN_EOF)) {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected field name.");
                char *key = parse_string_value(parser->previous.start, parser->previous.length);
                consume(parser, VSS_TOKEN_COLON, "Expected ':' after field name.");
                VSS_Expr *val = parse_expression(parser);
                
                keys = realloc(keys, sizeof(char*) * (count + 1));
                values = realloc(values, sizeof(VSS_Expr*) * (count + 1));
                keys[count] = key;
                values[count] = val;
                count++;
                
                if (!match(parser, VSS_TOKEN_COMMA)) break;
            }
            consume(parser, VSS_TOKEN_RIGHT_BRACE, "Expected '}' to close shape literal.");
            return tag_expr(vss_expr_new_struct_literal(struct_name, keys, values, count, name_tok.line, name_tok.column),
                            name_tok.id, name_tok.id, parser->previous.id);
        }
    }

    if (match(parser, VSS_TOKEN_LEFT_PAREN)) {
        VSS_Token open_tok = parser->previous;
        while (match(parser, VSS_TOKEN_NEWLINE));
        if (match(parser, VSS_TOKEN_RIGHT_PAREN)) {
            return tag_expr(vss_expr_new_empty(open_tok.line, open_tok.column),
                            open_tok.id, open_tok.id, parser->previous.id);
        }
        VSS_Expr *expr = parse_expression(parser);
        while (match(parser, VSS_TOKEN_NEWLINE));
        if (match(parser, VSS_TOKEN_COMMA)) {
            VSS_Expr **elems = malloc(sizeof(VSS_Expr*) * 2);
            size_t count = 0;
            elems[count++] = expr;
            do {
                while (match(parser, VSS_TOKEN_NEWLINE));
                if (check(parser, VSS_TOKEN_RIGHT_PAREN)) break;
                elems = realloc(elems, sizeof(VSS_Expr*) * (count + 1));
                elems[count++] = parse_expression(parser);
                while (match(parser, VSS_TOKEN_NEWLINE));
            } while (match(parser, VSS_TOKEN_COMMA));
            consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' to close tuple.");
            return tag_expr(vss_expr_new_tuple(elems, count, open_tok.line, open_tok.column),
                            open_tok.id, open_tok.id, parser->previous.id);
        }
        consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' after expression.");
        return tag_expr(expr, open_tok.id, open_tok.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_NUMBER)) {
        VSS_Token num_tok = parser->previous;
        double val = parse_number_literal(num_tok.start, num_tok.length);
        bool is_float = false;
        if (!(num_tok.length >= 2 && num_tok.start[0] == '0' &&
              (num_tok.start[1] == 'x' || num_tok.start[1] == 'X' ||
               num_tok.start[1] == 'b' || num_tok.start[1] == 'B' ||
               num_tok.start[1] == 'o' || num_tok.start[1] == 'O'))) {
            for (size_t i = 0; i < num_tok.length; i++) {
                if (num_tok.start[i] == '.' || num_tok.start[i] == 'e' || num_tok.start[i] == 'E') {
                    is_float = true;
                    break;
                }
            }
        }
        VSS_Expr *num_expr = vss_expr_new_number(val, num_tok.line, num_tok.column);
        if (num_expr) num_expr->is_float_literal = is_float;
        return tag_expr(num_expr, num_tok.id, num_tok.id, num_tok.id);
    }
    if (match(parser, VSS_TOKEN_STRING)) {
        VSS_Token str_tok = parser->previous;
        char *str = parse_string_value(str_tok.start, str_tok.length);
        VSS_Expr *expr = NULL;
        if (strchr(str, '{')) {
            expr = parse_interpolated_string(parser, str, str_tok.line, str_tok.column);
            fill_missing_expr_tokens(expr, str_tok.id);
        } else {
            expr = vss_expr_new_string(str, str_tok.line, str_tok.column);
        }
        free(str);
        return tag_expr(expr, str_tok.id, str_tok.id, str_tok.id);
    }
    if (match(parser, VSS_TOKEN_MINE)) {
        return tag_expr(vss_expr_new_mine(parser->previous.line, parser->previous.column),
                        parser->previous.id, parser->previous.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_PARENT)) {
        return tag_expr(vss_expr_new_parent(parser->previous.line, parser->previous.column),
                        parser->previous.id, parser->previous.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_YES)) {
        return tag_expr(vss_expr_new_bool(true, parser->previous.line, parser->previous.column),
                        parser->previous.id, parser->previous.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_NO)) {
        return tag_expr(vss_expr_new_bool(false, parser->previous.line, parser->previous.column),
                        parser->previous.id, parser->previous.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_EMPTY)) {
        return tag_expr(vss_expr_new_empty(parser->previous.line, parser->previous.column),
                        parser->previous.id, parser->previous.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_IDENTIFIER)) {
        VSS_Token id_tok = parser->previous;
        char *name = malloc(id_tok.length + 1);
        memcpy(name, id_tok.start, id_tok.length);
        name[id_tok.length] = '\0';
        VSS_Expr *expr = vss_expr_new_name(name, id_tok.line, id_tok.column);
        free(name);
        return tag_expr(expr, id_tok.id, id_tok.id, id_tok.id);
    }
    
    // Built-ins desugared directly
    if (match(parser, VSS_TOKEN_SIZE)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_OF, "Expected 'of' after 'size'.");
        VSS_Expr *collection = parse_unary(parser);
        VSS_Expr **args = malloc(sizeof(VSS_Expr*));
        args[0] = collection;
        VSS_Expr *callee = tag_expr(vss_expr_new_name("__size", op.line, op.column), op.id, op.id, op.id);
        return tag_expr(vss_expr_new_call(callee, args, 1, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_EXISTS)) {
        VSS_Token op = parser->previous;
        VSS_Expr *path = parse_unary(parser);
        VSS_Expr **args = malloc(sizeof(VSS_Expr*));
        args[0] = path;
        VSS_Expr *callee = tag_expr(vss_expr_new_name("__exists", op.line, op.column), op.id, op.id, op.id);
        return tag_expr(vss_expr_new_call(callee, args, 1, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_READ)) {
        VSS_Token op = parser->previous;
        VSS_Expr *path = parse_unary(parser);
        VSS_Expr **args = malloc(sizeof(VSS_Expr*));
        args[0] = path;
        VSS_Expr *callee = tag_expr(vss_expr_new_name("__read", op.line, op.column), op.id, op.id, op.id);
        return tag_expr(vss_expr_new_call(callee, args, 1, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }
    
    // List Literal or List Comprehension
    if (match(parser, VSS_TOKEN_LEFT_BRACKET)) {
        VSS_Token op = parser->previous;
        VSS_Expr **elements = NULL;
        size_t count = 0;
        
        while (match(parser, VSS_TOKEN_NEWLINE)); // Skip newlines inside bracket
        
        if (!check(parser, VSS_TOKEN_RIGHT_BRACKET) && !check(parser, VSS_TOKEN_EOF)) {
            VSS_Expr *first_elem = parse_expression(parser);
            while (match(parser, VSS_TOKEN_NEWLINE));
            
            if (match(parser, VSS_TOKEN_EACH)) {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected loop variable name after 'each' in list comprehension.");
                char *var_name = parse_string_value(parser->previous.start, parser->previous.length);
                char *val_var = NULL;
                if (match(parser, VSS_TOKEN_COMMA)) {
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected second variable name after ',' in list comprehension.");
                    val_var = parse_string_value(parser->previous.start, parser->previous.length);
                }
                consume(parser, VSS_TOKEN_IN, "Expected 'in' after variable name in list comprehension.");
                VSS_Expr *collection = parse_expression(parser);
                VSS_Expr *cond = NULL;
                while (match(parser, VSS_TOKEN_NEWLINE));
                if (match(parser, VSS_TOKEN_WHEN)) {
                    cond = parse_expression(parser);
                    while (match(parser, VSS_TOKEN_NEWLINE));
                }
                consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' at the end of list comprehension.");
                VSS_Expr *comp = tag_expr(
                    vss_expr_new_list_comp(first_elem, var_name, collection, cond, op.line, op.column),
                    op.id, op.id, parser->previous.id
                );
                if (comp && val_var) {
                    comp->as.list_comp.val_var = val_var;
                } else {
                    free(val_var);
                }
                free(var_name);
                return comp;
            }
            
            elements = realloc(elements, sizeof(VSS_Expr*) * (count + 1));
            elements[count++] = first_elem;
            
            while (match(parser, VSS_TOKEN_COMMA)) {
                while (match(parser, VSS_TOKEN_NEWLINE));
                if (check(parser, VSS_TOKEN_RIGHT_BRACKET)) break;
                VSS_Expr *elem = parse_expression(parser);
                elements = realloc(elements, sizeof(VSS_Expr*) * (count + 1));
                elements[count++] = elem;
                while (match(parser, VSS_TOKEN_NEWLINE));
            }
        }
        
        while (match(parser, VSS_TOKEN_NEWLINE));
        consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' at the end of list literal.");
        return tag_expr(vss_expr_new_list(elements, count, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }
    
    // Map Literal or Map Comprehension
    if (match(parser, VSS_TOKEN_MAP)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_LEFT_BRACKET, "Expected '[' after 'map'.");
        
        char **keys = NULL;
        VSS_Expr **values = NULL;
        size_t count = 0;
        
        while (match(parser, VSS_TOKEN_NEWLINE));
        
        if (!check(parser, VSS_TOKEN_RIGHT_BRACKET) && !check(parser, VSS_TOKEN_EOF)) {
            VSS_Expr *first_key = parse_expression(parser);
            consume(parser, VSS_TOKEN_COLON, "Expected ':' after key in map entry.");
            VSS_Expr *first_val = parse_expression(parser);
            while (match(parser, VSS_TOKEN_NEWLINE));
            
            if (match(parser, VSS_TOKEN_EACH)) {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected loop variable name after 'each' in map comprehension.");
                char *var_name = parse_string_value(parser->previous.start, parser->previous.length);
                char *val_var = NULL;
                if (match(parser, VSS_TOKEN_COMMA)) {
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected second variable name after ',' in map comprehension.");
                    val_var = parse_string_value(parser->previous.start, parser->previous.length);
                }
                consume(parser, VSS_TOKEN_IN, "Expected 'in' after variable name in map comprehension.");
                VSS_Expr *collection = parse_expression(parser);
                VSS_Expr *cond = NULL;
                while (match(parser, VSS_TOKEN_NEWLINE));
                if (match(parser, VSS_TOKEN_WHEN)) {
                    cond = parse_expression(parser);
                    while (match(parser, VSS_TOKEN_NEWLINE));
                }
                consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' at the end of map comprehension.");
                VSS_Expr *comp = tag_expr(
                    vss_expr_new_map_comp(first_key, first_val, var_name, collection, cond, op.line, op.column),
                    op.id, op.id, parser->previous.id
                );
                if (comp && val_var) {
                    comp->as.map_comp.val_var = val_var;
                } else {
                    free(val_var);
                }
                free(var_name);
                return comp;
            }
            
            if (!first_key || first_key->kind != VSS_EXPR_STRING) {
                error_at(parser, &parser->previous, "Expected string key in map literal.");
                vss_expr_free(first_key);
                vss_expr_free(first_val);
            } else {
                keys = realloc(keys, sizeof(char*) * (count + 1));
                values = realloc(values, sizeof(VSS_Expr*) * (count + 1));
                keys[count] = safe_strdup(first_key->as.string);
                values[count] = first_val;
                count++;
                vss_expr_free(first_key);
            }
            
            match(parser, VSS_TOKEN_COMMA);
            while (match(parser, VSS_TOKEN_NEWLINE));
            
            while (!check(parser, VSS_TOKEN_RIGHT_BRACKET) && !check(parser, VSS_TOKEN_EOF)) {
                if (!match(parser, VSS_TOKEN_STRING)) {
                    error_at(parser, &parser->current, "Expected string key in map literal.");
                    break;
                }
                char *key = parse_string_value(parser->previous.start, parser->previous.length);
                
                consume(parser, VSS_TOKEN_COLON, "Expected ':' after key in map entry.");
                VSS_Expr *val = parse_expression(parser);
                
                keys = realloc(keys, sizeof(char*) * (count + 1));
                values = realloc(values, sizeof(VSS_Expr*) * (count + 1));
                keys[count] = key;
                values[count] = val;
                count++;
                
                match(parser, VSS_TOKEN_COMMA);
                while (match(parser, VSS_TOKEN_NEWLINE));
            }
        }
        
        consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' at the end of map literal.");
        return tag_expr(vss_expr_new_map(keys, values, count, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }
    
    error_at(parser, &parser->current, "Expected expression.");
    return NULL;
}

static VSS_Stmt *parse_statement_inner(VSS_Parser *parser);

static VSS_Stmt *parse_statement(VSS_Parser *parser) {
    VSS_Token start_tok = parser->current;
    VSS_Stmt *stmt = parse_statement_inner(parser);
    if (stmt) {
        int end_id = parser->previous.id >= start_tok.id ? parser->previous.id : start_tok.id;
        if (stmt->token_id < 0) stmt->token_id = start_tok.id;
        if (stmt->token_start_id < 0) stmt->token_start_id = start_tok.id;
        if (stmt->token_end_id < 0) stmt->token_end_id = end_id;
    }
    return stmt;
}

static VSS_Expr *parse_pattern_dotted_chain(VSS_Parser *parser, VSS_Token id_tok) {
    char *base_name = parse_string_value(id_tok.start, id_tok.length);
    VSS_Expr *expr = tag_expr(vss_expr_new_name(base_name, id_tok.line, id_tok.column),
                              id_tok.id, id_tok.id, id_tok.id);
    free(base_name);
    while (match(parser, VSS_TOKEN_DOT)) {
        VSS_Token dot_tok = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected member name after '.' in pattern.");
        VSS_Token mem_tok = parser->previous;
        char *mem_name = parse_string_value(mem_tok.start, mem_tok.length);
        VSS_Expr *field_str = tag_expr(vss_expr_new_string(mem_name, mem_tok.line, mem_tok.column),
                                       mem_tok.id, mem_tok.id, mem_tok.id);
        free(mem_name);
        expr = tag_expr(vss_expr_new_field_access(expr, field_str, dot_tok.line, dot_tok.column),
                        dot_tok.id, expr->token_start_id, mem_tok.id);
    }
    return expr;
}

static VSS_Expr *parse_pattern_bound_expr(VSS_Parser *parser) {
    if (match(parser, VSS_TOKEN_LEFT_PAREN)) {
        VSS_Token open_tok = parser->previous;
        VSS_Expr *e = parse_expression(parser);
        consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' after range bound expression.");
        return tag_expr(e, open_tok.id, open_tok.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_MINUS)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_NUMBER, "Expected number after '-' in range bound.");
        double val = parse_number_literal(parser->previous.start, parser->previous.length);
        return tag_expr(vss_expr_new_number(-val, op.line, op.column),
                        op.id, op.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_NUMBER)) {
        double val = parse_number_literal(parser->previous.start, parser->previous.length);
        return tag_expr(vss_expr_new_number(val, parser->previous.line, parser->previous.column),
                        parser->previous.id, parser->previous.id, parser->previous.id);
    }
    if (match(parser, VSS_TOKEN_STRING)) {
        VSS_Token str_tok = parser->previous;
        char *s = parse_string_value(str_tok.start, str_tok.length);
        VSS_Expr *e = tag_expr(vss_expr_new_string(s, str_tok.line, str_tok.column),
                               str_tok.id, str_tok.id, str_tok.id);
        free(s);
        return e;
    }
    if (match(parser, VSS_TOKEN_IDENTIFIER)) {
        return parse_pattern_dotted_chain(parser, parser->previous);
    }
    error_at(parser, &parser->current, "Expected range bound expression in pattern.");
    return vss_expr_new_empty(parser->current.line, parser->current.column);
}

static bool collect_unique_check_dups(VSS_Parser *parser, const VSS_MatchPattern *pat, char ***seen, size_t *count) {
    if (!pat) return true;
    switch (pat->kind) {
        case VSS_PAT_WILDCARD:
        case VSS_PAT_EXPR:
        case VSS_PAT_RANGE:
            return true;
        case VSS_PAT_BIND: {
            const char *name = pat->as.bind_pat.name;
            for (size_t i = 0; i < *count; i++) {
                if (strcmp((*seen)[i], name) == 0) {
                    VSS_Token dummy = {VSS_TOKEN_IDENTIFIER, name, strlen(name), pat->line, pat->column, -1};
                    error_at(parser, &dummy, "Duplicate variable binding in pattern.");
                    return false;
                }
            }
            *seen = realloc(*seen, sizeof(char *) * (*count + 1));
            (*seen)[(*count)++] = safe_strdup(name);
            return true;
        }
        case VSS_PAT_TYPE: {
            const char *name = pat->as.type_pat.bind_name;
            if (!name) return true;
            for (size_t i = 0; i < *count; i++) {
                if (strcmp((*seen)[i], name) == 0) {
                    VSS_Token dummy = {VSS_TOKEN_IDENTIFIER, name, strlen(name), pat->line, pat->column, -1};
                    error_at(parser, &dummy, "Duplicate variable binding in pattern.");
                    return false;
                }
            }
            *seen = realloc(*seen, sizeof(char *) * (*count + 1));
            (*seen)[(*count)++] = safe_strdup(name);
            return true;
        }
        case VSS_PAT_LIST: {
            for (size_t i = 0; i < pat->as.list_pat.count; i++) {
                if (!collect_unique_check_dups(parser, pat->as.list_pat.elements[i], seen, count)) {
                    return false;
                }
            }
            if (pat->as.list_pat.has_gather && pat->as.list_pat.gather_name &&
                strcmp(pat->as.list_pat.gather_name, "_") != 0) {
                const char *gname = pat->as.list_pat.gather_name;
                for (size_t i = 0; i < *count; i++) {
                    if (strcmp((*seen)[i], gname) == 0) {
                        VSS_Token dummy = {VSS_TOKEN_IDENTIFIER, gname, strlen(gname), pat->line, pat->column, -1};
                        error_at(parser, &dummy, "Duplicate variable binding in pattern.");
                        return false;
                    }
                }
                *seen = realloc(*seen, sizeof(char *) * (*count + 1));
                (*seen)[(*count)++] = safe_strdup(gname);
            }
            return true;
        }
        case VSS_PAT_MAP: {
            for (size_t i = 0; i < pat->as.map_pat.count; i++) {
                if (!collect_unique_check_dups(parser, pat->as.map_pat.values[i], seen, count)) {
                    return false;
                }
            }
            return true;
        }
        case VSS_PAT_OR: {
            VSS_PatternBindings first = {0};
            if (pat->as.or_pat.count > 0) {
                vss_match_pattern_collect_bindings(pat->as.or_pat.alternatives[0], &first);
            }
            for (size_t i = 0; i < pat->as.or_pat.count; i++) {
                char **alt_seen = NULL;
                size_t alt_count = 0;
                bool ok = collect_unique_check_dups(parser, pat->as.or_pat.alternatives[i], &alt_seen, &alt_count);
                for (size_t k = 0; k < alt_count; k++) free(alt_seen[k]);
                free(alt_seen);
                if (!ok) {
                    vss_pattern_bindings_free(&first);
                    return false;
                }
                if (i > 0) {
                    VSS_PatternBindings alt_b = {0};
                    vss_match_pattern_collect_bindings(pat->as.or_pat.alternatives[i], &alt_b);
                    bool match_same = (alt_b.count == first.count);
                    if (match_same) {
                        for (size_t a = 0; a < first.count; a++) {
                            bool found = false;
                            for (size_t b = 0; b < alt_b.count; b++) {
                                if (strcmp(first.names[a], alt_b.names[b]) == 0) {
                                    found = true;
                                    break;
                                }
                            }
                            if (!found) { match_same = false; break; }
                        }
                    }
                    vss_pattern_bindings_free(&alt_b);
                    if (!match_same) {
                        VSS_Token dummy = {VSS_TOKEN_CASE, "case", 4, pat->line, pat->column, -1};
                        error_at(parser, &dummy, "All alternatives in an OR pattern must bind the same variables.");
                        vss_pattern_bindings_free(&first);
                        return false;
                    }
                }
            }
            for (size_t i = 0; i < first.count; i++) {
                for (size_t j = 0; j < *count; j++) {
                    if (strcmp((*seen)[j], first.names[i]) == 0) {
                        VSS_Token dummy = {VSS_TOKEN_IDENTIFIER, first.names[i], strlen(first.names[i]), pat->line, pat->column, -1};
                        error_at(parser, &dummy, "Duplicate variable binding in pattern.");
                        vss_pattern_bindings_free(&first);
                        return false;
                    }
                }
                *seen = realloc(*seen, sizeof(char *) * (*count + 1));
                (*seen)[(*count)++] = safe_strdup(first.names[i]);
            }
            vss_pattern_bindings_free(&first);
            return true;
        }
    }
    return true;
}

static void validate_pattern_bindings(VSS_Parser *parser, const VSS_MatchPattern *pat) {
    char **seen = NULL;
    size_t count = 0;
    collect_unique_check_dups(parser, pat, &seen, &count);
    for (size_t i = 0; i < count; i++) free(seen[i]);
    free(seen);
}

static char *consume_pattern_type_name(VSS_Parser *parser) {
    if (match(parser, VSS_TOKEN_IDENTIFIER) ||
        match(parser, VSS_TOKEN_MAP) ||
        match(parser, VSS_TOKEN_EMPTY) ||
        match(parser, VSS_TOKEN_TASK) ||
        match(parser, VSS_TOKEN_OBJECT) ||
        match(parser, VSS_TOKEN_CHOICES)) {
        return parse_string_value(parser->previous.start, parser->previous.length);
    }
    error_at(parser, &parser->current, "Expected type name after ':' in pattern.");
    return safe_strdup("any");
}

static VSS_MatchPattern *parse_single_pattern(VSS_Parser *parser) {
    if (match(parser, VSS_TOKEN_COLON)) {
        VSS_Token op = parser->previous;
        char *tname = consume_pattern_type_name(parser);
        VSS_MatchPattern *p = vss_match_pattern_new_type(NULL, tname, op.line, op.column);
        free(tname);
        return p;
    }

    if (match(parser, VSS_TOKEN_LEFT_BRACKET)) {
        VSS_Token op = parser->previous;
        VSS_MatchPattern **elements = NULL;
        size_t count = 0;
        bool has_gather = false;
        size_t gather_index = 0;
        char *gather_name = NULL;

        while (match(parser, VSS_TOKEN_NEWLINE));

        while (!check(parser, VSS_TOKEN_RIGHT_BRACKET) && !check(parser, VSS_TOKEN_EOF)) {
            if (match(parser, VSS_TOKEN_GATHER)) {
                if (has_gather) {
                    error_at(parser, &parser->previous, "Only one 'gather' rest pattern is allowed per list pattern.");
                } else {
                    has_gather = true;
                    gather_index = count;
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected variable name or '_' after 'gather' in list pattern.");
                    gather_name = parse_string_value(parser->previous.start, parser->previous.length);
                }
            } else {
                VSS_MatchPattern *elem = parse_single_pattern(parser);
                if (elem) {
                    elements = realloc(elements, sizeof(VSS_MatchPattern *) * (count + 1));
                    elements[count++] = elem;
                }
            }
            while (match(parser, VSS_TOKEN_NEWLINE));
            if (!match(parser, VSS_TOKEN_COMMA)) break;
            while (match(parser, VSS_TOKEN_NEWLINE));
        }

        consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' at end of list pattern.");
        VSS_MatchPattern *p = vss_match_pattern_new_list(elements, count, has_gather, gather_index, gather_name, op.line, op.column);
        if (gather_name) free(gather_name);
        return p;
    }

    if (match(parser, VSS_TOKEN_MAP)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_LEFT_BRACKET, "Expected '[' after 'map' in pattern.");
        char **keys = NULL;
        VSS_MatchPattern **values = NULL;
        size_t count = 0;

        while (match(parser, VSS_TOKEN_NEWLINE));

        while (!check(parser, VSS_TOKEN_RIGHT_BRACKET) && !check(parser, VSS_TOKEN_EOF)) {
            consume(parser, VSS_TOKEN_STRING, "Expected string key in map pattern.");
            char *key = parse_string_value(parser->previous.start, parser->previous.length);
            consume(parser, VSS_TOKEN_COLON, "Expected ':' after key in map pattern.");
            VSS_MatchPattern *val_pat = parse_single_pattern(parser);
            keys = realloc(keys, sizeof(char *) * (count + 1));
            values = realloc(values, sizeof(VSS_MatchPattern *) * (count + 1));
            keys[count] = key;
            values[count] = val_pat;
            count++;
            while (match(parser, VSS_TOKEN_NEWLINE));
            if (!match(parser, VSS_TOKEN_COMMA)) break;
            while (match(parser, VSS_TOKEN_NEWLINE));
        }

        consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' at end of map pattern.");
        return vss_match_pattern_new_map(keys, values, count, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_LEFT_PAREN)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = parse_expression(parser);
        consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' after expression in pattern.");
        if (match(parser, VSS_TOKEN_THROUGH) || match(parser, VSS_TOKEN_TO)) {
            bool is_inc = (parser->previous.type == VSS_TOKEN_THROUGH);
            VSS_Expr *end_expr = parse_pattern_bound_expr(parser);
            return vss_match_pattern_new_range(expr, end_expr, is_inc, op.line, op.column);
        }
        return vss_match_pattern_new_expr(expr, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_MINUS)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_NUMBER, "Expected number after '-' in pattern.");
        double val = parse_number_literal(parser->previous.start, parser->previous.length);
        VSS_Expr *expr = tag_expr(vss_expr_new_number(-val, op.line, op.column),
                                  op.id, op.id, parser->previous.id);
        if (match(parser, VSS_TOKEN_THROUGH) || match(parser, VSS_TOKEN_TO)) {
            bool is_inc = (parser->previous.type == VSS_TOKEN_THROUGH);
            VSS_Expr *end_expr = parse_pattern_bound_expr(parser);
            return vss_match_pattern_new_range(expr, end_expr, is_inc, op.line, op.column);
        }
        return vss_match_pattern_new_expr(expr, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_NUMBER)) {
        VSS_Token op = parser->previous;
        double val = parse_number_literal(op.start, op.length);
        VSS_Expr *expr = tag_expr(vss_expr_new_number(val, op.line, op.column), op.id, op.id, op.id);
        if (match(parser, VSS_TOKEN_THROUGH) || match(parser, VSS_TOKEN_TO)) {
            bool is_inc = (parser->previous.type == VSS_TOKEN_THROUGH);
            VSS_Expr *end_expr = parse_pattern_bound_expr(parser);
            return vss_match_pattern_new_range(expr, end_expr, is_inc, op.line, op.column);
        }
        return vss_match_pattern_new_expr(expr, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_STRING)) {
        VSS_Token str_tok = parser->previous;
        char *s = parse_string_value(str_tok.start, str_tok.length);
        VSS_Expr *expr = NULL;
        if (strchr(s, '{')) {
            expr = parse_interpolated_string(parser, s, str_tok.line, str_tok.column);
            fill_missing_expr_tokens(expr, str_tok.id);
        } else {
            expr = vss_expr_new_string(s, str_tok.line, str_tok.column);
        }
        free(s);
        expr = tag_expr(expr, str_tok.id, str_tok.id, str_tok.id);
        if (match(parser, VSS_TOKEN_THROUGH) || match(parser, VSS_TOKEN_TO)) {
            bool is_inc = (parser->previous.type == VSS_TOKEN_THROUGH);
            VSS_Expr *end_expr = parse_pattern_bound_expr(parser);
            return vss_match_pattern_new_range(expr, end_expr, is_inc, str_tok.line, str_tok.column);
        }
        return vss_match_pattern_new_expr(expr, str_tok.line, str_tok.column);
    }

    if (match(parser, VSS_TOKEN_YES)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = tag_expr(vss_expr_new_bool(true, op.line, op.column), op.id, op.id, op.id);
        return vss_match_pattern_new_expr(expr, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_NO)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = tag_expr(vss_expr_new_bool(false, op.line, op.column), op.id, op.id, op.id);
        return vss_match_pattern_new_expr(expr, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_EMPTY)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = tag_expr(vss_expr_new_empty(op.line, op.column), op.id, op.id, op.id);
        return vss_match_pattern_new_expr(expr, op.line, op.column);
    }

    if (match(parser, VSS_TOKEN_IDENTIFIER)) {
        VSS_Token id_tok = parser->previous;
        if (id_tok.length == 1 && id_tok.start[0] == '_') {
            return vss_match_pattern_new_wildcard(id_tok.line, id_tok.column);
        }
        if (check(parser, VSS_TOKEN_DOT)) {
            VSS_Expr *chain = parse_pattern_dotted_chain(parser, id_tok);
            if (match(parser, VSS_TOKEN_THROUGH) || match(parser, VSS_TOKEN_TO)) {
                bool is_inc = (parser->previous.type == VSS_TOKEN_THROUGH);
                VSS_Expr *end_expr = parse_pattern_bound_expr(parser);
                return vss_match_pattern_new_range(chain, end_expr, is_inc, id_tok.line, id_tok.column);
            }
            return vss_match_pattern_new_expr(chain, id_tok.line, id_tok.column);
        }
        if (match(parser, VSS_TOKEN_COLON)) {
            char *bname = parse_string_value(id_tok.start, id_tok.length);
            char *tname = consume_pattern_type_name(parser);
            VSS_MatchPattern *p = vss_match_pattern_new_type(bname, tname, id_tok.line, id_tok.column);
            free(bname);
            free(tname);
            return p;
        }
        if (match(parser, VSS_TOKEN_THROUGH) || match(parser, VSS_TOKEN_TO)) {
            bool is_inc = (parser->previous.type == VSS_TOKEN_THROUGH);
            char *bname = parse_string_value(id_tok.start, id_tok.length);
            VSS_Expr *start_expr = tag_expr(vss_expr_new_name(bname, id_tok.line, id_tok.column),
                                            id_tok.id, id_tok.id, id_tok.id);
            free(bname);
            VSS_Expr *end_expr = parse_pattern_bound_expr(parser);
            return vss_match_pattern_new_range(start_expr, end_expr, is_inc, id_tok.line, id_tok.column);
        }
        char *bname = parse_string_value(id_tok.start, id_tok.length);
        VSS_MatchPattern *p = vss_match_pattern_new_bind(bname, id_tok.line, id_tok.column);
        free(bname);
        return p;
    }

    error_at(parser, &parser->current, "Expected pattern after 'case'.");
    return vss_match_pattern_new_wildcard(parser->current.line, parser->current.column);
}

static VSS_MatchPattern *parse_match_pattern(VSS_Parser *parser) {
    VSS_MatchPattern *first = parse_single_pattern(parser);
    if (!check(parser, VSS_TOKEN_COMMA)) {
        return first;
    }
    VSS_MatchPattern **alts = malloc(sizeof(VSS_MatchPattern *));
    size_t count = 1;
    alts[0] = first;
    while (match(parser, VSS_TOKEN_COMMA)) {
        while (match(parser, VSS_TOKEN_NEWLINE));
        VSS_MatchPattern *next = parse_single_pattern(parser);
        alts = realloc(alts, sizeof(VSS_MatchPattern *) * (count + 1));
        alts[count++] = next;
    }
    return vss_match_pattern_new_or(alts, count, first ? first->line : parser->previous.line, first ? first->column : parser->previous.column);
}

static VSS_Stmt *parse_statement_inner(VSS_Parser *parser) {
    // Variable definition: make
    if (match(parser, VSS_TOKEN_MAKE)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected variable name after 'make'.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        
        if (match(parser, VSS_TOKEN_COMMA)) {
            // Destructuring declaration: make x, y, ... becomes expr
            char **names = malloc(sizeof(char*) * 2);
            names[0] = name;
            size_t count = 1;
            do {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected variable name in destructuring declaration.");
                char *next_name = parse_string_value(parser->previous.start, parser->previous.length);
                names = realloc(names, sizeof(char*) * (count + 1));
                names[count++] = next_name;
            } while (match(parser, VSS_TOKEN_COMMA));
            
            consume_becomes_or_equal(parser, "Expected 'becomes' or '=' after variable names.");
            VSS_Expr *init = parse_expression(parser);
            return vss_stmt_new_unpack(names, count, init, true, op.line, op.column);
        }

        char *type_name = NULL;
        if (match(parser, VSS_TOKEN_COLON)) {
            type_name = parse_type_annotation(parser);
        }
        consume_becomes_or_equal(parser, "Expected 'becomes' or '=' after variable name.");
        VSS_Expr *init = parse_expression(parser);
        VSS_Stmt *stmt = vss_stmt_new_make(name, type_name, init, op.line, op.column);
        free(name);
        if (type_name) free(type_name);
        return stmt;
    }
    
    // Constant definition: keep
    if (match(parser, VSS_TOKEN_KEEP)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected constant name after 'keep'.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        char *type_name = NULL;
        if (match(parser, VSS_TOKEN_COLON)) {
            type_name = parse_type_annotation(parser);
        }
        consume_becomes_or_equal(parser, "Expected 'becomes' or '=' after constant name.");
        VSS_Expr *init = parse_expression(parser);
        VSS_Stmt *stmt = vss_stmt_new_keep(name, type_name, init, op.line, op.column);
        free(name);
        if (type_name) free(type_name);
        return stmt;
    }
    
    // Output: say
    if (match(parser, VSS_TOKEN_SAY)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = parse_expression(parser);
        return vss_stmt_new_say(expr, op.line, op.column);
    }
    
    // Return: send
    if (match(parser, VSS_TOKEN_SEND)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = parse_expression(parser);
        if (match(parser, VSS_TOKEN_COMMA)) {
            // Multiple return values: send a, b, ...
            VSS_Expr **items = malloc(sizeof(VSS_Expr*) * 2);
            items[0] = expr;
            size_t count = 1;
            do {
                VSS_Expr *next_item = parse_expression(parser);
                items = realloc(items, sizeof(VSS_Expr*) * (count + 1));
                items[count++] = next_item;
            } while (match(parser, VSS_TOKEN_COMMA));
            expr = vss_expr_new_list(items, count, op.line, op.column);
        }
        return vss_stmt_new_send(expr, op.line, op.column);
    }
    
    // Loop control: leave
    if (match(parser, VSS_TOKEN_LEAVE)) {
        return vss_stmt_new_leave(parser->previous.line, parser->previous.column);
    }
    
    // Loop control: skip
    if (match(parser, VSS_TOKEN_SKIP)) {
        return vss_stmt_new_skip(parser->previous.line, parser->previous.column);
    }
    
    // Import: grab
    if (match(parser, VSS_TOKEN_GRAB)) {
        VSS_Token op = parser->previous;
        char *name = NULL;
        if (match(parser, VSS_TOKEN_STRING)) {
            name = parse_string_value(parser->previous.start, parser->previous.length);
        } else {
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected module name or path string after 'grab'.");
            name = parse_string_value(parser->previous.start, parser->previous.length);
        }
        char *alias = NULL;
        if (check(parser, VSS_TOKEN_IDENTIFIER) &&
            parser->current.length == 2 &&
            strncmp(parser->current.start, "as", 2) == 0) {
            advance(parser); // consume contextual 'as'
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected alias identifier after 'as' in 'grab' statement.");
            alias = parse_string_value(parser->previous.start, parser->previous.length);
        }
        VSS_Stmt *stmt = vss_stmt_new_grab_aliased(name, alias, op.line, op.column);
        free(name);
        if (alias) free(alias);
        return stmt;
    }
    
    // File built-ins desugared into call statements
    if (match(parser, VSS_TOKEN_WRITE)) {
        VSS_Token op = parser->previous;
        VSS_Expr *content = parse_expression(parser);
        consume(parser, VSS_TOKEN_INTO, "Expected 'into' after content in 'write' statement.");
        VSS_Expr *path = parse_expression(parser);
        VSS_Expr **args = malloc(sizeof(VSS_Expr*) * 2);
        args[0] = content;
        args[1] = path;
        VSS_Expr *callee = tag_expr(vss_expr_new_name("__write", op.line, op.column), op.id, op.id, op.id);
        return vss_stmt_new_expr(tag_expr(vss_expr_new_call(callee, args, 2, op.line, op.column), op.id, op.id, parser->previous.id), op.line, op.column);
    }
    if (match(parser, VSS_TOKEN_ADD)) {
        VSS_Token op = parser->previous;
        VSS_Expr *content = parse_expression(parser);
        consume(parser, VSS_TOKEN_INTO, "Expected 'into' after content in 'add' statement.");
        VSS_Expr *path = parse_expression(parser);
        VSS_Expr **args = malloc(sizeof(VSS_Expr*) * 2);
        args[0] = content;
        args[1] = path;
        VSS_Expr *callee = tag_expr(vss_expr_new_name("__add", op.line, op.column), op.id, op.id, op.id);
        return vss_stmt_new_expr(tag_expr(vss_expr_new_call(callee, args, 2, op.line, op.column), op.id, op.id, parser->previous.id), op.line, op.column);
    }
    if (match(parser, VSS_TOKEN_ERASE)) {
        VSS_Token op = parser->previous;
        VSS_Expr *path = parse_expression(parser);
        VSS_Expr **args = malloc(sizeof(VSS_Expr*));
        args[0] = path;
        VSS_Expr *callee = tag_expr(vss_expr_new_name("__erase", op.line, op.column), op.id, op.id, op.id);
        return vss_stmt_new_expr(tag_expr(vss_expr_new_call(callee, args, 1, op.line, op.column), op.id, op.id, parser->previous.id), op.line, op.column);
    }
    
    // List collection update: put
    if (match(parser, VSS_TOKEN_PUT)) {
        VSS_Token op = parser->previous;
        VSS_Expr *val = parse_expression(parser);
        consume(parser, VSS_TOKEN_INTO, "Expected 'into' after value in 'put' statement.");
        VSS_Expr *list = parse_expression(parser);
        return vss_stmt_new_put(val, list, op.line, op.column);
    }
    
    // Map/List collection update: set
    if (match(parser, VSS_TOKEN_SET)) {
        VSS_Token op = parser->previous;
        VSS_Expr *target = parse_expression(parser);
        if (!target) return NULL;
        if (target->kind == VSS_EXPR_FIELD_ACCESS) {
            consume_becomes_or_equal(parser, "Expected 'becomes' or '=' after map field access in 'set' statement.");
            VSS_Expr *val = parse_expression(parser);
            VSS_Expr *map = target->as.field_access.map;
            VSS_Expr *field = target->as.field_access.field;
            target->as.field_access.map = NULL;
            target->as.field_access.field = NULL;
            vss_expr_free(target);
            return vss_stmt_new_set_field(map, field, val, op.line, op.column);
        } else if (target->kind == VSS_EXPR_ITEM_ACCESS) {
            consume_becomes_or_equal(parser, "Expected 'becomes' or '=' after item access in 'set' statement.");
            VSS_Expr *val = parse_expression(parser);
            VSS_Expr *list = target->as.item_access.list;
            VSS_Expr *index = target->as.item_access.index;
            target->as.item_access.list = NULL;
            target->as.item_access.index = NULL;
            vss_expr_free(target);
            return vss_stmt_new_set_item(list, index, val, op.line, op.column);
        } else {
            error_at(parser, &parser->previous, "Expected map field or list item access after 'set'.");
            vss_expr_free(target);
            return NULL;
        }
    }
    
    if (match(parser, VSS_TOKEN_HI)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_HTMVSS, "Expected 'htmvss' after 'hi'.");
        return vss_stmt_new_hi_htmvss(op.line, op.column);
    }
    
    if (match(parser, VSS_TOKEN_BYE)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_HTMVSS, "Expected 'htmvss' after 'bye'.");
        return vss_stmt_new_bye_htmvss(op.line, op.column);
    }
    
    // Conditional: when
    if (match(parser, VSS_TOKEN_WHEN)) {
        VSS_Token op = parser->previous;
        VSS_WhenBranch *branches = NULL;
        size_t count = 0;
        
        VSS_Expr *cond = parse_expression(parser);
        VSS_Block block = parse_block(parser);
        
        branches = realloc(branches, sizeof(VSS_WhenBranch) * (count + 1));
        branches[count].condition = cond;
        branches[count].block = block;
        count++;
        
        while (match(parser, VSS_TOKEN_ORWHEN)) {
            VSS_Expr *ocond = parse_expression(parser);
            VSS_Block oblock = parse_block(parser);
            branches = realloc(branches, sizeof(VSS_WhenBranch) * (count + 1));
            branches[count].condition = ocond;
            branches[count].block = oblock;
            count++;
        }
        
        VSS_Block otherwise_branch = {NULL, 0};
        if (match(parser, VSS_TOKEN_OTHERWISE)) {
            otherwise_branch = parse_block(parser);
        }
        
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'when' block.");
        return vss_stmt_new_when(branches, count, otherwise_branch, op.line, op.column);
    }
    
    // Loops: repeat
    if (match(parser, VSS_TOKEN_REPEAT)) {
        VSS_Token op = parser->previous;
        
        if (match(parser, VSS_TOKEN_EACH)) {
            // each loop
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected variable name after 'each'.");
            char *var_name = parse_string_value(parser->previous.start, parser->previous.length);
            char *val_var = NULL;
            if (match(parser, VSS_TOKEN_COMMA)) {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected second variable name after ',' in 'each' loop.");
                val_var = parse_string_value(parser->previous.start, parser->previous.length);
            }
            consume(parser, VSS_TOKEN_IN, "Expected 'in' after variable name in 'each' loop.");
            VSS_Expr *collection = parse_expression(parser);
            VSS_Block body = parse_block(parser);
            consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'repeat each' loop.");
            VSS_Stmt *stmt = vss_stmt_new_repeat_each(var_name, collection, body, op.line, op.column);
            if (stmt && val_var) {
                stmt->as.repeat_each.val_var = val_var;
            } else {
                free(val_var);
            }
            free(var_name);
            return stmt;
        } else {
            // Check if range loop or count loop
            // Since we need to look ahead without consuming (unless it's an identifier),
            // if current is IDENTIFIER and token after it is THROUGH:
            // But we don't have standard lookahead for two tokens. Wait!
            // We can just parse the next expression. If that expression is a name (VSS_EXPR_NAME) and the current token is VSS_TOKEN_THROUGH:
            // This is super clever! We parse the expression. If it is VSS_EXPR_NAME, and we match VSS_TOKEN_THROUGH, we know it's a range loop!
            // If it's anything else, it's a count loop!
            // Wait, does that work?
            // E.g., `repeat i through 1 to 5` -> first we parse `i` as expression. It returns `VSS_EXPR_NAME` for `i`.
            // Then we see `through`! We match `through`. This is perfect!
            // What if it is `repeat 5 times`? First we parse `5` as expression. It returns `VSS_EXPR_NUMBER` for `5`.
            // The next token is `times`. We do NOT match `through`. So we fall back to count loop!
            // This is absolutely brilliant and doesn't require looking ahead in the token stream at all!
            VSS_Expr *first_expr = parse_expression(parser);
            if (!first_expr) return NULL;
            if (first_expr->kind == VSS_EXPR_NAME && match(parser, VSS_TOKEN_THROUGH)) {
                char *var_name = safe_strdup(first_expr->as.name);
                vss_expr_free(first_expr);
                
                VSS_Expr *start = parse_expression(parser);
                consume(parser, VSS_TOKEN_TO, "Expected 'to' in range loop.");
                VSS_Expr *end = parse_expression(parser);
                VSS_Block body = parse_block(parser);
                consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end range loop.");
                VSS_Stmt *stmt = vss_stmt_new_repeat_range(var_name, start, end, body, op.line, op.column);
                free(var_name);
                return stmt;
            } else {
                consume(parser, VSS_TOKEN_TIMES, "Expected 'times' after count expression in repeat loop.");
                VSS_Block body = parse_block(parser);
                consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end repeat loop.");
                return vss_stmt_new_repeat_count(first_expr, body, op.line, op.column);
            }
        }
    }
    
    // Loops: during
    if (match(parser, VSS_TOKEN_DURING)) {
        VSS_Token op = parser->previous;
        VSS_Expr *cond = parse_expression(parser);
        VSS_Block body = parse_block(parser);
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'during' loop.");
        return vss_stmt_new_during(cond, body, op.line, op.column);
    }
    
    // Task Definition: task, async task, coroutine task, durable task
    bool is_coroutine = false;
    bool is_async = false;
    bool is_durable = false;
    VSS_Token op;
    bool matched_task = false;
    
    if (match(parser, VSS_TOKEN_COROUTINE)) {
        op = parser->previous;
        consume(parser, VSS_TOKEN_TASK, "Expected 'task' after 'coroutine'.");
        is_coroutine = true;
        matched_task = true;
    } else if (match(parser, VSS_TOKEN_ASYNC)) {
        op = parser->previous;
        consume(parser, VSS_TOKEN_TASK, "Expected 'task' after 'async'.");
        is_async = true;
        matched_task = true;
    } else if (check_ident_text(parser, "durable") && peek_next_token(parser).type == VSS_TOKEN_TASK) {
        advance(parser);
        op = parser->previous;
        consume(parser, VSS_TOKEN_TASK, "Expected 'task' after 'durable'.");
        is_durable = true;
        matched_task = true;
    } else if (match(parser, VSS_TOKEN_TASK)) {
        op = parser->previous;
        matched_task = true;
    }
    
    if (matched_task) {
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected task name.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        
        char **lifetime_params = NULL;
        size_t lifetime_param_count = 0;
        if (match(parser, VSS_TOKEN_LEFT_BRACKET)) {
            consume(parser, VSS_TOKEN_LIFETIME, "Expected lifetime parameter (e.g. 'a) in task signature.");
            char *lt = parse_string_value(parser->previous.start, parser->previous.length);
            lifetime_params = realloc(lifetime_params, sizeof(char*) * (lifetime_param_count + 1));
            lifetime_params[lifetime_param_count++] = lt;
            while (match(parser, VSS_TOKEN_COMMA)) {
                consume(parser, VSS_TOKEN_LIFETIME, "Expected lifetime parameter (e.g. 'a).");
                lt = parse_string_value(parser->previous.start, parser->previous.length);
                lifetime_params = realloc(lifetime_params, sizeof(char*) * (lifetime_param_count + 1));
                lifetime_params[lifetime_param_count++] = lt;
            }
            consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' after task lifetime parameters.");
        }

        char **params = NULL;
        char **param_types = NULL;
        char *return_type = NULL;
        char **where_lhs = NULL;
        char **where_rhs = NULL;
        size_t where_count = 0;
        VSS_Expr **defaults = NULL;
        size_t count = 0;
        size_t min_param_count = 0;
        bool has_gather = false;

        if (match(parser, VSS_TOKEN_NEEDS) || match(parser, VSS_TOKEN_LEFT_PAREN)) {
            bool paren_params = (parser->previous.type == VSS_TOKEN_LEFT_PAREN);
            while (check(parser, VSS_TOKEN_IDENTIFIER) || check(parser, VSS_TOKEN_GATHER) || check(parser, VSS_TOKEN_MINE)) {
                bool is_gather = false;
                if (match(parser, VSS_TOKEN_GATHER)) {
                    is_gather = true;
                    has_gather = true;
                }

                if (!match(parser, VSS_TOKEN_MINE)) {
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected parameter name.");
                }
                char *p = parse_string_value(parser->previous.start, parser->previous.length);
                params = realloc(params, sizeof(char*) * (count + 1));
                param_types = realloc(param_types, sizeof(char*) * (count + 1));
                defaults = realloc(defaults, sizeof(VSS_Expr*) * (count + 1));
                params[count] = p;
                param_types[count] = NULL;
                defaults[count] = NULL;
                
                if (match(parser, VSS_TOKEN_COLON)) {
                    param_types[count] = parse_type_annotation(parser);
                }

                if (!is_gather && match_becomes_or_equal(parser)) {
                    defaults[count] = parse_expression(parser);
                } else if (!is_gather) {
                    min_param_count++;
                }
                count++;

                if (is_gather) {
                    match(parser, VSS_TOKEN_COMMA);
                    break;
                }
                if (!match(parser, VSS_TOKEN_COMMA)) break;
            }
            if (paren_params) {
                consume(parser, VSS_TOKEN_RIGHT_PAREN, "Expected ')' after parameter list.");
            }
        }
        
        if (match(parser, VSS_TOKEN_ARROW)) {
            return_type = parse_type_annotation(parser);
        } else if (check_ident_text(parser, "sends")) {
            advance(parser);
            return_type = parse_type_annotation(parser);
        }

        if (check_ident_text(parser, "where")) {
            advance(parser);
            for (;;) {
                consume(parser, VSS_TOKEN_LIFETIME, "Expected lifetime parameter in 'where' clause.");
                char *lhs = parse_string_value(parser->previous.start, parser->previous.length);
                consume(parser, VSS_TOKEN_COLON, "Expected ':' in outlives constraint (e.g. 'b: 'a).");
                consume(parser, VSS_TOKEN_LIFETIME, "Expected target lifetime after ':'.");
                char *rhs = parse_string_value(parser->previous.start, parser->previous.length);
                where_lhs = realloc(where_lhs, sizeof(char*) * (where_count + 1));
                where_rhs = realloc(where_rhs, sizeof(char*) * (where_count + 1));
                where_lhs[where_count] = lhs;
                where_rhs[where_count] = rhs;
                where_count++;
                if (!match(parser, VSS_TOKEN_COMMA)) break;
            }
        }
        
        VSS_Block body = parse_block(parser);
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end task definition.");
        VSS_Stmt *stmt = vss_stmt_new_task(name, params, defaults, count, min_param_count, has_gather, body, op.line, op.column);
        stmt->as.task.param_types = param_types;
        stmt->as.task.return_type = return_type;
        stmt->as.task.lifetime_params = lifetime_params;
        stmt->as.task.lifetime_param_count = lifetime_param_count;
        stmt->as.task.where_lhs = where_lhs;
        stmt->as.task.where_rhs = where_rhs;
        stmt->as.task.where_count = where_count;
        stmt->as.task.is_coroutine = is_coroutine;
        stmt->as.task.is_async = is_async;
        stmt->as.task.is_durable = is_durable;
        free(name);
        return stmt;
    }

    // Durable execution: emit <key>, <value>
    if (check_ident_text(parser, "emit")) {
        VSS_Token nxt = peek_next_token(parser);
        if (nxt.type != VSS_TOKEN_BECOMES && nxt.type != VSS_TOKEN_EQUAL && nxt.type != VSS_TOKEN_LEFT_PAREN) {
            advance(parser);
            VSS_Token op = parser->previous;
            VSS_Expr *key_expr = parse_expression(parser);
            consume(parser, VSS_TOKEN_COMMA, "Expected ',' between key and value in 'emit'.");
            VSS_Expr *val_expr = parse_expression(parser);
            return vss_stmt_new_emit(key_expr, val_expr, op.line, op.column);
        }
    }

    // Durable execution: step "<name>" [-> <out_var>] ... finish
    if (check_ident_text(parser, "step") && peek_next_token(parser).type == VSS_TOKEN_STRING) {
        advance(parser);
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_STRING, "Expected string step name after 'step'.");
        char *sname = parse_string_value(parser->previous.start + 1, parser->previous.length - 2);
        char *out_var = NULL;
        if (match(parser, VSS_TOKEN_ARROW)) {
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected output variable name after '->' in 'step'.");
            out_var = parse_string_value(parser->previous.start, parser->previous.length);
        }
        VSS_Block body = parse_block(parser);
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'step' block.");
        VSS_Stmt *st = vss_stmt_new_step(sname, out_var, body, op.line, op.column);
        free(sname);
        free(out_var);
        return st;
    }

    // Durable execution: retry <N> times [delay <ms>] ... finish
    if (check_ident_text(parser, "retry") &&
        peek_next_token(parser).type != VSS_TOKEN_BECOMES &&
        peek_next_token(parser).type != VSS_TOKEN_EQUAL &&
        peek_next_token(parser).type != VSS_TOKEN_LEFT_PAREN) {
        advance(parser);
        VSS_Token op = parser->previous;
        VSS_Expr *max_expr = parse_expression(parser);
        consume(parser, VSS_TOKEN_TIMES, "Expected 'times' after retry count.");
        VSS_Expr *delay_expr = NULL;
        if (check_ident_text(parser, "delay")) {
            advance(parser);
            delay_expr = parse_expression(parser);
        }
        VSS_Block body = parse_block(parser);
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'retry' block.");
        return vss_stmt_new_retry(max_expr, delay_expr, body, op.line, op.column);
    }

    // Durable execution: checkpoint every <interval> items
    if (check_ident_text(parser, "checkpoint")) {
        VSS_Token nxt = peek_next_token(parser);
        if (nxt.type == VSS_TOKEN_IDENTIFIER && nxt.length == 5 && strncmp(nxt.start, "every", 5) == 0) {
            advance(parser);
            VSS_Token op = parser->previous;
            advance(parser);
            VSS_Expr *interval_expr = parse_expression(parser);
            if (check_ident_text(parser, "items") || check_ident_text(parser, "item")) {
                advance(parser);
            }
            return vss_stmt_new_checkpoint(interval_expr, op.line, op.column);
        }
    }
    
    // Error Handling: raise
    if (match(parser, VSS_TOKEN_RAISE)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = parse_expression(parser);
        return vss_stmt_new_raise(expr, op.line, op.column);
    }

    // Error Handling: attempt
    if (match(parser, VSS_TOKEN_ATTEMPT)) {
        VSS_Token op = parser->previous;
        VSS_Block try_body = parse_block(parser);

        VSS_RescueClause *rescues = NULL;
        size_t rescue_count = 0;
        while (match(parser, VSS_TOKEN_RESCUE)) {
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected error type or variable name after 'rescue'.");
            char *first_id = parse_string_value(parser->previous.start, parser->previous.length);
            char *error_type = NULL;
            char *prob_var = NULL;
            if (check(parser, VSS_TOKEN_IDENTIFIER) &&
                parser->current.length == 2 &&
                strncmp(parser->current.start, "as", 2) == 0) {
                advance(parser); // consume 'as'
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected variable name after 'as'.");
                error_type = first_id;
                prob_var = parse_string_value(parser->previous.start, parser->previous.length);
            } else {
                prob_var = first_id;
            }
            VSS_Block rescue_body = parse_block(parser);
            VSS_RescueClause *next = realloc(rescues, sizeof(VSS_RescueClause) * (rescue_count + 1));
            if (next) {
                rescues = next;
                rescues[rescue_count].error_type = error_type;
                rescues[rescue_count].problem_var = prob_var;
                rescues[rescue_count].body = rescue_body;
                rescue_count++;
            } else {
                free(error_type);
                free(prob_var);
                vss_block_free(rescue_body);
            }
        }

        VSS_Block always_body = {NULL, 0};
        bool has_always = false;
        if (match(parser, VSS_TOKEN_ALWAYS) || match(parser, VSS_TOKEN_FINALLY)) {
            has_always = true;
            always_body = parse_block(parser);
        }
        if (rescue_count == 0 && !has_always) {
            error_at(parser, &parser->current, "Expected 'rescue' or 'always' after 'attempt' block.");
        }
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'attempt' block.");
        return vss_stmt_new_attempt_clauses(try_body, rescues, rescue_count, always_body, op.line, op.column);
    }
    
    // Choose: choose
    if (match(parser, VSS_TOKEN_CHOOSE)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = parse_expression(parser);
        
        while (match(parser, VSS_TOKEN_NEWLINE));
        
        VSS_ChooseCase *cases = NULL;
        size_t count = 0;
        
        while (match(parser, VSS_TOKEN_CASE)) {
            VSS_Expr *case_expr = parse_expression(parser);
            VSS_Block case_block;
            
            if (match(parser, VSS_TOKEN_ARROW)) {
                if (check(parser, VSS_TOKEN_NEWLINE)) {
                    case_block = parse_block(parser);
                } else {
                    VSS_Stmt *stmt = parse_statement(parser);
                    VSS_Stmt **stmts = malloc(sizeof(VSS_Stmt*));
                    stmts[0] = stmt;
                    case_block.statements = stmts;
                    case_block.count = 1;
                }
            } else {
                case_block = parse_block(parser);
            }
            
            cases = realloc(cases, sizeof(VSS_ChooseCase) * (count + 1));
            cases[count].expr = case_expr;
            cases[count].block = case_block;
            count++;
            while (match(parser, VSS_TOKEN_NEWLINE));
        }
        
        VSS_Block otherwise_branch = {NULL, 0};
        if (match(parser, VSS_TOKEN_OTHERWISE) || match(parser, VSS_TOKEN_ARROW)) {
            // Note: in case they write otherwise -> ...
            otherwise_branch = parse_block(parser);
        }
        
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end block.");
        return vss_stmt_new_choose(expr, cases, count, otherwise_branch, op.line, op.column);
    }

    // Structural Pattern Matching: match
    if (match(parser, VSS_TOKEN_MATCH)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = parse_expression(parser);

        while (match(parser, VSS_TOKEN_NEWLINE));

        VSS_MatchArm *arms = NULL;
        size_t arm_count = 0;

        while (match(parser, VSS_TOKEN_CASE)) {
            VSS_MatchPattern *pattern = parse_match_pattern(parser);
            validate_pattern_bindings(parser, pattern);

            VSS_Expr *guard = NULL;
            if (match(parser, VSS_TOKEN_WHEN)) {
                guard = parse_expression(parser);
            }

            VSS_Block case_block;
            if (match(parser, VSS_TOKEN_ARROW)) {
                if (check(parser, VSS_TOKEN_NEWLINE)) {
                    case_block = parse_block(parser);
                } else {
                    VSS_Stmt *stmt = parse_statement(parser);
                    VSS_Stmt **stmts = malloc(sizeof(VSS_Stmt *));
                    stmts[0] = stmt;
                    case_block.statements = stmts;
                    case_block.count = 1;
                }
            } else {
                case_block = parse_block(parser);
            }

            arms = realloc(arms, sizeof(VSS_MatchArm) * (arm_count + 1));
            arms[arm_count].pattern = pattern;
            arms[arm_count].guard = guard;
            arms[arm_count].block = case_block;
            arm_count++;
            while (match(parser, VSS_TOKEN_NEWLINE));
        }

        VSS_Block otherwise_branch = {NULL, 0};
        if (match(parser, VSS_TOKEN_OTHERWISE)) {
            if (match(parser, VSS_TOKEN_ARROW) && !check(parser, VSS_TOKEN_NEWLINE)) {
                VSS_Stmt *stmt = parse_statement(parser);
                VSS_Stmt **stmts = malloc(sizeof(VSS_Stmt *));
                stmts[0] = stmt;
                otherwise_branch.statements = stmts;
                otherwise_branch.count = 1;
            } else {
                otherwise_branch = parse_block(parser);
            }
            while (match(parser, VSS_TOKEN_NEWLINE));
        }

        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end 'match' block.");
        return vss_stmt_new_match(expr, arms, arm_count, otherwise_branch, op.line, op.column);
    }
    
    // Yield: yield
    if (match(parser, VSS_TOKEN_YIELD)) {
        VSS_Token op = parser->previous;
        VSS_Expr *expr = NULL;
        if (!check(parser, VSS_TOKEN_NEWLINE) && !check(parser, VSS_TOKEN_FINISH) && !check(parser, VSS_TOKEN_EOF)) {
            expr = parse_expression(parser);
        }
        return vss_stmt_new_yield(expr, op.line, op.column);
    }
    
    // Field: field
    if (match(parser, VSS_TOKEN_FIELD)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected field name after 'field'.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        char *type_name = NULL;
        if (match(parser, VSS_TOKEN_COLON)) {
            type_name = parse_type_annotation(parser);
        }
        VSS_Expr *default_val = NULL;
        if (match(parser, VSS_TOKEN_BECOMES) || match(parser, VSS_TOKEN_EQUAL)) {
            default_val = parse_expression(parser);
        }
        VSS_Stmt *stmt = vss_stmt_new_field(name, type_name, default_val, op.line, op.column);
        free(name);
        if (type_name) free(type_name);
        return stmt;
    }
    
    // Shape: shape
    if (match(parser, VSS_TOKEN_SHAPE)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected shape name after 'shape'.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);

        char **lifetime_params = NULL;
        size_t lifetime_param_count = 0;
        if (match(parser, VSS_TOKEN_LEFT_BRACKET)) {
            consume(parser, VSS_TOKEN_LIFETIME, "Expected lifetime parameter (e.g. 'a) in shape declaration.");
            char *lt = parse_string_value(parser->previous.start, parser->previous.length);
            lifetime_params = realloc(lifetime_params, sizeof(char*) * (lifetime_param_count + 1));
            lifetime_params[lifetime_param_count++] = lt;
            while (match(parser, VSS_TOKEN_COMMA)) {
                consume(parser, VSS_TOKEN_LIFETIME, "Expected lifetime parameter (e.g. 'a).");
                lt = parse_string_value(parser->previous.start, parser->previous.length);
                lifetime_params = realloc(lifetime_params, sizeof(char*) * (lifetime_param_count + 1));
                lifetime_params[lifetime_param_count++] = lt;
            }
            consume(parser, VSS_TOKEN_RIGHT_BRACKET, "Expected ']' after shape lifetime parameters.");
        }

        while (match(parser, VSS_TOKEN_NEWLINE));
        
        VSS_Stmt **members = NULL;
        size_t member_count = 0;
        
        while (!check(parser, VSS_TOKEN_FINISH) && !check(parser, VSS_TOKEN_EOF)) {
            VSS_Stmt *m = parse_statement(parser);
            if (m) {
                members = realloc(members, sizeof(VSS_Stmt*) * (member_count + 1));
                members[member_count++] = m;
            }
            while (match(parser, VSS_TOKEN_NEWLINE));
        }
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end shape declaration.");
        VSS_Stmt *stmt = vss_stmt_new_shape(name, members, member_count, op.line, op.column);
        stmt->as.shape_decl.lifetime_params = lifetime_params;
        stmt->as.shape_decl.lifetime_param_count = lifetime_param_count;
        free(name);
        return stmt;
    }
    
    // Choices: choices
    if (match(parser, VSS_TOKEN_CHOICES)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected enum name after 'choices'.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        
        while (match(parser, VSS_TOKEN_NEWLINE));
        
        char **members = NULL;
        size_t count = 0;
        
        while (!check(parser, VSS_TOKEN_FINISH) && !check(parser, VSS_TOKEN_EOF)) {
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected enum member name.");
            char *member = parse_string_value(parser->previous.start, parser->previous.length);
            members = realloc(members, sizeof(char*) * (count + 1));
            members[count++] = member;
            
            while (match(parser, VSS_TOKEN_NEWLINE));
        }
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end enum declaration.");
        return vss_stmt_new_choices(name, members, count, op.line, op.column);
    }

    // Interface/Blueprint: interface / blueprint
    if (match(parser, VSS_TOKEN_INTERFACE) || match(parser, VSS_TOKEN_BLUEPRINT)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected interface/blueprint name.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        while (match(parser, VSS_TOKEN_NEWLINE));
        VSS_Stmt **task_decls = NULL;
        size_t count = 0;
        while (match(parser, VSS_TOKEN_TASK)) {
            VSS_Token task_op = parser->previous;
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected task name in interface.");
            char *task_name = parse_string_value(parser->previous.start, parser->previous.length);
            char **params = NULL;
            size_t param_count = 0;
            if (match(parser, VSS_TOKEN_NEEDS)) {
                while (check(parser, VSS_TOKEN_IDENTIFIER)) {
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected parameter name.");
                    char *p = parse_string_value(parser->previous.start, parser->previous.length);
                    params = realloc(params, sizeof(char*) * (param_count + 1));
                    params[param_count++] = p;
                    
                    if (match(parser, VSS_TOKEN_COLON)) {
                        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected type name after ':'.");
                    }
                    match(parser, VSS_TOKEN_COMMA);
                }
            }
            // Also parse optional arrow / return type: e.g. '-> number'
            if (match(parser, VSS_TOKEN_ARROW)) {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected return type name after '->'.");
            }
            VSS_Block empty_body = {NULL, 0};
            VSS_Stmt *task_decl = vss_stmt_new_task(task_name, params, NULL, param_count, param_count, false, empty_body, task_op.line, task_op.column);
            if (task_decl) {
                task_decl->token_id = task_op.id;
                task_decl->token_start_id = task_op.id;
                task_decl->token_end_id = parser->previous.id;
            }
            free(task_name);
            task_decls = realloc(task_decls, sizeof(VSS_Stmt*) * (count + 1));
            task_decls[count++] = task_decl;
            while (match(parser, VSS_TOKEN_NEWLINE));
        }
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end interface declaration.");
        return vss_stmt_new_interface(name, task_decls, count, op.line, op.column);
    }

    if (check(parser, VSS_TOKEN_IDENTIFIER)) {
        VSS_Token next;
        if (parser->tokens != NULL) {
            size_t idx = parser->token_pos;
            next = (idx < parser->token_count) ? parser->tokens[idx++] : parser->tokens[parser->token_count - 1];
            while (next.type == VSS_TOKEN_NEWLINE && idx < parser->token_count) {
                next = parser->tokens[idx++];
            }
        } else {
            VSS_Lexer temp = *parser->lexer;
            next = vss_lexer_next(&temp);
            while (next.type == VSS_TOKEN_NEWLINE) {
                next = vss_lexer_next(&temp);
            }
        }
        if (next.type == VSS_TOKEN_TASK) {
            advance(parser);
            char *name = parse_string_value(parser->previous.start, parser->previous.length);
            while (match(parser, VSS_TOKEN_NEWLINE));
            VSS_Stmt **task_decls = NULL;
            size_t count = 0;
            while (match(parser, VSS_TOKEN_TASK)) {
                VSS_Token task_op = parser->previous;
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected task name in interface.");
                char *task_name = parse_string_value(parser->previous.start, parser->previous.length);
                char **params = NULL;
                size_t param_count = 0;
                if (match(parser, VSS_TOKEN_NEEDS)) {
                    while (check(parser, VSS_TOKEN_IDENTIFIER)) {
                        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected parameter name.");
                        char *p = parse_string_value(parser->previous.start, parser->previous.length);
                        params = realloc(params, sizeof(char*) * (param_count + 1));
                        params[param_count++] = p;
                        
                        if (match(parser, VSS_TOKEN_COLON)) {
                            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected type name after ':'.");
                        }
                        match(parser, VSS_TOKEN_COMMA);
                    }
                }
                if (match(parser, VSS_TOKEN_ARROW)) {
                    consume(parser, VSS_TOKEN_IDENTIFIER, "Expected return type name after '->'.");
                }
                VSS_Block empty_body = {NULL, 0};
                VSS_Stmt *task_decl = vss_stmt_new_task(task_name, params, NULL, param_count, param_count, false, empty_body, task_op.line, task_op.column);
                if (task_decl) {
                    task_decl->token_id = task_op.id;
                    task_decl->token_start_id = task_op.id;
                    task_decl->token_end_id = parser->previous.id;
                }
                free(task_name);
                task_decls = realloc(task_decls, sizeof(VSS_Stmt*) * (count + 1));
                task_decls[count++] = task_decl;
                while (match(parser, VSS_TOKEN_NEWLINE));
            }
            consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end interface declaration.");
            return vss_stmt_new_interface(name, task_decls, count, parser->previous.line, parser->previous.column);
        }
    }

    // Object: object
    if (match(parser, VSS_TOKEN_OBJECT)) {
        VSS_Token op = parser->previous;
        consume(parser, VSS_TOKEN_IDENTIFIER, "Expected object name.");
        char *name = parse_string_value(parser->previous.start, parser->previous.length);
        
        char *parent_name = NULL;
        if (match(parser, VSS_TOKEN_EXTENDS)) {
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected parent object name after 'extends'.");
            parent_name = parse_string_value(parser->previous.start, parser->previous.length);
        }
        
        char **interfaces = NULL;
        size_t interface_count = 0;
        if (match(parser, VSS_TOKEN_IMPLEMENTS)) {
            do {
                consume(parser, VSS_TOKEN_IDENTIFIER, "Expected interface name after 'implements'.");
                char *iface = parse_string_value(parser->previous.start, parser->previous.length);
                interfaces = realloc(interfaces, sizeof(char*) * (interface_count + 1));
                interfaces[interface_count++] = iface;
            } while (match(parser, VSS_TOKEN_COMMA));
        }
        
        while (match(parser, VSS_TOKEN_NEWLINE));
        
        VSS_Stmt **members = NULL;
        size_t member_count = 0;
        
        while (!check(parser, VSS_TOKEN_FINISH) && !check(parser, VSS_TOKEN_EOF)) {
            VSS_Stmt *m = parse_statement(parser);
            if (m) {
                members = realloc(members, sizeof(VSS_Stmt*) * (member_count + 1));
                members[member_count++] = m;
            }
            while (match(parser, VSS_TOKEN_NEWLINE));
        }
        consume(parser, VSS_TOKEN_FINISH, "Expected 'finish' to end object declaration.");
        VSS_Stmt *obj_stmt = vss_stmt_new_object(name, parent_name, interfaces, interface_count, members, member_count, op.line, op.column);
        free(name);
        free(parent_name);
        return obj_stmt;
    }

    // Assignment or Expression Statement
    VSS_Expr *expr = parse_expression(parser);
    if (!expr) return NULL;
    if (expr->kind == VSS_EXPR_NAME && match(parser, VSS_TOKEN_COMMA)) {
        // Destructuring assignment: x, y, ... becomes expr
        char **names = malloc(sizeof(char*) * 2);
        names[0] = safe_strdup(expr->as.name);
        size_t count = 1;
        int line = expr->line;
        int col = expr->column;
        vss_expr_free(expr);
        do {
            consume(parser, VSS_TOKEN_IDENTIFIER, "Expected variable name in destructuring assignment.");
            char *next_name = parse_string_value(parser->previous.start, parser->previous.length);
            names = realloc(names, sizeof(char*) * (count + 1));
            names[count++] = next_name;
        } while (match(parser, VSS_TOKEN_COMMA));
        
        consume_becomes_or_equal(parser, "Expected 'becomes' or '=' after variable names.");
        VSS_Expr *val = parse_expression(parser);
        return vss_stmt_new_unpack(names, count, val, false, line, col);
    }
    if (match_becomes_or_equal(parser)) {
        VSS_Expr *val = parse_expression(parser);
        if (expr->kind == VSS_EXPR_NAME) {
            char *name = safe_strdup(expr->as.name);
            int line = expr->line;
            int col = expr->column;
            vss_expr_free(expr);
            VSS_Stmt *assign_stmt = vss_stmt_new_assign(name, val, line, col);
            free(name);
            return assign_stmt;
        } else if (expr->kind == VSS_EXPR_FIELD_ACCESS) {
            VSS_Expr *map = expr->as.field_access.map;
            VSS_Expr *field = expr->as.field_access.field;
            int line = expr->line;
            int col = expr->column;
            expr->as.field_access.map = NULL;
            expr->as.field_access.field = NULL;
            vss_expr_free(expr);
            return vss_stmt_new_set_field(map, field, val, line, col);
        } else if (expr->kind == VSS_EXPR_ITEM_ACCESS) {
            VSS_Expr *list = expr->as.item_access.list;
            VSS_Expr *index = expr->as.item_access.index;
            int line = expr->line;
            int col = expr->column;
            expr->as.item_access.list = NULL;
            expr->as.item_access.index = NULL;
            vss_expr_free(expr);
            return vss_stmt_new_set_item(list, index, val, line, col);
        } else if (expr->kind == VSS_EXPR_DEREF) {
            VSS_Expr *target = expr->as.deref.target;
            int line = expr->line;
            int col = expr->column;
            expr->as.deref.target = NULL;
            vss_expr_free(expr);
            return vss_stmt_new_deref_assign(target, val, line, col);
        } else {
            error_at(parser, &parser->previous, "Invalid assignment target.");
            vss_expr_free(expr);
            vss_expr_free(val);
            return NULL;
        }
    }
    
    return vss_stmt_new_expr(expr, expr->line, expr->column);
}

void vss_parser_init(VSS_Parser *parser, VSS_Lexer *lexer) {
    parser->lexer = lexer;
    parser->tokens = NULL;
    parser->token_count = 0;
    parser->token_pos = 0;
    parser->had_error = false;
    parser->panic_mode = false;
    advance(parser); // Populate current token
}

void vss_parser_init_tokens(VSS_Parser *parser, const VSS_Token *tokens, size_t token_count) {
    parser->lexer = NULL;
    parser->tokens = tokens;
    parser->token_count = token_count;
    parser->token_pos = 0;
    parser->had_error = false;
    parser->panic_mode = false;
    advance(parser); // Populate first token with its stable pre-lexed ID
}

static void synchronize(VSS_Parser *parser) {
    parser->panic_mode = false;
    while (parser->current.type != VSS_TOKEN_EOF) {
        if (parser->previous.type == VSS_TOKEN_NEWLINE) return;
        switch (parser->current.type) {
            case VSS_TOKEN_SAY:
            case VSS_TOKEN_MAKE:
            case VSS_TOKEN_KEEP:
            case VSS_TOKEN_WHEN:
            case VSS_TOKEN_REPEAT:
            case VSS_TOKEN_DURING:
            case VSS_TOKEN_TASK:
            case VSS_TOKEN_CHOOSE:
            case VSS_TOKEN_ATTEMPT:
            case VSS_TOKEN_GRAB:
            case VSS_TOKEN_OBJECT:
            case VSS_TOKEN_CHOICES:
            case VSS_TOKEN_INTERFACE:
                return;
            default:
                break;
        }
        advance(parser);
    }
}

VSS_Block vss_parse_program(VSS_Parser *parser) {
    VSS_Stmt **statements = NULL;
    size_t count = 0;
    
    while (match(parser, VSS_TOKEN_NEWLINE));

    if (check_ident_text(parser, "profile")) {
        VSS_Token next = peek_next_token(parser);
        if (next.type == VSS_TOKEN_IDENTIFIER &&
            ((next.length == 7 && strncmp(next.start, "systems", 7) == 0) ||
             (next.length == 8 && strncmp(next.start, "standard", 8) == 0))) {
            advance(parser);
            advance(parser);
            while (match(parser, VSS_TOKEN_NEWLINE));
        }
    }
    
    while (!check(parser, VSS_TOKEN_EOF)) {
        if (vss_explorer_is_active() && vss_explorer_has_error()) break;
        VSS_Stmt *stmt = parse_statement(parser);
        if (stmt) {
            statements = realloc(statements, sizeof(VSS_Stmt*) * (count + 1));
            statements[count++] = stmt;
        } else {
            synchronize(parser);
        }
        
        if (check(parser, VSS_TOKEN_EOF)) break;
        if (vss_explorer_is_active() && vss_explorer_has_error()) break;
        
        // Statements must end with newlines
        if (!match(parser, VSS_TOKEN_NEWLINE)) {
            error_at(parser, &parser->current, "Expected newline after statement.");
            // Simple recovery: consume until newline or EOF
            while (!is_newline_or_eof(parser)) {
                advance(parser);
            }
            if (check(parser, VSS_TOKEN_NEWLINE)) advance(parser);
        }
        
        while (match(parser, VSS_TOKEN_NEWLINE));
        parser->panic_mode = false; // Reset panic mode at statement boundary
    }
    
    VSS_Block b;
    b.statements = statements;
    b.count = count;
    return b;
}
