#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/backend.h"
#include "systems/borrow.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool compile_vss_to_obj(const char *src,
                               const char *obj_path,
                               bool overwrite,
                               VSS_TypeDiagList *out_diags) {
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    if (parser.had_error) {
        vss_block_free(ast);
        return false;
    }

    VSS_SysTypeChecker tc;
    vss_sys_checker_init(&tc, src);
    VSS_MirProgram prog;
    vss_mir_program_init(&prog);

    bool ok = vss_sys_check_program(&tc, ast);
    if (ok) ok = vss_mir_lower_program(&tc, ast, &prog);
    if (ok) ok = vss_ownership_analyze_program(&prog, &tc.diags);
    if (ok) ok = vss_borrow_check_program(&prog, &tc.diags);
    if (ok) {
        VSS_BackendCompileOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.backend_name = "cranelift";
        opts.output_path = obj_path;
        vss_backend_detect_host_target(&opts.target);
        opts.overwrite = overwrite;
        ok = vss_backend_compile_program(&prog, &tc, &opts);
    }

    if (out_diags) {
        for (size_t i = 0; i < tc.diags.count; i++) {
            const VSS_TypeDiag *d = &tc.diags.items[i];
            vss_type_diag_emit(out_diags, d->code, d->line, 0, NULL, NULL, "%s", d->message);
        }
    }

    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    vss_block_free(ast);
    return ok;
}

static void test_backend_abstraction_and_targets(void) {
    assert(vss_backend_init());
    assert(vss_backend_get("cranelift") != NULL);
    assert(vss_backend_get("unknown_backend") == NULL);
    assert(strncmp(vss_backend_cranelift_version(), "cranelift-", 10) == 0);

    VSS_TargetConfig host;
    vss_backend_detect_host_target(&host);
    assert(host.pointer_size == 8);
    assert(strlen(host.triple) > 0);

    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, "");
    VSS_TargetConfig lin;
    assert(vss_backend_parse_target("linux-x64", &lin, &diags));
    assert(lin.os == VSS_OS_LINUX && lin.arch == VSS_ARCH_X86_64);

    VSS_TargetConfig bad;
    assert(!vss_backend_parse_target("invalid-arch-os", &bad, &diags));
    assert(vss_type_diag_has_code(&diags, "E0705"));
    vss_type_diag_free(&diags);
    vss_backend_shutdown();
    printf("[PASS] M9 Backend abstraction, target parsing, and Cranelift version (%s)\n",
           vss_backend_cranelift_version());
}

static void test_supported_compilation_suite(void) {
    const char *src =
        "profile systems\n"
        "task ret_int() -> i64\n"
        "    send 42\n"
        "finish\n"
        "task ret_bool() -> Bool\n"
        "    send yes\n"
        "finish\n"
        "task ret_float() -> f64\n"
        "    send 3.5\n"
        "finish\n"
        "task arith(a: i64, b: i64) -> i64\n"
        "    make s: i64 = a + b\n"
        "    make d: i64 = s - 2\n"
        "    make m: i64 = d * 3\n"
        "    make q: i64 = m / 2\n"
        "    send q\n"
        "finish\n"
        "task cmp_branch(x: i64) -> i64\n"
        "    when x above 10\n"
        "        send 100\n"
        "    otherwise\n"
        "        send 200\n"
        "    finish\n"
        "finish\n"
        "task loop_sum(n: i64) -> i64\n"
        "    make i: i64 = 1\n"
        "    make acc: i64 = 0\n"
        "    during i at_most n\n"
        "        acc = acc + i\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send acc\n"
        "finish\n"
        "task cast_and_ref(v: i64) -> i64\n"
        "    make f: f64 = v as f64\n"
        "    make back: i64 = f as i64\n"
        "    make x: i64 = back\n"
        "    when yes\n"
        "        make r: edit i64 = edit x\n"
        "        make cur: i64 = *r\n"
        "        make nxt: i64 = cur + 5\n"
        "        *r = nxt\n"
        "    finish\n"
        "    send x\n"
        "finish\n"
        "task div_fn(a: i64, b: i64) -> i64\n"
        "    send a / b\n"
        "finish\n"
        "say ret_int()\n"
        "say ret_bool()\n"
        "say ret_float()\n"
        "say arith(10, 4)\n"
        "say cmp_branch(15)\n"
        "say loop_sum(10)\n"
        "say cast_and_ref(7)\n"
        "say div_fn(20, 4)\n";

    const char *obj_path = "m9_test_suite.obj";
    remove(obj_path);
    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, src);
    bool ok = compile_vss_to_obj(src, obj_path, true, &diags);
    if (!ok) {
        vss_type_diag_print_all(&diags);
    }
    assert(ok);
    vss_type_diag_free(&diags);

    /* Verify non-empty object file emitted */
    FILE *f = fopen(obj_path, "rb");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fclose(f);
    assert(sz > 100);

    /* Verify overwrite protection without --force */
    VSS_TypeDiagList ow_diags;
    vss_type_diag_init(&ow_diags, src);
    assert(!compile_vss_to_obj(src, obj_path, false, &ow_diags));
    assert(vss_type_diag_has_code(&ow_diags, "E0704"));
    vss_type_diag_free(&ow_diags);

    /* Also compile a Linux ELF object from the same MIR */
    {
        VSS_Lexer lexer;
        vss_lexer_init(&lexer, src);
        VSS_Parser parser;
        vss_parser_init(&parser, &lexer);
        VSS_Block ast = vss_parse_program(&parser);
        VSS_SysTypeChecker tc;
        vss_sys_checker_init(&tc, src);
        VSS_MirProgram prog;
        assert(vss_sys_check_program(&tc, ast));
        assert(vss_mir_lower_program(&tc, ast, &prog));
        VSS_BackendCompileOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.backend_name = "cranelift";
        opts.output_path = "m9_test_linux.o";
        opts.overwrite = true;
        assert(vss_backend_parse_target("linux-x64", &opts.target, &tc.diags));
        assert(vss_backend_compile_program(&prog, &tc, &opts));
        FILE *elf = fopen("m9_test_linux.o", "rb");
        assert(elf != NULL);
        unsigned char magic[4] = {0};
        assert(fread(magic, 1, 4, elf) == 4);
        fclose(elf);
        assert(magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F');
        remove("m9_test_linux.o");
        vss_mir_program_free(&prog);
        vss_sys_checker_free(&tc);
        vss_block_free(ast);
    }

    printf("[PASS] M9 Object generation (Windows COFF %ld bytes + Linux ELF verified + overwrite guard E0704)\n", sz);
}

static void test_unsupported_and_safety_rejection(void) {
    /* 1. Safety violation MUST still be rejected before codegen (E0301) */
    {
        const char *bad_own =
            "profile systems\n"
            "make s: Text = \"hello\"\n"
            "make t: Text = s\n"
            "say s\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_own);
        assert(!compile_vss_to_obj(bad_own, "m9_should_not_exist.obj", true, &diags));
        assert(vss_type_diag_has_code(&diags, "E0301"));
        assert(fopen("m9_should_not_exist.obj", "rb") == NULL);
        vss_type_diag_free(&diags);
    }

    /* 2. Unsupported Slice[i64] type emits explicit E0701 + cleanup */
    {
        const char *agg_src =
            "profile systems\n"
            "task take_slice(s: Slice[i64]) -> i64\n"
            "    send 0\n"
            "finish\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, agg_src);
        assert(!compile_vss_to_obj(agg_src, "m9_should_not_exist2.obj", true, &diags));
        assert(vss_type_diag_has_code(&diags, "E0701") || vss_type_diag_has_code(&diags, "E0702"));
        assert(fopen("m9_should_not_exist2.obj", "rb") == NULL);
        vss_type_diag_free(&diags);
    }

    /* 3. Unsupported Result[i64, Text] emits explicit diagnostic */
    {
        const char *txt_src =
            "profile systems\n"
            "task take_res(r: Result[i64, Text]) -> i64\n"
            "    send 0\n"
            "finish\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, txt_src);
        assert(!compile_vss_to_obj(txt_src, "m9_should_not_exist3.obj", true, &diags));
        assert(vss_type_diag_has_code(&diags, "E0701"));
        vss_type_diag_free(&diags);
    }

    /* 4. Invalid MIR CFG (TERM_NONE) rejected cleanly */
    {
        VSS_TypeArena arena;
        vss_type_arena_init(&arena);
        VSS_SysTypeChecker tc;
        vss_sys_checker_init(&tc, "");
        VSS_MirProgram prog;
        vss_mir_program_init(&prog);
        VSS_MirFunction *fn = vss_mir_function_new("bad_mir", arena.t_i64, 1, 1);
        vss_mir_add_block(fn, 1, 1);
        vss_mir_program_add_function(&prog, fn);

        VSS_BackendCompileOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.backend_name = "cranelift";
        opts.output_path = "m9_should_not_exist4.obj";
        vss_backend_detect_host_target(&opts.target);
        opts.overwrite = true;
        assert(!vss_backend_compile_program(&prog, &tc, &opts));
        assert(vss_type_diag_has_code(&tc.diags, "E0702"));
        assert(fopen("m9_should_not_exist4.obj", "rb") == NULL);
        vss_mir_program_free(&prog);
        vss_sys_checker_free(&tc);
        vss_type_arena_free(&arena);
    }

    printf("[PASS] M9 Safety enforcement (E0301), unsupported MIR diagnostics (E0701/E0702), and failure cleanup\n");
}

int main(void) {
    test_backend_abstraction_and_targets();
    test_supported_compilation_suite();
    test_unsupported_and_safety_rejection();
    printf("\nAll M9 Cranelift Native Backend C tests PASSED.\n");
    return 0;
}
