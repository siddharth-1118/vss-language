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

static bool compile_m11_obj(const char *src, const char *obj_path, VSS_TypeDiagList *out_diags) {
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

static void test_send_sync_type_rules(void) {
    VSS_TypeArena a;
    vss_type_arena_init(&a);

    assert(vss_sys_type_is_send(a.t_i64) && vss_sys_type_is_sync(a.t_i64));
    assert(vss_sys_type_is_send(a.t_text) && vss_sys_type_is_sync(a.t_text));

    VSS_SysType *sh_i64 = vss_sys_type_shared(&a, a.t_i64);
    assert(!vss_sys_type_is_send(sh_i64) && !vss_sys_type_is_sync(sh_i64));
    assert(!vss_sys_type_is_copy(sh_i64));

    VSS_SysType *ssh_i64 = vss_sys_type_sync_shared(&a, a.t_i64);
    assert(vss_sys_type_is_send(ssh_i64) && vss_sys_type_is_sync(ssh_i64));

    VSS_SysType *ssh_sh = vss_sys_type_sync_shared(&a, sh_i64);
    assert(!vss_sys_type_is_send(ssh_sh) && !vss_sys_type_is_sync(ssh_sh));

    VSS_SysType *view_i64 = vss_sys_type_ref(&a, a.t_i64, false);
    VSS_SysType *edit_i64 = vss_sys_type_ref(&a, a.t_i64, true);
    assert(vss_sys_type_is_send(view_i64) && vss_sys_type_is_sync(view_i64));
    assert(vss_sys_type_is_send(edit_i64) && !vss_sys_type_is_sync(edit_i64));

    VSS_SysType *mtx_i64 = vss_sys_type_mutex(&a, a.t_i64);
    VSS_SysType *ch_txt = vss_sys_type_channel(&a, a.t_text);
    VSS_SysType *jh_i64 = vss_sys_type_join_handle(&a, a.t_i64);
    assert(vss_sys_type_is_send(mtx_i64) && vss_sys_type_is_sync(mtx_i64));
    assert(vss_sys_type_is_send(ch_txt) && vss_sys_type_is_sync(ch_txt));
    assert(vss_sys_type_is_send(jh_i64) && !vss_sys_type_is_sync(jh_i64));

    vss_type_arena_free(&a);
    printf("[PASS] M11 Send/Sync Type Rules: primitives, Text, Shared (!Send/!Sync), SyncShared, Mutex, Channel, JoinHandle\n");
}

static void test_concurrency_rejections(void) {
    /* 1. Sending Shared[i64] across thread_spawn rejected with E0601 */
    {
        const char *bad_shared =
            "profile systems\n"
            "task w(s: Shared[i64]) -> i64\n"
            "    send 1\n"
            "finish\n"
            "make s: Shared[i64] = shared_new(10)\n"
            "make h: JoinHandle[i64] = thread_spawn(w, s)\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_shared);
        assert(!compile_m11_obj(bad_shared, "m11_bad1.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0601"));
        vss_type_diag_free(&diags);
    }

    /* 2. Sending edit i64 across thread_spawn rejected with E0601 */
    {
        const char *bad_ref =
            "profile systems\n"
            "task w(r: edit i64) -> i64\n"
            "    send *r\n"
            "finish\n"
            "make x: i64 = 5\n"
            "make r: edit i64 = edit x\n"
            "make h: JoinHandle[i64] = thread_spawn(w, r)\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_ref);
        assert(!compile_m11_obj(bad_ref, "m11_bad2.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0601"));
        vss_type_diag_free(&diags);
    }

    /* 3. Wrapping Shared[i64] in SyncShared rejected with E0601 */
    {
        const char *bad_sync =
            "profile systems\n"
            "make s: Shared[i64] = shared_new(1)\n"
            "make ss: SyncShared[Shared[i64]] = sync_shared_new(s)\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_sync);
        assert(!compile_m11_obj(bad_sync, "m11_bad3.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0601"));
        vss_type_diag_free(&diags);
    }

    /* 4. Double thread_join rejected with E0301 (use after move) */
    {
        const char *bad_join =
            "profile systems\n"
            "task w(x: i64) -> i64\n"
            "    send x + 1\n"
            "finish\n"
            "make h: JoinHandle[i64] = thread_spawn(w, 1)\n"
            "make a: i64 = thread_join(h)\n"
            "make b: i64 = thread_join(h)\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_join);
        assert(!compile_m11_obj(bad_join, "m11_bad4.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0301"));
        vss_type_diag_free(&diags);
    }

    /* 5. Use-after-move of Text transferred to thread_spawn rejected with E0301 */
    {
        const char *bad_uam =
            "profile systems\n"
            "task w(t: Text) -> i64\n"
            "    send 1\n"
            "finish\n"
            "make s: Text = \"owned\"\n"
            "make h: JoinHandle[i64] = thread_spawn(w, s)\n"
            "make s2: Text = s\n";
        VSS_TypeDiagList diags;
        vss_type_diag_init(&diags, bad_uam);
        assert(!compile_m11_obj(bad_uam, "m11_bad5.obj", &diags));
        assert(vss_type_diag_has_code(&diags, "E0301"));
        vss_type_diag_free(&diags);
    }

    printf("[PASS] M11 Concurrency Rejections: E0601 (Shared, edit ref, SyncShared), E0301 (double join, moved Text)\n");
}

static void test_emit_m11_concurrency_module(void) {
    const char *src =
        "profile systems\n"
        "task worker_add10(x: i64) -> i64\n"
        "    send x + 10\n"
        "finish\n"
        "task worker_text(s: Text) -> Text\n"
        "    send s\n"
        "finish\n"
        "task worker_mutex(sm: SyncShared[Mutex[i64]]) -> i64\n"
        "    make m: view Mutex[i64] = sync_shared_inner(view sm)\n"
        "    make i: i64 = 0\n"
        "    during i below 100\n"
        "        make v: i64 = mutex_add(m, 10)\n"
        "        i = i + 1\n"
        "    finish\n"
        "    send 1\n"
        "finish\n"
        "task worker_producer(sc: SyncShared[Channel[Text]]) -> i64\n"
        "    make ch: view Channel[Text] = sync_shared_inner(view sc)\n"
        "    make ok1: bool = channel_send(ch, \"msg1\")\n"
        "    make ok2: bool = channel_send(ch, \"msg2\")\n"
        "    make ok3: bool = channel_send(ch, \"msg3\")\n"
        "    channel_close(ch)\n"
        "    send 3\n"
        "finish\n"
        "task worker_oom(x: i64) -> i64\n"
        "    make t: Text = \"child_oom_text\"\n"
        "    send x\n"
        "finish\n"
        "task m11_spawn_scalar(x: i64) -> i64\n"
        "    make h: JoinHandle[i64] = thread_spawn(worker_add10, x)\n"
        "    send thread_join(h)\n"
        "finish\n"
        "task m11_spawn_text_transfer() -> i64\n"
        "    make s: Text = \"hello_thread\"\n"
        "    make h: JoinHandle[Text] = thread_spawn(worker_text, s)\n"
        "    make out: Text = thread_join(h)\n"
        "    send 12\n"
        "finish\n"
        "task m11_sync_shared_mutex() -> i64\n"
        "    make sm: SyncShared[Mutex[i64]] = sync_shared_new(mutex_new(0))\n"
        "    make h1: JoinHandle[i64] = thread_spawn(worker_mutex, sync_shared_clone(view sm))\n"
        "    make h2: JoinHandle[i64] = thread_spawn(worker_mutex, sync_shared_clone(view sm))\n"
        "    make h3: JoinHandle[i64] = thread_spawn(worker_mutex, sync_shared_clone(view sm))\n"
        "    make h4: JoinHandle[i64] = thread_spawn(worker_mutex, sync_shared_clone(view sm))\n"
        "    make r1: i64 = thread_join(h1)\n"
        "    make r2: i64 = thread_join(h2)\n"
        "    make r3: i64 = thread_join(h3)\n"
        "    make r4: i64 = thread_join(h4)\n"
        "    make mv: view Mutex[i64] = sync_shared_inner(view sm)\n"
        "    send mutex_get(mv)\n"
        "finish\n"
        "task m11_channel_text_fifo() -> i64\n"
        "    make sc: SyncShared[Channel[Text]] = sync_shared_new(channel_new_text(2))\n"
        "    make hp: JoinHandle[i64] = thread_spawn(worker_producer, sync_shared_clone(view sc))\n"
        "    make ch: view Channel[Text] = sync_shared_inner(view sc)\n"
        "    make m1: Text = channel_recv(ch)\n"
        "    make m2: Text = channel_recv(ch)\n"
        "    make m3: Text = channel_recv(ch)\n"
        "    make pr: i64 = thread_join(hp)\n"
        "    send pr\n"
        "finish\n"
        "task m11_unjoined_handle_drop() -> i64\n"
        "    make h: JoinHandle[i64] = thread_spawn(worker_add10, 32)\n"
        "    send 1\n"
        "finish\n"
        "task m11_child_oom_call() -> i64\n"
        "    make h: JoinHandle[i64] = thread_spawn(worker_oom, 99)\n"
        "    send thread_join(h)\n"
        "finish\n";

    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, src);
    bool ok = compile_m11_obj(src, "m11_suite.obj", &diags);
    if (!ok) vss_type_diag_print_all(&diags);
    assert(ok);
    vss_type_diag_free(&diags);
    printf("[PASS] M11 Native Concurrency Module emitted to m11_suite.obj\n");
}

int main(void) {
    assert(vss_backend_init());
    test_send_sync_type_rules();
    test_concurrency_rejections();
    test_emit_m11_concurrency_module();
    vss_backend_shutdown();
    printf("\nAll M11 Concurrency C tests PASSED.\n");
    return 0;
}
