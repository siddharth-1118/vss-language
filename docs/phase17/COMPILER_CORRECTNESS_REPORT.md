# VSS Phase 17.2 — Compiler Correctness Report

**Date:** 2026-12-20  
**Scope:** Core VM/bytecode compiler, AST constant folding, semantic/grab pipeline, Systems borrow/backend ABI, and standard packages.

---

## 1. Confirmed Defects Fixed & Verified

| ID | Component | Root Cause | Fix | Verification |
|---|---|---|---|---|
| **17.2-C1** | `vss/src/ast.c`, `vss/src/interpreter.c`, `vss/src/vm.c` | Modulo `%` cast `rv` to `long long` without checking fractional divisors (`1 % 0.5`), causing `0xC0000094` integer divide-by-zero in AST constant folding, VM, and interpreter. | Added `isfinite()`, exact-integer range checks, `LLONG_MIN % -1` guard, and `fmod()` fallback for non-integer operands. | `tests/phase17_2_regression_test.vss` (`1 % 0.5 == 0`, `5.5 % 2 == 1.5`, `10 % 0` caught by `attempt/rescue`). |
| **17.2-C2** | `vss/src/vm.c` (`VSS_OP_GRAB`) | Missing `read_file_text` NULL/size checks; skipped `vss_semantic_analyze` on imported modules; failed module run returned `false` leaving stale `is_loading=true` cache and bypassing `attempt/rescue`; single-export unwrap dereferenced non-map `exports.as.map`. | Added `size < 0`/OOM checks, `vss_semantic_analyze(mod_ast)`, `remove_cached_module` + `raise_runtime_error` on failure, and `exports.type == VSS_VAL_MAP` guard. | `tests/phase17_2_regression_test.vss` + full 42/42 VM suite. |
| **17.2-C3** | `vss/src/systems/borrow.c` | `find_loan_index` ignored projections (`col`/field/index); `region_outlives_pairs` had a hardcoded 64-entry stack/visited cap. | Added `places_exact_equal()` projection comparison and dynamic `malloc`/`realloc` DFS stack/visited arrays. | Compiled cleanly; `check-systems` on `valid_systems.vss`, `m7_lifetimes.vss`, `invalid_systems.vss` (`E0207`). |
| **17.2-C4** | `vss/src/systems/backend.c` | `say` helper passed narrow scalars (`i8`/`i16`/`i32`/`u8`/`u16`/`u32`/`f32`) without widening to `i64`/`u64`/`f64`. | Emits `VSS_CL_RVAL_CAST` widening temp local before `__vss_say_{i64,u64,f64}`. | Compiled cleanly with Cranelift backend. |
| **17.2-C5** | `packages/string.vss`, `flags.vss`, `migrate.vss`, `vault.vss`, `lockfile.vss`, `filesystem.vss` | `string.substring` param misnamed `len` (actually `end_idx`); `lockfile.vss` reversed `__write(path, json_str)`; `filesystem.create_directory` was a no-op; `migrate.vss` used string-concat SQL. | Unified `(s, start, end_idx)` across callers; fixed `__write(json_str, path)`; wired `create_directory` to new `__mkdir` builtin (`vss_make_dir`); parameterized `migrate.vss` query. | `tests/phase17_2_regression_test.vss` + `tests/lockfile_test.vss`. |

---

## 2. Remaining Compiler Items (Documented for Subsequent Phases)
- `vss/src/systems/type_check.c:1354` `default: return true;` for unimplemented AST statement kinds.
- `vss/src/systems/mir_builder.c` `expr_type()` `i64` fallback for unannotated aggregates, `is_temp` `Text`/handle drops, and non-Copy reassignment drops.
- `vss/src/compiler.c` `keep` immutability, `leave`/`skip` loop-local popping, and `always` on early `send`.
- `vss/src/systems/backend.c` `Shape['a]` `GENERIC_APP` layout and `sync_shared_get`/`mutex_*` non-`i64` `Copy` types.
