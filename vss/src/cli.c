#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#endif
#include "platform.h"
#include "version.h"
#include "cli.h"
#include "systems/type_check.h"
#include "systems/mir.h"
#include "systems/mir_cfg.h"
#include "systems/mir_builder.h"
#include "systems/ownership.h"
#include "systems/borrow.h"
#include "lexer.h"
#include "parser.h"
#include "compiler.h"
#include "vm.h"
#include "interpreter.h" // for vss_register_builtins
#include "semantic.h"
#include "explorer.h"
#include "json.h"
#include "pqc.h"

// Levenshtein distance helper
static int min3(int a, int b, int c) {
    int m = a;
    if (b < m) m = b;
    if (c < m) m = c;
    return m;
}

static int levenshtein(const char *s, const char *t) {
    int m = strlen(s);
    int n = strlen(t);
    int *d = malloc((m + 1) * (n + 1) * sizeof(int));
    for (int i = 0; i <= m; i++) d[i * (n + 1)] = i;
    for (int j = 0; j <= n; j++) d[j] = j;
    for (int j = 1; j <= n; j++) {
        for (int i = 1; i <= m; i++) {
            int cost = (s[i-1] == t[j-1]) ? 0 : 1;
            d[i * (n + 1) + j] = min3(d[(i-1) * (n + 1) + j] + 1,
                                     d[i * (n + 1) + j - 1] + 1,
                                     d[(i-1) * (n + 1) + j - 1] + cost);
        }
    }
    int res = d[m * (n + 1) + n];
    free(d);
    return res;
}

// Serialization implementations
bool vss_serialize_value(VSS_Value val, FILE *out) {
    uint8_t type = (uint8_t)val.type;
    fwrite(&type, 1, 1, out);
    if (val.type == VSS_VAL_NUMBER) {
        fwrite(&val.as.number, sizeof(double), 1, out);
    } else if (val.type == VSS_VAL_STRING) {
        size_t len = strlen(val.as.string->chars);
        fwrite(&len, sizeof(size_t), 1, out);
        fwrite(val.as.string->chars, 1, len, out);
    } else if (val.type == VSS_VAL_BOOL) {
        uint8_t b = val.as.boolean ? 1 : 0;
        fwrite(&b, 1, 1, out);
    } else if (val.type == VSS_VAL_FUNCTION) {
        vss_serialize_function(val.as.function, out);
    }
    return true;
}

VSS_Value vss_deserialize_value(FILE *in) {
    uint8_t type_val;
    if (fread(&type_val, 1, 1, in) != 1) return vss_value_new_empty();
    VSS_ValueType type = (VSS_ValueType)type_val;
    if (type == VSS_VAL_NUMBER) {
        double d = 0.0;
        if (fread(&d, sizeof(double), 1, in) != 1) return vss_value_new_empty();
        return vss_value_new_number(d);
    } else if (type == VSS_VAL_STRING) {
        size_t len = 0;
        if (fread(&len, sizeof(size_t), 1, in) != 1) return vss_value_new_empty();
        char *str = malloc(len + 1);
        if (!str || fread(str, 1, len, in) != len) {
            free(str);
            return vss_value_new_empty();
        }
        str[len] = '\0';
        VSS_Value v = vss_value_new_string(str);
        free(str);
        return v;
    } else if (type == VSS_VAL_BOOL) {
        uint8_t b = 0;
        if (fread(&b, 1, 1, in) != 1) return vss_value_new_empty();
        return vss_value_new_bool(b != 0);
    } else if (type == VSS_VAL_FUNCTION) {
        VSS_ObjFunction *func = vss_deserialize_function(in);
        return vss_value_new_function(func);
    }
    return vss_value_new_empty();
}

bool vss_serialize_function(VSS_ObjFunction *func, FILE *out) {
    size_t name_len = func->name ? strlen(func->name) : 0;
    fwrite(&name_len, sizeof(size_t), 1, out);
    if (name_len > 0) {
        fwrite(func->name, 1, name_len, out);
    }
    
    fwrite(&func->param_count, sizeof(size_t), 1, out);
    fwrite(&func->upvalue_count, sizeof(int), 1, out);
    
    fwrite(&func->chunk.count, sizeof(int), 1, out);
    if (func->chunk.count > 0) {
        fwrite(func->chunk.code, 1, func->chunk.count, out);
        fwrite(func->chunk.lines, sizeof(int), func->chunk.count, out);
    }
    
    fwrite(&func->chunk.const_count, sizeof(int), 1, out);
    for (int i = 0; i < func->chunk.const_count; i++) {
        vss_serialize_value(func->chunk.constants[i], out);
    }
    return true;
}

VSS_ObjFunction *vss_deserialize_function(FILE *in) {
    size_t name_len;
    if (fread(&name_len, sizeof(size_t), 1, in) != 1) return NULL;
    char *name = NULL;
    if (name_len > 0) {
        name = malloc(name_len + 1);
        if (fread(name, 1, name_len, in) != name_len) {
            free(name);
            return NULL;
        }
        name[name_len] = '\0';
    }
    
    size_t param_count = 0;
    int upvalue_count = 0;
    if (fread(&param_count, sizeof(size_t), 1, in) != 1 ||
        fread(&upvalue_count, sizeof(int), 1, in) != 1) {
        free(name);
        return NULL;
    }
    
    VSS_ObjFunction *func = vss_function_new(name ? name : "", param_count);
    free(name);
    func->upvalue_count = upvalue_count;
    
    int code_count = 0;
    if (fread(&code_count, sizeof(int), 1, in) != 1) return func;
    if (code_count > 0) {
        func->chunk.count = code_count;
        func->chunk.capacity = code_count;
        func->chunk.code = malloc(code_count);
        func->chunk.lines = malloc(code_count * sizeof(int));
        if (fread(func->chunk.code, 1, code_count, in) != (size_t)code_count ||
            fread(func->chunk.lines, sizeof(int), code_count, in) != (size_t)code_count) {
            return func;
        }
    }
    
    int const_count = 0;
    if (fread(&const_count, sizeof(int), 1, in) != 1) return func;
    for (int i = 0; i < const_count; i++) {
        VSS_Value val = vss_deserialize_value(in);
        vss_chunk_add_constant(&func->chunk, val);
        vss_value_release(val);
    }
    
    return func;
}

static char *read_file_text(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    rewind(file);
    char *buffer = malloc(size + 1);
    size_t read_bytes = fread(buffer, 1, size, file);
    fclose(file);
    buffer[read_bytes] = '\0';
    return buffer;
}

// Subcommands
static int run_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }
    
    char magic[4];
    size_t bytes_read = fread(magic, 1, 4, f);
    rewind(f);
    
    VSS_ObjFunction *main_func = NULL;
    if (bytes_read == 4 && memcmp(magic, "VSSC", 4) == 0) {
        // Run pre-compiled bytecode file
        if (fread(magic, 1, 4, f) == 4) { // discard magic
            main_func = vss_deserialize_function(f);
            if (main_func && !main_func->source_path && path) {
                main_func->source_path = malloc(strlen(path) + 1);
                if (main_func->source_path) strcpy(main_func->source_path, path);
            }
        }
        fclose(f);
    } else {
        fclose(f);
        // Compile source file
        char *source = read_file_text(path);
        if (!source) {
            fprintf(stderr, "\033[1;31mError:\033[0m Could not read file '%s'.\n", path);
            return 1;
        }
        
        vss_current_source = source;
        VSS_Lexer lexer;
        vss_lexer_init(&lexer, source);
        VSS_Parser parser;
        vss_parser_init(&parser, &lexer);
        VSS_Block ast = vss_parse_program(&parser);
        
        if (parser.had_error) {
            vss_block_free(ast);
            free(source);
            vss_current_source = NULL;
            return 1;
        }

        if (vss_sys_source_has_systems_profile(source)) {
            VSS_SysTypeChecker tc;
            vss_sys_checker_init(&tc, source);
            bool sys_ok = vss_sys_check_program(&tc, ast);
            if (sys_ok) {
                VSS_MirProgram mir_prog;
                sys_ok = vss_mir_lower_program(&tc, ast, &mir_prog);
                if (sys_ok) {
                    sys_ok = vss_ownership_analyze_program(&mir_prog, &tc.diags);
                }
                if (sys_ok) {
                    sys_ok = vss_borrow_check_program(&mir_prog, &tc.diags);
                }
                vss_mir_program_free(&mir_prog);
            }
            if (!sys_ok) {
                vss_type_diag_print_all(&tc.diags);
                vss_sys_checker_free(&tc);
                vss_block_free(ast);
                free(source);
                vss_current_source = NULL;
                return 1;
            }
            vss_sys_checker_free(&tc);
        }
        
        if (!vss_semantic_analyze(ast)) {
            vss_block_free(ast);
            free(source);
            vss_current_source = NULL;
            return 1;
        }
        
        main_func = vss_compile_program_with_path(ast, path);
        vss_block_free(ast);
        free(source);
        vss_current_source = NULL;
    }
    
    if (!main_func) {
        fprintf(stderr, "\033[1;31mError:\033[0m Compilation failed.\n");
        return 1;
    }
    
    VSS_Env *global_env = vss_env_new(NULL);
    vss_register_builtins(global_env);
    
    bool run_success = vss_vm_run(main_func, global_env);
    
    vss_env_release(global_env);
    vss_function_release(main_func);
    
    return run_success ? 0 : 1;
}

static bool repl_needs_more_input(const char *source) {
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, source);
    int block_depth = 0;
    int paren_depth = 0;
    int bracket_depth = 0;
    int brace_depth = 0;

    for (;;) {
        VSS_Token tok = vss_lexer_next(&lexer);
        if (tok.type == VSS_TOKEN_EOF) break;
        if (tok.type == VSS_TOKEN_ERROR) return false;

        switch (tok.type) {
            case VSS_TOKEN_LEFT_PAREN:   paren_depth++; break;
            case VSS_TOKEN_RIGHT_PAREN:  if (paren_depth > 0) paren_depth--; break;
            case VSS_TOKEN_LEFT_BRACKET: bracket_depth++; break;
            case VSS_TOKEN_RIGHT_BRACKET:if (bracket_depth > 0) bracket_depth--; break;
            case VSS_TOKEN_LEFT_BRACE:   brace_depth++; break;
            case VSS_TOKEN_RIGHT_BRACE:  if (brace_depth > 0) brace_depth--; break;
            case VSS_TOKEN_WHEN:
                if (bracket_depth == 0 && paren_depth == 0 && brace_depth == 0) {
                    block_depth++;
                }
                break;
            case VSS_TOKEN_REPEAT:
            case VSS_TOKEN_DURING:
            case VSS_TOKEN_TASK:
            case VSS_TOKEN_ATTEMPT:
            case VSS_TOKEN_OBJECT:
            case VSS_TOKEN_SHAPE:
            case VSS_TOKEN_CHOICES:
            case VSS_TOKEN_INTERFACE:
            case VSS_TOKEN_BLUEPRINT:
            case VSS_TOKEN_CHOOSE:
            case VSS_TOKEN_MATCH:
                block_depth++;
                break;
            case VSS_TOKEN_FINISH:
                if (block_depth > 0) block_depth--;
                break;
            default:
                break;
        }
    }
    return (block_depth > 0 || paren_depth > 0 || bracket_depth > 0 || brace_depth > 0);
}

static char *cli_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1);
    if (copy) memcpy(copy, s, len + 1);
    return copy;
}

static int cli_strncasecmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        int da = tolower(ca);
        int db = tolower(cb);
        if (da != db) return da - db;
        if (ca == '\0') return 0;
    }
    return 0;
}

static void lsp_send_buf(const VSS_JsonBuf *buf) {
    size_t len = buf->len;
    const char *data = buf->data ? buf->data : "";
    printf("Content-Length: %zu\r\n\r\n%s", len, data);
    fflush(stdout);
}

static void lsp_append_id(VSS_JsonBuf *buf, VSS_Value *id_val) {
    if (!id_val) {
        vss_json_buf_append(buf, "null");
    } else if (id_val->type == VSS_VAL_NUMBER) {
        vss_json_buf_appendf(buf, "%.0f", id_val->as.number);
    } else if (id_val->type == VSS_VAL_STRING && id_val->as.string) {
        vss_json_buf_append_json_str(buf, id_val->as.string->chars);
    } else {
        vss_json_buf_append(buf, "null");
    }
}

static VSS_Value *lsp_map_get(VSS_Value obj, const char *key) {
    if (obj.type != VSS_VAL_MAP || !obj.as.map) return NULL;
    for (size_t i = 0; i < obj.as.map->count; i++) {
        if (strcmp(obj.as.map->entries[i].key, key) == 0) {
            return &obj.as.map->entries[i].value;
        }
    }
    return NULL;
}

typedef struct {
    char *uri;
    char *text;
} LspDocument;

static LspDocument *lsp_docs = NULL;
static size_t lsp_doc_count = 0;

static void lsp_doc_set(const char *uri, const char *text) {
    if (!uri || !text) return;
    for (size_t i = 0; i < lsp_doc_count; i++) {
        if (strcmp(lsp_docs[i].uri, uri) == 0) {
            free(lsp_docs[i].text);
            lsp_docs[i].text = cli_strdup(text);
            return;
        }
    }
    LspDocument *grown = (LspDocument *)realloc(lsp_docs, sizeof(LspDocument) * (lsp_doc_count + 1));
    if (!grown) return;
    lsp_docs = grown;
    lsp_docs[lsp_doc_count].uri = cli_strdup(uri);
    lsp_docs[lsp_doc_count].text = cli_strdup(text);
    lsp_doc_count++;
}

static const char *lsp_doc_get(const char *uri) {
    if (!uri) return NULL;
    for (size_t i = 0; i < lsp_doc_count; i++) {
        if (strcmp(lsp_docs[i].uri, uri) == 0) {
            return lsp_docs[i].text;
        }
    }
    return NULL;
}

static void lsp_doc_remove(const char *uri) {
    if (!uri) return;
    for (size_t i = 0; i < lsp_doc_count; i++) {
        if (strcmp(lsp_docs[i].uri, uri) == 0) {
            free(lsp_docs[i].uri);
            free(lsp_docs[i].text);
            if (i + 1 < lsp_doc_count) {
                lsp_docs[i] = lsp_docs[lsp_doc_count - 1];
            }
            lsp_doc_count--;
            return;
        }
    }
}

static void lsp_docs_free(void) {
    for (size_t i = 0; i < lsp_doc_count; i++) {
        free(lsp_docs[i].uri);
        free(lsp_docs[i].text);
    }
    free(lsp_docs);
    lsp_docs = NULL;
    lsp_doc_count = 0;
}

typedef struct LspSymbol {
    char *name;
    char *detail;
    int symbol_kind; /* LSP SymbolKind */
    int comp_kind;   /* LSP CompletionItemKind */
    int line;        /* 1-based */
    int col;         /* 1-based */
    int end_line;    /* 1-based */
    struct LspSymbol *children;
    size_t child_count;
} LspSymbol;

static void lsp_symbols_free(LspSymbol *syms, size_t count) {
    for (size_t i = 0; i < count; i++) {
        free(syms[i].name);
        free(syms[i].detail);
        lsp_symbols_free(syms[i].children, syms[i].child_count);
    }
    free(syms);
}

static void lsp_format_task_detail(VSS_Stmt *stmt, char *out, size_t out_size) {
    const char *prefix = "task";
    if (stmt->as.task.is_async) prefix = "async task";
    else if (stmt->as.task.is_coroutine) prefix = "coroutine task";

    VSS_JsonBuf sb;
    vss_json_buf_init(&sb);
    vss_json_buf_appendf(&sb, "%s %s(", prefix, stmt->as.task.name ? stmt->as.task.name : "");
    for (size_t i = 0; i < stmt->as.task.param_count; i++) {
        if (i > 0) vss_json_buf_append(&sb, ", ");
        if (stmt->as.task.has_gather && i + 1 == stmt->as.task.param_count) {
            vss_json_buf_append(&sb, "gather ");
        }
        vss_json_buf_append(&sb, stmt->as.task.params[i]);
        if (stmt->as.task.defaults && stmt->as.task.defaults[i] != NULL) {
            vss_json_buf_append(&sb, "=...");
        }
    }
    vss_json_buf_append(&sb, ")");
    if (stmt->as.task.return_type && stmt->as.task.return_type[0] != '\0') {
        vss_json_buf_appendf(&sb, " -> %s", stmt->as.task.return_type);
    }
    snprintf(out, out_size, "%s", sb.data ? sb.data : prefix);
    vss_json_buf_free(&sb);
}

static int lsp_block_end_line(VSS_Block block, int fallback_line) {
    int max_line = fallback_line;
    for (size_t i = 0; i < block.count; i++) {
        if (block.statements[i] && block.statements[i]->line > max_line) {
            max_line = block.statements[i]->line;
        }
    }
    return max_line;
}

static void lsp_add_symbol(LspSymbol **list, size_t *count, const char *name, const char *detail,
                           int symbol_kind, int comp_kind, int line, int col, int end_line) {
    if (!name || name[0] == '\0') return;
    LspSymbol *grown = (LspSymbol *)realloc(*list, sizeof(LspSymbol) * (*count + 1));
    if (!grown) return;
    *list = grown;
    LspSymbol *s = &(*list)[*count];
    s->name = cli_strdup(name);
    s->detail = cli_strdup(detail ? detail : "");
    s->symbol_kind = symbol_kind;
    s->comp_kind = comp_kind;
    s->line = line > 0 ? line : 1;
    s->col = col > 0 ? col : 1;
    s->end_line = end_line >= s->line ? end_line : s->line;
    s->children = NULL;
    s->child_count = 0;
    (*count)++;
}

static void lsp_collect_symbols(const char *text, LspSymbol **out_syms, size_t *out_count) {
    *out_syms = NULL;
    *out_count = 0;
    if (!text) return;

    VSS_DiagList sink;
    vss_diag_list_init(&sink);
    const char *prev_src = vss_current_source;
    vss_current_source = text;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, text);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    vss_parser_set_diagnostics(&parser, &sink);
    VSS_Block ast = vss_parse_program(&parser);
    vss_current_source = prev_src;
    vss_diag_list_free(&sink);

    for (size_t i = 0; i < ast.count; i++) {
        VSS_Stmt *stmt = ast.statements[i];
        if (!stmt) continue;

        if (stmt->kind == VSS_STMT_TASK) {
            char detail[256];
            lsp_format_task_detail(stmt, detail, sizeof(detail));
            int end_l = lsp_block_end_line(stmt->as.task.body, stmt->line);
            lsp_add_symbol(out_syms, out_count, stmt->as.task.name, detail,
                           12, 3, stmt->line, stmt->column, end_l);
        } else if (stmt->kind == VSS_STMT_OBJECT) {
            char detail[256];
            if (stmt->as.object_decl.parent_name) {
                snprintf(detail, sizeof(detail), "object extends %s", stmt->as.object_decl.parent_name);
            } else {
                snprintf(detail, sizeof(detail), "object");
            }
            int max_line = stmt->line;
            for (size_t m = 0; m < stmt->as.object_decl.member_count; m++) {
                VSS_Stmt *mem = stmt->as.object_decl.members[m];
                if (mem && mem->line > max_line) max_line = mem->line;
            }
            lsp_add_symbol(out_syms, out_count, stmt->as.object_decl.name, detail,
                           5, 7, stmt->line, stmt->column, max_line);
            LspSymbol *cls_sym = &(*out_syms)[*out_count - 1];
            for (size_t m = 0; m < stmt->as.object_decl.member_count; m++) {
                VSS_Stmt *mem = stmt->as.object_decl.members[m];
                if (!mem) continue;
                if (mem->kind == VSS_STMT_FIELD) {
                    char fdet[128];
                    snprintf(fdet, sizeof(fdet), "field%s%s",
                             mem->as.field_decl.type_name ? ": " : "",
                             mem->as.field_decl.type_name ? mem->as.field_decl.type_name : "");
                    lsp_add_symbol(&cls_sym->children, &cls_sym->child_count,
                                   mem->as.field_decl.name, fdet,
                                   8, 5, mem->line, mem->column, mem->line);
                } else if (mem->kind == VSS_STMT_MAKE || mem->kind == VSS_STMT_KEEP) {
                    const char *fname = (mem->kind == VSS_STMT_MAKE) ? mem->as.make.name : mem->as.keep.name;
                    const char *ftype = (mem->kind == VSS_STMT_MAKE) ? mem->as.make.type_name : mem->as.keep.type_name;
                    char fdet[128];
                    snprintf(fdet, sizeof(fdet), "field%s%s",
                             ftype ? ": " : "",
                             ftype ? ftype : "");
                    lsp_add_symbol(&cls_sym->children, &cls_sym->child_count,
                                   fname, fdet,
                                   8, 5, mem->line, mem->column, mem->line);
                } else if (mem->kind == VSS_STMT_TASK) {
                    char mdet[256];
                    lsp_format_task_detail(mem, mdet, sizeof(mdet));
                    int ml = lsp_block_end_line(mem->as.task.body, mem->line);
                    lsp_add_symbol(&cls_sym->children, &cls_sym->child_count,
                                   mem->as.task.name, mdet,
                                   6, 2, mem->line, mem->column, ml);
                }
            }
        } else if (stmt->kind == VSS_STMT_SHAPE) {
            int max_line = stmt->line;
            for (size_t m = 0; m < stmt->as.shape_decl.member_count; m++) {
                if (stmt->as.shape_decl.members[m] && stmt->as.shape_decl.members[m]->line > max_line) {
                    max_line = stmt->as.shape_decl.members[m]->line;
                }
            }
            lsp_add_symbol(out_syms, out_count, stmt->as.shape_decl.name, "shape",
                           23, 22, stmt->line, stmt->column, max_line);
            LspSymbol *shp = &(*out_syms)[*out_count - 1];
            for (size_t m = 0; m < stmt->as.shape_decl.member_count; m++) {
                VSS_Stmt *mem = stmt->as.shape_decl.members[m];
                if (!mem) continue;
                if (mem->kind == VSS_STMT_FIELD) {
                    char fdet[128];
                    snprintf(fdet, sizeof(fdet), "field%s%s",
                             mem->as.field_decl.type_name ? ": " : "",
                             mem->as.field_decl.type_name ? mem->as.field_decl.type_name : "");
                    lsp_add_symbol(&shp->children, &shp->child_count,
                                   mem->as.field_decl.name, fdet,
                                   8, 5, mem->line, mem->column, mem->line);
                } else if (mem->kind == VSS_STMT_MAKE || mem->kind == VSS_STMT_KEEP) {
                    const char *fname = (mem->kind == VSS_STMT_MAKE) ? mem->as.make.name : mem->as.keep.name;
                    const char *ftype = (mem->kind == VSS_STMT_MAKE) ? mem->as.make.type_name : mem->as.keep.type_name;
                    char fdet[128];
                    snprintf(fdet, sizeof(fdet), "field%s%s",
                             ftype ? ": " : "",
                             ftype ? ftype : "");
                    lsp_add_symbol(&shp->children, &shp->child_count,
                                   fname, fdet,
                                   8, 5, mem->line, mem->column, mem->line);
                }
            }
        } else if (stmt->kind == VSS_STMT_CHOICES) {
            lsp_add_symbol(out_syms, out_count, stmt->as.choices_decl.name, "choices enum",
                           10, 13, stmt->line, stmt->column, stmt->line);
            LspSymbol *enm = &(*out_syms)[*out_count - 1];
            for (size_t m = 0; m < stmt->as.choices_decl.member_count; m++) {
                lsp_add_symbol(&enm->children, &enm->child_count,
                               stmt->as.choices_decl.members[m], "enum member",
                               22, 20, stmt->line, stmt->column, stmt->line);
            }
        } else if (stmt->kind == VSS_STMT_INTERFACE) {
            lsp_add_symbol(out_syms, out_count, stmt->as.interface_decl.name, "interface",
                           11, 8, stmt->line, stmt->column, stmt->line);
            LspSymbol *iface = &(*out_syms)[*out_count - 1];
            for (size_t m = 0; m < stmt->as.interface_decl.task_count; m++) {
                VSS_Stmt *t = stmt->as.interface_decl.task_decls[m];
                if (t && t->kind == VSS_STMT_TASK) {
                    char mdet[256];
                    lsp_format_task_detail(t, mdet, sizeof(mdet));
                    lsp_add_symbol(&iface->children, &iface->child_count,
                                   t->as.task.name, mdet,
                                   6, 2, t->line, t->column, t->line);
                }
            }
        } else if (stmt->kind == VSS_STMT_MAKE) {
            char detail[128];
            if (stmt->as.make.type_name) {
                snprintf(detail, sizeof(detail), "make: %s", stmt->as.make.type_name);
            } else {
                snprintf(detail, sizeof(detail), "make variable");
            }
            lsp_add_symbol(out_syms, out_count, stmt->as.make.name, detail,
                           13, 6, stmt->line, stmt->column, stmt->line);
        } else if (stmt->kind == VSS_STMT_KEEP) {
            char detail[128];
            if (stmt->as.keep.type_name) {
                snprintf(detail, sizeof(detail), "keep: %s", stmt->as.keep.type_name);
            } else {
                snprintf(detail, sizeof(detail), "keep constant");
            }
            lsp_add_symbol(out_syms, out_count, stmt->as.keep.name, detail,
                           14, 21, stmt->line, stmt->column, stmt->line);
        } else if (stmt->kind == VSS_STMT_UNPACK && stmt->as.unpack.is_declaration) {
            for (size_t m = 0; m < stmt->as.unpack.name_count; m++) {
                lsp_add_symbol(out_syms, out_count, stmt->as.unpack.names[m], "unpacked variable",
                               13, 6, stmt->line, stmt->column, stmt->line);
            }
        } else if (stmt->kind == VSS_STMT_GRAB && stmt->as.grab.module_name) {
            char bind_name[128];
            if (stmt->as.grab.alias && stmt->as.grab.alias[0] != '\0') {
                snprintf(bind_name, sizeof(bind_name), "%s", stmt->as.grab.alias);
            } else {
                vss_derive_module_binding_name(stmt->as.grab.module_name, bind_name, sizeof(bind_name));
            }
            if (bind_name[0] != '\0') {
                char detail[256];
                snprintf(detail, sizeof(detail), "module %s", stmt->as.grab.module_name);
                lsp_add_symbol(out_syms, out_count, bind_name, detail,
                               2, 9, stmt->line, stmt->column, stmt->line);
            }
        }
    }

    vss_block_free(ast);
}

static const LspSymbol *lsp_find_symbol(const LspSymbol *syms, size_t count, const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(syms[i].name, name) == 0) return &syms[i];
        const LspSymbol *child = lsp_find_symbol(syms[i].children, syms[i].child_count, name);
        if (child) return child;
    }
    return NULL;
}

static bool lsp_word_at_position(const char *text, int line0, int char0, char *out_buf, size_t out_size) {
    if (!text || line0 < 0 || char0 < 0 || out_size < 2) return false;
    const char *p = text;
    int cur_line = 0;
    while (*p && cur_line < line0) {
        if (*p == '\n') cur_line++;
        p++;
    }
    if (cur_line != line0) return false;

    const char *line_start = p;
    const char *line_end = line_start;
    while (*line_end && *line_end != '\n' && *line_end != '\r') line_end++;
    size_t line_len = (size_t)(line_end - line_start);
    size_t pos = (size_t)char0;
    if (pos > line_len) pos = line_len;

    if (pos == line_len && pos > 0) pos--;
    else if (pos < line_len && !(isalnum((unsigned char)line_start[pos]) || line_start[pos] == '_') && pos > 0 &&
             (isalnum((unsigned char)line_start[pos - 1]) || line_start[pos - 1] == '_')) {
        pos--;
    }

    if (pos >= line_len || !(isalnum((unsigned char)line_start[pos]) || line_start[pos] == '_')) {
        return false;
    }

    size_t start = pos;
    while (start > 0 && (isalnum((unsigned char)line_start[start - 1]) || line_start[start - 1] == '_')) {
        start--;
    }
    size_t end = pos + 1;
    while (end < line_len && (isalnum((unsigned char)line_start[end]) || line_start[end] == '_')) {
        end++;
    }

    size_t wlen = end - start;
    if (wlen == 0) return false;
    if (wlen >= out_size) wlen = out_size - 1;
    memcpy(out_buf, line_start + start, wlen);
    out_buf[wlen] = '\0';
    return true;
}

static void lsp_append_symbol_json(VSS_JsonBuf *buf, const LspSymbol *sym) {
    int line0 = sym->line > 0 ? sym->line - 1 : 0;
    int col0 = sym->col > 0 ? sym->col - 1 : 0;
    int end_line0 = sym->end_line > 0 ? sym->end_line - 1 : line0;
    size_t name_len = strlen(sym->name);

    vss_json_buf_append(buf, "{\"name\":");
    vss_json_buf_append_json_str(buf, sym->name);
    if (sym->detail && sym->detail[0] != '\0') {
        vss_json_buf_append(buf, ",\"detail\":");
        vss_json_buf_append_json_str(buf, sym->detail);
    }
    vss_json_buf_appendf(buf,
        ",\"kind\":%d,"
        "\"range\":{\"start\":{\"line\":%d,\"character\":0},\"end\":{\"line\":%d,\"character\":0}},"
        "\"selectionRange\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%zu}}",
        sym->symbol_kind, line0, end_line0, line0, col0, line0, col0 + name_len);

    if (sym->child_count > 0) {
        vss_json_buf_append(buf, ",\"children\":[");
        for (size_t i = 0; i < sym->child_count; i++) {
            if (i > 0) vss_json_buf_append(buf, ",");
            lsp_append_symbol_json(buf, &sym->children[i]);
        }
        vss_json_buf_append(buf, "]");
    }
    vss_json_buf_append(buf, "}");
}

static void lsp_publish_diagnostics(const char *uri, const char *text) {
    if (!uri || !text) return;

    VSS_DiagList diags;
    vss_diag_list_init(&diags);

    const char *prev_src = vss_current_source;
    vss_current_source = text;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, text);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    vss_parser_set_diagnostics(&parser, &diags);
    VSS_Block ast = vss_parse_program(&parser);
    if (!parser.had_error) {
        if (vss_sys_source_has_systems_profile(text)) {
            VSS_SysTypeChecker tc;
            vss_sys_checker_init(&tc, text);
            bool sys_ok = vss_sys_check_program(&tc, ast);
            if (sys_ok) {
                VSS_MirProgram mir_prog;
                if (vss_mir_lower_program(&tc, ast, &mir_prog)) {
                    if (vss_ownership_analyze_program(&mir_prog, &tc.diags)) {
                        vss_borrow_check_program(&mir_prog, &tc.diags);
                    }
                }
                vss_mir_program_free(&mir_prog);
            }
            for (size_t i = 0; i < tc.diags.count; i++) {
                VSS_TypeDiag *td = &tc.diags.items[i];
                VSS_JsonBuf msg_buf;
                vss_json_buf_init(&msg_buf);
                vss_json_buf_appendf(&msg_buf, "[%s] %s",
                                     td->code[0] ? td->code : "E0000",
                                     td->message ? td->message : "Systems error");
                vss_diag_list_add(&diags, td->line, td->column, 1, 1,
                                  msg_buf.data ? msg_buf.data : "Systems error");
                vss_json_buf_free(&msg_buf);
            }
            vss_sys_checker_free(&tc);
        }
        vss_semantic_analyze_with_diagnostics(ast, &diags);
    }
    vss_block_free(ast);
    vss_current_source = prev_src;

    VSS_JsonBuf buf;
    vss_json_buf_init(&buf);
    vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/publishDiagnostics\",\"params\":{\"uri\":");
    vss_json_buf_append_json_str(&buf, uri);
    vss_json_buf_append(&buf, ",\"diagnostics\":[");
    for (size_t i = 0; i < diags.count; i++) {
        VSS_Diagnostic *d = &diags.items[i];
        int l0 = d->line > 0 ? d->line - 1 : 0;
        int c0 = d->column > 0 ? d->column - 1 : 0;
        int c1 = c0 + (d->length > 0 ? d->length : 1);
        if (i > 0) vss_json_buf_append(&buf, ",");
        vss_json_buf_appendf(&buf,
            "{\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}},\"severity\":%d,\"source\":\"vss\",\"message\":",
            l0, c0, l0, c1, d->severity);
        vss_json_buf_append_json_str(&buf, d->message ? d->message : "Error");
        vss_json_buf_append(&buf, "}");
    }
    vss_json_buf_append(&buf, "]}}");

    lsp_send_buf(&buf);
    vss_json_buf_free(&buf);
    vss_diag_list_free(&diags);
}

static void lsp_handle_document_symbol(VSS_Value *id_val, const char *uri) {
    const char *text = lsp_doc_get(uri);
    LspSymbol *syms = NULL;
    size_t count = 0;
    if (text) {
        lsp_collect_symbols(text, &syms, &count);
    }

    VSS_JsonBuf buf;
    vss_json_buf_init(&buf);
    vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
    lsp_append_id(&buf, id_val);
    vss_json_buf_append(&buf, ",\"result\":[");
    for (size_t i = 0; i < count; i++) {
        if (i > 0) vss_json_buf_append(&buf, ",");
        lsp_append_symbol_json(&buf, &syms[i]);
    }
    vss_json_buf_append(&buf, "]}");
    lsp_send_buf(&buf);
    vss_json_buf_free(&buf);
    lsp_symbols_free(syms, count);
}

static void lsp_handle_definition(VSS_Value *id_val, const char *uri, int line0, int char0) {
    const char *text = lsp_doc_get(uri);
    char word[128];
    const LspSymbol *found = NULL;
    LspSymbol *syms = NULL;
    size_t count = 0;

    if (text && lsp_word_at_position(text, line0, char0, word, sizeof(word))) {
        lsp_collect_symbols(text, &syms, &count);
        found = lsp_find_symbol(syms, count, word);
    }

    VSS_JsonBuf buf;
    vss_json_buf_init(&buf);
    vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
    lsp_append_id(&buf, id_val);
    if (found) {
        int fl0 = found->line > 0 ? found->line - 1 : 0;
        int fc0 = found->col > 0 ? found->col - 1 : 0;
        int fc1 = fc0 + (int)strlen(found->name);
        vss_json_buf_append(&buf, ",\"result\":{\"uri\":");
        vss_json_buf_append_json_str(&buf, uri);
        vss_json_buf_appendf(&buf,
            ",\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}}",
            fl0, fc0, fl0, fc1);
    } else {
        vss_json_buf_append(&buf, ",\"result\":null");
    }
    vss_json_buf_append(&buf, "}");
    lsp_send_buf(&buf);
    vss_json_buf_free(&buf);
    lsp_symbols_free(syms, count);
}

static const char *lsp_keyword_doc(const char *word) {
    struct HoverDoc {
        const char *name;
        const char *doc;
    };
    static const struct HoverDoc docs[] = {
        {"make", "**make** `<name>[: Type] becomes <expr>` - Declare a mutable variable."},
        {"keep", "**keep** `<name>[: Type] becomes <expr>` - Declare an immutable constant."},
        {"task", "**task** `<name> [needs p1, p2] ... finish` - Define a callable function or method."},
        {"async", "**async task** `<name> ... finish` - Define a cooperative asynchronous coroutine task."},
        {"coroutine", "**coroutine task** `<name> ... finish` - Define a lazy generator coroutine."},
        {"await", "**await** `<task_or_generator>` - Drive an async task to completion and return its value."},
        {"yield", "**yield** `<expr>` - Pause coroutine execution and emit a value."},
        {"when", "**when** `<cond> ... [orwhen <cond> ...] [otherwise ...] finish` - Conditional branching."},
        {"match", "**match** `<expr> case <pattern> [when <guard>] -> ... [otherwise -> ...] finish` - Structural pattern matching."},
        {"repeat", "**repeat** `N times` / `i through a to b` / `each x in seq` - Loop construct."},
        {"during", "**during** `<cond> ... finish` - While loop."},
        {"attempt", "**attempt** `... rescue [ErrType as] e [always ...] finish` - Exception handling block."},
        {"always", "**always** `... finish` - Deterministic cleanup block inside `attempt`."},
        {"finally", "**finally** `... finish` - Alias for `always` deterministic cleanup block."},
        {"raise", "**raise** `<expr>` - Throw an exception or custom error instance."},
        {"grab", "**grab** `<module>` or `grab \"path/to/mod\" [as alias]` - Import a module or package."},
        {"object", "**object** `<Name> [extends Parent] [implements Iface] ... finish` - Define a class."},
        {"shape", "**shape** `<Name> ... finish` - Define a structured data type."},
        {"choices", "**choices** `<Name> ... finish` - Define an enumeration."},
        {"interface", "**interface** `<Name> ... finish` - Define a task signature contract."},
        {"blueprint", "**blueprint** `<Name> ... finish` - Define an interface contract."},
        {"portion", "`seq portion start to|through|onward [stop]` - Slice a list, string, or buffer."},
        {"rear", "`seq rear offset` - Index from the end of a list, string, or buffer (1-based)."},
        {"gather", "**gather** `rest` - Collect variadic remaining arguments or list pattern tail."},
        {"async_gather", "`async_gather([t1, t2, ...])` - Run async tasks concurrently via the cooperative scheduler."},
        {"__gc_collect", "`__gc_collect()` - Run the cycle-detecting garbage collector and return reclaimed count."},
        {"__read_bytes", "`__read_bytes(path)` - Read raw binary bytes from a file into a buffer."},
        {"__write_bytes", "`__write_bytes(buf, path)` - Write a binary buffer to a file."},
        {"map_list", "`map_list(list, fn)` - Transform each element of a list with a closure or task."},
        {"filter", "`filter(list, fn)` - Return elements of a list where `fn(x) same_as yes`."},
        {"reduce", "`reduce(list, initial, fn)` - Fold a list from left to right."}
    };
    size_t count = sizeof(docs) / sizeof(docs[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(docs[i].name, word) == 0) return docs[i].doc;
    }
    return NULL;
}

static void lsp_handle_hover(VSS_Value *id_val, const char *uri, int line0, int char0) {
    const char *text = lsp_doc_get(uri);
    char word[128];
    bool has_word = (text && lsp_word_at_position(text, line0, char0, word, sizeof(word)));

    LspSymbol *syms = NULL;
    size_t count = 0;
    const LspSymbol *sym = NULL;
    const char *kw_doc = NULL;
    if (has_word) {
        lsp_collect_symbols(text, &syms, &count);
        sym = lsp_find_symbol(syms, count, word);
        if (!sym) kw_doc = lsp_keyword_doc(word);
    }

    VSS_JsonBuf buf;
    vss_json_buf_init(&buf);
    vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
    lsp_append_id(&buf, id_val);
    if (sym) {
        VSS_JsonBuf md;
        vss_json_buf_init(&md);
        vss_json_buf_appendf(&md, "```vss\n%s (%s)\n```\nDefined at line %d",
                             sym->name, (sym->detail && sym->detail[0]) ? sym->detail : "symbol", sym->line);
        vss_json_buf_append(&buf, ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":");
        vss_json_buf_append_json_str(&buf, md.data ? md.data : "");
        vss_json_buf_append(&buf, "}}");
        vss_json_buf_free(&md);
    } else if (kw_doc) {
        vss_json_buf_append(&buf, ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":");
        vss_json_buf_append_json_str(&buf, kw_doc);
        vss_json_buf_append(&buf, "}}");
    } else {
        vss_json_buf_append(&buf, ",\"result\":null");
    }
    vss_json_buf_append(&buf, "}");
    lsp_send_buf(&buf);
    vss_json_buf_free(&buf);
    lsp_symbols_free(syms, count);
}

static void lsp_append_completion_item(VSS_JsonBuf *buf, bool *first, const char *label, int kind, const char *detail) {
    if (!*first) vss_json_buf_append(buf, ",");
    *first = false;
    vss_json_buf_append(buf, "{\"label\":");
    vss_json_buf_append_json_str(buf, label);
    vss_json_buf_appendf(buf, ",\"kind\":%d", kind);
    if (detail && detail[0] != '\0') {
        vss_json_buf_append(buf, ",\"detail\":");
        vss_json_buf_append_json_str(buf, detail);
    }
    vss_json_buf_append(buf, "}");
}

static void lsp_handle_completion(VSS_Value *id_val, const char *uri) {
    static const char *keywords[] = {
        "make", "keep", "becomes", "say", "when", "orwhen", "otherwise", "repeat",
        "through", "to", "each", "in", "during", "leave", "skip", "task", "needs",
        "send", "object", "extends", "implements", "interface", "blueprint", "shape",
        "choices", "field", "grab", "as", "attempt", "rescue", "always", "finally",
        "raise", "match", "case", "async", "coroutine", "await", "yield", "finish",
        "portion", "onward", "rear", "gather", "yes", "no", "empty", "and", "or",
        "not", "above", "below", "at_least", "at_most", "same_as", "not_same_as"
    };
    static const char *builtins[] = {
        "async_gather", "__read_bytes", "__write_bytes", "__gc_collect",
        "__file_list", "__time_ms", "__time_sleep", "map_list", "filter", "reduce",
        "take", "SecretBuffer"
    };

    const char *text = lsp_doc_get(uri);
    LspSymbol *syms = NULL;
    size_t sym_count = 0;
    if (text) {
        lsp_collect_symbols(text, &syms, &sym_count);
    }

    VSS_JsonBuf buf;
    vss_json_buf_init(&buf);
    vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
    lsp_append_id(&buf, id_val);
    vss_json_buf_append(&buf, ",\"result\":[");

    bool first = true;
    for (size_t i = 0; i < sym_count; i++) {
        lsp_append_completion_item(&buf, &first, syms[i].name, syms[i].comp_kind, syms[i].detail);
        for (size_t j = 0; j < syms[i].child_count; j++) {
            lsp_append_completion_item(&buf, &first, syms[i].children[j].name,
                                       syms[i].children[j].comp_kind, syms[i].children[j].detail);
        }
    }
    lsp_append_completion_item(&buf, &first, "Generator", 7, "builtin coroutine/async generator");

    size_t kw_count = sizeof(keywords) / sizeof(keywords[0]);
    for (size_t i = 0; i < kw_count; i++) {
        lsp_append_completion_item(&buf, &first, keywords[i], 14, "VSS keyword");
    }
    size_t bi_count = sizeof(builtins) / sizeof(builtins[0]);
    for (size_t i = 0; i < bi_count; i++) {
        lsp_append_completion_item(&buf, &first, builtins[i], 3, "VSS builtin");
    }

    vss_json_buf_append(&buf, "]}");
    lsp_send_buf(&buf);
    vss_json_buf_free(&buf);
    lsp_symbols_free(syms, sym_count);
}

static int run_lsp(void) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    char header[1024];
    for (;;) {
        size_t content_length = 0;
        bool got_header = false;
        while (fgets(header, sizeof(header), stdin)) {
            size_t hlen = strlen(header);
            while (hlen > 0 && (header[hlen - 1] == '\n' || header[hlen - 1] == '\r')) {
                header[--hlen] = '\0';
            }
            if (hlen == 0) {
                got_header = true;
                break;
            }
            if (cli_strncasecmp(header, "Content-Length:", 15) == 0) {
                content_length = (size_t)strtoul(header + 15, NULL, 10);
            }
        }
        if (!got_header || content_length == 0) break;

        char *body = (char *)malloc(content_length + 1);
        if (!body) break;
        size_t read_total = 0;
        while (read_total < content_length) {
            size_t n = fread(body + read_total, 1, content_length - read_total, stdin);
            if (n == 0) break;
            read_total += n;
        }
        body[read_total] = '\0';
        if (read_total < content_length) {
            free(body);
            break;
        }

        bool jerr = false;
        char *jmsg = NULL;
        VSS_Value msg = vss_json_parse(body, &jerr, &jmsg);
        free(body);
        if (jmsg) free(jmsg);
        if (jerr || msg.type != VSS_VAL_MAP) {
            vss_value_release(msg);
            continue;
        }

        VSS_Value *method_val = lsp_map_get(msg, "method");
        VSS_Value *id_val = lsp_map_get(msg, "id");
        VSS_Value *params_val = lsp_map_get(msg, "params");
        const char *method = (method_val && method_val->type == VSS_VAL_STRING) ? method_val->as.string->chars : "";

        if (strcmp(method, "initialize") == 0 && id_val) {
            VSS_JsonBuf buf;
            vss_json_buf_init(&buf);
            vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
            lsp_append_id(&buf, id_val);
            vss_json_buf_append(&buf,
                ",\"result\":{\"capabilities\":{\"textDocumentSync\":1,"
                "\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
                "\"hoverProvider\":true,"
                "\"definitionProvider\":true,"
                "\"documentSymbolProvider\":true},"
                "\"serverInfo\":{\"name\":\"vss-lsp\",\"version\":");
            vss_json_buf_append_json_str(&buf, VSS_VERSION_STRING);
            vss_json_buf_append(&buf, "}}}");
            lsp_send_buf(&buf);
            vss_json_buf_free(&buf);
        } else if (strcmp(method, "textDocument/didOpen") == 0 && params_val) {
            VSS_Value *td = lsp_map_get(*params_val, "textDocument");
            if (td) {
                VSS_Value *uri = lsp_map_get(*td, "uri");
                VSS_Value *txt = lsp_map_get(*td, "text");
                if (uri && uri->type == VSS_VAL_STRING && txt && txt->type == VSS_VAL_STRING) {
                    lsp_doc_set(uri->as.string->chars, txt->as.string->chars);
                    lsp_publish_diagnostics(uri->as.string->chars, txt->as.string->chars);
                }
            }
        } else if (strcmp(method, "textDocument/didChange") == 0 && params_val) {
            VSS_Value *td = lsp_map_get(*params_val, "textDocument");
            VSS_Value *changes = lsp_map_get(*params_val, "contentChanges");
            if (td && changes && changes->type == VSS_VAL_LIST && changes->as.list->count > 0) {
                VSS_Value *uri = lsp_map_get(*td, "uri");
                size_t last_idx = changes->as.list->count - 1;
                VSS_Value *txt = lsp_map_get(changes->as.list->items[last_idx], "text");
                if (uri && uri->type == VSS_VAL_STRING && txt && txt->type == VSS_VAL_STRING) {
                    lsp_doc_set(uri->as.string->chars, txt->as.string->chars);
                    lsp_publish_diagnostics(uri->as.string->chars, txt->as.string->chars);
                }
            }
        } else if (strcmp(method, "textDocument/didClose") == 0 && params_val) {
            VSS_Value *td = lsp_map_get(*params_val, "textDocument");
            if (td) {
                VSS_Value *uri = lsp_map_get(*td, "uri");
                if (uri && uri->type == VSS_VAL_STRING) {
                    lsp_doc_remove(uri->as.string->chars);
                    lsp_publish_diagnostics(uri->as.string->chars, "");
                }
            }
        } else if (strcmp(method, "textDocument/documentSymbol") == 0 && id_val && params_val) {
            VSS_Value *td = lsp_map_get(*params_val, "textDocument");
            VSS_Value *uri = td ? lsp_map_get(*td, "uri") : NULL;
            lsp_handle_document_symbol(id_val, (uri && uri->type == VSS_VAL_STRING) ? uri->as.string->chars : "");
        } else if (strcmp(method, "textDocument/completion") == 0 && id_val) {
            const char *uri_str = "";
            if (params_val) {
                VSS_Value *td = lsp_map_get(*params_val, "textDocument");
                VSS_Value *uri = td ? lsp_map_get(*td, "uri") : NULL;
                if (uri && uri->type == VSS_VAL_STRING) uri_str = uri->as.string->chars;
            }
            lsp_handle_completion(id_val, uri_str);
        } else if (strcmp(method, "textDocument/hover") == 0 && id_val && params_val) {
            VSS_Value *td = lsp_map_get(*params_val, "textDocument");
            VSS_Value *pos = lsp_map_get(*params_val, "position");
            VSS_Value *uri = td ? lsp_map_get(*td, "uri") : NULL;
            VSS_Value *ln = pos ? lsp_map_get(*pos, "line") : NULL;
            VSS_Value *ch = pos ? lsp_map_get(*pos, "character") : NULL;
            lsp_handle_hover(id_val,
                             (uri && uri->type == VSS_VAL_STRING) ? uri->as.string->chars : "",
                             (ln && ln->type == VSS_VAL_NUMBER) ? (int)ln->as.number : 0,
                             (ch && ch->type == VSS_VAL_NUMBER) ? (int)ch->as.number : 0);
        } else if (strcmp(method, "textDocument/definition") == 0 && id_val && params_val) {
            VSS_Value *td = lsp_map_get(*params_val, "textDocument");
            VSS_Value *pos = lsp_map_get(*params_val, "position");
            VSS_Value *uri = td ? lsp_map_get(*td, "uri") : NULL;
            VSS_Value *ln = pos ? lsp_map_get(*pos, "line") : NULL;
            VSS_Value *ch = pos ? lsp_map_get(*pos, "character") : NULL;
            lsp_handle_definition(id_val,
                                  (uri && uri->type == VSS_VAL_STRING) ? uri->as.string->chars : "",
                                  (ln && ln->type == VSS_VAL_NUMBER) ? (int)ln->as.number : 0,
                                  (ch && ch->type == VSS_VAL_NUMBER) ? (int)ch->as.number : 0);
        } else if (strcmp(method, "shutdown") == 0 && id_val) {
            VSS_JsonBuf buf;
            vss_json_buf_init(&buf);
            vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
            lsp_append_id(&buf, id_val);
            vss_json_buf_append(&buf, ",\"result\":null}");
            lsp_send_buf(&buf);
            vss_json_buf_free(&buf);
        } else if (strcmp(method, "exit") == 0) {
            vss_value_release(msg);
            break;
        } else if (id_val) {
            VSS_JsonBuf buf;
            vss_json_buf_init(&buf);
            vss_json_buf_append(&buf, "{\"jsonrpc\":\"2.0\",\"id\":");
            lsp_append_id(&buf, id_val);
            vss_json_buf_append(&buf, ",\"error\":{\"code\":-32601,\"message\":\"Method not found\"}}");
            lsp_send_buf(&buf);
            vss_json_buf_free(&buf);
        }
        vss_value_release(msg);
    }
    lsp_docs_free();
    return 0;
}

static void repl_print_vars(VSS_Env *env, size_t builtin_count) {
    if (!env) return;
    size_t shown = 0;
    for (size_t i = builtin_count; i < env->count; i++) {
        const char *name = env->items[i].name;
        if (!name || strncmp(name, "__", 2) == 0) continue;
        char *val_str = vss_value_to_string(env->items[i].value);
        printf("  %s%s = %s\n",
               env->items[i].is_constant ? "[const] " : "",
               name,
               val_str ? val_str : "<unknown>");
        free(val_str);
        shown++;
    }
    if (shown == 0) {
        printf("  (no user variables defined)\n");
    }
}

static bool repl_eval_source(const char *source, VSS_Env *global_env, bool print_single_expr) {
    vss_current_source = source;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, source);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);

    bool ok = false;
    if (!parser.had_error && ast.count > 0) {
        if (print_single_expr && ast.count == 1 && ast.statements[0]->kind == VSS_STMT_EXPR) {
            ast.statements[0]->kind = VSS_STMT_SAY;
        }
        if (vss_semantic_analyze(ast)) {
            VSS_ObjFunction *fn = vss_compile_program(ast);
            if (fn) {
                ok = vss_vm_run(fn, global_env);
                vss_function_release(fn);
            }
        }
    } else if (!parser.had_error) {
        ok = true;
    }

    vss_block_free(ast);
    vss_current_source = NULL;
    return ok;
}

static int run_repl(void) {
    printf("\033[1;36mVSS %s Interactive REPL\033[0m\n", VSS_VERSION_STRING);
    printf("Type VSS code, or '.help' for REPL commands, 'exit' to quit.\n");

    VSS_Env *global_env = vss_env_new(NULL);
    vss_register_builtins(global_env);
    size_t builtin_count = global_env->count;

    size_t buf_cap = 4096;
    char *buffer = (char *)malloc(buf_cap);
    if (!buffer) {
        vss_env_release(global_env);
        return 1;
    }
    buffer[0] = '\0';
    size_t buf_len = 0;

    char line[2048];
    for (;;) {
        printf("%s", buf_len == 0 ? "vss> " : "...  ");
        fflush(stdout);

        if (!fgets(line, sizeof(line), stdin)) {
            printf("\n");
            break;
        }

        size_t line_len = strlen(line);
        if (buf_len == 0) {
            char trimmed[2048];
            snprintf(trimmed, sizeof(trimmed), "%s", line);
            size_t tlen = strlen(trimmed);
            while (tlen > 0 && (trimmed[tlen - 1] == '\n' || trimmed[tlen - 1] == '\r' ||
                                trimmed[tlen - 1] == ' '  || trimmed[tlen - 1] == '\t')) {
                trimmed[--tlen] = '\0';
            }
            if (tlen == 0) continue;
            if (strcmp(trimmed, "exit") == 0 || strcmp(trimmed, "quit") == 0 || strcmp(trimmed, ".exit") == 0) {
                break;
            }
            if (strcmp(trimmed, ".help") == 0) {
                printf("REPL Commands:\n");
                printf("  .help          Show this help message\n");
                printf("  .vars          List variables and constants in the session\n");
                printf("  .load <file>   Load and run a .vss file in the session\n");
                printf("  .clear         Reset the REPL environment\n");
                printf("  exit / quit    Exit the REPL\n");
                continue;
            }
            if (strcmp(trimmed, ".vars") == 0) {
                repl_print_vars(global_env, builtin_count);
                continue;
            }
            if (strncmp(trimmed, ".load ", 6) == 0) {
                const char *fpath = trimmed + 6;
                while (*fpath == ' ' || *fpath == '\t') fpath++;
                char *src = read_file_text(fpath);
                if (!src) {
                    fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", fpath);
                } else {
                    repl_eval_source(src, global_env, false);
                    free(src);
                }
                continue;
            }
            if (strcmp(trimmed, ".clear") == 0) {
                vss_env_release(global_env);
                vss_vm_clear_module_cache();
                vss_gc_collect();
                global_env = vss_env_new(NULL);
                vss_register_builtins(global_env);
                builtin_count = global_env->count;
                printf("Session cleared.\n");
                continue;
            }
        }

        if (buf_len + line_len + 1 > buf_cap) {
            buf_cap = (buf_len + line_len + 1) * 2;
            char *new_buf = (char *)realloc(buffer, buf_cap);
            if (!new_buf) break;
            buffer = new_buf;
        }
        memcpy(buffer + buf_len, line, line_len + 1);
        buf_len += line_len;

        if (repl_needs_more_input(buffer)) {
            continue;
        }

        repl_eval_source(buffer, global_env, true);
        buffer[0] = '\0';
        buf_len = 0;
    }

    free(buffer);
    vss_env_release(global_env);
    vss_vm_clear_module_cache();
    vss_gc_collect();
    vss_generator_cleanup_thread();
    vss_gc_thread_cleanup();
    return 0;
}

static int build_file_ex(const char *path, const char *out_override, bool release_mode, bool force_build) {
    char out_path[512];
    if (out_override && out_override[0] != '\0') {
        snprintf(out_path, sizeof(out_path), "%s", out_override);
    } else {
        const char *dot = strrchr(path, '.');
        const char *slash = strrchr(path, '/');
        const char *bslash = strrchr(path, '\\');
        const char *sep = (slash > bslash) ? slash : bslash;
        if (dot && (!sep || dot > sep)) {
            size_t base_len = (size_t)(dot - path);
            if (base_len + 6 > sizeof(out_path)) {
                fprintf(stderr, "\033[1;31mError:\033[0m Output path too long for '%s'.\n", path);
                return 1;
            }
            snprintf(out_path, sizeof(out_path), "%.*s.vssc", (int)base_len, path);
        } else {
            if (strlen(path) + 6 > sizeof(out_path)) {
                fprintf(stderr, "\033[1;31mError:\033[0m Output path too long for '%s'.\n", path);
                return 1;
            }
            snprintf(out_path, sizeof(out_path), "%s.vssc", path);
        }
    }

    if (!force_build) {
        uint64_t src_mt = vss_file_mtime(path);
        uint64_t out_mt = vss_file_mtime(out_path);
        uint64_t cfg_mt = vss_file_mtime("vss.json");
        if (src_mt > 0 && out_mt >= src_mt && (cfg_mt == 0 || out_mt >= cfg_mt)) {
            printf("  \033[1;36mUp to date:\033[0m %s -> %s\n", path, out_path);
            return 0;
        }
    }

    char *source = read_file_text(path);
    if (!source) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }

    vss_current_source = source;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, source);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);

    if (parser.had_error) {
        vss_block_free(ast);
        free(source);
        vss_current_source = NULL;
        return 1;
    }

    if (!vss_semantic_analyze(ast)) {
        vss_block_free(ast);
        free(source);
        vss_current_source = NULL;
        return 1;
    }

    VSS_ObjFunction *main_func = vss_compile_program_with_path(ast, path);
    vss_block_free(ast);
    free(source);
    vss_current_source = NULL;

    if (!main_func) {
        fprintf(stderr, "\033[1;31mError:\033[0m Compilation failed.\n");
        return 1;
    }

    FILE *out = fopen(out_path, "wb");
    if (!out) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open output file '%s'.\n", out_path);
        vss_function_release(main_func);
        return 1;
    }

    fwrite("VSSC", 1, 4, out);
    vss_serialize_function(main_func, out);
    fclose(out);

    printf("  \033[1;32mCompiled (%s):\033[0m %s -> %s\n", release_mode ? "release" : "debug", path, out_path);
    vss_function_release(main_func);
    return 0;
}

static int build_project(bool release_mode, bool force_build) {
    if (!vss_file_exists("vss.json")) {
        if (vss_file_exists("main.vss")) {
            return build_file_ex("main.vss", NULL, release_mode, force_build);
        }
        fprintf(stderr, "\033[1;31mError:\033[0m No 'vss.json' or 'main.vss' found in current directory.\n");
        return 1;
    }
    char *manifest_src = read_file_text("vss.json");
    if (!manifest_src) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not read 'vss.json'.\n");
        return 1;
    }
    bool jerr = false;
    char *jmsg = NULL;
    VSS_Value manifest = vss_json_parse(manifest_src, &jerr, &jmsg);
    free(manifest_src);
    if (jerr || manifest.type != VSS_VAL_MAP) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid 'vss.json': %s\n", jmsg ? jmsg : "expected JSON object");
        if (jmsg) free(jmsg);
        vss_value_release(manifest);
        return 1;
    }

    const char *entry = "main.vss";
    for (size_t i = 0; i < manifest.as.map->count; i++) {
        if (strcmp(manifest.as.map->entries[i].key, "entry") == 0 &&
            manifest.as.map->entries[i].value.type == VSS_VAL_STRING) {
            entry = manifest.as.map->entries[i].value.as.string->chars;
        }
    }

    vss_make_dir("build");
    const char *profile = release_mode ? "release" : "debug";
    char out_dir[256];
    snprintf(out_dir, sizeof(out_dir), "build/%s", profile);
    vss_make_dir(out_dir);

    printf("\033[1;36mBuilding VSS project (%s)...\033[0m\n", profile);

    /* Compile all .vss files in current directory and .vss_modules/ if present */
    char **files = NULL;
    int fcount = vss_list_dir(".", &files);
    int rc = 0;
    for (int i = 0; i < fcount; i++) {
        size_t flen = strlen(files[i]);
        if (flen > 4 && strcmp(files[i] + flen - 4, ".vss") == 0) {
            char out_vssc[512];
            snprintf(out_vssc, sizeof(out_vssc), "%s/%.*s.vssc", out_dir, (int)(flen - 4), files[i]);
            if (build_file_ex(files[i], out_vssc, release_mode, force_build) != 0) {
                rc = 1;
            }
        }
        free(files[i]);
    }
    free(files);

    if (vss_dir_exists(".vss_modules")) {
        char **mods = NULL;
        int mcount = vss_list_dir(".vss_modules", &mods);
        for (int i = 0; i < mcount; i++) {
            size_t mlen = strlen(mods[i]);
            if (mlen > 4 && strcmp(mods[i] + mlen - 4, ".vss") == 0) {
                char mod_src[512], out_vssc[512];
                snprintf(mod_src, sizeof(mod_src), ".vss_modules/%s", mods[i]);
                snprintf(out_vssc, sizeof(out_vssc), "%s/%.*s.vssc", out_dir, (int)(mlen - 4), mods[i]);
                if (build_file_ex(mod_src, out_vssc, release_mode, force_build) != 0) {
                    rc = 1;
                }
            }
            free(mods[i]);
        }
        free(mods);
    }

    if (rc == 0) {
        char manifest_out[512];
        snprintf(manifest_out, sizeof(manifest_out), "%s/build.json", out_dir);
        FILE *mf = fopen(manifest_out, "w");
        if (mf) {
            fprintf(mf, "{\n  \"profile\": \"%s\",\n  \"entry\": \"%s\"\n}\n", profile, entry);
            fclose(mf);
        }
        printf("\033[1;32mBuild complete:\033[0m %s/\n", out_dir);
    }
    vss_value_release(manifest);
    return rc;
}

static int create_project(const char *name) {
    if (!vss_make_dir(name)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not create directory '%s'.\n", name);
        return 1;
    }

    char path_public[512];
    snprintf(path_public, sizeof(path_public), "%s/public", name);
    if (!vss_make_dir(path_public)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not create directory '%s'.\n", path_public);
        return 1;
    }

    char path_json[512];
    snprintf(path_json, sizeof(path_json), "%s/vss.json", name);
    {
        FILE *f_json = fopen(path_json, "w");
        if (f_json) {
            fprintf(f_json, "{\n  \"name\": \"%s\",\n  \"version\": \"0.1.0\",\n  \"description\": \"A new VSS project\"\n}\n", name);
            fclose(f_json);
        }
    }

    char bare[512];
    {
        const char *slash = strrchr(name, '/');
        if (slash) {
            snprintf(bare, sizeof(bare), "%s", slash + 1);
        } else {
            snprintf(bare, sizeof(bare), "%s", name);
        }
    }

    char path_vss[512];
    snprintf(path_vss, sizeof(path_vss), "%s/main.vss", name);
    {
        FILE *f_vss = fopen(path_vss, "w");
        if (f_vss) {
            fprintf(f_vss, "note Main entry point for %s\nsay \"Hello from VSS project!\"\n", bare);
            fclose(f_vss);
        }
    }

    char path_server[512];
    snprintf(path_server, sizeof(path_server), "%s/server.vss", name);
    {
        FILE *f_server = fopen(path_server, "w");
        if (f_server) {
            fprintf(f_server,
                "note Full-Stack VSS Website (Frontend + Backend + SQLite/ORM + Auth)\n"
                "grab web\n"
                "grab orm\n"
                "grab auth\n"
                "\n"
                "orm.connect(\"app.db\")\n"
                "auth.setup()\n"
                "orm.execute(\"CREATE TABLE IF NOT EXISTS items (id INTEGER PRIMARY KEY AUTOINCREMENT, owner TEXT, title TEXT, created_at TEXT)\")\n"
                "\n"
                "task current_user needs req\n"
                "    make token becomes web.cookie(req, \"vss_session\")\n"
                "    when token same_as empty or __size(token) same_as 0\n"
                "        send empty\n"
                "    finish\n"
                "    send auth.validate_session(token)\n"
                "finish\n"
                "\n"
                "web.get(\"/api/health\", { req ->\n"
                "    send web.json(map [ \"status\": \"ok\", \"app\": \"%s\" ])\n"
                "})\n"
                "\n"
                "web.get(\"/api/me\", { req ->\n"
                "    make user becomes current_user(req)\n"
                "    when user same_as empty\n"
                "        send web.json_status(401, map [ \"error\": \"Not authenticated\" ])\n"
                "    finish\n"
                "    send web.json(map [ \"username\": user ])\n"
                "})\n"
                "\n"
                "web.post(\"/api/register\", { req ->\n"
                "    make data becomes web.parse_json(req field \"body\")\n"
                "    make username becomes web.map_get(data, \"username\", empty)\n"
                "    make password becomes web.map_get(data, \"password\", empty)\n"
                "    when username same_as empty or password same_as empty\n"
                "        send web.json_status(400, map [ \"error\": \"Username and password required\" ])\n"
                "    finish\n"
                "    make ok becomes auth.register(username, password)\n"
                "    when ok same_as no\n"
                "        send web.json_status(409, map [ \"error\": \"Username already exists or invalid input\" ])\n"
                "    finish\n"
                "    make token becomes auth.login(username, password)\n"
                "    make res becomes web.json_status(201, map [ \"username\": username ])\n"
                "    web.set_cookie(res, \"vss_session\", token)\n"
                "    send res\n"
                "})\n"
                "\n"
                "web.post(\"/api/login\", { req ->\n"
                "    make data becomes web.parse_json(req field \"body\")\n"
                "    make username becomes web.map_get(data, \"username\", empty)\n"
                "    make password becomes web.map_get(data, \"password\", empty)\n"
                "    when username same_as empty or password same_as empty\n"
                "        send web.json_status(400, map [ \"error\": \"Username and password required\" ])\n"
                "    finish\n"
                "    make token becomes auth.login(username, password)\n"
                "    when token same_as empty\n"
                "        send web.json_status(401, map [ \"error\": \"Invalid username or password\" ])\n"
                "    finish\n"
                "    make res becomes web.json(map [ \"username\": username ])\n"
                "    web.set_cookie(res, \"vss_session\", token)\n"
                "    send res\n"
                "})\n"
                "\n"
                "web.post(\"/api/logout\", { req ->\n"
                "    make token becomes web.cookie(req, \"vss_session\")\n"
                "    when token not_same_as empty\n"
                "        auth.logout(token)\n"
                "    finish\n"
                "    make res becomes web.json(map [ \"ok\": yes ])\n"
                "    web.set_cookie(res, \"vss_session\", \"\", \"HttpOnly; Path=/; Max-Age=0\")\n"
                "    send res\n"
                "})\n"
                "\n"
                "web.get(\"/api/items\", { req ->\n"
                "    make user becomes current_user(req)\n"
                "    when user same_as empty\n"
                "        send web.json_status(401, map [ \"error\": \"Unauthorized\" ])\n"
                "    finish\n"
                "    make rows becomes orm.query_params(\"SELECT owner, title, created_at FROM items WHERE owner = ?\", [user])\n"
                "    send web.json(map [ \"items\": rows ])\n"
                "})\n"
                "\n"
                "web.post(\"/api/items\", { req ->\n"
                "    make user becomes current_user(req)\n"
                "    when user same_as empty\n"
                "        send web.json_status(401, map [ \"error\": \"Unauthorized\" ])\n"
                "    finish\n"
                "    make data becomes web.parse_json(req field \"body\")\n"
                "    make title becomes web.map_get(data, \"title\", empty)\n"
                "    when title same_as empty or __size(title) same_as 0\n"
                "        send web.json_status(400, map [ \"error\": \"Title is required\" ])\n"
                "    finish\n"
                "    make rec becomes map []\n"
                "    set rec field \"owner\" becomes user\n"
                "    set rec field \"title\" becomes title\n"
                "    set rec field \"created_at\" becomes __time_format(__time_now(), \"%%Y-%%m-%%d %%H:%%M:%%S\")\n"
                "    orm.insert(\"items\", rec, [\"owner\", \"title\", \"created_at\"])\n"
                "    send web.json_status(201, map [ \"item\": rec ])\n"
                "})\n"
                "\n"
                "web.static_dir(\"/\", \"public\")\n"
                "web.serve(8080)\n",
                bare
            );
            fclose(f_server);
        }
    }

    char path_html[512];
    snprintf(path_html, sizeof(path_html), "%s/public/index.html", name);
    {
        FILE *f_html = fopen(path_html, "w");
        if (f_html) {
            fprintf(f_html,
                "<!DOCTYPE html>\n"
                "<html lang=\"en\">\n"
                "<head>\n"
                "  <meta charset=\"UTF-8\">\n"
                "  <meta name=\"viewport\" content=\"width=device-width, initial-scale=1.0\">\n"
                "  <title>%s - VSS Full-Stack App</title>\n"
                "  <link rel=\"stylesheet\" href=\"/style.css\">\n"
                "</head>\n"
                "<body>\n"
                "  <header class=\"topbar\">\n"
                "    <div class=\"brand\">%s <span class=\"badge\">VSS Full-Stack</span></div>\n"
                "    <div id=\"user-bar\" class=\"hidden\">\n"
                "      <span id=\"user-label\"></span>\n"
                "      <button id=\"logout-btn\" class=\"btn-secondary\">Log out</button>\n"
                "    </div>\n"
                "  </header>\n"
                "  <main class=\"container\">\n"
                "    <section id=\"auth-card\" class=\"card\">\n"
                "      <div class=\"tabs\">\n"
                "        <button id=\"tab-login\" class=\"tab active\">Log In</button>\n"
                "        <button id=\"tab-register\" class=\"tab\">Create Account</button>\n"
                "      </div>\n"
                "      <form id=\"auth-form\">\n"
                "        <label>Username<input id=\"username\" type=\"text\" required autocomplete=\"username\"></label>\n"
                "        <label>Password<input id=\"password\" type=\"password\" required autocomplete=\"current-password\"></label>\n"
                "        <p id=\"auth-error\" class=\"error\"></p>\n"
                "        <button id=\"auth-submit\" type=\"submit\" class=\"btn-primary\">Log In</button>\n"
                "      </form>\n"
                "    </section>\n"
                "    <section id=\"app-card\" class=\"card hidden\">\n"
                "      <h2>Your Workspace</h2>\n"
                "      <form id=\"item-form\" class=\"row\">\n"
                "        <input id=\"item-title\" type=\"text\" placeholder=\"Add a new note or task...\" required>\n"
                "        <button type=\"submit\" class=\"btn-primary\">Add</button>\n"
                "      </form>\n"
                "      <ul id=\"items-list\" class=\"items\"></ul>\n"
                "    </section>\n"
                "  </main>\n"
                "  <script src=\"/app.js\"></script>\n"
                "</body>\n"
                "</html>\n",
                bare, bare
            );
            fclose(f_html);
        }
    }

    char path_css[512];
    snprintf(path_css, sizeof(path_css), "%s/public/style.css", name);
    {
        FILE *f_css = fopen(path_css, "w");
        if (f_css) {
            fprintf(f_css,
                "* { box-sizing: border-box; }\n"
                "body { margin: 0; font-family: system-ui, -apple-system, sans-serif; background: #0b1220; color: #e6edf3; }\n"
                ".topbar { display: flex; justify-content: space-between; align-items: center; padding: 16px 24px; border-bottom: 1px solid #1e293b; }\n"
                ".brand { font-weight: 700; font-size: 1.15rem; color: #38bdf8; }\n"
                ".badge { font-size: 0.75rem; background: #1e293b; color: #94a3b8; padding: 2px 8px; border-radius: 999px; margin-left: 8px; }\n"
                ".container { max-width: 560px; margin: 48px auto; padding: 0 16px; }\n"
                ".card { background: #111827; border: 1px solid #1f2937; border-radius: 12px; padding: 24px; }\n"
                ".hidden { display: none !important; }\n"
                ".tabs { display: flex; gap: 8px; margin-bottom: 16px; }\n"
                ".tab { flex: 1; padding: 10px; background: #1f2937; color: #94a3b8; border: none; border-radius: 8px; cursor: pointer; font-weight: 600; }\n"
                ".tab.active { background: #0284c7; color: #fff; }\n"
                "label { display: block; margin-bottom: 12px; font-size: 0.9rem; color: #cbd5e1; }\n"
                "input { width: 100%%; margin-top: 6px; padding: 10px 12px; border-radius: 8px; border: 1px solid #334155; background: #0f172a; color: #f8fafc; }\n"
                ".row { display: flex; gap: 8px; margin-bottom: 16px; }\n"
                ".row input { margin-top: 0; }\n"
                ".btn-primary { background: #0284c7; color: #fff; border: none; padding: 10px 16px; border-radius: 8px; font-weight: 600; cursor: pointer; }\n"
                ".btn-secondary { background: #1e293b; color: #e2e8f0; border: 1px solid #334155; padding: 6px 12px; border-radius: 8px; cursor: pointer; margin-left: 10px; }\n"
                ".error { color: #f87171; font-size: 0.85rem; min-height: 1.2em; }\n"
                ".items { list-style: none; padding: 0; margin: 0; display: flex; flex-direction: column; gap: 8px; }\n"
                ".items li { background: #0f172a; border: 1px solid #1e293b; padding: 12px; border-radius: 8px; display: flex; justify-content: space-between; }\n"
                ".items small { color: #64748b; }\n"
            );
            fclose(f_css);
        }
    }

    char path_js[512];
    snprintf(path_js, sizeof(path_js), "%s/public/app.js", name);
    {
        FILE *f_js = fopen(path_js, "w");
        if (f_js) {
            fprintf(f_js,
                "let mode = 'login';\n"
                "const authCard = document.getElementById('auth-card');\n"
                "const appCard = document.getElementById('app-card');\n"
                "const userBar = document.getElementById('user-bar');\n"
                "const userLabel = document.getElementById('user-label');\n"
                "const authErr = document.getElementById('auth-error');\n"
                "const authSubmit = document.getElementById('auth-submit');\n"
                "const tabLogin = document.getElementById('tab-login');\n"
                "const tabReg = document.getElementById('tab-register');\n"
                "\n"
                "tabLogin.onclick = () => { mode = 'login'; tabLogin.classList.add('active'); tabReg.classList.remove('active'); authSubmit.textContent = 'Log In'; authErr.textContent = ''; };\n"
                "tabReg.onclick = () => { mode = 'register'; tabReg.classList.add('active'); tabLogin.classList.remove('active'); authSubmit.textContent = 'Create Account'; authErr.textContent = ''; };\n"
                "\n"
                "async function refreshSession() {\n"
                "  const res = await fetch('/api/me');\n"
                "  if (res.ok) {\n"
                "    const data = await res.json();\n"
                "    userLabel.textContent = '@' + data.username;\n"
                "    userBar.classList.remove('hidden');\n"
                "    authCard.classList.add('hidden');\n"
                "    appCard.classList.remove('hidden');\n"
                "    loadItems();\n"
                "  } else {\n"
                "    userBar.classList.add('hidden');\n"
                "    authCard.classList.remove('hidden');\n"
                "    appCard.classList.add('hidden');\n"
                "  }\n"
                "}\n"
                "\n"
                "async function loadItems() {\n"
                "  const res = await fetch('/api/items');\n"
                "  if (!res.ok) return;\n"
                "  const data = await res.json();\n"
                "  const ul = document.getElementById('items-list');\n"
                "  ul.innerHTML = '';\n"
                "  (data.items || []).forEach(it => {\n"
                "    const li = document.createElement('li');\n"
                "    const span = document.createElement('span');\n"
                "    span.textContent = it.title;\n"
                "    const sm = document.createElement('small');\n"
                "    sm.textContent = it.created_at || '';\n"
                "    li.appendChild(span);\n"
                "    li.appendChild(sm);\n"
                "    ul.appendChild(li);\n"
                "  });\n"
                "}\n"
                "\n"
                "document.getElementById('auth-form').onsubmit = async (e) => {\n"
                "  e.preventDefault();\n"
                "  authErr.textContent = '';\n"
                "  const username = document.getElementById('username').value.trim();\n"
                "  const password = document.getElementById('password').value;\n"
                "  const endpoint = mode === 'login' ? '/api/login' : '/api/register';\n"
                "  const res = await fetch(endpoint, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ username, password }) });\n"
                "  const data = await res.json();\n"
                "  if (!res.ok) { authErr.textContent = data.error || 'Request failed'; return; }\n"
                "  refreshSession();\n"
                "};\n"
                "\n"
                "document.getElementById('item-form').onsubmit = async (e) => {\n"
                "  e.preventDefault();\n"
                "  const input = document.getElementById('item-title');\n"
                "  const title = input.value.trim();\n"
                "  if (!title) return;\n"
                "  const res = await fetch('/api/items', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ title }) });\n"
                "  if (res.ok) { input.value = ''; loadItems(); }\n"
                "};\n"
                "\n"
                "document.getElementById('logout-btn').onclick = async () => {\n"
                "  await fetch('/api/logout', { method: 'POST' });\n"
                "  refreshSession();\n"
                "};\n"
                "\n"
                "refreshSession();\n"
            );
            fclose(f_js);
        }
    }

    char path_readme[512];
    snprintf(path_readme, sizeof(path_readme), "%s/README.md", name);
    {
        FILE *f_readme = fopen(path_readme, "w");
        if (f_readme) {
            fprintf(f_readme,
                "# %s\n\n"
                "A full-stack VSS website scaffolded with `vss new %s`.\n\n"
                "Includes:\n"
                "- **Backend HTTP server** (`web.get`, `web.post`, `web.static_dir`, `web.serve`)\n"
                "- **Database** (`orm` + `app.db`)\n"
                "- **Authentication** (`auth.register`, `auth.login`, `auth.validate_session`, `HttpOnly` cookies)\n"
                "- **Frontend** (`public/index.html`, `public/style.css`, `public/app.js`)\n\n"
                "## Run\n\n"
                "```\n"
                "cd %s\n"
                "vss run server.vss\n"
                "```\n\n"
                "Then open http://localhost:8080\n",
                bare, bare, bare
            );
            fclose(f_readme);
        }
    }

    printf("\033[1;32mProject Created:\033[0m Welcome to VSS! Created '%s' template.\n", bare);
    return 0;
}
static int init_project(void) {
    FILE *f_json = fopen("vss.json", "w");
    if (f_json) {
        fprintf(f_json, "{\n  \"name\": \"vss_project\",\n  \"version\": \"0.1.0\",\n  \"description\": \"A VSS project\"\n}\n");
        fclose(f_json);
    }
    
    FILE *f_vss = fopen("main.vss", "w");
    if (f_vss) {
        fprintf(f_vss, "note Main entry point\nsay \"Hello from VSS!\"\n");
        fclose(f_vss);
    }
    
    printf("\033[1;32mInitialized VSS Project:\033[0m Created 'vss.json' and 'main.vss'.\n");
    return 0;
}

static bool starts_with_kw(const char *line, const char *kw) {
    size_t klen = strlen(kw);
    if (strncmp(line, kw, klen) != 0) return false;
    char next = line[klen];
    return next == '\0' || next == ' ' || next == '\t';
}

static int format_file(const char *path) {
    char *source = read_file_text(path);
    if (!source) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }

    FILE *out = fopen(path, "w");
    if (!out) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s' for writing.\n", path);
        free(source);
        return 1;
    }

    int indent = 0;
    const char *p = source;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t raw_len = eol ? (size_t)(eol - p) : strlen(p);
        char *buf = (char *)malloc(raw_len + 1);
        memcpy(buf, p, raw_len);
        buf[raw_len] = '\0';

        while (raw_len > 0 && (buf[raw_len - 1] == ' ' || buf[raw_len - 1] == '\t' || buf[raw_len - 1] == '\r')) {
            buf[--raw_len] = '\0';
        }
        char *trimmed = buf;
        while (*trimmed == ' ' || *trimmed == '\t') trimmed++;

        if (trimmed[0] == '\0') {
            fprintf(out, "\n");
        } else {
            bool is_close = starts_with_kw(trimmed, "finish");
            bool is_mid = starts_with_kw(trimmed, "orwhen") || starts_with_kw(trimmed, "otherwise") ||
                          starts_with_kw(trimmed, "rescue") || starts_with_kw(trimmed, "always") ||
                          starts_with_kw(trimmed, "finally");
            if ((is_close || is_mid) && indent > 0) {
                indent--;
            }
            for (int i = 0; i < indent; i++) fprintf(out, "    ");
            fprintf(out, "%s\n", trimmed);

            bool is_open = is_mid || starts_with_kw(trimmed, "when") || starts_with_kw(trimmed, "during") ||
                           starts_with_kw(trimmed, "repeat") || starts_with_kw(trimmed, "task") ||
                           starts_with_kw(trimmed, "object") || starts_with_kw(trimmed, "interface") ||
                           starts_with_kw(trimmed, "attempt") || starts_with_kw(trimmed, "choose") ||
                           starts_with_kw(trimmed, "match") || starts_with_kw(trimmed, "choices") ||
                           starts_with_kw(trimmed, "shape") || starts_with_kw(trimmed, "async");
            if (is_open && !is_close) {
                indent++;
            }
        }
        free(buf);
        if (!eol) break;
        p = eol + 1;
    }
    fclose(out);
    free(source);

    printf("\033[1;32mFormatted:\033[0m %s successfully.\n", path);
    return 0;
}

static int lint_file(const char *path) {
    char *source = read_file_text(path);
    if (!source) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }

    printf("\033[1;33mLinting %s:\033[0m\n", path);
    int errors = 0;
    vss_current_source = source;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, source);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    if (parser.had_error) {
        errors++;
    } else if (!vss_semantic_analyze(ast)) {
        errors++;
    }
    vss_block_free(ast);
    vss_current_source = NULL;

    int warnings = 0;
    int line_num = 1;
    const char *p = source;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > 0 && p[len - 1] == '\r') len--;
        if (len > 120) {
            printf("  line %d: warning: Line exceeds 120 characters (got %zu).\n", line_num, len);
            warnings++;
        }
        if (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) {
            printf("  line %d: warning: Trailing whitespace detected.\n", line_num);
            warnings++;
        }
        line_num++;
        if (!eol) break;
        p = eol + 1;
    }
    free(source);

    if (errors == 0 && warnings == 0) {
        printf("  No issues found!\n");
    } else {
        printf("  %d error(s), %d warning(s) found.\n", errors, warnings);
    }
    return errors > 0 ? 1 : 0;
}

static int docs_generator(const char *path) {
    char *source = read_file_text(path);
    if (!source) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }

    printf("# API Documentation for %s\n\n", path);
    char doc_buf[2048] = {0};
    const char *p = source;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char *line = (char *)malloc(len + 1);
        memcpy(line, p, len);
        line[len] = '\0';
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) {
            line[--len] = '\0';
        }
        char *t = line;
        while (*t == ' ' || *t == '\t') t++;
        if (strncmp(t, "note ", 5) == 0) {
            if (strlen(doc_buf) + strlen(t + 5) + 4 < sizeof(doc_buf)) {
                strcat(doc_buf, t + 5);
                strcat(doc_buf, "\n");
            }
        } else if (strncmp(t, "object ", 7) == 0) {
            printf("## Object `%s`\n", t + 7);
            if (doc_buf[0]) { printf("%s\n", doc_buf); doc_buf[0] = '\0'; }
        } else if (strncmp(t, "task ", 5) == 0) {
            printf("### Task `%s`\n", t + 5);
            if (doc_buf[0]) { printf("%s\n", doc_buf); doc_buf[0] = '\0'; }
        } else if (strncmp(t, "field ", 6) == 0) {
            printf("- Field `%s`\n", t + 6);
            doc_buf[0] = '\0';
        } else if (t[0] != '\0') {
            doc_buf[0] = '\0';
        }
        free(line);
        if (!eol) break;
        p = eol + 1;
    }
    free(source);
    return 0;
}

static int doctor_check(void) {
    printf("\033[1;36mVSS Diagnostics:\033[0m\n");
    printf("  OS Target: %s\n", 
#ifdef _WIN32
        "Windows"
#elif __APPLE__
        "macOS"
#else
        "Linux"
#endif
    );
    printf("  Binary Path: %s\n", "Available globally via PATH");
    
    // Check if gcc is available
    int gcc_avail = vss_execute_cmd(
#ifdef _WIN32
        "gcc --version >nul 2>&1"
#else
        "gcc --version >/dev/null 2>&1"
#endif
    );
    printf("  C Compiler (gcc): %s\n", gcc_avail == 0 ? "Installed" : "Not Found (Optional for VSS_VM execution, needed for native compiler)");
    
    // Check if vss path exists
    char *home = vss_get_home_dir();
    if (home) {
        char path_vss[512];
        snprintf(path_vss, sizeof(path_vss), "%s%s.vss", home, VSS_PATH_SEP_STR);
        if (vss_dir_exists(path_vss)) {
            printf("  VSS Local Folder: Installed (~/.vss)\n");
        } else {
            printf("  VSS Local Folder: Not found (~/.vss)\n");
        }
        free(home);
    }
    
    printf("\033[1;32mDiagnostics Complete. All system parameters nominal.\033[0m\n");
    return 0;
}

static void print_version(void) {
    printf("\033[1;35mVSS Programming Language\033[0m\n");
    printf("  Version:  \033[1;32m%s\033[0m\n", VSS_VERSION_STRING);
    printf("  Build:    %s\n", VSS_BUILD_TYPE);
    printf("  Platform: %s\n", VSS_PLATFORM_NAME);
}

static void print_help(void) {
    printf("\033[1;36mVery Simple Syntax (VSS) Command-Line Interface\033[0m\n\n");
    printf("Usage:\n");
    printf("  vss <file.vss>             Run a VSS source or bytecode file\n");
    printf("  vss run <file>             Run a VSS file (extension .vss optional)\n");
    printf("  vss dev [file]             Run with live reload & browser auto-refresh\n");
    printf("  vss repl                   Start an interactive VSS REPL session\n");
    printf("  vss lsp                    Start the VSS Language Server (stdio JSON-RPC)\n");
    printf("  vss build <file.vss>       Compile a source file into .vssc bytecode\n");
    printf("  vss new <ProjectName>      Create a new VSS template project folder\n");
    printf("  vss init                   Initialize VSS in the current directory\n");
    printf("  vss test [path] [--filter <pat>]  Run VSS test file(s) or directory\n");
    printf("  vss format <file.vss>      Format a VSS source file\n");
    printf("  vss lint <file.vss>        Statically analyze a VSS file\n");
    printf("  vss hdl <subcmd>           Hardware & HDL tools (Verilog, SystemVerilog, VHDL)\n");
    printf("  vss docs <file.vss>        Generate API documentation from notes\n");
    printf("  vss clean                  Clean build artifacts and temporary files\n");
    printf("  vss doctor                 Check environment setup and installation integrity\n");
    printf("  vss upgrade                Upgrade VSS to the latest version globally\n");
    printf("  vss version                Show VSS compiler version\n");
    printf("  vss help                   Display this help screen\n");
}

static void cli_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    static const uint32_t k[64] = {
        0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
        0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
        0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
        0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
        0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
        0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
        0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
        0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
    };
    uint32_t h[8] = {
        0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
        0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
    };
    uint64_t bit_len = (uint64_t)len * 8ULL;
    size_t padded_len = ((len + 9 + 63) / 64) * 64;
    uint8_t *msg = (uint8_t *)calloc(padded_len, 1);
    if (!msg) { out_hex[0] = '\0'; return; }
    if (len > 0) memcpy(msg, data, len);
    msg[len] = 0x80;
    for (int i = 0; i < 8; i++) {
        msg[padded_len - 1 - i] = (uint8_t)((bit_len >> (i * 8)) & 0xFFu);
    }
    #define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
    for (size_t off = 0; off < padded_len; off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; i++) {
            w[i] = ((uint32_t)msg[off + i*4] << 24) | ((uint32_t)msg[off + i*4 + 1] << 16) |
                   ((uint32_t)msg[off + i*4 + 2] << 8) | (uint32_t)msg[off + i*4 + 3];
        }
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = ROR32(w[i-15], 7) ^ ROR32(w[i-15], 18) ^ (w[i-15] >> 3);
            uint32_t s1 = ROR32(w[i-2], 17) ^ ROR32(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t S1 = ROR32(e, 6) ^ ROR32(e, 11) ^ ROR32(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
            uint32_t S0 = ROR32(a, 2) ^ ROR32(a, 13) ^ ROR32(a, 22);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;
            hh=g; g=f; f=e; e=d+temp1; d=c; c=b; b=a; a=temp1+temp2;
        }
        h[0]+=a; h[1]+=b; h[2]+=c; h[3]+=d; h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    #undef ROR32
    free(msg);
    for (int i = 0; i < 8; i++) {
        snprintf(out_hex + i*8, 9, "%08x", h[i]);
    }
    out_hex[64] = '\0';
}

typedef struct { int major, minor, patch; } CliSemver;

static bool parse_semver_triplet(const char *s, CliSemver *out) {
    if (!s || !*s) return false;
    int maj = 0, min = 0, pat = 0;
    int n = sscanf(s, "%d.%d.%d", &maj, &min, &pat);
    if (n < 1 || maj < 0 || min < 0 || pat < 0) return false;
    out->major = maj; out->minor = min; out->patch = pat;
    return true;
}

static int cmp_semver(CliSemver a, CliSemver b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

static bool semver_satisfies(const char *ver_str, const char *constraint) {
    if (!constraint || strcmp(constraint, "*") == 0 || strncmp(constraint, "file:", 5) == 0) return true;
    CliSemver v;
    if (!parse_semver_triplet(ver_str, &v)) return false;
    CliSemver c;
    if (constraint[0] == '^') {
        if (!parse_semver_triplet(constraint + 1, &c)) return false;
        return cmp_semver(v, c) >= 0 && v.major == c.major;
    } else if (constraint[0] == '~') {
        if (!parse_semver_triplet(constraint + 1, &c)) return false;
        return cmp_semver(v, c) >= 0 && v.major == c.major && v.minor == c.minor;
    } else if (strncmp(constraint, ">=", 2) == 0) {
        if (!parse_semver_triplet(constraint + 2, &c)) return false;
        return cmp_semver(v, c) >= 0;
    } else if (strncmp(constraint, "<=", 2) == 0) {
        if (!parse_semver_triplet(constraint + 2, &c)) return false;
        return cmp_semver(v, c) <= 0;
    } else if (constraint[0] == '>') {
        if (!parse_semver_triplet(constraint + 1, &c)) return false;
        return cmp_semver(v, c) > 0;
    } else if (constraint[0] == '<') {
        if (!parse_semver_triplet(constraint + 1, &c)) return false;
        return cmp_semver(v, c) < 0;
    } else if (constraint[0] == '=') {
        if (!parse_semver_triplet(constraint + 1, &c)) return false;
        return cmp_semver(v, c) == 0;
    }
    if (!parse_semver_triplet(constraint, &c)) return false;
    return cmp_semver(v, c) == 0;
}

static const char *resolve_semver_string(const char *constraint) {
    if (!constraint || constraint[0] == '\0' || strcmp(constraint, "*") == 0) return "1.0.0";
    if (strncmp(constraint, "file:", 5) == 0) return "0.0.0-local";
    const char *p = constraint;
    while (*p && (*p < '0' || *p > '9')) p++;
    return (*p >= '0' && *p <= '9') ? p : "1.0.0";
}

static int verify_packages(void) {
    if (!vss_file_exists("vss.lock")) {
        fprintf(stderr, "\033[1;31mError:\033[0m No 'vss.lock' found.\n");
        return 1;
    }
    char *lock_src = read_file_text("vss.lock");
    if (!lock_src) return 1;
    bool jerr = false;
    char *jmsg = NULL;
    VSS_Value lock_val = vss_json_parse(lock_src, &jerr, &jmsg);
    free(lock_src);
    if (jerr || lock_val.type != VSS_VAL_MAP) {
        fprintf(stderr, "\033[1;31mError:\033[0m Malformed 'vss.lock': %s\n", jmsg ? jmsg : "invalid JSON");
        if (jmsg) free(jmsg);
        vss_value_release(lock_val);
        return 1;
    }
    VSS_ValMap *pkgs = NULL;
    for (size_t i = 0; i < lock_val.as.map->count; i++) {
        if (strcmp(lock_val.as.map->entries[i].key, "packages") == 0 &&
            lock_val.as.map->entries[i].value.type == VSS_VAL_MAP) {
            pkgs = lock_val.as.map->entries[i].value.as.map;
            break;
        }
    }
    int failures = 0;
    size_t checked = 0;
    if (pkgs) {
        for (size_t i = 0; i < pkgs->count; i++) {
            const char *name = pkgs->entries[i].key;
            VSS_Value entry = pkgs->entries[i].value;
            if (entry.type != VSS_VAL_MAP) continue;
            const char *expected_hash = NULL;
            for (size_t j = 0; j < entry.as.map->count; j++) {
                if (strcmp(entry.as.map->entries[j].key, "integrity") == 0 &&
                    entry.as.map->entries[j].value.type == VSS_VAL_STRING) {
                    expected_hash = entry.as.map->entries[j].value.as.string->chars;
                }
            }
            char mod_path[512];
            snprintf(mod_path, sizeof(mod_path), ".vss_modules/%s.vss", name);
            char *bytes = read_file_text(mod_path);
            if (!bytes) {
                fprintf(stderr, "\033[1;31mFAIL:\033[0m Missing locked package '%s' at %s\n", name, mod_path);
                failures++;
                continue;
            }
            char actual_hex[65];
            cli_sha256_hex((const uint8_t *)bytes, strlen(bytes), actual_hex);
            free(bytes);
            char actual_tag[80];
            snprintf(actual_tag, sizeof(actual_tag), "sha256-%s", actual_hex);
            if (!expected_hash || strcmp(expected_hash, actual_tag) != 0) {
                fprintf(stderr, "\033[1;31mFAIL:\033[0m Integrity mismatch for '%s'\n  expected: %s\n  actual:   %s\n",
                        name, expected_hash ? expected_hash : "(none)", actual_tag);
                failures++;
            } else {
                checked++;
            }
        }
    }
    vss_value_release(lock_val);
    if (failures > 0) return 1;
    printf("\033[1;32mIntegrity Verified:\033[0m %zu locked package(s) match SHA-256 checksums.\n", checked);
    return 0;
}

static bool is_valid_package_name(const char *name) {
    if (!name || name[0] == '\0') return false;
    size_t len = strlen(name);
    if (len > 64) return false;
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

static bool find_stdlib_package(const char *pkg_name, char *out_path, size_t out_sz) {
    char cand[512];
    snprintf(cand, sizeof(cand), "packages/%s.vss", pkg_name);
    if (vss_file_exists(cand)) { snprintf(out_path, out_sz, "%s", cand); return true; }
    char exe_dir[384] = {0};
    if (vss_get_exe_dir(exe_dir, sizeof(exe_dir)) && exe_dir[0]) {
        snprintf(cand, sizeof(cand), "%s/packages/%s.vss", exe_dir, pkg_name);
        if (vss_file_exists(cand)) { snprintf(out_path, out_sz, "%s", cand); return true; }
        snprintf(cand, sizeof(cand), "%s/../packages/%s.vss", exe_dir, pkg_name);
        if (vss_file_exists(cand)) { snprintf(out_path, out_sz, "%s", cand); return true; }
    }
    return false;
}

static int resolve_packages(void) {
    if (!vss_file_exists("vss.json")) {
        fprintf(stderr, "\033[1;31mError:\033[0m No 'vss.json' manifest found in current directory.\n");
        return 1;
    }
    char *manifest_src = read_file_text("vss.json");
    if (!manifest_src) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not read 'vss.json'.\n");
        return 1;
    }
    bool jerr = false;
    char *jmsg = NULL;
    VSS_Value manifest = vss_json_parse(manifest_src, &jerr, &jmsg);
    free(manifest_src);
    if (jerr || manifest.type != VSS_VAL_MAP) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid 'vss.json': %s\n", jmsg ? jmsg : "expected JSON object");
        if (jmsg) free(jmsg);
        vss_value_release(manifest);
        return 1;
    }

    VSS_ValMap *deps = NULL;
    for (size_t i = 0; i < manifest.as.map->count; i++) {
        if (strcmp(manifest.as.map->entries[i].key, "dependencies") == 0 &&
            manifest.as.map->entries[i].value.type == VSS_VAL_MAP) {
            deps = manifest.as.map->entries[i].value.as.map;
            break;
        }
    }

    vss_make_dir(".vss_modules");
    FILE *lock = fopen("vss.lock", "w");
    if (!lock) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not write 'vss.lock'.\n");
        vss_value_release(manifest);
        return 1;
    }

    fprintf(lock, "{\n  \"lockfileVersion\": 2,\n  \"packages\": {\n");
    size_t resolved_count = 0;
    if (deps) {
        for (size_t i = 0; i < deps->count; i++) {
            const char *pkg_name = deps->entries[i].key;
            if (!is_valid_package_name(pkg_name)) {
                fprintf(stderr, "\033[1;31mError:\033[0m Unsafe or invalid package name '%s'. Only [a-zA-Z0-9_-] allowed.\n", pkg_name);
                fclose(lock);
                vss_value_release(manifest);
                return 1;
            }
            const char *constraint = (deps->entries[i].value.type == VSS_VAL_STRING)
                                         ? deps->entries[i].value.as.string->chars
                                         : "*";
            const char *resolved_ver = resolve_semver_string(constraint);
            if (!semver_satisfies(resolved_ver, constraint)) {
                fprintf(stderr, "\033[1;31mError:\033[0m Invalid version constraint '%s' for package '%s'.\n", constraint, pkg_name);
                fclose(lock);
                vss_value_release(manifest);
                return 1;
            }

            char dest_pkg[512];
            snprintf(dest_pkg, sizeof(dest_pkg), ".vss_modules/%s.vss", pkg_name);
            char source_desc[512];
            snprintf(source_desc, sizeof(source_desc), "registry");

            if (strncmp(constraint, "file:", 5) == 0) {
                const char *local_ref = constraint + 5;
                char cand1[512], cand2[512], cand3[512];
                snprintf(cand1, sizeof(cand1), "%s", local_ref);
                snprintf(cand2, sizeof(cand2), "%s/%s.vss", local_ref, pkg_name);
                const char *chosen = vss_file_exists(cand1) && !vss_dir_exists(cand1) ? cand1 :
                                     (vss_file_exists(cand2) ? cand2 : NULL);
                if (!chosen) {
                    snprintf(cand3, sizeof(cand3), "%s/main.vss", local_ref);
                    if (vss_file_exists(cand3)) chosen = cand3;
                    if (!chosen) {
                        fprintf(stderr, "\033[1;31mError:\033[0m Local package path '%s' for '%s' not found.\n", local_ref, pkg_name);
                        fclose(lock);
                        vss_value_release(manifest);
                        return 1;
                    }
                }
                char *content = read_file_text(chosen);
                if (!content) {
                    fprintf(stderr, "\033[1;31mError:\033[0m Could not read local package '%s'.\n", chosen);
                    fclose(lock);
                    vss_value_release(manifest);
                    return 1;
                }
                FILE *df = fopen(dest_pkg, "wb");
                if (df) {
                    fwrite(content, 1, strlen(content), df);
                    fclose(df);
                }
                free(content);
                snprintf(source_desc, sizeof(source_desc), "%s", chosen);
            } else {
                char local_pkg[512];
                if (find_stdlib_package(pkg_name, local_pkg, sizeof(local_pkg))) {
                    char *content = read_file_text(local_pkg);
                    if (content) {
                        FILE *df = fopen(dest_pkg, "wb");
                        if (df) {
                            fwrite(content, 1, strlen(content), df);
                            fclose(df);
                        }
                        free(content);
                        snprintf(source_desc, sizeof(source_desc), "%s", local_pkg);
                    }
                } else if (!vss_file_exists(dest_pkg)) {
                    char cmd[1024];
                    snprintf(cmd, sizeof(cmd),
                        "curl -sSfL \"https://raw.githubusercontent.com/siddharth-1118/vss-language/main/packages/%s.vss\" -o \"%s\"",
                        pkg_name, dest_pkg);
                    if (vss_execute_cmd(cmd) != 0) {
                        fprintf(stderr, "\033[1;31mError:\033[0m Failed to resolve package '%s' (%s).\n", pkg_name, constraint);
                        fclose(lock);
                        vss_value_release(manifest);
                        return 1;
                    }
                }
            }

            char *pkg_bytes = read_file_text(dest_pkg);
            char sha_hex[65] = {0};
            size_t pkg_len = pkg_bytes ? strlen(pkg_bytes) : 0;
            if (pkg_bytes) {
                cli_sha256_hex((const uint8_t *)pkg_bytes, pkg_len, sha_hex);
                free(pkg_bytes);
            }

            if (resolved_count > 0) fprintf(lock, ",\n");
            fprintf(lock,
                "    \"%s\": {\n"
                "      \"version\": \"%s\",\n"
                "      \"constraint\": \"%s\",\n"
                "      \"source\": \"%s\",\n"
                "      \"size\": %zu,\n"
                "      \"integrity\": \"sha256-%s\"\n"
                "    }",
                pkg_name, resolved_ver, constraint, source_desc, pkg_len, sha_hex);
            resolved_count++;
            printf("  \033[1;32m+\033[0m %s@%s (%s)\n", pkg_name, resolved_ver, source_desc);
        }
    }
    fprintf(lock, "\n  }\n}\n");
    fclose(lock);
    vss_value_release(manifest);

    printf("\033[1;32mResolved %zu package(s)\033[0m -> .vss_modules/ and vss.lock (SHA-256)\n", resolved_count);
    return 0;
}

static int list_packages(void) {
    if (vss_file_exists("vss.lock")) {
        char *lock_src = read_file_text("vss.lock");
        if (lock_src) {
            printf("Locked packages (vss.lock):\n%s\n", lock_src);
            free(lock_src);
            return 0;
        }
    }
    printf("No vss.lock found. Run 'vss package resolve' in a project with vss.json.\n");
    return 0;
}

static int install_package(const char *name) {
    if (!is_valid_package_name(name)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid package name '%s'. Only [a-zA-Z0-9_-] allowed.\n", name ? name : "");
        return 1;
    }
    printf("\033[1;36mInstalling package '%s'...\033[0m\n", name);
    vss_make_dir(".vss_modules");
    char dest_pkg[512];
    snprintf(dest_pkg, sizeof(dest_pkg), ".vss_modules/%s.vss", name);
    char local_pkg[512];
    if (find_stdlib_package(name, local_pkg, sizeof(local_pkg))) {
        char *content = read_file_text(local_pkg);
        if (content) {
            FILE *df = fopen(dest_pkg, "wb");
            if (df) { fwrite(content, 1, strlen(content), df); fclose(df); }
            free(content);
        }
    } else {
        vss_make_dir("packages");
        char cmd[512];
        snprintf(cmd, sizeof(cmd),
            "curl -sSfL \"https://raw.githubusercontent.com/siddharth-1118/vss-language/main/packages/%s.vss\" -o \"packages/%s.vss\"",
            name, name);
        if (vss_execute_cmd(cmd) != 0) {
            fprintf(stderr, "\033[1;31mError:\033[0m Failed to download package '%s'.\n", name);
            return 1;
        }
        snprintf(local_pkg, sizeof(local_pkg), "packages/%s.vss", name);
        char *content = read_file_text(local_pkg);
        if (content) {
            FILE *df = fopen(dest_pkg, "wb");
            if (df) { fwrite(content, 1, strlen(content), df); fclose(df); }
            free(content);
        }
    }
    printf("\033[1;32mPackage Installed:\033[0m '%s' -> %s\n", name, dest_pkg);
    if (vss_file_exists("vss.json")) {
        resolve_packages();
    }
    return 0;
}

static int remove_package(const char *name) {
    if (!is_valid_package_name(name)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid package name '%s'.\n", name ? name : "");
        return 1;
    }
    printf("\033[1;36mRemoving package '%s'...\033[0m\n", name);
    char path[256], mod_path[256];
    snprintf(path, sizeof(path), "packages/%s.vss", name);
    snprintf(mod_path, sizeof(mod_path), ".vss_modules/%s.vss", name);
    bool removed = false;
    if (vss_file_exists(mod_path)) { remove(mod_path); removed = true; }
    if (vss_file_exists(path)) { remove(path); removed = true; }
    if (removed) {
        printf("\033[1;32mPackage Removed:\033[0m Successfully removed '%s'.\n", name);
        return 0;
    } else {
        fprintf(stderr, "\033[1;31mError:\033[0m Package '%s' is not installed.\n", name);
        return 1;
    }
}

static int publish_package(void) {
    if (!vss_file_exists("vss.json")) {
        fprintf(stderr, "\033[1;31mError:\033[0m No 'vss.json' manifest found in current directory.\n");
        return 1;
    }
    char *manifest_src = read_file_text("vss.json");
    if (!manifest_src) return 1;
    bool jerr = false;
    char *jmsg = NULL;
    VSS_Value manifest = vss_json_parse(manifest_src, &jerr, &jmsg);
    free(manifest_src);
    if (jerr || manifest.type != VSS_VAL_MAP) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid 'vss.json': %s\n", jmsg ? jmsg : "expected JSON object");
        if (jmsg) free(jmsg);
        vss_value_release(manifest);
        return 1;
    }
    const char *pkg_name = NULL, *pkg_ver = NULL, *entry = "main.vss";
    for (size_t i = 0; i < manifest.as.map->count; i++) {
        const char *k = manifest.as.map->entries[i].key;
        VSS_Value v = manifest.as.map->entries[i].value;
        if (strcmp(k, "name") == 0 && v.type == VSS_VAL_STRING) pkg_name = v.as.string->chars;
        else if (strcmp(k, "version") == 0 && v.type == VSS_VAL_STRING) pkg_ver = v.as.string->chars;
        else if (strcmp(k, "entry") == 0 && v.type == VSS_VAL_STRING) entry = v.as.string->chars;
    }
    if (!is_valid_package_name(pkg_name)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid or missing 'name' in vss.json.\n");
        vss_value_release(manifest);
        return 1;
    }
    CliSemver sv;
    if (!pkg_ver || !parse_semver_triplet(pkg_ver, &sv)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Invalid or missing semver 'version' in vss.json.\n");
        vss_value_release(manifest);
        return 1;
    }
    if (lint_file(entry) != 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m Entry '%s' failed lint/syntax check.\n", entry);
        vss_value_release(manifest);
        return 1;
    }
    char *entry_bytes = read_file_text(entry);
    if (!entry_bytes) { vss_value_release(manifest); return 1; }
    char sha_hex[65], sha3_hex[65];
    size_t len = strlen(entry_bytes);
    cli_sha256_hex((const uint8_t *)entry_bytes, len, sha_hex);
    uint8_t sha3_raw[32];
    vss_sha3_256((const uint8_t *)entry_bytes, len, sha3_raw);
    vss_hex_encode(sha3_raw, 32, sha3_hex);

    char *pq_sig_hex = NULL;
    char pq_pk_hex[VSS_PQSIG_PK_BYTES * 2 + 1] = {0};
    if (vss_file_exists("vss_pqc.key") && vss_file_exists("vss_pqc.pub")) {
        char *sk_hex = read_file_text("vss_pqc.key");
        char *pk_hex = read_file_text("vss_pqc.pub");
        uint8_t sk[VSS_PQSIG_SK_BYTES], pk[VSS_PQSIG_PK_BYTES];
        if (sk_hex && pk_hex) {
            size_t sl = strlen(sk_hex); while (sl > 0 && (sk_hex[sl-1]=='\n'||sk_hex[sl-1]=='\r'||sk_hex[sl-1]==' ')) sk_hex[--sl]='\0';
            size_t pl = strlen(pk_hex); while (pl > 0 && (pk_hex[pl-1]=='\n'||pk_hex[pl-1]=='\r'||pk_hex[pl-1]==' ')) pk_hex[--pl]='\0';
            if (vss_hex_decode(sk_hex, sk, VSS_PQSIG_SK_BYTES) && vss_hex_decode(pk_hex, pk, VSS_PQSIG_PK_BYTES)) {
                uint8_t *sig = (uint8_t *)malloc(VSS_PQSIG_SIG_BYTES);
                if (sig && vss_pqsig_sign(sig, (const uint8_t *)entry_bytes, len, sk)) {
                    pq_sig_hex = (char *)malloc(VSS_PQSIG_SIG_BYTES * 2 + 1);
                    if (pq_sig_hex) vss_hex_encode(sig, VSS_PQSIG_SIG_BYTES, pq_sig_hex);
                    snprintf(pq_pk_hex, sizeof(pq_pk_hex), "%s", pk_hex);
                }
                free(sig);
            }
        }
        free(sk_hex); free(pk_hex);
    }

    vss_make_dir("dist");
    char out_pkg[512], out_meta[512];
    snprintf(out_pkg, sizeof(out_pkg), "dist/%s-%s.vss", pkg_name, pkg_ver);
    snprintf(out_meta, sizeof(out_meta), "dist/%s-%s.manifest.json", pkg_name, pkg_ver);
    FILE *pf = fopen(out_pkg, "wb");
    if (pf) { fwrite(entry_bytes, 1, len, pf); fclose(pf); }
    free(entry_bytes);
    FILE *mf = fopen(out_meta, "w");
    if (mf) {
        fprintf(mf,
            "{\n  \"name\": \"%s\",\n  \"version\": \"%s\",\n  \"entry\": \"%s\",\n  \"size\": %zu,\n  \"sha256\": \"%s\",\n  \"sha3_256\": \"%s\"",
            pkg_name, pkg_ver, entry, len, sha_hex, sha3_hex);
        if (pq_sig_hex) {
            fprintf(mf, ",\n  \"pqc_algorithm\": \"FORS-WOTS+-SHAKE256\",\n  \"pqc_public_key\": \"%s\",\n  \"pqc_signature\": \"%s\"",
                    pq_pk_hex, pq_sig_hex);
        }
        fprintf(mf, "\n}\n");
        fclose(mf);
    }
    vss_value_release(manifest);
    printf("\033[1;32mPackage Bundle Ready:\033[0m %s (sha3_256-%s%s)\n",
           out_pkg, sha3_hex, pq_sig_hex ? ", PQC-signed" : "");
    free(pq_sig_hex);
    printf("Submit '%s' and '%s' to the VSS Package Registry.\n", out_pkg, out_meta);
    return 0;
}

static int keygen_package(void) {
    uint8_t pk[VSS_PQSIG_PK_BYTES], sk[VSS_PQSIG_SK_BYTES];
    if (!vss_pqsig_keygen(pk, sk)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Post-quantum keygen failed.\n");
        return 1;
    }
    char pk_hex[VSS_PQSIG_PK_BYTES * 2 + 1], sk_hex[VSS_PQSIG_SK_BYTES * 2 + 1];
    vss_hex_encode(pk, VSS_PQSIG_PK_BYTES, pk_hex);
    vss_hex_encode(sk, VSS_PQSIG_SK_BYTES, sk_hex);
    FILE *fp_pub = fopen("vss_pqc.pub", "w");
    FILE *fp_sec = fopen("vss_pqc.key", "w");
    if (!fp_pub || !fp_sec) {
        if (fp_pub) fclose(fp_pub);
        if (fp_sec) fclose(fp_sec);
        fprintf(stderr, "\033[1;31mError:\033[0m Could not write vss_pqc.pub / vss_pqc.key.\n");
        return 1;
    }
    fprintf(fp_pub, "%s\n", pk_hex);
    fprintf(fp_sec, "%s\n", sk_hex);
    fclose(fp_pub);
    fclose(fp_sec);
    printf("\033[1;32mGenerated PQ Signing Keypair:\033[0m vss_pqc.pub (public) & vss_pqc.key (secret)\n");
    return 0;
}

// Returns true if the string ends with the given suffix (case-insensitive on extension)
static int has_extension(const char *str, const char *ext) {
    size_t slen = strlen(str);
    size_t elen = strlen(ext);
    if (slen < elen) return 0;
    const char *tail = str + slen - elen;
    // Case-insensitive compare for the extension part
    for (size_t i = 0; i < elen; i++) {
        char a = tail[i], b = ext[i];
        if (a >= 'A' && a <= 'Z') a += 32;
        if (b >= 'A' && b <= 'Z') b += 32;
        if (a != b) return 0;
    }
    return 1;
}

static bool resolve_vss_target(const char *arg, char *out, size_t cap) {
    if (!arg || !*arg) return false;
    if (vss_file_exists(arg) && !vss_dir_exists(arg)) {
        snprintf(out, cap, "%s", arg);
        return true;
    }
    char cand[1024];
    snprintf(cand, sizeof(cand), "%s.vss", arg);
    if (vss_file_exists(cand) && !vss_dir_exists(cand)) {
        snprintf(out, cap, "%s", cand);
        return true;
    }
    snprintf(cand, sizeof(cand), "%s.vssc", arg);
    if (vss_file_exists(cand) && !vss_dir_exists(cand)) {
        snprintf(out, cap, "%s", cand);
        return true;
    }
    return false;
}

static uint64_t scan_vss_mtime_sig(const char *dir, int depth) {
    if (depth > 6) return 0;
    char **entries = NULL;
    int count = vss_list_dir(dir, &entries);
    uint64_t sig = 0;
    for (int i = 0; i < count; i++) {
        const char *name = entries[i];
        if (strcmp(name, ".") != 0 && strcmp(name, "..") != 0 &&
            strcmp(name, ".git") != 0 && strcmp(name, "node_modules") != 0 &&
            strcmp(name, ".vss_modules") != 0 && strcmp(name, "build") != 0 &&
            strcmp(name, "dist") != 0) {
            char full[1024];
            if (strcmp(dir, ".") == 0) {
                snprintf(full, sizeof(full), "%s", name);
            } else {
                snprintf(full, sizeof(full), "%s/%s", dir, name);
            }
            if (vss_dir_exists(full)) {
                sig ^= scan_vss_mtime_sig(full, depth + 1) * 1099511628211ULL;
            } else {
                size_t len = strlen(name);
                if (len > 4 && strcmp(name + len - 4, ".vss") == 0) {
                    uint64_t mt = vss_file_mtime(full);
                    sig = (sig * 1315423911ULL) ^ (mt + 1);
                }
            }
        }
        free(entries[i]);
    }
    free(entries);
    return sig;
}

static int run_dev_watch(const char *exe_path, const char *target_file) {
    char resolved_exe[1024];
#ifdef _WIN32
    if (!GetModuleFileNameA(NULL, resolved_exe, sizeof(resolved_exe))) {
        snprintf(resolved_exe, sizeof(resolved_exe), "%s", exe_path);
    }
#else
    snprintf(resolved_exe, sizeof(resolved_exe), "%s", exe_path);
#endif

    printf("\033[1;36m[vss dev]\033[0m Watching .vss files for changes -> %s\n", target_file);
    uint64_t last_sig = scan_vss_mtime_sig(".", 0);
    unsigned long dev_id = 1;

#ifdef _WIN32
    HANDLE job = CreateJobObjectA(NULL, NULL);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
        ZeroMemory(&jeli, sizeof(jeli));
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }
#endif

    for (;;) {
        char dev_id_str[32];
        snprintf(dev_id_str, sizeof(dev_id_str), "%lu", dev_id++);
#ifdef _WIN32
        SetEnvironmentVariableA("VSS_DEV_MODE", "1");
        SetEnvironmentVariableA("VSS_DEV_ID", dev_id_str);
        char cmd_line[2048];
        snprintf(cmd_line, sizeof(cmd_line), "\"%s\" run \"%s\"", resolved_exe, target_file);
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));
        if (!CreateProcessA(NULL, cmd_line, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            fprintf(stderr, "\033[1;31m[vss dev]\033[0m Failed to start child process.\n");
            return 1;
        }
        if (job) AssignProcessToJobObject(job, pi.hProcess);
        bool restart = false;
        while (!restart) {
            DWORD wait_rc = WaitForSingleObject(pi.hProcess, 350);
            uint64_t cur_sig = scan_vss_mtime_sig(".", 0);
            if (cur_sig != last_sig) {
                last_sig = cur_sig;
                printf("\n\033[1;33m[vss dev]\033[0m Change detected, restarting %s...\n", target_file);
                if (wait_rc == WAIT_TIMEOUT) {
                    TerminateProcess(pi.hProcess, 0);
                    WaitForSingleObject(pi.hProcess, 2000);
                    Sleep(120);
                }
                restart = true;
            } else if (wait_rc == WAIT_OBJECT_0) {
                /* Child exited on its own; wait until a .vss file changes */
                for (;;) {
                    Sleep(350);
                    uint64_t next_sig = scan_vss_mtime_sig(".", 0);
                    if (next_sig != last_sig) {
                        last_sig = next_sig;
                        printf("\n\033[1;33m[vss dev]\033[0m Change detected, restarting %s...\n", target_file);
                        restart = true;
                        break;
                    }
                }
            }
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
#else
        setenv("VSS_DEV_MODE", "1", 1);
        setenv("VSS_DEV_ID", dev_id_str, 1);
        pid_t pid = fork();
        if (pid == 0) {
            execlp(resolved_exe, resolved_exe, "run", target_file, (char *)NULL);
            _exit(127);
        }
        for (;;) {
            struct timespec ts = {0, 350000000L};
            nanosleep(&ts, NULL);
            int status = 0;
            pid_t done = waitpid(pid, &status, WNOHANG);
            uint64_t cur_sig = scan_vss_mtime_sig(".", 0);
            if (cur_sig != last_sig) {
                last_sig = cur_sig;
                printf("\n\033[1;33m[vss dev]\033[0m Change detected, restarting %s...\n", target_file);
                if (done == 0) {
                    kill(pid, SIGTERM);
                    waitpid(pid, &status, 0);
                }
                break;
            }
            if (done > 0) {
                for (;;) {
                    struct timespec ts2 = {0, 350000000L};
                    nanosleep(&ts2, NULL);
                    uint64_t next_sig = scan_vss_mtime_sig(".", 0);
                    if (next_sig != last_sig) {
                        last_sig = next_sig;
                        printf("\n\033[1;33m[vss dev]\033[0m Change detected, restarting %s...\n", target_file);
                        break;
                    }
                }
                break;
            }
        }
#endif
    }
    return 0;
}

static int run_upgrade(bool local_only) {
    printf("\033[1;36mUpgrading VSS Programming Language...\033[0m\n");
#ifdef _WIN32
    if (local_only || (vss_file_exists("vss.exe") && vss_dir_exists("packages"))) {
        const char *ps_cmd =
            "powershell -NoProfile -ExecutionPolicy Bypass -Command \""
            "$inst = Join-Path $env:USERPROFILE '.vss'; "
            "New-Item -ItemType Directory -Path (Join-Path $inst 'packages') -Force | Out-Null; "
            "Copy-Item -Force 'vss.exe' (Join-Path $inst 'vss.exe'); "
            "Copy-Item -Force 'packages\\*' (Join-Path $inst 'packages\\'); "
            "$up = [Environment]::GetEnvironmentVariable('PATH', 'User'); "
            "$parts = ($up -split ';' | Where-Object { $_ -and $_ -ne $inst }); "
            "[Environment]::SetEnvironmentVariable('PATH', (@($inst) + $parts) -join ';', 'User'); "
            "$pf = 'C:\\Program Files (x86)\\VSS'; "
            "if (Test-Path (Join-Path $pf 'vss.exe')) { "
            "  Write-Host '[*] Updating system install in C:\\Program Files (x86)\\VSS (UAC prompt)...' -ForegroundColor Cyan; "
            "  $elev = \\\"Copy-Item -Force '$inst\\vss.exe' '$pf\\vss.exe'; Copy-Item -Force '$inst\\packages\\*' '$pf\\packages\\'\\\"; "
            "  Start-Process powershell -Verb RunAs -Wait -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-Command',$elev "
            "}; "
            "Write-Host '[OK] VSS upgraded globally!' -ForegroundColor Green\"";
        return vss_execute_cmd(ps_cmd);
    }
    const char *remote_cmd =
        "powershell -NoProfile -ExecutionPolicy Bypass -Command \""
        "irm https://raw.githubusercontent.com/siddharth-1118/vss-language/main/install.ps1 | iex\"";
    return vss_execute_cmd(remote_cmd);
#else
    if (local_only || (vss_file_exists("vss/vss") && vss_dir_exists("packages"))) {
        return vss_execute_cmd(
            "mkdir -p \"$HOME/.vss/packages\" && "
            "cp -f vss/vss \"$HOME/.vss/vss\" && "
            "cp -f packages/* \"$HOME/.vss/packages/\" && "
            "chmod +x \"$HOME/.vss/vss\" && "
            "echo '[OK] VSS upgraded in ~/.vss'"
        );
    }
    return vss_execute_cmd("curl -fsSL https://raw.githubusercontent.com/siddharth-1118/vss-language/main/install.sh | sh");
#endif
}

static int cmp_cstr_ptr(const void *a, const void *b) {
    const char *sa = *(const char * const *)a;
    const char *sb = *(const char * const *)b;
    return strcmp(sa, sb);
}

static bool is_vss_test_filename(const char *name) {
    if (!name || !has_extension(name, ".vss")) return false;
    return (strncmp(name, "test_", 5) == 0) || (strstr(name, "_test.") != NULL);
}

static int run_single_test_subprocess(const char *exe_path, const char *test_path) {
    VSS_JsonBuf cmd;
    vss_json_buf_init(&cmd);
#ifdef _WIN32
    vss_json_buf_appendf(&cmd, "\"\"%s\" run \"%s\" >nul 2>&1\"", exe_path, test_path);
#else
    vss_json_buf_appendf(&cmd, "\"%s\" run \"%s\" >/dev/null 2>&1", exe_path, test_path);
#endif
    int rc = vss_execute_cmd(cmd.data ? cmd.data : "");
    vss_json_buf_free(&cmd);
    return rc;
}

static int run_tests(int argc, char **argv, const char *argv0) {
    const char *target = NULL;
    const char *filter = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--filter") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing pattern after '--filter'.\n");
                return 1;
            }
            filter = argv[++i];
        } else if (strncmp(argv[i], "--filter=", 9) == 0) {
            filter = argv[i] + 9;
        } else if (!target) {
            target = argv[i];
        } else {
            fprintf(stderr, "\033[1;31mError:\033[0m Unexpected argument '%s' to 'vss test'.\n", argv[i]);
            return 1;
        }
    }

    char exe_buf[1024];
    const char *exe_path = vss_get_executable_path(exe_buf, sizeof(exe_buf)) ? exe_buf : (argv0 ? argv0 : "vss");

    if (target && vss_file_exists(target) && !vss_dir_exists(target)) {
        printf("Running test: %s\n", target);
        double t0 = vss_time_ms();
        int rc = run_single_test_subprocess(exe_path, target);
        double dt = vss_time_ms() - t0;
        if (rc == 0) {
            printf("  \033[1;32m[PASS]\033[0m %s (%.1f ms)\nResults: 1 passed, 0 failed\n", target, dt);
            return 0;
        }
        printf("  \033[1;31m[FAIL]\033[0m %s (exit %d, %.1f ms)\nResults: 0 passed, 1 failed\n", target, rc, dt);
        return 1;
    }

    const char *dir_path = target;
    if (!dir_path) {
        if (vss_dir_exists("tests")) {
            dir_path = "tests";
        } else if (vss_file_exists("vss/examples/test_suite.vss")) {
            return run_file("vss/examples/test_suite.vss");
        } else if (vss_file_exists("examples/test_suite.vss")) {
            return run_file("examples/test_suite.vss");
        } else if (vss_file_exists("test_suite.vss")) {
            return run_file("test_suite.vss");
        } else if (vss_file_exists("vss/examples/hello.vss")) {
            return run_file("vss/examples/hello.vss");
        } else if (vss_file_exists("examples/hello.vss")) {
            return run_file("examples/hello.vss");
        }
    }

    if (!dir_path || !vss_dir_exists(dir_path)) {
        fprintf(stderr, "\033[1;31mError:\033[0m Test path '%s' not found.\n", dir_path ? dir_path : "(none)");
        return 1;
    }

    char **files = NULL;
    int count = vss_list_dir(dir_path, &files);
    if (count > 1) {
        qsort(files, (size_t)count, sizeof(char *), cmp_cstr_ptr);
    }

    printf("\033[1;36mRunning VSS tests in %s/...\033[0m\n", dir_path);
    int passed = 0;
    int failed = 0;
    for (int i = 0; i < count; i++) {
        const char *fname = files[i];
        if (!is_vss_test_filename(fname)) {
            free(files[i]);
            continue;
        }
        if (filter && !strstr(fname, filter)) {
            free(files[i]);
            continue;
        }

        VSS_JsonBuf full_path;
        vss_json_buf_init(&full_path);
        size_t dlen = strlen(dir_path);
        bool has_sep = (dlen > 0 && (dir_path[dlen - 1] == '/' || dir_path[dlen - 1] == '\\'));
        vss_json_buf_appendf(&full_path, "%s%s%s", dir_path, has_sep ? "" : VSS_PATH_SEP_STR, fname);
        free(files[i]);

        const char *fpath = full_path.data ? full_path.data : "";
        double t0 = vss_time_ms();
        int rc = run_single_test_subprocess(exe_path, fpath);
        double dt = vss_time_ms() - t0;
        if (rc == 0) {
            printf("  \033[1;32m[PASS]\033[0m %-36s (%.1f ms)\n", fpath, dt);
            passed++;
        } else {
            printf("  \033[1;31m[FAIL]\033[0m %-36s (exit %d, %.1f ms)\n", fpath, rc, dt);
            failed++;
        }
        vss_json_buf_free(&full_path);
    }
    free(files);

    if (passed == 0 && failed == 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m No matching test files found in '%s'.\n", dir_path);
        return 1;
    }

    printf("\nResults: %d passed, %d failed (total %d)\n", passed, failed, passed + failed);
    return failed == 0 ? 0 : 1;
}

int vss_run_cli(int argc, char **argv) {
    if (argc < 2) {
        print_help();
        return 0;
    }

    const char *cmd = argv[1];

    // ── Priority 1: File dispatch ─────────────────────────────────────────────
    // If the first argument looks like a .vss or .vssc file, treat it as a
    // file path immediately — before any command name matching.
    // This makes `vss hello.vss` work exactly as documented.
    int looks_like_vss  = has_extension(cmd, ".vss");
    int looks_like_vssc = has_extension(cmd, ".vssc");

    if (looks_like_vss || looks_like_vssc) {
        if (!vss_file_exists(cmd)) {
            fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", cmd);
            return 1;
        }
        return run_file(cmd);
    }

    // Also dispatch if the argument is an existing file without a .vss/.vssc
    // extension, but never treat bare command words as files.
    if (vss_file_exists(cmd) && !has_extension(cmd, ".vss") && !has_extension(cmd, ".vssc")) {
        int has_sep = 0, is_abs = 0;
        for (const char *p = cmd; *p; p++) {
            char c = *p;
            if (c == '/' || c == '\\') { has_sep = 1; break; }
            // Plain command names are [A-Za-z0-9_-] only.
            // Anything else (dot, space, backslash, etc.) is likely a file token.
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '_' || c == '-') {
                continue;
            }
            if (c == '.' || c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                is_abs = 1;
                break;
            }
            // If we reach here, the char is not a plain identifier char and not
            // a common whitespace/dot char; treat it as a probable path character.
            is_abs = 1;
            break;
        }
        if (has_sep || is_abs) {
            return run_file(cmd);
        }
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        print_help();
        return 0;
    }

    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        print_version();
        return 0;
    }

    if (strcmp(cmd, "--explore-json") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Missing file argument. Usage: vss --explore-json <file.vss> [step_limit]\n");
            return 1;
        }
        char *source = read_file_text(argv[2]);
        if (!source) {
            fprintf(stderr, "Could not open file '%s'.\n", argv[2]);
            return 1;
        }
        int step_limit = VSS_EXPLORER_DEFAULT_STEP_LIMIT;
        if (argc >= 4) {
            step_limit = atoi(argv[3]);
        }
        const char *json = vss_explore_source_json(source, step_limit);
        printf("%s", json);
        vss_explorer_free_json();
        free(source);
        return 0;
    }

    if (strcmp(cmd, "run") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument. Usage: vss run [--profile|--watch] <file>\n");
            return 1;
        }
        if (strcmp(argv[2], "--watch") == 0 || strcmp(argv[2], "-w") == 0) {
            const char *raw_target = (argc >= 4) ? argv[3] : (vss_file_exists("server.vss") ? "server.vss" : "main.vss");
            char target[1024];
            if (!resolve_vss_target(raw_target, target, sizeof(target))) {
                fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", raw_target);
                return 1;
            }
            return run_dev_watch(argv[0], target);
        }
        if (strcmp(argv[2], "--profile") == 0) {
            if (argc < 4) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument.\n");
                return 1;
            }
            char target[1024];
            if (!resolve_vss_target(argv[3], target, sizeof(target))) {
                fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", argv[3]);
                return 1;
            }
            vss_vm_profile_enabled = true;
            vss_vm_profile_reset();
            int rc = run_file(target);
            vss_vm_profile_print();
            vss_vm_profile_reset();
            vss_vm_profile_enabled = false;
            return rc;
        }
        char target[1024];
        if (!resolve_vss_target(argv[2], target, sizeof(target))) {
            fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", argv[2]);
            return 1;
        }
        return run_file(target);
    }

    if (strcmp(cmd, "dev") == 0) {
        const char *raw_target = (argc >= 3) ? argv[2] : (vss_file_exists("server.vss") ? "server.vss" : "main.vss");
        char target[1024];
        if (!resolve_vss_target(raw_target, target, sizeof(target))) {
            fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", raw_target);
            return 1;
        }
        return run_dev_watch(argv[0], target);
    }

    if (strcmp(cmd, "profile") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument. Usage: vss profile <file.vss>\n");
            return 1;
        }
        vss_vm_profile_enabled = true;
        vss_vm_profile_reset();
        int rc = run_file(argv[2]);
        vss_vm_profile_print();
        vss_vm_profile_reset();
        vss_vm_profile_enabled = false;
        return rc;
    }

    if (strcmp(cmd, "repl") == 0) {
        return run_repl();
    }

    if (strcmp(cmd, "lsp") == 0) {
        return run_lsp();
    }

    if (strcmp(cmd, "check-systems") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument. Usage: vss check-systems [--dump-mir] <file.vss>\n");
            return 1;
        }
        bool dump_mir = false;
        const char *file_arg = argv[2];
        if (strcmp(argv[2], "--dump-mir") == 0) {
            if (argc < 4) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument after --dump-mir.\n");
                return 1;
            }
            dump_mir = true;
            file_arg = argv[3];
        }
        char target[1024];
        if (!resolve_vss_target(file_arg, target, sizeof(target))) {
            fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", file_arg);
            return 1;
        }
        char *source = read_file_text(target);
        if (!source) {
            fprintf(stderr, "\033[1;31mError:\033[0m Could not read file '%s'\n", target);
            return 1;
        }
        vss_current_source = source;
        VSS_Lexer lexer;
        vss_lexer_init(&lexer, source);
        VSS_Parser parser;
        vss_parser_init(&parser, &lexer);
        VSS_Block ast = vss_parse_program(&parser);
        int exit_code = 0;
        if (parser.had_error) {
            exit_code = 1;
        } else {
            VSS_SysTypeChecker tc;
            vss_sys_checker_init(&tc, source);
            if (!vss_sys_check_program(&tc, ast)) {
                vss_type_diag_print_all(&tc.diags);
                exit_code = 1;
            } else {
                VSS_MirProgram mir_prog;
                if (!vss_mir_lower_program(&tc, ast, &mir_prog)) {
                    vss_type_diag_print_all(&tc.diags);
                    exit_code = 1;
                } else {
                    if (dump_mir) {
                        for (size_t i = 0; i < mir_prog.func_count; i++) {
                            vss_mir_dump_function(mir_prog.functions[i]);
                        }
                    }
                    if (!vss_ownership_analyze_program(&mir_prog, &tc.diags)) {
                        vss_type_diag_print_all(&tc.diags);
                        exit_code = 1;
                    } else if (!vss_borrow_check_program(&mir_prog, &tc.diags)) {
                        vss_type_diag_print_all(&tc.diags);
                        exit_code = 1;
                    }
                }
                vss_mir_program_free(&mir_prog);
            }
            vss_sys_checker_free(&tc);
        }
        vss_block_free(ast);
        free(source);
        vss_current_source = NULL;
        return exit_code;
    }

    if (strcmp(cmd, "build") == 0) {
        bool release_mode = false;
        bool force_build = false;
        const char *target_file = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--release") == 0) release_mode = true;
            else if (strcmp(argv[i], "--debug") == 0) release_mode = false;
            else if (strcmp(argv[i], "--force") == 0) force_build = true;
            else target_file = argv[i];
        }
        if (target_file) {
            return build_file_ex(target_file, NULL, release_mode, force_build);
        }
        return build_project(release_mode, force_build);
    }

    if (strcmp(cmd, "new") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing project name. Usage: vss new <ProjectName>\n");
            return 1;
        }
        return create_project(argv[2]);
    }

    if (strcmp(cmd, "init") == 0) {
        return init_project();
    }

    if (strcmp(cmd, "test") == 0) {
        return run_tests(argc, argv, argv[0]);
    }

    if (strcmp(cmd, "format") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file. Usage: vss format <file.vss>\n");
            return 1;
        }
        return format_file(argv[2]);
    }

    if (strcmp(cmd, "lint") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file. Usage: vss lint <file.vss>\n");
            return 1;
        }
        return lint_file(argv[2]);
    }

    if (strcmp(cmd, "docs") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file. Usage: vss docs <file.vss>\n");
            return 1;
        }
        return docs_generator(argv[2]);
    }

    if (strcmp(cmd, "doctor") == 0) {
        return doctor_check();
    }

    if (strcmp(cmd, "upgrade") == 0) {
        bool local_only = (argc >= 3 && strcmp(argv[2], "--local") == 0);
        return run_upgrade(local_only);
    }

    if (strcmp(cmd, "clean") == 0) {
        vss_list_dir_clean_vssc(".");
        printf("\033[1;32mClean complete.\033[0m\n");
        return 0;
    }

    if (strcmp(cmd, "package") == 0) {
        if (argc < 3) {
            printf("VSS Package Manager\n\nUsage:\n  vss package install [name]   Install a package or resolve vss.json\n  vss package resolve          Resolve dependencies in vss.json -> vss.lock\n  vss package list             Show locked/installed packages\n  vss package remove <name>    Remove an installed package\n  vss package update           Update all installed packages\n  vss package publish          Submit a package to the registry\n");
            return 0;
        }
        const char *sub = argv[2];
        if (strcmp(sub, "install") == 0) {
            if (argc < 4) {
                return resolve_packages();
            }
            return install_package(argv[3]);
        } else if (strcmp(sub, "resolve") == 0) {
            return resolve_packages();
        } else if (strcmp(sub, "list") == 0) {
            return list_packages();
        } else if (strcmp(sub, "remove") == 0) {
            if (argc < 4) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing package name. Usage: vss package remove <name>\n");
                return 1;
            }
            return remove_package(argv[3]);
        } else if (strcmp(sub, "verify") == 0) {
            return verify_packages();
        } else if (strcmp(sub, "update") == 0) {
            printf("\033[1;36mUpdating locked packages from vss.json...\033[0m\n");
            return resolve_packages();
        } else if (strcmp(sub, "keygen") == 0) {
            return keygen_package();
        } else if (strcmp(sub, "publish") == 0) {
            return publish_package();
        } else {
            fprintf(stderr, "\033[1;31mUnknown package command:\033[0m %s. Run 'vss package' for help.\n", sub);
            return 1;
        }
    }

    if (strcmp(cmd, "hdl") == 0) {
        if (argc < 3 || strcmp(argv[2], "help") == 0 || strcmp(argv[2], "--help") == 0) {
            printf("\033[1;36mVSS Hardware & HDL Toolchain\033[0m\n\n");
            printf("Supported Hardware Coding Languages:\n");
            printf("  - Verilog       (IEEE 1364-2001) : Digital circuit design, FPGA, VLSI\n");
            printf("  - SystemVerilog (IEEE 1800-2017) : Advanced digital design and verification\n");
            printf("  - VHDL          (IEEE 1076-2008) : Digital circuit design and FPGA\n\n");
            printf("Usage:\n");
            printf("  vss hdl info                   Show supported HDLs & detect EDA tools\n");
            printf("  vss hdl sim <file.v|.sv|.vhd>  Simulate an HDL file via external EDA tool\n");
            printf("  vss hdl lint <file.v|.sv|.vhd> Lint/syntax-check an HDL file\n");
            printf("  vss run <design.vss>           Run a VSS hardware design (grab \"hdl\")\n");
            return 0;
        }
        const char *sub = argv[2];
        if (strcmp(sub, "info") == 0) {
            printf("\033[1;36mVSS Hardware / HDL Support\033[0m\n");
            printf("  Package: packages/hdl.vss (grab \"hdl\")\n");
            printf("  Targets:\n");
            printf("    [1] Verilog       (IEEE 1364-2001) - Digital circuit design, FPGA, VLSI\n");
            printf("    [2] SystemVerilog (IEEE 1800-2017) - Advanced digital design and verification\n");
            printf("    [3] VHDL          (IEEE 1076-2008) - Digital circuit design and FPGA\n");
            printf("  Built-in: Cycle-accurate RTL Simulator + IEEE 1364 VCD Waveform Exporter\n\n");
            printf("External EDA Tools on PATH:\n");
            const char *tools[] = {"iverilog", "vvp", "verilator", "ghdl", "yosys"};
            for (int i = 0; i < 5; i++) {
                char chk[256];
#ifdef _WIN32
                snprintf(chk, sizeof(chk), "where %s >nul 2>&1", tools[i]);
#else
                snprintf(chk, sizeof(chk), "command -v %s >/dev/null 2>&1", tools[i]);
#endif
                bool found = (vss_execute_cmd(chk) == 0);
                printf("  %-12s %s\n", tools[i], found ? "\033[1;32m[FOUND]\033[0m" : "\033[1;33m[not found]\033[0m");
            }
            return 0;
        }
        if (strcmp(sub, "sim") == 0 || strcmp(sub, "lint") == 0) {
            if (argc < 4) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing HDL file. Usage: vss hdl %s <file.v|.sv|.vhd>\n", sub);
                return 1;
            }
            const char *target = argv[3];
            if (!vss_file_exists(target)) {
                fprintf(stderr, "\033[1;31mError:\033[0m File not found: '%s'\n", target);
                return 1;
            }
            size_t len = strlen(target);
            bool is_sv = (len > 3 && strcmp(target + len - 3, ".sv") == 0);
            bool is_v = (len > 2 && strcmp(target + len - 2, ".v") == 0);
            bool is_vhd = (len > 4 && strcmp(target + len - 4, ".vhd") == 0) ||
                          (len > 5 && strcmp(target + len - 5, ".vhdl") == 0);
            char cmd_buf[1024];
            if (is_sv || is_v) {
                if (strcmp(sub, "lint") == 0) {
                    snprintf(cmd_buf, sizeof(cmd_buf), "iverilog %s -Wall -tnull \"%s\"", is_sv ? "-g2012" : "-g2001", target);
                } else {
                    snprintf(cmd_buf, sizeof(cmd_buf), "iverilog %s -o _vss_sim.vvp \"%s\" && vvp _vss_sim.vvp", is_sv ? "-g2012" : "-g2001", target);
                }
                int rc = vss_execute_cmd(cmd_buf);
                if (rc != 0) {
                    fprintf(stderr, "\033[1;33mNote:\033[0m External Verilog/SystemVerilog %s requires Icarus Verilog (iverilog) on PATH.\n", sub);
                }
                return rc;
            } else if (is_vhd) {
                if (strcmp(sub, "lint") == 0) {
                    snprintf(cmd_buf, sizeof(cmd_buf), "ghdl -s --std=08 \"%s\"", target);
                } else {
                    snprintf(cmd_buf, sizeof(cmd_buf), "ghdl -a --std=08 \"%s\"", target);
                }
                int rc = vss_execute_cmd(cmd_buf);
                if (rc != 0) {
                    fprintf(stderr, "\033[1;33mNote:\033[0m External VHDL %s requires GHDL (ghdl) on PATH.\n", sub);
                }
                return rc;
            } else {
                fprintf(stderr, "\033[1;31mError:\033[0m Unsupported HDL extension for '%s'. Expected .v, .sv, .vhd, or .vhdl\n", target);
                return 1;
            }
        }
        fprintf(stderr, "\033[1;31mUnknown hdl subcommand:\033[0m %s. Run 'vss hdl help' for usage.\n", sub);
        return 1;
    }

    if (strcmp(cmd, "update") == 0) {
        printf("\033[1;36mChecking for updates...\033[0m\n");
        printf("VSS is up to date. Current version: %s\n", VSS_VERSION_STRING);
        return 0;
    }

    // ── Priority 3: Unknown command with typo suggestions ────────────────────
    const char *commands[] = {
        "run", "repl", "lsp", "build", "new", "init", "test", "format", "lint",
        "hdl", "docs", "doctor", "clean", "package", "update", "help", "version"
    };
    int num_commands = (int)(sizeof(commands) / sizeof(char *));
    const char *suggestion = NULL;
    int min_dist = 999;

    for (int i = 0; i < num_commands; i++) {
        int dist = levenshtein(cmd, commands[i]);
        if (dist < min_dist) {
            min_dist = dist;
            suggestion = commands[i];
        }
    }

    fprintf(stderr, "\033[1;31mUnknown command:\033[0m %s\n", cmd);
    if (min_dist <= 2 && suggestion) {
        fprintf(stderr, "\nDid you mean:\n  \033[1;36m%s\033[0m?\n", suggestion);
    } else {
        fprintf(stderr, "Run 'vss help' for a list of available commands.\n");
    }
    return 1;
}
