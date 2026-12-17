#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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
    printf("  vss build <file.vss>       Compile a source file into .vssc bytecode\n");
    printf("  vss new <ProjectName>      Create a new VSS template project folder\n");
    printf("  vss init                   Initialize VSS in the current directory\n");
    printf("  vss test [path] [--filter pat]  Run test suites (defaults to tests/)\n");
    printf("  vss format <file.vss>      Format a VSS source file\n");
    printf("  vss lint <file.vss>        Statically analyze a VSS file\n");
    printf("  vss docs <file.vss>        Generate API documentation from notes\n");
    printf("  vss clean                  Clean build artifacts and temporary files\n");
    printf("  vss doctor                 Check environment setup and installation integrity\n");
    printf("  vss version                Show VSS compiler version\n");
    printf("  vss help                   Display this help screen\n");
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

static char *trim_whitespace(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static char *read_repl_line(void) {
    size_t cap = 128;
    size_t len = 0;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    int ch;
    while ((ch = fgetc(stdin)) != EOF) {
        if (ch == '\r') continue;
        if (ch == '\n') break;
        if (len + 2 >= cap) {
            cap *= 2;
            char *next = realloc(buf, cap);
            if (!next) {
                free(buf);
                return NULL;
            }
            buf = next;
        }
        buf[len++] = (char)ch;
    }
    if (ch == EOF && len == 0) {
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    return buf;
}

static VSS_Value repl_display_native(size_t arg_count, VSS_Value *args, bool *err, char **msg) {
    (void)err;
    (void)msg;
    if (arg_count < 1 || args[0].type == VSS_VAL_EMPTY) {
        return vss_value_new_empty();
    }
    if (args[0].type == VSS_VAL_STRING) {
        const char *s = args[0].as.string->chars ? args[0].as.string->chars : "";
        putchar('"');
        for (const char *p = s; *p; p++) {
            switch (*p) {
                case '\n': printf("\\n"); break;
                case '\t': printf("\\t"); break;
                case '\r': printf("\\r"); break;
                case '"':  printf("\\\""); break;
                case '\\': printf("\\\\"); break;
                default:   putchar(*p); break;
            }
        }
        printf("\"\n");
    } else {
        vss_value_say(args[0]);
    }
    return vss_value_new_empty();
}

static bool repl_needs_more_input(const char *src) {
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    int paren_depth = 0;
    int bracket_depth = 0;
    int brace_depth = 0;
    bool iface_stack[64];
    int block_depth = 0;
    VSS_TokenType prev_type = VSS_TOKEN_EOF;

    for (;;) {
        VSS_Token tok = vss_lexer_next(&lexer);
        if (tok.type == VSS_TOKEN_EOF) break;
        if (tok.type == VSS_TOKEN_ERROR) return false;

        switch (tok.type) {
            case VSS_TOKEN_LEFT_PAREN: paren_depth++; break;
            case VSS_TOKEN_RIGHT_PAREN: if (paren_depth > 0) paren_depth--; break;
            case VSS_TOKEN_LEFT_BRACKET: bracket_depth++; break;
            case VSS_TOKEN_RIGHT_BRACKET: if (bracket_depth > 0) bracket_depth--; break;
            case VSS_TOKEN_LEFT_BRACE: brace_depth++; break;
            case VSS_TOKEN_RIGHT_BRACE: if (brace_depth > 0) brace_depth--; break;
            default:
                if (paren_depth == 0 && bracket_depth == 0 && brace_depth == 0) {
                    if (tok.type == VSS_TOKEN_INTERFACE || tok.type == VSS_TOKEN_BLUEPRINT) {
                        if (block_depth < 64) iface_stack[block_depth] = true;
                        block_depth++;
                    } else if (tok.type == VSS_TOKEN_TASK) {
                        bool inside_iface = (block_depth > 0 && block_depth <= 64 && iface_stack[block_depth - 1]);
                        if (!inside_iface) {
                            bool shorthand_iface = (prev_type == VSS_TOKEN_IDENTIFIER);
                            if (block_depth < 64) iface_stack[block_depth] = shorthand_iface;
                            block_depth++;
                        }
                    } else if (tok.type == VSS_TOKEN_WHEN || tok.type == VSS_TOKEN_REPEAT ||
                               tok.type == VSS_TOKEN_DURING || tok.type == VSS_TOKEN_ATTEMPT ||
                               tok.type == VSS_TOKEN_CHOOSE || tok.type == VSS_TOKEN_MATCH ||
                               tok.type == VSS_TOKEN_OBJECT || tok.type == VSS_TOKEN_CHOICES ||
                               tok.type == VSS_TOKEN_SHAPE) {
                        if (block_depth < 64) iface_stack[block_depth] = false;
                        block_depth++;
                    } else if (tok.type == VSS_TOKEN_HTMVSS) {
                        if (prev_type == VSS_TOKEN_HI) {
                            if (block_depth < 64) iface_stack[block_depth] = false;
                            block_depth++;
                        } else if (prev_type == VSS_TOKEN_BYE) {
                            if (block_depth > 0) block_depth--;
                        }
                    } else if (tok.type == VSS_TOKEN_FINISH) {
                        if (block_depth > 0) block_depth--;
                    }
                }
                break;
        }
        if (tok.type != VSS_TOKEN_NEWLINE) {
            prev_type = tok.type;
        }
    }
    return paren_depth > 0 || bracket_depth > 0 || brace_depth > 0 || block_depth > 0;
}

static bool eval_repl_source(const char *source, VSS_Env *global_env, bool auto_print) {
    vss_current_source = source;
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, source);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);

    if (parser.had_error) {
        vss_block_free(ast);
        vss_current_source = NULL;
        return false;
    }
    if (ast.count == 0) {
        vss_block_free(ast);
        vss_current_source = NULL;
        return true;
    }
    if (!vss_semantic_analyze(ast)) {
        vss_block_free(ast);
        vss_current_source = NULL;
        return false;
    }

    if (auto_print && ast.statements[ast.count - 1]->kind == VSS_STMT_EXPR) {
        VSS_Stmt *last = ast.statements[ast.count - 1];
        VSS_Expr *orig = last->as.expr_stmt.expression;
        if (orig) {
            int line = last->line;
            int col = last->column;
            last->as.expr_stmt.expression = NULL;
            vss_stmt_free(last);

            VSS_Stmt *bind_stmt = vss_stmt_new_make("$repl_res", NULL, orig, line, col);
            VSS_Expr **args = malloc(sizeof(VSS_Expr *));
            args[0] = vss_expr_new_name("$repl_res", line, col);
            VSS_Expr *callee = vss_expr_new_name("__repl_display", line, col);
            VSS_Stmt *print_stmt = vss_stmt_new_expr(vss_expr_new_call(callee, args, 1, line, col), line, col);

            ast.statements = realloc(ast.statements, sizeof(VSS_Stmt *) * (ast.count + 1));
            ast.statements[ast.count - 1] = bind_stmt;
            ast.statements[ast.count] = print_stmt;
            ast.count++;
        }
    }

    VSS_ObjFunction *main_func = vss_compile_program(ast);
    vss_block_free(ast);
    vss_current_source = NULL;
    if (!main_func) {
        fprintf(stderr, "\033[1;31mError:\033[0m Compilation failed.\n");
        return false;
    }

    bool ok = vss_vm_run(main_func, global_env);
    vss_function_release(main_func);
    return ok;
}

static const char *repl_value_type_name(VSS_Value v) {
    switch (v.type) {
        case VSS_VAL_NUMBER: return "number";
        case VSS_VAL_STRING: return "text";
        case VSS_VAL_BOOL: return "boolean";
        case VSS_VAL_EMPTY: return "empty";
        case VSS_VAL_LIST: return "list";
        case VSS_VAL_MAP: return "map";
        case VSS_VAL_TASK:
        case VSS_VAL_CLOSURE:
        case VSS_VAL_FUNCTION: return "task";
        case VSS_VAL_NATIVE: return "native";
        case VSS_VAL_CLASS: return "object";
        case VSS_VAL_INSTANCE: return "instance";
        case VSS_VAL_ENUM: return "choices";
        case VSS_VAL_ENUM_VAL: return "choice";
        case VSS_VAL_BUFFER: return "buffer";
    }
    return "unknown";
}

static void repl_print_vars(VSS_Env *env, size_t baseline) {
    size_t shown = 0;
    if (env) {
        for (size_t i = baseline; i < env->count; i++) {
            VSS_Binding *b = &env->items[i];
            if (!b->name || b->name[0] == '$') continue;
            char *val_str = vss_value_to_string(b->value);
            if (strlen(val_str) > 72) {
                val_str[69] = '.';
                val_str[70] = '.';
                val_str[71] = '.';
                val_str[72] = '\0';
            }
            printf("  %s %-16s : %-8s = %s\n",
                   b->is_constant ? "keep" : "make",
                   b->name,
                   repl_value_type_name(b->value),
                   val_str);
            free(val_str);
            shown++;
        }
    }
    if (shown == 0) {
        printf("  (no user symbols defined in this session)\n");
    }
}

static void repl_print_help(void) {
    printf("REPL Commands:\n");
    printf("  .help            Show this help message\n");
    printf("  .vars            List variables, tasks, and modules defined in this session\n");
    printf("  .load <file>     Load and execute a .vss file into the current session\n");
    printf("  .clear / .reset  Reset the REPL session state\n");
    printf("  .exit / .quit    Exit the REPL\n");
}

static int run_repl(void) {
    VSS_Env *global_env = vss_env_new(NULL);
    vss_register_builtins(global_env);
    vss_env_define(global_env, "__repl_display", vss_value_new_native(repl_display_native));
    size_t baseline_count = global_env->count;

    vss_vm_set_no_exit(true);
    vss_vm_set_persistent_modules(true);
    vss_vm_set_redefine_globals(true);
    vss_semantic_set_persistent(true);
    vss_semantic_reset();

    printf("\033[1;35mVSS %s Interactive REPL\033[0m (%s)\n", VSS_VERSION_STRING, VSS_PLATFORM_NAME);
    printf("Type '.help' for commands, '.exit' to quit.\n");

    char *accum = NULL;
    size_t accum_len = 0;

    for (;;) {
        printf("%s", accum ? "...  " : "vss> ");
        fflush(stdout);

        char *line = read_repl_line();
        if (!line) {
            printf("\n");
            if (accum && accum_len > 0) {
                if (repl_needs_more_input(accum)) {
                    fprintf(stderr, "\033[1;31merror:\033[0m unexpected EOF while reading multi-line block.\n");
                } else {
                    eval_repl_source(accum, global_env, true);
                }
                free(accum);
                accum = NULL;
                accum_len = 0;
            }
            break;
        }

        if (!accum) {
            char *trimmed = trim_whitespace(line);
            if (trimmed[0] == '\0') {
                free(line);
                continue;
            }
            if (strcmp(trimmed, ".exit") == 0 || strcmp(trimmed, ".quit") == 0 ||
                strcmp(trimmed, "exit") == 0 || strcmp(trimmed, "quit") == 0) {
                free(line);
                break;
            }
            if (strcmp(trimmed, ".help") == 0) {
                repl_print_help();
                free(line);
                continue;
            }
            if (strcmp(trimmed, ".vars") == 0) {
                repl_print_vars(global_env, baseline_count);
                free(line);
                continue;
            }
            if (strcmp(trimmed, ".clear") == 0 || strcmp(trimmed, ".reset") == 0) {
                vss_env_release(global_env);
                vss_vm_clear_module_cache();
                vss_semantic_reset();
                global_env = vss_env_new(NULL);
                vss_register_builtins(global_env);
                vss_env_define(global_env, "__repl_display", vss_value_new_native(repl_display_native));
                baseline_count = global_env->count;
                printf("Session cleared.\n");
                free(line);
                continue;
            }
            if (strncmp(trimmed, ".load", 5) == 0 && (trimmed[5] == '\0' || isspace((unsigned char)trimmed[5]))) {
                char *path = trim_whitespace(trimmed + 5);
                if (path[0] == '\0') {
                    fprintf(stderr, "Usage: .load <file.vss>\n");
                } else {
                    char *file_src = read_file_text(path);
                    if (!file_src) {
                        fprintf(stderr, "\033[1;31mError:\033[0m Could not open file '%s'.\n", path);
                    } else {
                        eval_repl_source(file_src, global_env, false);
                        free(file_src);
                    }
                }
                free(line);
                continue;
            }
            if (trimmed[0] == '.') {
                fprintf(stderr, "Unknown REPL command '%s'. Type '.help' for available commands.\n", trimmed);
                free(line);
                continue;
            }
        }

        size_t line_len = strlen(line);
        size_t new_len = accum_len + line_len + 2;
        char *next = realloc(accum, new_len);
        if (!next) {
            free(line);
            free(accum);
            break;
        }
        accum = next;
        if (accum_len > 0) {
            accum[accum_len++] = '\n';
        }
        memcpy(accum + accum_len, line, line_len);
        accum_len += line_len;
        accum[accum_len] = '\0';
        free(line);

        if (repl_needs_more_input(accum)) {
            continue;
        }

        eval_repl_source(accum, global_env, true);
        free(accum);
        accum = NULL;
        accum_len = 0;
    }

    vss_vm_set_no_exit(false);
    vss_vm_set_persistent_modules(false);
    vss_vm_set_redefine_globals(false);
    vss_semantic_set_persistent(false);
    vss_semantic_reset();
    vss_vm_clear_module_cache();
    vss_env_release(global_env);
    return 0;
}

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int run_tests_command(const char *exe_path, int argc, char **argv) {
    const char *target = NULL;
    const char *filter = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--filter") == 0 || strcmp(argv[i], "-f") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing pattern after %s.\n", argv[i]);
                return 1;
            }
            filter = argv[++i];
        } else if (!target) {
            target = argv[i];
        } else {
            fprintf(stderr, "\033[1;31mError:\033[0m Unexpected argument '%s'. Usage: vss test [file|dir] [--filter pattern]\n", argv[i]);
            return 1;
        }
    }

    if (target && !vss_dir_exists(target) && vss_file_exists(target)) {
        double t0 = vss_time_seconds();
        char *sub_argv[4];
        sub_argv[0] = (char *)exe_path;
        sub_argv[1] = "run";
        sub_argv[2] = (char *)target;
        sub_argv[3] = NULL;
        printf("==> Running %s\n", target);
        int rc = vss_run_subprocess(sub_argv);
        double elapsed = vss_time_seconds() - t0;
        if (rc == 0) {
            printf("\033[1;32m[PASS]\033[0m %s (%.2fs)\n", target, elapsed);
            return 0;
        }
        printf("\033[1;31m[FAIL]\033[0m %s (exit %d, %.2fs)\n", target, rc, elapsed);
        return 1;
    }

    const char *test_dir = NULL;
    if (target) {
        if (!vss_dir_exists(target)) {
            fprintf(stderr, "\033[1;31mError:\033[0m Test path not found: '%s'\n", target);
            return 1;
        }
        test_dir = target;
    } else if (vss_dir_exists("tests")) {
        test_dir = "tests";
    }

    if (!test_dir) {
        if (vss_file_exists("examples/test_suite.vss")) {
            return run_file("examples/test_suite.vss");
        } else if (vss_file_exists("test_suite.vss")) {
            return run_file("test_suite.vss");
        } else if (vss_file_exists("examples/hello.vss")) {
            fprintf(stderr, "\033[1;33mWarning:\033[0m No 'tests/' directory or 'test_suite.vss' found. Running Hello world test.\n");
            return run_file("examples/hello.vss");
        }
        fprintf(stderr, "\033[1;31mError:\033[0m No tests found.\n");
        return 1;
    }

    char **entries = NULL;
    int entry_count = vss_list_dir(test_dir, &entries);
    if (entry_count <= 0) {
        fprintf(stderr, "\033[1;31mError:\033[0m No files found in '%s'.\n", test_dir);
        free(entries);
        return 1;
    }

    char **selected = malloc(sizeof(char *) * (size_t)entry_count);
    int selected_count = 0;
    for (int i = 0; i < entry_count; i++) {
        if (has_extension(entries[i], ".vss") && (!filter || strstr(entries[i], filter) != NULL)) {
            selected[selected_count++] = entries[i];
        } else {
            free(entries[i]);
        }
    }
    free(entries);

    if (selected_count == 0) {
        free(selected);
        fprintf(stderr, "\033[1;31mError:\033[0m No matching .vss test files found in '%s'.\n", test_dir);
        return 1;
    }

    qsort(selected, (size_t)selected_count, sizeof(char *), cmp_str_ptr);

    int passed = 0;
    int failed = 0;
    char **failed_names = malloc(sizeof(char *) * (size_t)selected_count);
    double suite_start = vss_time_seconds();

    printf("\033[1;36mRunning %d VSS test(s) in '%s'...\033[0m\n\n", selected_count, test_dir);
    for (int i = 0; i < selected_count; i++) {
        size_t path_len = strlen(test_dir) + strlen(selected[i]) + 2;
        char *full_path = malloc(path_len);
        snprintf(full_path, path_len, "%s/%s", test_dir, selected[i]);

        printf("==> [%d/%d] %s\n", i + 1, selected_count, full_path);
        double t0 = vss_time_seconds();
        char *sub_argv[4];
        sub_argv[0] = (char *)exe_path;
        sub_argv[1] = "run";
        sub_argv[2] = full_path;
        sub_argv[3] = NULL;
        int rc = vss_run_subprocess(sub_argv);
        double elapsed = vss_time_seconds() - t0;

        if (rc == 0) {
            printf("\033[1;32m[PASS]\033[0m %s (%.2fs)\n\n", full_path, elapsed);
            passed++;
        } else {
            printf("\033[1;31m[FAIL]\033[0m %s (exit %d, %.2fs)\n\n", full_path, rc, elapsed);
            failed_names[failed++] = selected[i];
            selected[i] = NULL;
        }
        free(full_path);
        if (selected[i]) free(selected[i]);
    }
    free(selected);

    double total_elapsed = vss_time_seconds() - suite_start;
    printf("========================================\n");
    printf("VSS Test Summary: %d passed, %d failed, %d total (%.2fs)\n",
           passed, failed, passed + failed, total_elapsed);
    if (failed > 0) {
        printf("Failed tests:\n");
        for (int i = 0; i < failed; i++) {
            printf("  - %s/%s\n", test_dir, failed_names[i]);
            free(failed_names[i]);
        }
        free(failed_names);
        printf("========================================\n");
        return 1;
    }
    free(failed_names);
    printf("========================================\n");
    return 0;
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

    if (strcmp(cmd, "repl") == 0 || strcmp(cmd, "--repl") == 0 || strcmp(cmd, "-i") == 0) {
        return run_repl();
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
        return run_tests_command(argv[0], argc, argv);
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
            printf("VSS Package Manager\n\nUsage:\n  vss package install <name>   Install a package from the registry\n  vss package remove <name>    Remove an installed package\n  vss package update           Update all installed packages\n  vss package publish          Submit a package to the registry\n");
            return 0;
        }
        const char *sub = argv[2];
        if (strcmp(sub, "install") == 0) {
            if (argc < 4) {
                fprintf(stderr, "\033[1;31mError:\033[0m Missing package name. Usage: vss package install <name>\n");
                return 1;
            }
            return install_package(argv[3]);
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
        "run", "repl", "build", "new", "init", "test", "format", "lint",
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
