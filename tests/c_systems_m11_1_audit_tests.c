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

static bool compile_m11_1_obj(const char *src,
                              const char *obj_path,
                              const char *target_triple,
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
        if (target_triple) {
            ok = vss_backend_parse_target(target_triple, &opts.target, &tc.diags);
        } else {
            vss_backend_detect_host_target(&opts.target);
        }
        opts.overwrite = true;
        if (ok) ok = vss_backend_compile_program(&prog, &tc, &opts);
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

static void assert_rejected_e0601(const char *src, const char *label) {
    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, src);
    bool ok = compile_m11_1_obj(src, "m11_1_bad.obj", NULL, &diags);
    if (ok || !vss_type_diag_has_code(&diags, "E0601")) {
        fprintf(stderr, "Expected E0601 for %s, got ok=%d\n", label, ok);
        vss_type_diag_print_all(&diags);
        assert(0);
    }
    vss_type_diag_free(&diags);
}

static void test_nested_send_sync_adversarial(void) {
    VSS_TypeArena a;
    vss_type_arena_init(&a);
    VSS_SysType *gp = vss_sys_type_generic_param(&a, "T", 0);
    assert(!vss_sys_type_is_send(gp) && !vss_sys_type_is_sync(gp));
    VSS_SysType *sl = vss_sys_type_slice(&a, a.t_i64);
    assert(!vss_sys_type_is_send(sl) && !vss_sys_type_is_sync(sl));
    vss_type_arena_free(&a);

    assert_rejected_e0601(
        "profile systems\n"
        "task w(x: (Shared[i64], i64)) -> i64\n"
        "    send 1\n"
        "finish\n"
        "make p: (Shared[i64], i64) = (shared_new(1), 2)\n"
        "make h: JoinHandle[i64] = thread_spawn(w, p)\n",
        "tuple containing Shared[i64]");

    assert_rejected_e0601(
        "profile systems\n"
        "task w(x: [Shared[i64]; 2]) -> i64\n"
        "    send 1\n"
        "finish\n"
        "make arr: [Shared[i64]; 2] = [shared_new(1), shared_new(2)]\n"
        "make h: JoinHandle[i64] = thread_spawn(w, arr)\n",
        "array containing Shared[i64]");

    assert_rejected_e0601(
        "profile systems\n"
        "shape Wrap\n"
        "    field s: Shared[i64]\n"
        "finish\n"
        "task w(x: Wrap) -> i64\n"
        "    send 1\n"
        "finish\n"
        "make wr: Wrap = Wrap { s: shared_new(1) }\n"
        "make h: JoinHandle[i64] = thread_spawn(w, wr)\n",
        "shape containing Shared[i64]");

    assert_rejected_e0601(
        "profile systems\n"
        "task w(x: (view i64, i64)) -> i64\n"
        "    send 1\n"
        "finish\n"
        "make v: i64 = 5\n"
        "make p: (view i64, i64) = (view v, 1)\n"
        "make h: JoinHandle[i64] = thread_spawn(w, p)\n",
        "tuple containing non-static view ref");

    assert_rejected_e0601(
        "profile systems\n"
        "make v: i64 = 5\n"
        "make s: SyncShared[view i64] = sync_shared_new(view v)\n",
        "SyncShared[view i64]");

    assert_rejected_e0601(
        "profile systems\n"
        "make v: i64 = 5\n"
        "make m: Mutex[view i64] = mutex_new(view v)\n",
        "Mutex[view i64]");

    printf("[PASS] M11.1 Nested Send/Sync Adversarial Rejections (6x E0601 + GenericParam/Slice)\n");
}

static void test_emit_m11_1_modules(void) {
    const char *src =
        "profile systems\n"
        "task w_clone_drop(ss: SyncShared[Text]) -> i64\n"
        "    make i: i64 = 0\n"
        "    during i below 50\n"
        "        make c: SyncShared[Text] = sync_shared_clone(view ss)\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send 1\n"
        "finish\n"
        "task w_mpmc_prod(sc: SyncShared[Channel[Text]]) -> i64\n"
        "    make ch: view Channel[Text] = sync_shared_inner(view sc)\n"
        "    make i: i64 = 0\n"
        "    during i below 5\n"
        "        make ok: bool = channel_send(ch, \"mpmc_msg\")\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send 5\n"
        "finish\n"
        "task w_mpmc_cons(sc: SyncShared[Channel[Text]]) -> i64\n"
        "    make ch: view Channel[Text] = sync_shared_inner(view sc)\n"
        "    make i: i64 = 0\n"
        "    during i below 5\n"
        "        make msg: Text = channel_recv(ch)\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send 5\n"
        "finish\n"
        "task w_mtx(sm: SyncShared[Mutex[i64]]) -> i64\n"
        "    make m: view Mutex[i64] = sync_shared_inner(view sm)\n"
        "    make i: i64 = 0\n"
        "    during i below 200\n"
        "        make v: i64 = mutex_add(m, 1)\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send 1\n"
        "finish\n"
        "task w_noop(t: Text) -> i64\n"
        "    send 1\n"
        "finish\n"
        "task m11_1_sync_shared_contention() -> i64\n"
        "    make ss: SyncShared[Text] = sync_shared_new(\"shared_payload\")\n"
        "    make h1: JoinHandle[i64] = thread_spawn(w_clone_drop, sync_shared_clone(view ss))\n"
        "    make h2: JoinHandle[i64] = thread_spawn(w_clone_drop, sync_shared_clone(view ss))\n"
        "    make h3: JoinHandle[i64] = thread_spawn(w_clone_drop, sync_shared_clone(view ss))\n"
        "    make h4: JoinHandle[i64] = thread_spawn(w_clone_drop, sync_shared_clone(view ss))\n"
        "    send thread_join(h1) + thread_join(h2) + thread_join(h3) + thread_join(h4)\n"
        "finish\n"
        "task m11_1_mpmc_channel() -> i64\n"
        "    make sc: SyncShared[Channel[Text]] = sync_shared_new(channel_new_text(2))\n"
        "    make p1: JoinHandle[i64] = thread_spawn(w_mpmc_prod, sync_shared_clone(view sc))\n"
        "    make p2: JoinHandle[i64] = thread_spawn(w_mpmc_prod, sync_shared_clone(view sc))\n"
        "    make c1: JoinHandle[i64] = thread_spawn(w_mpmc_cons, sync_shared_clone(view sc))\n"
        "    make c2: JoinHandle[i64] = thread_spawn(w_mpmc_cons, sync_shared_clone(view sc))\n"
        "    make r: i64 = thread_join(c1) + thread_join(c2)\n"
        "    make rp: i64 = thread_join(p1) + thread_join(p2)\n"
        "    send r\n"
        "finish\n"
        "task m11_1_mutex_contention() -> i64\n"
        "    make sm: SyncShared[Mutex[i64]] = sync_shared_new(mutex_new(0))\n"
        "    make h1: JoinHandle[i64] = thread_spawn(w_mtx, sync_shared_clone(view sm))\n"
        "    make h2: JoinHandle[i64] = thread_spawn(w_mtx, sync_shared_clone(view sm))\n"
        "    make h3: JoinHandle[i64] = thread_spawn(w_mtx, sync_shared_clone(view sm))\n"
        "    make h4: JoinHandle[i64] = thread_spawn(w_mtx, sync_shared_clone(view sm))\n"
        "    make d: i64 = thread_join(h1) + thread_join(h2) + thread_join(h3) + thread_join(h4)\n"
        "    send mutex_get(sync_shared_inner(view sm))\n"
        "finish\n"
        "task m11_1_closed_channel_text() -> i64\n"
        "    make ch: Channel[Text] = channel_new_text(2)\n"
        "    channel_close(view ch)\n"
        "    make s: Text = \"dropped_on_closed_send\"\n"
        "    make ok: bool = channel_send(view ch, s)\n"
        "    when ok\n"
        "        send 0\n"
        "    finish\n"
        "    send 1\n"
        "finish\n"
        "task m11_1_sync_shared_oom_text() -> i64\n"
        "    make s: Text = \"oom_preserved\"\n"
        "    make ss: SyncShared[Text] = sync_shared_new(s)\n"
        "    send 1\n"
        "finish\n"
        "task m11_1_thread_spawn_oom_text() -> i64\n"
        "    make s: Text = \"spawn_oom\"\n"
        "    make h: JoinHandle[i64] = thread_spawn(w_noop, s)\n"
        "    send thread_join(h)\n"
        "finish\n";

    VSS_TypeDiagList diags_win;
    vss_type_diag_init(&diags_win, src);
    bool ok_win = compile_m11_1_obj(src, "m11_1_suite.obj", NULL, &diags_win);
    if (!ok_win) vss_type_diag_print_all(&diags_win);
    assert(ok_win);
    vss_type_diag_free(&diags_win);

    VSS_TypeDiagList diags_lin;
    vss_type_diag_init(&diags_lin, src);
    bool ok_lin = compile_m11_1_obj(src, "m11_1_suite_linux.o", "x86_64-unknown-linux-gnu", &diags_lin);
    if (!ok_lin) vss_type_diag_print_all(&diags_lin);
    assert(ok_lin);
    vss_type_diag_free(&diags_lin);

    printf("[PASS] M11.1 Emitted Windows COFF (m11_1_suite.obj) & Linux ELF64 (m11_1_suite_linux.o)\n");
}

int main(void) {
    assert(vss_backend_init());
    test_nested_send_sync_adversarial();
    test_emit_m11_1_modules();
    vss_backend_shutdown();
    printf("\nAll M11.1 Audit C tests PASSED.\n");
    return 0;
}
