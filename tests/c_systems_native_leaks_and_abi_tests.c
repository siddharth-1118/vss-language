#include <assert.h>
#include <stdint.h>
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

static bool compile_obj(const char *src, const char *obj_path) {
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

    if (!ok) {
        vss_type_diag_print_all(&tc.diags);
    }

    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);
    vss_block_free(ast);
    return ok;
}

int main(void) {
    const char *src =
        "profile systems\n"
        "shape LabelBox\n"
        "    field label: Text\n"
        "    field tag: i32\n"
        "finish\n"
        "shape RefWrap['a]\n"
        "    field r: view 'a i32\n"
        "finish\n"
        "task echo_txt(t: Text) -> Text\n"
        "    send t\n"
        "finish\n"
        "task make_txt(n: i64) -> Text\n"
        "    send \"worker_text\"\n"
        "finish\n"
        "task text_len_consume(t: Text) -> i64\n"
        "    send 1\n"
        "finish\n"
        "task test_temp_and_say() -> i64\n"
        "    say \"temp_lit_say\"\n"
        "    make ignored: Text = make_txt(1)\n"
        "    send 7\n"
        "finish\n"
        "task test_loop_cond_temps() -> i64\n"
        "    make i: i64 = 0\n"
        "    during (i below 5) and (text_len_consume(\"cond_tmp\") same_as 1)\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send i\n"
        "finish\n"
        "task test_reassignments() -> i64\n"
        "    make s: Text = \"first\"\n"
        "    s = \"second\"\n"
        "    s = echo_txt(s)\n"
        "    make bx: LabelBox = LabelBox { label: \"b0\", tag: 1 }\n"
        "    bx.label = \"b1\"\n"
        "    make arr: [Text; 2] = [\"a0\", \"a1\"]\n"
        "    arr item 0 = \"a0_new\"\n"
        "    send (bx.tag as i64) + 10\n"
        "finish\n"
        "task test_unjoined_text_thread() -> i64\n"
        "    make h: JoinHandle[Text] = thread_spawn(make_txt, 9)\n"
        "    send 33\n"
        "finish\n"
        "task test_generic_copy_concurrency() -> i64\n"
        "    make si: SyncShared[i32] = sync_shared_new(12 as i32)\n"
        "    make iv: i32 = sync_shared_get(view si)\n"
        "    make sf: SyncShared[f64] = sync_shared_new(2.5)\n"
        "    make fv: f64 = sync_shared_get(view sf)\n"
        "    make st: SyncShared[(i32, Bool)] = sync_shared_new((5 as i32, yes))\n"
        "    make tv: (i32, Bool) = sync_shared_get(view st)\n"
        "    make mf: Mutex[f64] = mutex_new(1.25)\n"
        "    make mf_a: f64 = mutex_add(view mf, 2.75)\n"
        "    mutex_set(view mf, 10.5)\n"
        "    make mf_g: f64 = mutex_get(view mf)\n"
        "    make mb: Mutex[Bool] = mutex_new(no)\n"
        "    mutex_set(view mb, yes)\n"
        "    make mb_g: Bool = mutex_get(view mb)\n"
        "    when (iv same_as 12) and (fv same_as 2.5) and (mf_a same_as 4.0) and (mf_g same_as 10.5) and mb_g\n"
        "        send 100\n"
        "    otherwise\n"
        "        send 0\n"
        "    finish\n"
        "finish\n"
        "task test_narrow_cmp_and_lifetime_shape() -> i64\n"
        "    make x: i32 = 4\n"
        "    make f: f32 = 1.5\n"
        "    make w: RefWrap = RefWrap { r: view x }\n"
        "    when (x below 10) and (f below 2.5) and (*w.r same_as 4)\n"
        "        send (x + 3) as i64\n"
        "    otherwise\n"
        "        send 0\n"
        "    finish\n"
        "finish\n";

    assert(compile_obj(src, "soundness_native_suite.obj"));
    printf("[PASS] Emitted soundness_native_suite.obj cleanly\n");
    return 0;
}
