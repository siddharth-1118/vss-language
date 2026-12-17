#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "common.h"
#include "platform.h"
#include "lexer.h"
#include "parser.h"
#include "semantic.h"
#include "compiler.h"
#include "env.h"
#include "vm.h"
#include "interpreter.h"
#include "explorer.h"

static void test_derive_binding_names(void) {
    char buf[128];

    vss_derive_module_binding_name("math", buf, sizeof(buf));
    assert(strcmp(buf, "math") == 0);

    vss_derive_module_binding_name("./utils/helper.vss", buf, sizeof(buf));
    assert(strcmp(buf, "helper") == 0);

    vss_derive_module_binding_name("../shared/cfg", buf, sizeof(buf));
    assert(strcmp(buf, "cfg") == 0);

    vss_derive_module_binding_name("./pkg/index.vss", buf, sizeof(buf));
    assert(strcmp(buf, "pkg") == 0);

    vss_derive_module_binding_name("pkg\\sub\\mod.vss", buf, sizeof(buf));
    assert(strcmp(buf, "mod") == 0);

    vss_derive_module_binding_name("index", buf, sizeof(buf));
    assert(strcmp(buf, "index") == 0);

    printf("PASS: test_derive_binding_names\n");
}

static void test_relative_resolution_and_canonical_paths(void) {
    char fp1[1024], canon1[1024];
    char fp2[1024], canon2[1024];

    assert(vss_resolve_module_path("./shared", "tests/fixtures/modules/entry.vss",
                                   fp1, sizeof(fp1), canon1, sizeof(canon1)));
    assert(vss_resolve_module_path("../shared.vss", "tests/fixtures/modules/pkg/entry.vss",
                                   fp2, sizeof(fp2), canon2, sizeof(canon2)));
    assert(strcmp(canon1, canon2) == 0);

    /* Directory index.vss resolution */
    assert(vss_resolve_module_path("./pkg", "tests/fixtures/modules/entry.vss",
                                   fp1, sizeof(fp1), canon1, sizeof(canon1)));
    assert(strstr(canon1, "index.vss") != NULL);

    /* Explicit relative path must NOT fall back to packages/ */
    assert(!vss_resolve_module_path("./math", "tests/fixtures/modules/entry.vss",
                                    fp1, sizeof(fp1), canon1, sizeof(canon1)));

    printf("PASS: test_relative_resolution_and_canonical_paths\n");
}

static void test_vm_source_path_and_alias_isolation(void) {
    const char *src =
        "grab \"./v1/cfg\" as cfg1\n"
        "grab \"./v2/cfg\" as cfg2\n"
        "grab \"./task_importer\" as ti\n"
        "make sum_ver becomes cfg1.ver + cfg2.ver\n"
        "make tag_res becomes ti.load_inner_label()\n";

    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    assert(vss_semantic_analyze(ast));

    VSS_ObjFunction *fn = vss_compile_program_with_path(ast, "tests/fixtures/modules/synthetic_entry.vss");
    vss_block_free(ast);
    assert(fn != NULL);
    assert(fn->source_path != NULL);

    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    assert(vss_vm_run(fn, env));

    VSS_Value sum_val;
    assert(vss_env_get(env, "sum_ver", &sum_val));
    assert(sum_val.type == VSS_VAL_NUMBER && sum_val.as.number == 3.0);
    vss_value_release(sum_val);

    VSS_Value tag_val;
    assert(vss_env_get(env, "tag_res", &tag_val));
    assert(tag_val.type == VSS_VAL_STRING && strcmp(tag_val.as.string->chars, "inner-ok") == 0);
    vss_value_release(tag_val);

    /* Aliased grab must not pollute globals with 'ver' */
    VSS_Value leaked;
    assert(!vss_env_get(env, "ver", &leaked));

    vss_env_release(env);
    vss_function_release(fn);
    vss_vm_clear_module_cache();
    printf("PASS: test_vm_source_path_and_alias_isolation\n");
}

static void test_module_namespace_gc_cycle(void) {
    vss_gc_collect();

    const char *src =
        "grab \"./pkg\" as mypkg\n"
        "make info becomes mypkg.pkg_info()\n";

    VSS_Lexer lexer;
    vss_lexer_init(&lexer, src);
    VSS_Parser parser;
    vss_parser_init(&parser, &lexer);
    VSS_Block ast = vss_parse_program(&parser);
    assert(!parser.had_error);
    assert(vss_semantic_analyze(ast));

    VSS_ObjFunction *fn = vss_compile_program_with_path(ast, "tests/fixtures/modules/synthetic_entry.vss");
    vss_block_free(ast);
    assert(fn != NULL);

    VSS_Env *env = vss_env_new(NULL);
    vss_register_builtins(env);
    assert(vss_vm_run(fn, env));

    VSS_Value info;
    assert(vss_env_get(env, "info", &info));
    assert(info.type == VSS_VAL_STRING && strcmp(info.as.string->chars, "pkg:inner-ok") == 0);
    vss_value_release(info);

    vss_env_release(env);
    vss_function_release(fn);
    vss_vm_clear_module_cache();

    size_t collected = vss_gc_collect();
    assert(collected >= 2);
    printf("PASS: test_module_namespace_gc_cycle (collected=%zu)\n", collected);
}

static void test_explorer_grab_alias_json(void) {
    const char *src = "grab math as m\nsay m.sqrt(25)\n";
    const char *json = vss_explore_source_json(src, 2000);
    assert(json != NULL);
    assert(strstr(json, "\"alias\":\"m\"") != NULL);
    assert(strstr(json, "\"OP_GRAB_AS\"") != NULL);
    assert(strstr(json, "5") != NULL);
    vss_explorer_free_json();
    printf("PASS: test_explorer_grab_alias_json\n");
}

int main(void) {
    test_derive_binding_names();
    test_relative_resolution_and_canonical_paths();
    test_vm_source_path_and_alias_isolation();
    test_module_namespace_gc_cycle();
    test_explorer_grab_alias_json();
    printf("ALL C MODULE SYSTEM TESTS PASSED.\n");
    return 0;
}
