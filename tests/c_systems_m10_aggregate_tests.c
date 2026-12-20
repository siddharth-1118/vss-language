#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/backend.h"
#include "systems/borrow.h"
#include "systems/layout.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool compile_m10_obj(const char *src, const char *obj_path, VSS_TypeDiagList *out_diags) {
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

static void test_native_data_layouts(void) {
    VSS_TargetConfig tgt;
    vss_backend_detect_host_target(&tgt);
    VSS_TypeArena arena;
    vss_type_arena_init(&arena);

    /* 1. Text: { ptr, len, cap } = 24 bytes, align 8 */
    VSS_TypeLayout l_text;
    assert(vss_layout_compute(&tgt, arena.t_text, &l_text));
    assert(l_text.size == 24 && l_text.align == 8 && l_text.is_aggregate && l_text.needs_drop);
    assert(l_text.field_offsets[0] == 0 && l_text.field_offsets[1] == 8 && l_text.field_offsets[2] == 16);
    vss_layout_free(&l_text);

    /* 2. Tuple (i8, i64, i16): offsets 0, 8, 16 -> size 24, align 8 */
    VSS_SysType *t_elems[3] = { arena.t_i8, arena.t_i64, arena.t_i16 };
    VSS_SysType *t_tup = vss_sys_type_tuple(&arena, t_elems, 3);
    VSS_TypeLayout l_tup;
    assert(vss_layout_compute(&tgt, t_tup, &l_tup));
    assert(l_tup.align == 8 && l_tup.size == 24 && !l_tup.needs_drop);
    assert(l_tup.field_offsets[0] == 0 && l_tup.field_offsets[1] == 8 && l_tup.field_offsets[2] == 16);
    vss_layout_free(&l_tup);

    /* 3. Array [(i8, i64); 3]: elem size 16, align 8, stride 16 -> size 48 */
    VSS_SysType *pair_elems[2] = { arena.t_i8, arena.t_i64 };
    VSS_SysType *pair_tup = vss_sys_type_tuple(&arena, pair_elems, 2);
    VSS_SysType *arr_t = vss_sys_type_array(&arena, pair_tup, 3);
    VSS_TypeLayout l_arr;
    assert(vss_layout_compute(&tgt, arr_t, &l_arr));
    assert(l_arr.align == 8 && l_arr.stride == 16 && l_arr.size == 48);
    vss_layout_free(&l_arr);

    /* 4. Option[Text]: tag=0 (u8), payload=8 (Text 24B) -> size 32, align 8, needs_drop */
    VSS_SysType *opt_t = vss_sys_type_option(&arena, arena.t_text);
    VSS_TypeLayout l_opt;
    assert(vss_layout_compute(&tgt, opt_t, &l_opt));
    assert(l_opt.align == 8 && l_opt.size == 32 && l_opt.needs_drop);
    assert(l_opt.field_offsets[0] == 0 && l_opt.field_offsets[1] == 8);
    vss_layout_free(&l_opt);

    vss_type_arena_free(&arena);
    printf("[PASS] M10 Data Layout: Text(24/8), Tuple(0,8,16->24), Array(stride 16->48), Option[Text](0,8->32)\n");
}

static void test_emit_m10_aggregate_module(void) {
    const char *src =
        "profile systems\n"
        "shape Box\n"
        "    field a: i64\n"
        "    field label: Text\n"
        "    field b: i8\n"
        "finish\n"
        "shape Outer\n"
        "    field inner: Box\n"
        "    field tag: i64\n"
        "finish\n"
        "task echo_text(t: Text) -> Text\n"
        "    send t\n"
        "finish\n"
        "task text_roundtrip() -> i64\n"
        "    make empty_s: Text = \"\"\n"
        "    make ascii_s: Text = \"hello\"\n"
        "    make utf8_s: Text = \"h\\xC3\\xA9llo\"\n"
        "    make moved: Text = echo_text(ascii_s)\n"
        "    when yes\n"
        "        make inner_mv: Text = moved\n"
        "    finish\n"
        "    send 1\n"
        "finish\n"
        "task array_ops(idx: i64) -> i64\n"
        "    make arr: [i64; 4] = [10, 20, 30, 40]\n"
        "    arr item 1 = 99\n"
        "    make x: i64 = arr item idx\n"
        "    send x + (arr item 1)\n"
        "finish\n"
        "task array_text_drop() -> i64\n"
        "    make words: [Text; 2] = [\"alpha\", \"beta\"]\n"
        "    make w2: [Text; 2] = words\n"
        "    send 2\n"
        "finish\n"
        "task make_box(v: i64) -> Box\n"
        "    make bx: Box = Box { b: 7 as i8, label: \"box_val\", a: v }\n"
        "    send bx\n"
        "finish\n"
        "task shape_and_proj() -> i64\n"
        "    make bx: Box = make_box(50)\n"
        "    make o: Outer = Outer { tag: 5, inner: bx }\n"
        "    when yes\n"
        "        make r: edit Outer = edit o\n"
        "        r.inner.a = 150\n"
        "    finish\n"
        "    send o.inner.a + o.tag + (o.inner.b as i64)\n"
        "finish\n"
        "choices Color\n"
        "    Red\n"
        "    Green\n"
        "    Blue\n"
        "finish\n"
        "task choice_test(c: Color) -> i64\n"
        "    make g: Color = Color.Green\n"
        "    when c same_as g\n"
        "        send 2\n"
        "    finish\n"
        "    when c same_as Color.Blue\n"
        "        send 3\n"
        "    finish\n"
        "    send 1\n"
        "finish\n"
        "task branch_text_drop(flag: bool) -> i64\n"
        "    make t: Text = \"branch_val\"\n"
        "    when flag\n"
        "        make moved: Text = t\n"
        "        send 10\n"
        "    finish\n"
        "    send 20\n"
        "finish\n"
        "task early_return_text(flag: bool) -> i64\n"
        "    make a: Text = \"early_a\"\n"
        "    make b: Text = \"early_b\"\n"
        "    when flag\n"
        "        send 77\n"
        "    finish\n"
        "    send 88\n"
        "finish\n"
        "task tuple_and_option() -> i64\n"
        "    make tup: (Text, i64) = (\"tup\", 33)\n"
        "    make opt: Option[Text] = Some(\"opt_val\")\n"
        "    make opt2: Option[Text] = opt\n"
        "    send 33\n"
        "finish\n";

    char *large_a = (char *)malloc(4097);
    assert(large_a != NULL);
    memset(large_a, 'A', 4096);
    large_a[4096] = '\0';

    size_t full_cap = strlen(src) + 4300;
    char *full_src = (char *)malloc(full_cap);
    assert(full_src != NULL);
    snprintf(full_src, full_cap,
        "%s"
        "task large_text_test() -> i64\n"
        "    make big: Text = \"%s\"\n"
        "    make big2: Text = echo_text(big)\n"
        "    send 4096\n"
        "finish\n",
        src, large_a);
    free(large_a);

    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, full_src);
    bool ok = compile_m10_obj(full_src, "m10_suite.obj", &diags);
    if (!ok) vss_type_diag_print_all(&diags);
    assert(ok);
    vss_type_diag_free(&diags);
    free(full_src);
    printf("[PASS] M10 Aggregate, Text, Projection & Drop Module emitted to m10_suite.obj\n");
}

static void test_m10_safety_and_unsupported_rejections(void) {
    /* 1. Use-after-move of Text rejected BEFORE codegen (E0301) */
    {
        const char *bad_uam =
            "profile systems\n"
            "make s: Text = \"secret\"\n"
            "make t: Text = s\n"
            "say s\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_uam);
        assert(!compile_m10_obj(bad_uam, "m10_no.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0301"));
        assert(fopen("m10_no.obj", "rb") == NULL);
        vss_type_diag_free(&diags);
    }

    /* 2. Move out of edit Shape field rejected (E0316) */
    {
        const char *bad_edit =
            "profile systems\n"
            "shape Holder\n"
            "    field txt: Text\n"
            "finish\n"
            "make h: Holder = Holder { txt: \"pinned\" }\n"
            "make r: edit Holder = edit h\n"
            "make stolen: Text = r.txt\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_edit);
        assert(!compile_m10_obj(bad_edit, "m10_no2.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0316"));
        vss_type_diag_free(&diags);
    }

    /* 3. Unsupported Slice[i64] emits explicit E0701 */
    {
        const char *bad_slice =
            "profile systems\n"
            "task take_slice(s: Slice[i64]) -> i64\n"
            "    send 0\n"
            "finish\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_slice);
        assert(!compile_m10_obj(bad_slice, "m10_no3.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0701"));
        vss_type_diag_free(&diags);
    }

    printf("[PASS] M10 Safety & Unsupported Rejections: E0301 UAM, E0316 edit field move, E0701 Slice[T]\n");
}

int main(void) {
    assert(vss_backend_init());
    test_native_data_layouts();
    test_emit_m10_aggregate_module();
    test_m10_safety_and_unsupported_rejections();
    vss_backend_shutdown();
    printf("\nAll M10 Aggregate/Text/Drop C tests PASSED.\n");
    return 0;
}
