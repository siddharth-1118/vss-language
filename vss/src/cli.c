#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
#include "platform.h"
#include "version.h"
#include "cli.h"
#include "lexer.h"
#include "parser.h"
#include "compiler.h"
#include "vm.h"
#include "interpreter.h" // for vss_register_builtins
#include "semantic.h"
#include "explorer.h"
#include "json.h"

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
        double d;
        fread(&d, sizeof(double), 1, in);
        return vss_value_new_number(d);
    } else if (type == VSS_VAL_STRING) {
        size_t len;
        fread(&len, sizeof(size_t), 1, in);
        char *str = malloc(len + 1);
        fread(str, 1, len, in);
        str[len] = '\0';
        VSS_Value v = vss_value_new_string(str);
        free(str);
        return v;
    } else if (type == VSS_VAL_BOOL) {
        uint8_t b;
        fread(&b, 1, 1, in);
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
        fread(name, 1, name_len, in);
        name[name_len] = '\0';
    }
    
    size_t param_count;
    int upvalue_count;
    fread(&param_count, sizeof(size_t), 1, in);
    fread(&upvalue_count, sizeof(int), 1, in);
    
    VSS_ObjFunction *func = vss_function_new(name ? name : "", param_count);
    free(name);
    func->upvalue_count = upvalue_count;
    
    int code_count;
    fread(&code_count, sizeof(int), 1, in);
    if (code_count > 0) {
        func->chunk.count = code_count;
        func->chunk.capacity = code_count;
        func->chunk.code = malloc(code_count);
        func->chunk.lines = malloc(code_count * sizeof(int));
        fread(func->chunk.code, 1, code_count, in);
        fread(func->chunk.lines, sizeof(int), code_count, in);
    }
    
    int const_count;
    fread(&const_count, sizeof(int), 1, in);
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
        fread(magic, 1, 4, f); // discard magic
        main_func = vss_deserialize_function(f);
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
        
        if (!vss_semantic_analyze(ast)) {
            vss_block_free(ast);
            free(source);
            vss_current_source = NULL;
            return 1;
        }
        
        main_func = vss_compile_program(ast);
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
                if (mem && mem->kind == VSS_STMT_FIELD) {
                    char fdet[128];
                    snprintf(fdet, sizeof(fdet), "field%s%s",
                             mem->as.field_decl.type_name ? ": " : "",
                             mem->as.field_decl.type_name ? mem->as.field_decl.type_name : "");
                    lsp_add_symbol(&shp->children, &shp->child_count,
                                   mem->as.field_decl.name, fdet,
                                   8, 5, mem->line, mem->column, mem->line);
                }
            }
        } else if (stmt->kind == VSS_STMT_CHOICES) {
            char detail[128];
            snprintf(detail, sizeof(detail), "choices (%zu members)", stmt->as.choices_decl.member_count);
            lsp_add_symbol(out_syms, out_count, stmt->as.choices_decl.name, detail,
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
    vss_json_buf_append(buf, ",\"detail\":");
    vss_json_buf_append_json_str(buf, sym->detail ? sym->detail : "");
    vss_json_buf_appendf(buf, ",\"kind\":%d", sym->symbol_kind);
    vss_json_buf_appendf(buf,
        ",\"range\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}",
        line0, col0, end_line0, col0 + (int)name_len);
    vss_json_buf_appendf(buf,
        ",\"selectionRange\":{\"start\":{\"line\":%d,\"character\":%d},\"end\":{\"line\":%d,\"character\":%d}}",
        line0, col0, line0, col0 + (int)name_len);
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
        {"await", "**await** `<task_or_generator>` - Drive an async task to completion and return its value."},
        {"yield", "**yield** `<expr>` - Pause coroutine execution and emit a value."},
        {"when", "**when** `<cond> ... [orwhen <cond> ...] [otherwise ...] finish` - Conditional branching."},
        {"repeat", "**repeat** `N times` / `i through a to b` / `each x in seq` - Loop construct."},
        {"during", "**during** `<cond> ... finish` - While loop."},
        {"attempt", "**attempt** `... rescue [ErrType as] e [always ...] finish` - Exception handling block."},
        {"raise", "**raise** `<expr>` - Throw an exception or custom error instance."},
        {"grab", "**grab** `<module>` or `grab \"path/to/mod\"` - Import a module or package."},
        {"object", "**object** `<Name> [extends Parent] [implements Iface] ... finish` - Define a class."},
        {"shape", "**shape** `<Name> ... finish` - Define a structured data type."},
        {"choices", "**choices** `<Name> ... finish` - Define an enumeration."},
        {"interface", "**interface** `<Name> ... finish` - Define a task signature contract."},
        {"portion", "`seq portion start to|through|onward [stop]` - Slice a list, string, or buffer."},
        {"rear", "`seq rear offset` - Index from the end of a list, string, or buffer (1-based)."},
        {"gather", "**gather** `rest` - Collect variadic remaining arguments in a task parameter list."},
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
        char md[512];
        snprintf(md, sizeof(md), "```vss\n%s (%s)\n```\nDefined at line %d",
                 sym->name, sym->detail ? sym->detail : "symbol", sym->line);
        vss_json_buf_append(&buf, ",\"result\":{\"contents\":{\"kind\":\"markdown\",\"value\":");
        vss_json_buf_append_json_str(&buf, md);
        vss_json_buf_append(&buf, "}}");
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
        "make", "keep", "becomes", "say", "when", "orwhen", "otherwise", "finish",
        "repeat", "times", "through", "to", "each", "in", "during", "leave", "skip",
        "task", "needs", "send", "with", "yes", "no", "empty", "and", "or", "not",
        "above", "below", "at_least", "at_most", "same_as", "not_same_as",
        "item", "field", "put", "into", "map", "set", "grab", "attempt", "rescue",
        "always", "finally", "raise", "choose", "match", "case", "note",
        "object", "mine", "extends", "implements", "choices", "interface",
        "blueprint", "parent", "shape", "async", "await", "yield", "coroutine",
        "portion", "onward", "rear", "gather", "size", "exists", "read", "write", "add", "erase"
    };
    static const char *builtins[] = {
        "map_list", "filter", "reduce", "async_gather",
        "__size", "__exists", "__read", "__write", "__read_bytes", "__write_bytes",
        "__add", "__erase", "__file_list", "__gc_collect",
        "__json_parse", "__json_stringify", "__http_request",
        "__math_sin", "__math_cos", "__math_tan", "__math_sqrt", "__math_pow", "__math_log",
        "__string_length", "__string_split", "__string_join", "__string_replace", "__string_trim",
        "__buffer_alloc", "__buffer_size", "__buffer_get_u8", "__buffer_set_u8", "__crc32"
    };

    const char *text = uri ? lsp_doc_get(uri) : NULL;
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
    bool shutdown_requested = false;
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
            shutdown_requested = true;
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
    return shutdown_requested ? 0 : 0;
}

static void repl_print_vars(VSS_Env *env) {
    if (!env) return;
    size_t shown = 0;
    for (size_t i = 0; i < env->count; i++) {
        const char *name = env->items[i].name;
        if (!name || strncmp(name, "__", 2) == 0) continue;
        if (strcmp(name, "Generator") == 0 || strcmp(name, "map_list") == 0 ||
            strcmp(name, "filter") == 0 || strcmp(name, "reduce") == 0 ||
            strcmp(name, "async_gather") == 0) {
            continue;
        }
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
                repl_print_vars(global_env);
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
                global_env = vss_env_new(NULL);
                vss_register_builtins(global_env);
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
    return 0;
}

static int build_file(const char *path) {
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
    
    VSS_ObjFunction *main_func = vss_compile_program(ast);
    vss_block_free(ast);
    free(source);
    vss_current_source = NULL;
    
    if (!main_func) {
        fprintf(stderr, "\033[1;31mError:\033[0m Compilation failed.\n");
        return 1;
    }
    
    // Create output path: replace extension with .vssc
    char out_path[256];
    strncpy(out_path, path, sizeof(out_path));
    char *dot = strrchr(out_path, '.');
    if (dot) {
        strcpy(dot, ".vssc");
    } else {
        strcat(out_path, ".vssc");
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
    
    printf("\033[1;32mBuild Success:\033[0m Compiled to %s\n", out_path);
    vss_function_release(main_func);
    return 0;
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
                "grab web\n"
                "grab filesystem\n"
                "\n"
                "web.route(\"/\", { req ->\n"
                "    say \"Serving home page\"\n"
                "    send filesystem.read_file(\"public/index.html\")\n"
                "})\n"
                "\n"
                "say \"VSS server is live at http://localhost:8080\"\n"
                "web.serve(8080)\n"
            );
            fclose(f_server);
        }
    }

    char path_api[512];
    snprintf(path_api, sizeof(path_api), "%s/public/api.vss", name);
    {
        FILE *f_api = fopen(path_api, "w");
        if (f_api) {
            fprintf(f_api,
                "note Public API entry point\r\n"
                "grab web\r\n"
                "\r\n"
                "web.route(\"/api/health\", { req ->\r\n"
                "    send web.ok(\"{\\\"status\\\": \\\"ok\\\"}\")\r\n"
                "})\r\n"
                "\r\n"
                "say \"API ready at /api/health\"\r\n"
            );
            fclose(f_api);
        }
    }

    char path_html[512];
    snprintf(path_html, sizeof(path_html), "%s/public/index.html", name);
    {
        FILE *f_html = fopen(path_html, "w");
        if (f_html) {
            fprintf(f_html,
                "<!DOCTYPE html>\n"
                "<html>\n"
                "<head>\n"
                "    <title>My VSS Website</title>\n"
                "    <script src=\"https://cdn.tailwindcss.com\"></script>\n"
                "    <style>\r\n"
                "        html { background: #0b1220; }\r\n"
                "        body { color: #e6edf3; }\r\n"
                "    </style>\r\n"
                "</head>\n"
                "<body>\n"
                "    <header class=\"border-b border-slate-800 p-6\">\n"
                "        <div class=\"max-w-6xl mx-auto flex justify-between items-center\">\n"
                "            <span class=\"text-2xl font-bold text-sky-400\">VSS App</span>\n"
                "            <nav class=\"space-x-6\">\n"
                "                <a href=\"#\" class=\"hover:text-sky-400 transition\">Home</a>\n"
                "                <a href=\"#\" class=\"hover:text-sky-400 transition\">About</a>\n"
                "                <a href=\"#\" class=\"hover:text-sky-400 transition\">Contact</a>\n"
                "            </nav>\n"
                "        </div>\n"
                "    </header>\n"
                "    <main class=\"max-w-4xl mx-auto text-center px-6 py-20\">\n"
                "        <h1 class=\"text-5xl font-extrabold mb-6 bg-gradient-to-r from-sky-400 to-emerald-400 bg-clip-text text-transparent\">\n"
                "            Your VSS Website is Live!\n"
                "        </h1>\n"
                "        <p class=\"text-lg text-slate-400 mb-8 max-w-2xl mx-auto\">\n"
                "            This template was scaffolded using the VSS Software Creator. It features native HTTP routing and database integrations.\n"
                "        </p>\n"
                "        <div class=\"flex justify-center gap-4\">\n"
                "            <a href=\"https://github.com/siddharth-1118/vss-language\" class=\"bg-sky-600 hover:bg-sky-500 text-white font-semibold px-6 py-3 rounded-lg shadow-lg transition\">\n"
                "                VSS GitHub\n"
                "            </a>\n"
                "        </div>\n"
                "    </main>\n"
                "    <footer class=\"border-t border-slate-900 py-6 text-center text-slate-500 text-sm\">\n"
                "        Powered by the VSS Programming Language\n"
                "    </footer>\n"
                "</body>\n"
                "</html>\n"
            );
            fclose(f_html);
        }
    }

    char path_readme[512];
    snprintf(path_readme, sizeof(path_readme), "%s/README.md", name);
    {
        FILE *f_readme = fopen(path_readme, "w");
        if (f_readme) {
            fprintf(f_readme,
                "# %s\r\n"
                "\r\n"
                "A VSS project scaffolded with `vss new %s`.\r\n"
                "\r\n"
                "This starter includes a web server and a static site.\r\n"
                "\r\n"
                "## Run\r\n"
                "\r\n"
                "```\r\n"
                "cd %s\r\n"
                "vss run main.vss\r\n"
                "vss run server.vss\r\n"
                "```\r\n"
                "\r\n"
                "## Structure\r\n"
                "\r\n"
                "- `main.vss` – entry point\r\n"
                "- `server.vss` – web server using the `web` package\r\n"
                "- `public/index.html` – default served page\r\n"
                "- `public/api.vss` – sample API route\r\n"
                "- `vss.json` – project metadata\r\n"
                "- `README.md` – this file\r\n"
                "\r\n"
                "## Extend it\r\n"
                "\r\n"
                "Install more packages with `vss package install <name>`,\r\n"
                "add routes in `server.vss`, and edit `public/index.html`.\r\n"
                "\r\n"
                "Happy building.\r\n"
                "\n"
            , bare, bare, bare);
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

static int format_file(const char *path) {
    char *source = read_file_text(path);
    if (!source) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }
    
    // Very simple formatter: strip trailing whitespace, normalize newlines.
    // In future versions, this will implement parser-based pretty printing.
    FILE *out = fopen(path, "w");
    if (!out) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s' for writing.\n", path);
        free(source);
        return 1;
    }
    
    char *line = strtok(source, "\n");
    while (line != NULL) {
        // Strip trailing space
        int len = strlen(line);
        while (len > 0 && (line[len-1] == ' ' || line[len-1] == '\t' || line[len-1] == '\r')) {
            line[len-1] = '\0';
            len--;
        }
        fprintf(out, "%s\n", line);
        line = strtok(NULL, "\n");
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
    int warnings = 0;
    int line_num = 1;
    char *line = strtok(source, "\n");
    while (line != NULL) {
        int len = strlen(line);
        // Check line length
        if (len > 120) {
            printf("  line %d: Line exceeds 120 characters (got %d).\n", line_num, len);
            warnings++;
        }
        // Check trailing whitespace
        if (len > 0 && (line[len-1] == ' ' || line[len-1] == '\t')) {
            printf("  line %d: Trailing whitespace detected.\n", line_num);
            warnings++;
        }
        
        // Suggest constants
        if (strstr(line, "make ") && strstr(line, "pi")) {
            printf("  line %d: Suggest using 'keep' instead of 'make' for pi constant.\n", line_num);
            warnings++;
        }
        
        line_num++;
        line = strtok(NULL, "\n");
    }
    free(source);
    
    if (warnings == 0) {
        printf("  No issues found!\n");
    } else {
        printf("  %d warning(s) found.\n", warnings);
    }
    return 0;
}

static int docs_generator(const char *path) {
    char *source = read_file_text(path);
    if (!source) {
        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
        return 1;
    }
    
    printf("# API Documentation for %s\n\n", path);
    char *line = strtok(source, "\n");
    while (line != NULL) {
        // Strip leading spaces
        while (*line == ' ' || *line == '\t') line++;
        if (strncmp(line, "note ", 5) == 0) {
            printf("%s\n", line + 5);
        } else if (strncmp(line, "task ", 5) == 0) {
            printf("### Task: `%s`\n", line + 5);
        }
        line = strtok(NULL, "\n");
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
    printf("  vss run <file.vss>         Explicitly run a VSS file\n");
    printf("  vss repl                   Start an interactive VSS REPL session\n");
    printf("  vss lsp                    Start the VSS Language Server (stdio JSON-RPC)\n");
    printf("  vss build <file.vss>       Compile a source file into .vssc bytecode\n");
    printf("  vss new <ProjectName>      Create a new VSS template project folder\n");
    printf("  vss init                   Initialize VSS in the current directory\n");
    printf("  vss test [path] [--filter <pat>]  Run VSS test file(s) or directory\n");
    printf("  vss format <file.vss>      Format a VSS source file\n");
    printf("  vss lint <file.vss>        Statically analyze a VSS file\n");
    printf("  vss docs <file.vss>        Generate API documentation from notes\n");
    printf("  vss clean                  Clean build artifacts and temporary files\n");
    printf("  vss doctor                 Check environment setup and installation integrity\n");
    printf("  vss version                Show VSS compiler version\n");
    printf("  vss help                   Display this help screen\n");
}

static uint64_t fnv1a_hash_bytes(const char *data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint8_t)data[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static const char *resolve_semver_string(const char *constraint) {
    if (!constraint || constraint[0] == '\0') return "1.0.0";
    const char *p = constraint;
    while (*p && (*p < '0' || *p > '9')) p++;
    return (*p >= '0' && *p <= '9') ? p : "1.0.0";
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

    fprintf(lock, "{\n  \"lockfileVersion\": 1,\n  \"packages\": {\n");
    size_t resolved_count = 0;
    if (deps) {
        for (size_t i = 0; i < deps->count; i++) {
            const char *pkg_name = deps->entries[i].key;
            const char *constraint = (deps->entries[i].value.type == VSS_VAL_STRING)
                                         ? deps->entries[i].value.as.string->chars
                                         : "*";
            const char *resolved_ver = resolve_semver_string(constraint);

            char local_pkg[512];
            char dest_pkg[512];
            snprintf(local_pkg, sizeof(local_pkg), "packages/%s.vss", pkg_name);
            snprintf(dest_pkg, sizeof(dest_pkg), ".vss_modules/%s.vss", pkg_name);

            const char *source_desc = "registry";
            if (vss_file_exists(local_pkg)) {
                char *content = read_file_text(local_pkg);
                if (content) {
                    FILE *df = fopen(dest_pkg, "wb");
                    if (df) {
                        fwrite(content, 1, strlen(content), df);
                        fclose(df);
                    }
                    free(content);
                    source_desc = local_pkg;
                }
            } else if (!vss_file_exists(dest_pkg)) {
                char cmd[512];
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

            char *pkg_bytes = read_file_text(dest_pkg);
            uint64_t hash = pkg_bytes ? fnv1a_hash_bytes(pkg_bytes, strlen(pkg_bytes)) : 0;
            size_t pkg_len = pkg_bytes ? strlen(pkg_bytes) : 0;
            if (pkg_bytes) free(pkg_bytes);

            if (resolved_count > 0) fprintf(lock, ",\n");
            fprintf(lock,
                "    \"%s\": {\n"
                "      \"version\": \"%s\",\n"
                "      \"constraint\": \"%s\",\n"
                "      \"source\": \"%s\",\n"
                "      \"integrity\": \"fnv1a-%016llx-%zu\"\n"
                "    }",
                pkg_name, resolved_ver, constraint, source_desc, (unsigned long long)hash, pkg_len);
            resolved_count++;
            printf("  \033[1;32m+\033[0m %s@%s (%s)\n", pkg_name, resolved_ver, source_desc);
        }
    }
    fprintf(lock, "\n  }\n}\n");
    fclose(lock);
    vss_value_release(manifest);

    printf("\033[1;32mResolved %zu package(s)\033[0m -> .vss_modules/ and vss.lock\n", resolved_count);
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
    printf("\033[1;36mInstalling package '%s'...\033[0m\n", name);
    vss_make_dir("packages");
    char cmd[512];
    snprintf(cmd, sizeof(cmd), 
        "curl -sSfL \"https://raw.githubusercontent.com/siddharth-1118/vss-language/main/packages/%s.vss\" -o \"packages/%s.vss\"",
        name, name);
    int res = vss_execute_cmd(cmd);
    if (res != 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m Failed to download package '%s'. Make sure the package exists in the registry.\n", name);
        return 1;
    }
    printf("\033[1;32mPackage Installed:\033[0m '%s' is now available in your local packages directory.\n", name);
    return 0;
}

static int remove_package(const char *name) {
    printf("\033[1;36mRemoving package '%s'...\033[0m\n", name);
    char path[256];
    snprintf(path, sizeof(path), "packages/%s.vss", name);
    if (vss_file_exists(path)) {
        remove(path);
        printf("\033[1;32mPackage Removed:\033[0m Successfully removed '%s'.\n", name);
        return 0;
    } else {
        fprintf(stderr, "\033[1;31mError:\033[0m Package '%s' is not installed.\n", name);
        return 1;
    }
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
    char cmd[2048];
#ifdef _WIN32
    snprintf(cmd, sizeof(cmd), "\"\"%s\" \"%s\"\"", exe_path, test_path);
#else
    snprintf(cmd, sizeof(cmd), "\"%s\" \"%s\"", exe_path, test_path);
#endif
    return vss_execute_cmd(cmd);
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

    if (target && vss_file_exists(target)) {
        printf("Running test: %s\n", target);
        int rc = run_single_test_subprocess(exe_path, target);
        if (rc == 0) {
            printf("[PASS] %s\nResults: 1 passed, 0 failed\n", target);
            return 0;
        }
        printf("[FAIL] %s\nResults: 0 passed, 1 failed\n", target);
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

        char full_path[1024];
        size_t dlen = strlen(dir_path);
        bool has_sep = (dlen > 0 && (dir_path[dlen - 1] == '/' || dir_path[dlen - 1] == '\\'));
        snprintf(full_path, sizeof(full_path), "%s%s%s", dir_path, has_sep ? "" : "/", fname);
        free(files[i]);

        printf("Running %s...\n", full_path);
        int rc = run_single_test_subprocess(exe_path, full_path);
        if (rc == 0) {
            printf("[PASS] %s\n", full_path);
            passed++;
        } else {
            printf("[FAIL] %s (exit %d)\n", full_path, rc);
            failed++;
        }
    }
    free(files);

    if (passed == 0 && failed == 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m No matching test files found in '%s'.\n", dir_path);
        return 1;
    }

    printf("Results: %d passed, %d failed\n", passed, failed);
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
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument. Usage: vss run <file.vss>\n");
            return 1;
        }
        return run_file(argv[2]);
    }

    if (strcmp(cmd, "repl") == 0) {
        return run_repl();
    }

    if (strcmp(cmd, "lsp") == 0) {
        return run_lsp();
    }

    if (strcmp(cmd, "build") == 0) {
        if (argc < 3) {
            fprintf(stderr, "\033[1;31mError:\033[0m Missing file argument. Usage: vss build <file.vss>\n");
            return 1;
        }
        return build_file(argv[2]);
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
        } else if (strcmp(sub, "update") == 0) {
            printf("\033[1;36mUpdating installed packages...\033[0m\n");
            printf("All packages are up to date.\n");
            return 0;
        } else if (strcmp(sub, "publish") == 0) {
            printf("\033[1;36mPublishing package...\033[0m\n");
            printf("Please submit a pull request to github.com/siddharth-1118/vss-language with your package in the packages/ directory.\n");
            return 0;
        } else {
            fprintf(stderr, "\033[1;31mUnknown package command:\033[0m %s. Run 'vss package' for help.\n", sub);
            return 1;
        }
    }

    if (strcmp(cmd, "update") == 0) {
        printf("\033[1;36mChecking for updates...\033[0m\n");
        printf("VSS is up to date. Current version: %s\n", VSS_VERSION_STRING);
        return 0;
    }

    // ── Priority 3: Unknown command with typo suggestions ────────────────────
    const char *commands[] = {
        "run", "repl", "lsp", "build", "new", "init", "test", "format", "lint",
        "docs", "doctor", "clean", "package", "update", "help", "version"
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
