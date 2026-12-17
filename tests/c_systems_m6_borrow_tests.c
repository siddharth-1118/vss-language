#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "parser.h"
#include "systems/borrow.h"
#include "systems/mir.h"
#include "systems/mir_builder.h"
#include "systems/mir_cfg.h"
#include "systems/ownership.h"
#include "systems/type.h"
#include "systems/type_check.h"
#include "systems/type_diag.h"

static bool run_borrow_pipeline(const char *src, VSS_SysTypeChecker *tc, VSS_MirProgram *prog) {
    vss_sys_checker_init(tc, src);
    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);

    bool ok = vss_sys_check_program(tc, ast);
    if (ok) {
        ok = vss_mir_lower_program(tc, ast, prog);
        if (ok) ok = vss_ownership_analyze_program(prog, &tc->diags);
        if (ok) ok = vss_borrow_check_program(prog, &tc->diags);
    } else {
        vss_mir_program_init(prog);
    }
    vss_block_free(ast);
    return ok;
}

static void test_immutable_borrowing(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Multiple simultaneous immutable borrows + reads -> VALID */
    const char *ok_src =
        "profile systems\n"
        "make value: i64 = 42\n"
        "make first: view i64 = view value\n"
        "make second: view i64 = view value\n"
        "say *first + *second\n";
    bool ok1 = run_borrow_pipeline(ok_src, &tc, &prog);
    if (!ok1) vss_type_diag_print_all(&tc.diags);
    assert(ok1);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Direct mutation while immutably borrowed -> E0314 */
    const char *bad_mut =
        "profile systems\n"
        "make value: i64 = 42\n"
        "make r: view i64 = view value\n"
        "value = 100\n"
        "say *r\n";
    assert(!run_borrow_pipeline(bad_mut, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Mutate through immutable reference -> E0312 */
    const char *bad_deref_mut =
        "profile systems\n"
        "make value: i64 = 42\n"
        "make r: view i64 = view value\n"
        "*r = 100\n";
    assert(!run_borrow_pipeline(bad_deref_mut, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0312"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M6 Immutable borrowing: multiple views, reads, E0314 direct mut, E0312 deref mut\n");
}

static void test_mutable_borrowing(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Single mutable borrow + deref mutation -> VALID */
    const char *ok_src =
        "profile systems\n"
        "make value: i64 = 10\n"
        "make r: edit i64 = edit value\n"
        "*r = 25\n";
    bool ok1 = run_borrow_pipeline(ok_src, &tc, &prog);
    if (!ok1) vss_type_diag_print_all(&tc.diags);
    assert(ok1);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Second simultaneous mutable borrow (overlapping live ranges) -> E0311 */
    const char *bad_two_edit =
        "profile systems\n"
        "make value: i64 = 10\n"
        "make r1: edit i64 = edit value\n"
        "make r2: edit i64 = edit value\n"
        "*r1 = 20\n"
        "say *r2\n";
    assert(!run_borrow_pipeline(bad_two_edit, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0311"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Immutable borrow during mutable borrow (overlapping live ranges) -> E0311 */
    const char *bad_view_during_edit =
        "profile systems\n"
        "make value: i64 = 10\n"
        "make r1: edit i64 = edit value\n"
        "make r2: view i64 = view value\n"
        "*r1 = 20\n"
        "say *r2\n";
    assert(!run_borrow_pipeline(bad_view_during_edit, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0311"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Direct read/mutation during mutable borrow -> E0314 */
    const char *bad_direct =
        "profile systems\n"
        "make value: i64 = 10\n"
        "make r1: edit i64 = edit value\n"
        "say value\n"
        "*r1 = 20\n";
    assert(!run_borrow_pipeline(bad_direct, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Edit of immutable `keep` -> E0310 */
    const char *bad_keep_edit =
        "profile systems\n"
        "keep c: i64 = 10\n"
        "make r: edit i64 = edit c\n";
    assert(!run_borrow_pipeline(bad_keep_edit, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0310"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M6 Mutable borrowing: exclusivity, E0311, E0314, E0310, valid *r = ...\n");
}

static void test_ownership_and_borrow_interaction(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Borrow after move -> E0313 */
    const char *borrow_moved =
        "profile systems\n"
        "make s: Text = \"hi\"\n"
        "make t: Text = s\n"
        "make r: view Text = view s\n";
    assert(!run_borrow_pipeline(borrow_moved, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0313"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Borrow after valid reinitialization -> VALID */
    const char *borrow_reinit =
        "profile systems\n"
        "make s: Text = \"hi\"\n"
        "make t: Text = s\n"
        "s = \"new\"\n"
        "make r: view Text = view s\n"
        "say r\n";
    bool ok_reinit = run_borrow_pipeline(borrow_reinit, &tc, &prog);
    if (!ok_reinit) vss_type_diag_print_all(&tc.diags);
    assert(ok_reinit);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Move while borrowed -> E0314 */
    const char *move_borrowed =
        "profile systems\n"
        "make s: Text = \"hi\"\n"
        "make r: view Text = view s\n"
        "make t: Text = s\n"
        "say *r\n";
    assert(!run_borrow_pipeline(move_borrowed, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0314"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Direct MIR drop while borrowed (r used after DROP) -> E0315 */
    VSS_TypeArena arena;
    vss_type_arena_init(&arena);
    VSS_TypeDiagList diags;
    vss_type_diag_init(&diags, "");
    VSS_MirFunction *fn = vss_mir_function_new("drop_borrowed", arena.t_unit, 1, 1);
    VSS_MirLocalId x = vss_mir_add_local(fn, "x", arena.t_text, true, true, false, 0, 1, 1);
    VSS_MirLocalId r = vss_mir_add_local(fn, "r", vss_sys_type_ref(&arena, arena.t_text, false), false, false, false, 0, 2, 1);
    VSS_MirLocalId u = vss_mir_add_local(fn, "u", arena.t_text, false, false, true, 0, 4, 1);
    VSS_MirBlockId bb = vss_mir_add_block(fn, 1, 1);
    VSS_MirStmt s1;
    memset(&s1, 0, sizeof(s1));
    s1.kind = VSS_MIR_STMT_ASSIGN;
    s1.line = 2; s1.col = 1;
    s1.as.assign.dest = vss_mir_place_local(r);
    s1.as.assign.rvalue.kind = VSS_MIR_RVAL_REF;
    s1.as.assign.rvalue.as.ref.is_mut = false;
    s1.as.assign.rvalue.as.ref.place = vss_mir_place_local(x);
    vss_mir_block_append_stmt(&fn->blocks[bb], s1);
    VSS_MirStmt s2;
    memset(&s2, 0, sizeof(s2));
    s2.kind = VSS_MIR_STMT_DROP;
    s2.line = 3; s2.col = 1;
    s2.as.drop.place = vss_mir_place_local(x);
    vss_mir_block_append_stmt(&fn->blocks[bb], s2);
    VSS_MirStmt s3;
    memset(&s3, 0, sizeof(s3));
    s3.kind = VSS_MIR_STMT_ASSIGN;
    s3.line = 4; s3.col = 1;
    s3.as.assign.dest = vss_mir_place_local(u);
    s3.as.assign.rvalue.kind = VSS_MIR_RVAL_USE;
    s3.as.assign.rvalue.as.use.kind = VSS_MIR_OP_COPY;
    s3.as.assign.rvalue.as.use.as.place = vss_mir_place_local(r);
    vss_mir_block_append_stmt(&fn->blocks[bb], s3);
    VSS_MirTerminator rt;
    memset(&rt, 0, sizeof(rt));
    rt.kind = VSS_MIR_TERM_RETURN;
    vss_mir_block_set_terminator(&fn->blocks[bb], rt);
    assert(!vss_borrow_check_function(fn, &diags));
    assert(vss_type_diag_has_code(&diags, "E0315"));
    vss_mir_function_free(fn);
    vss_type_diag_free(&diags);
    vss_type_arena_free(&arena);

    printf("[PASS] M6 Ownership+Borrow: borrow-after-move, reinit, move-while-borrowed, drop-while-borrowed\n");
}

static void test_scope_and_lifetime_enforcement(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Nested scope borrow expires before outer mutation -> VALID */
    const char *nested_ok =
        "profile systems\n"
        "make x: i64 = 10\n"
        "when yes\n"
        "    make r: view i64 = view x\n"
        "    say *r\n"
        "finish\n"
        "x = 20\n";
    assert(run_borrow_pipeline(nested_ok, &tc, &prog));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Escaping outer scope: outer ref assigned borrow of inner local -> E0320 */
    const char *escape_scope =
        "profile systems\n"
        "make x: i64 = 1\n"
        "make outer_r: view i64 = view x\n"
        "when yes\n"
        "    make inner: i64 = 99\n"
        "    outer_r = view inner\n"
        "finish\n";
    assert(!run_borrow_pipeline(escape_scope, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0320"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Returning reference to local variable -> E0320 */
    const char *escape_ret =
        "profile systems\n"
        "task bad_ret() -> view i64\n"
        "    make local_v: i64 = 5\n"
        "    send view local_v\n"
        "finish\n";
    assert(!run_borrow_pipeline(escape_ret, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0320"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M6 Lifetimes: nested scope expiration, scope escape (E0320), return escape (E0320)\n");
}

static void test_function_boundaries(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Valid view & edit params + valid single-param returned reference (M2 elision) */
    const char *fn_ok =
        "profile systems\n"
        "task bump(p: edit i64) -> Empty\n"
        "    *p = *p + 1\n"
        "finish\n"
        "task passthrough(r: view i64) -> view i64\n"
        "    send r\n"
        "finish\n"
        "make n: i64 = 5\n"
        "bump(edit n)\n"
        "make res: view i64 = passthrough(view n)\n"
        "say *res\n";
    bool ok_fn = run_borrow_pipeline(fn_ok, &tc, &prog);
    if (!ok_fn) vss_type_diag_print_all(&tc.diags);
    assert(ok_fn);
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Conflicting borrowed arguments in same call: f(view n, edit n) -> E0311 */
    const char *fn_conflict =
        "profile systems\n"
        "task two(a: view i64, b: edit i64) -> Empty\n"
        "    *b = *a + 1\n"
        "finish\n"
        "make n: i64 = 5\n"
        "two(view n, edit n)\n";
    assert(!run_borrow_pipeline(fn_conflict, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0311"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Ambiguous returned reference with 2 input ref params -> E0321 */
    const char *fn_ambig =
        "profile systems\n"
        "task pick(a: view i64, b: view i64) -> view i64\n"
        "    send a\n"
        "finish\n";
    assert(!run_borrow_pipeline(fn_ambig, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0321"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M6 Function boundaries: valid params/returns, conflicting args (E0311), ambiguous lifetime (E0321)\n");
}

static void test_aliasing_projections_and_indices(void) {
    VSS_SysTypeChecker tc;
    VSS_MirProgram prog;

    /* Separate struct fields: view p.x and edit p.y simultaneously -> VALID */
    const char *disjoint_fields =
        "profile systems\n"
        "shape Pair\n"
        "    field x: i64\n"
        "    field y: i64\n"
        "finish\n"
        "make p: Pair = Pair { x: 1, y: 2 }\n"
        "make rx: view i64 = view p.x\n"
        "make ry: edit i64 = edit p.y\n"
        "*ry = *rx + 10\n";
    assert(run_borrow_pipeline(disjoint_fields, &tc, &prog));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Overlapping struct field: view p.x and edit p.x -> E0311 */
    const char *same_field =
        "profile systems\n"
        "shape Pair\n"
        "    field x: i64\n"
        "    field y: i64\n"
        "finish\n"
        "make p: Pair = Pair { x: 1, y: 2 }\n"
        "make rx: view i64 = view p.x\n"
        "make rx2: edit i64 = edit p.x\n"
        "say *rx + *rx2\n";
    assert(!run_borrow_pipeline(same_field, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0311"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    /* Dynamic array indices: conservatively treated as overlapping -> E0311 */
    const char *dyn_index =
        "profile systems\n"
        "make arr: [i64; 3] = [1, 2, 3]\n"
        "make i: i64 = 0\n"
        "make j: i64 = 1\n"
        "make r1: edit i64 = edit arr item i\n"
        "make r2: view i64 = view arr item j\n"
        "*r1 = *r2\n";
    assert(!run_borrow_pipeline(dyn_index, &tc, &prog));
    assert(vss_type_diag_has_code(&tc.diags, "E0311"));
    vss_mir_program_free(&prog);
    vss_sys_checker_free(&tc);

    printf("[PASS] M6 Aliasing: disjoint fields valid, same field E0311, dynamic indices conservatively E0311\n");
}

int main(void) {
    test_immutable_borrowing();
    test_mutable_borrowing();
    test_ownership_and_borrow_interaction();
    test_scope_and_lifetime_enforcement();
    test_function_boundaries();
    test_aliasing_projections_and_indices();
    printf("\nAll M6 Borrow Checker & Reference Safety tests PASSED.\n");
    return 0;
}
