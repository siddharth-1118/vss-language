#include <assert.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/backend.h"
#include "systems/borrow.h"
#include "systems/cranelift_bridge.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool compile_sys_to_obj(const char *src,
                               const char *obj_path,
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
        opts.overwrite = true;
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

static void test_c_abi_adversarial_safety(void) {
    char *err = NULL;

    /* 1. Null pointers & invalid triples */
    assert(vss_cl_is_target_supported(NULL) == 0);
    assert(vss_cl_is_target_supported("not-a-triple") == 0);
    assert(vss_cl_context_create(NULL, "m", 0, &err) == NULL);
    assert(err != NULL);
    vss_cl_free_string(err); err = NULL;

    assert(vss_cl_context_create("x86_64-pc-windows-msvc", "", 0, &err) == NULL);
    assert(err != NULL);
    vss_cl_free_string(err); err = NULL;

    vss_cl_context_destroy(NULL);
    vss_cl_free_string(NULL);

    assert(vss_cl_declare_global(NULL, NULL, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;
    assert(vss_cl_declare_function(NULL, NULL, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;
    assert(vss_cl_compile_function(NULL, NULL, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;
    assert(vss_cl_emit_object(NULL, "x.obj", &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;

    VssClContext *ctx = vss_cl_context_create("x86_64-pc-windows-msvc", "adv", 0, &err);
    assert(ctx != NULL && err == NULL);

    /* 2. Non-power-of-two alignment & empty global name */
    VssClGlobalDecl g_bad_align = { "g1", 8, 3, 0 };
    assert(vss_cl_declare_global(ctx, &g_bad_align, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;

    /* 3. Null slice pointer with non-zero count */
    VssClFuncDecl f_null_params = { "f_bad", NULL, 2, VSS_CL_TYPE_I64, 0 };
    assert(vss_cl_declare_function(ctx, &f_null_params, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;

    /* 4. Invalid VssClType tag */
    uint32_t bad_ty = 999;
    VssClFuncDecl f_bad_ty = { "f_bad_ty", &bad_ty, 1, VSS_CL_TYPE_I64, 0 };
    assert(vss_cl_declare_function(ctx, &f_bad_ty, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;

    /* 5. Signature mismatch on redeclaration */
    VssClFuncDecl f_ok = { "f_ok", NULL, 0, VSS_CL_TYPE_I64, 0 };
    assert(vss_cl_declare_function(ctx, &f_ok, &err) == 1 && err == NULL);
    VssClFuncDecl f_mismatch = { "f_ok", NULL, 0, VSS_CL_TYPE_F64, 0 };
    assert(vss_cl_declare_function(ctx, &f_mismatch, &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;

    /* 6. Out-of-bounds dest_local, invalid enum tags, and repeated failure cycles */
    VssClLocal locs[1] = { { 0, VSS_CL_TYPE_I64, 0, 0 } };
    for (int iter = 0; iter < 15; iter++) {
        VssClStmt bad_stmt;
        memset(&bad_stmt, 0, sizeof(bad_stmt));
        bad_stmt.kind = (iter % 3 == 0) ? 999 : VSS_CL_STMT_ASSIGN;
        bad_stmt.dest_local = (iter % 3 == 1) ? 42 : 0;
        bad_stmt.rvalue.kind = (iter % 3 == 2) ? 999 : VSS_CL_RVAL_USE;
        bad_stmt.rvalue.lhs.kind = VSS_CL_OP_CONST_INT;
        bad_stmt.rvalue.lhs.ty = VSS_CL_TYPE_I64;
        bad_stmt.rvalue.lhs.int_val = 7;

        VssClBlock bb;
        memset(&bb, 0, sizeof(bb));
        bb.id = 0;
        bb.stmts = &bad_stmt;
        bb.stmt_count = 1;
        bb.term.kind = VSS_CL_TERM_RETURN;
        bb.term.has_dest = 1;
        bb.term.cond_or_ret.kind = VSS_CL_OP_COPY_LOCAL;
        bb.term.cond_or_ret.ty = VSS_CL_TYPE_I64;
        bb.term.cond_or_ret.local = 0;

        VssClFunction fn = { "f_ok", VSS_CL_TYPE_I64, locs, 1, &bb, 1, 0 };
        assert(vss_cl_compile_function(ctx, &fn, &err) == 0);
        assert(err != NULL); vss_cl_free_string(err); err = NULL;
    }

    /* 7. Context remains clean & usable after repeated failures! */
    VssClBlock good_bb;
    memset(&good_bb, 0, sizeof(good_bb));
    good_bb.id = 0;
    good_bb.term.kind = VSS_CL_TERM_RETURN;
    good_bb.term.has_dest = 1;
    good_bb.term.cond_or_ret.kind = VSS_CL_OP_CONST_INT;
    good_bb.term.cond_or_ret.ty = VSS_CL_TYPE_I64;
    good_bb.term.cond_or_ret.int_val = 123;
    VssClFunction good_fn = { "f_ok", VSS_CL_TYPE_I64, NULL, 0, &good_bb, 1, 0 };
    assert(vss_cl_compile_function(ctx, &good_fn, &err) == 1 && err == NULL);

    /* 8. Empty output_path rejected; valid emit + double-emit rejected */
    assert(vss_cl_emit_object(ctx, "", &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;

    assert(vss_cl_emit_object(ctx, "m9_1_abi_ok.obj", &err) == 1 && err == NULL);
    assert(vss_cl_emit_object(ctx, "m9_1_abi_ok.obj", &err) == 0);
    assert(err != NULL); vss_cl_free_string(err); err = NULL;
    remove("m9_1_abi_ok.obj");

    vss_cl_context_destroy(ctx);
    printf("[PASS] M9.1 C ABI Adversarial Safety: null ptrs, bad slices/enums, OOB locals, 15x error recovery\n");
}

static void test_cross_target_object_formats(void) {
    const char *src =
        "profile systems\n"
        "task add2(a: i64, b: i64) -> i64\n"
        "    send a + b\n"
        "finish\n";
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

    /* 1. Linux x86_64 ELF (e_machine == 0x003E) */
    {
        VSS_BackendCompileOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.backend_name = "cranelift";
        opts.output_path = "m9_1_linux.o";
        opts.overwrite = true;
        assert(vss_backend_parse_target("linux-x64", &opts.target, &tc.diags));
        assert(vss_backend_compile_program(&prog, &tc, &opts));
        FILE *f = fopen("m9_1_linux.o", "rb");
        assert(f != NULL);
        unsigned char hdr[20] = {0};
        assert(fread(hdr, 1, 20, f) == 20);
        fclose(f);
        assert(hdr[0] == 0x7f && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F');
        assert(hdr[4] == 2); /* ELFCLASS64 */
        assert(hdr[18] == 0x3e && hdr[19] == 0x00); /* EM_X86_64 */
        remove("m9_1_linux.o");
    }

    /* 2. macOS x86_64 Mach-O (0xFEEDFACF little-endian: CF FA ED FE) */
    {
        VSS_BackendCompileOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.backend_name = "cranelift";
        opts.output_path = "m9_1_macos.o";
        opts.overwrite = true;
        assert(vss_backend_parse_target("macos-x64", &opts.target, &tc.diags));
        assert(vss_backend_compile_program(&prog, &tc, &opts));
        FILE *f = fopen("m9_1_macos.o", "rb");
        assert(f != NULL);
        unsigned char hdr[4] = {0};
        assert(fread(hdr, 1, 4, f) == 4);
        fclose(f);
        assert(hdr[0] == 0xcf && hdr[1] == 0xfa && hdr[2] == 0xed && hdr[3] == 0xfe);
        remove("m9_1_macos.o");
    }

    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    vss_block_free(ast);
    printf("[PASS] M9.1 Cross-Target Object Emission: Linux ELF64 (EM_X86_64) & macOS Mach-O64 headers verified\n");
}

static void test_emit_numeric_ref_abi_object(void) {
    /* Compile a rich VSS Systems module covering i8..i64, u8..u64, f32/f64, Bool,
     * references (view/edit params + returns), mutual recursion, and 8-arg Windows x64 ABI
     * into m9_1_suite.obj so our native C verifier links and calls every symbol directly! */
    const char *src =
        "profile systems\n"
        "task i8_ops(a: i8, b: i8) -> i8\n"
        "    send a + b\n"
        "finish\n"
        "task u8_lt(a: u8, b: u8) -> Bool\n"
        "    send a below b\n"
        "finish\n"
        "task i16_sub(a: i16, b: i16) -> i16\n"
        "    send a - b\n"
        "finish\n"
        "task u16_mul(a: u16, b: u16) -> u16\n"
        "    send a * b\n"
        "finish\n"
        "task i32_div(a: i32, b: i32) -> i32\n"
        "    send a / b\n"
        "finish\n"
        "task u32_rem(a: u32, b: u32) -> u32\n"
        "    send a % b\n"
        "finish\n"
        "task i64_lt(a: i64, b: i64) -> Bool\n"
        "    send a below b\n"
        "finish\n"
        "task u64_lt(a: u64, b: u64) -> Bool\n"
        "    send a below b\n"
        "finish\n"
        "task i64_div(a: i64, b: i64) -> i64\n"
        "    send a / b\n"
        "finish\n"
        "task i64_rem(a: i64, b: i64) -> i64\n"
        "    send a % b\n"
        "finish\n"
        "task cast_i64_to_i8(x: i64) -> i8\n"
        "    send x as i8\n"
        "finish\n"
        "task cast_u8_to_u64(x: u8) -> u64\n"
        "    send x as u64\n"
        "finish\n"
        "task cast_f64_to_i64(x: f64) -> i64\n"
        "    send x as i64\n"
        "finish\n"
        "task cast_f32_to_f64(x: f32) -> f64\n"
        "    send x as f64\n"
        "finish\n"
        "task f64_eq(a: f64, b: f64) -> Bool\n"
        "    send a same_as b\n"
        "finish\n"
        "task f64_ne(a: f64, b: f64) -> Bool\n"
        "    send a not_same_as b\n"
        "finish\n"
        "task f64_lt(a: f64, b: f64) -> Bool\n"
        "    send a below b\n"
        "finish\n"
        "task add_via_refs(dst: edit i64, src: view i64)\n"
        "    make a: i64 = *dst\n"
        "    make b: i64 = *src\n"
        "    make s: i64 = a + b\n"
        "    *dst = s\n"
        "finish\n"
        "task pick_ref['a](cond: Bool, a: edit 'a i64, b: edit 'a i64) -> edit 'a i64\n"
        "    when cond\n"
        "        send a\n"
        "    otherwise\n"
        "        send b\n"
        "    finish\n"
        "finish\n"
        "task test_ref_lifecycle() -> i64\n"
        "    make x: i64 = 10\n"
        "    make y: i64 = 25\n"
        "    make z: i64 = 10\n"
        "    when yes\n"
        "        make chosen: edit i64 = pick_ref(no, edit x, edit y)\n"
        "        add_via_refs(chosen, view z)\n"
        "    finish\n"
        "    send x + y + z\n"
        "finish\n"
        "task fib_rec(n: i64) -> i64\n"
        "    when n at_most 1\n"
        "        send n\n"
        "    finish\n"
        "    send fib_rec(n - 1) + fib_rec(n - 2)\n"
        "finish\n"
        "task nested_call(n: i64) -> i64\n"
        "    send fib_rec(n) + fib_rec(n - 1)\n"
        "finish\n"
        "task sum8(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64) -> i64\n"
        "    send a + b + c + d + e + f + g + h\n"
        "finish\n";

    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, src);
    bool ok = compile_sys_to_obj(src, "m9_1_suite.obj", &diags);
    if (!ok) vss_type_diag_print_all(&diags);
    assert(ok);
    vss_type_diag_free(&diags);
    printf("[PASS] M9.1 Native Verification Module emitted to m9_1_suite.obj\n");
}

int main(void) {
    assert(vss_backend_init());
    test_c_abi_adversarial_safety();
    test_cross_target_object_formats();
    test_emit_numeric_ref_abi_object();
    vss_backend_shutdown();
    printf("\nAll M9.1 Audit C tests PASSED.\n");
    return 0;
}
