# PR #20.4 — Independent Final Code Review

**Repository:** `siddharth-1118/vss-language`  
**PR:** #20 (`feat/builtin-value-methods` → `main`)  
**Reviewed Head SHA:** `82c985304bc5c342875cc2b4e4b67408060eb48f`

---

## 1. Repository & Diff Integrity

- **PR Status:** `OPEN`, `MERGEABLE`, `baseRefName: "main"`, `headRefName: "feat/builtin-value-methods"`.
- **Commit Ancestry:** `f649b56b15d` → `3c5d9f72f10` (PR #20) → `5567276f2f0` (PR #20.1) → `14c9af0169b` (PR #20.2/#20.3) → `82c985304bc` (PR #20.3 CI docs).
- **Diff Size:** `43` files changed against `vss/main` (`3465 insertions(+), 151 deletions(-)`). No temporary binaries, `.obj`/`.exe`, `.vssc` files, or unrelated changes are present.

---

## 2. Subsystem-by-Subsystem Invariant Review

| Area | Source | Verified Invariants & Ownership |
|---|---|---|
| **Bound native values (`VSS_VAL_BOUND_NATIVE`)** | `vss/include/value.h`, `vss/src/value.c:593-616, 794-805` | `vss_value_new_bound_native` initializes GC header (`BLACK`, `gc_buffered = false`, `gc_refs = 0`), retains `receiver`, and cleans up cleanly on `strdup` OOM. `vss_value_release` unbuffers on `ref_count == 0`, releases `receiver`, frees `name` and struct; otherwise buffers into `gc_roots`. |
| **Cycle-safe stringification (`VssToStrBuf`)** | `vss/src/value.c:903-1036` | Single-pass `realloc`-backed buffer with `const void *visited[64]` stack-ancestor tracking. Distinguishes true ancestor cycles from repeated DAG references; caps nesting at `depth >= 64`; handles OOM with `safe_strdup("")`. |
| **Two-pass cycle GC & `gc_unbuffer()`** | `vss/src/value.c:103-380` | `gc_collecting` reentrancy guard prevents nested `vss_gc_collect()`. `gc_unbuffer()` clears `gc_roots` entries via `gc_clear_root_entry(ptr)` when `gc_collecting == true`. Three-stage flat `VSS_THREAD_LOCAL g_white_nodes` pipeline (`gc_gather_white` → `gc_release_external_from_white_node` → `gc_free_white_node`) eliminates recursive-destruction UAF. Surviving roots have `gc_buffered` cleared before `gc_roots_count = 0`. |
| **`VSS_OP_GET_GLOBAL` & `VSS_OP_GRAB`** | `vss/src/vm.c:442-446, 1598-1603` | `vss_env_get()` already retains `*out_value`; `VSS_OP_GET_GLOBAL` no longer double-retains. `VSS_OP_GRAB` retains `cached->exports` on cache hit, matching the epilogue `vss_value_release(exports)`. |
| **VM teardown & callback reentrancy** | `vss/src/vm.c:118-150, 1915-2067` | `vss_vm_free` closes open upvalues, releases `vm->globals`, drains stack, frees `last_error`, and restores `prev_vm_instance`. `vss_vm_invoke_value()` supports `VSS_VAL_NATIVE`, `VSS_VAL_BOUND_NATIVE`, `VSS_VAL_CLASS`, and `VSS_VAL_CLOSURE` consistently with `VSS_OP_CALL`, saving/restoring `suppress_error_print` and propagating `last_error`. |
| **List/Map/Buffer methods** | `vss/src/builtins.c:4872-5363` | Higher-order list callbacks snapshot `limit = l->count`, guard `i < limit && i < l->count`, retain `item` across callback invocation, and release `res` on error. Buffer methods enforce `is_secret` redaction, `isfinite()` / `<= 9007199254740991.0` bounds checks, and OOM guards. |

---

## 3. Code Review Conclusion

Zero unresolved critical, high-severity, or compatibility defects remain in the PR #20 diff.
