# PR #21 — Memory Lifecycle Implementation

**Repository:** `siddharth-1118/vss-language`  
**Branch:** `feat/runtime-memory-lifecycle`  
**Base SHA:** `3bf684f58996fa5a324f9ec26df5c60e99869636`

---

## Implemented Changes

1. **Compiler Constant Ownership (`vss/src/compiler.c`):**
   - `make_constant(VSS_Value value, int line)` now calls `vss_value_release(value);` after `vss_chunk_add_constant(current_chunk(), value);`, matching `vss_deserialize_function` (`vss/src/cli.c:171-172`).
   - Removed the four redundant manual `vss_function_release(...)` calls (`compiled_body`, `compiled_outer`, `compiled_func`) that previously compensated only for function constants.
2. **Compiler Local Name Cleanup (`vss/src/compiler.c`):**
   - `compiler_end()` now frees all `current_compiler->locals[0 .. local_count-1].name` entries instead of only `locals[0].name`, eliminating leaked parameter/local name strings when functions/closures end with `scope_depth > 0`.
3. **Parser AST Name Cleanup (`vss/src/parser.c`):**
   - Freed temporary `name` and `parent_name` buffers after `vss_stmt_new_object()` and `vss_stmt_new_assign()` (both of which `safe_strdup()` their inputs in `vss/src/ast.c`).
4. **VM Upvalue Close Ownership (`vss/src/vm.c`):**
   - `close_upvalues()` now clears `uv->next = NULL` and calls `vss_upvalue_release(uv)` when unlinking an upvalue from `vm->open_upvalues`, fixing the `+1` refcount leak on every closed upvalue.
5. **Thread-Local GC Cleanup (`vss/include/value.h`, `vss/src/value.c`, `vss/src/builtins.c`):**
   - `vss_gc_collect()` frees `gc_roots` and resets `gc_roots_capacity = 0` when `gc_roots_count` returns to `0`.
   - Added `void vss_gc_thread_cleanup(void)` and called it at the end of `vss_worker_thread_fn` (`vss/src/builtins.c`).
6. **Regression Tests & CI (`tests/c_memory_tests.c`, `.github/workflows/vss_ci.yml`):**
   - Added `test_compiler_constant_ownership_and_cleanup` and `test_thread_local_gc_cleanup_lifecycle`.
   - Enabled `ASAN_OPTIONS=detect_leaks=1` on `c_mem_asan`, `c_gc_asan`, `vss_asan run tests/value_methods_test.vss`, and `vss_asan run tests/phase1_regression_test.vss`.
