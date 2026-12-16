# PR #20 — Bound Native Method & Memory-Safety Audit

**Scope:** `VSS_VAL_BOUND_NATIVE`, `VSS_ObjBoundNative`, reference counting, trial-decrement cycle GC (`vss/src/value.c`, `vss/include/value.h`), and `tests/c_memory_tests.c`.

## 1. Lifecycle & Reference Counting
- **Constructor (`vss_value_new_bound_native`):** Allocates `VSS_ObjBoundNative`, duplicates `name`, retains `receiver` via `vss_value_retain(receiver)`, initializes `ref_count = 1`, `gc_refs = 0`, `gc_color = VSS_GC_BLACK`, `gc_buffered = false`. On `malloc` or `safe_strdup` failure, frees partial state and returns `vss_value_new_empty()` without leaking or retaining `receiver`.
- **Retain/Release:** `vss_value_retain` increments `ref_count`. `vss_value_release` decrements `ref_count`; on `0`, unbuffers from `gc_roots`, releases `receiver`, frees `name`, and frees `bound_native`. On `> 0`, registers via `gc_possible_root(v)` for cycle collection.

## 2. Cycle-Detecting GC Audit & Defect F-01
- `gc_is_container` includes `VSS_VAL_BOUND_NATIVE`.
- `gc_for_each_child` traverses `v.as.bound_native->receiver` when `gc_is_container(receiver)` is true.
- **Defect F-01 (Fixed):** A single-pass `gc_collect_white` either leaked live (`BLACK`) receivers or risked reading freed `WHITE` siblings whose `gc_color` was already overwritten to `BLACK`. The two-pass `gc_release_from_white()` + `gc_collect_white()` sequence ensures:
  1. All `BLACK` and non-container children referenced by `WHITE` cycles are released while every `WHITE` object is still valid.
  2. Each `WHITE` node is visited at most once (`0x40` visited bit) and freed once.

## 3. Adversarial C Test Coverage (`tests/c_memory_tests.c`)
All 5 C unit tests pass under both MSVC `/O2` and MSVC `/fsanitize=address`:
1. `test_closure_receiver_refcount`
2. `test_cycle_gc_collection` (collected=2)
3. `test_env_hash_table`
4. `test_bound_native_refcount_and_cycle_gc` (list containing its own `push` bound method + self-cycle, `collected >= 2`)
5. `test_gc_live_receiver_and_mutual_bound_cycles`:
   - White cycle holding bound method on a live `BLACK` receiver `B` -> `collected == 2`, `B->ref_count` drops from `2` back to `1`.
   - Mutually referential bound methods (`L1 -> L2.push`, `L2 -> L1.push`) -> `collected == 4`.
   - DAG shared reference formatting (`[[1, 2], [1, 2]]`).
   - 500x repeated create/destroy + repeated `vss_gc_collect() == 0`.
