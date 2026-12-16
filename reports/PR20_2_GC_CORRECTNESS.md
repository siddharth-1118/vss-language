# PR #20.2 — Garbage Collector Correctness Audit

**Scope:** Three-stage `WHITE`-node collection pipeline (`gc_gather_white`, `gc_release_external_from_white_node`, `gc_free_white_node`, `vss_gc_collect`) in `vss/src/value.c`.

## 1. Graph Topology & Reachability Transitions
Verified via `tests/c_gc_stress_tests.c` (22 targeted scenarios + 1,000 randomized graphs):
- Self-referential lists and maps, 2-node/5-node/100-node cycles, wide 100-fanout back-edge graphs, diamond dead graphs, shared live+dead children, 10-root shared cycles, duplicate edges, and mixed `VSS_VAL_INSTANCE` + `fields` + `VSS_VAL_LIST` + `VSS_VAL_BOUND_NATIVE` cycles.
- Reachability transitions: anchor-retained cycles (`0` collected), re-acquired/released cycles, detached cycles (`1` collected), repeated `vss_gc_collect()` without intervening allocations (`0`), and VM shutdown with reachable/unreachable cycles.

## 2. Newly Discovered & Fixed Defects
1. **Dangling `gc_roots` Pointer on `BLACK` Container Free During `gc_collecting` (`vss/src/value.c:106`):**
   - **Reproduction:** Scenario 16 (`test_extended_adversarial_gc_scenarios` — cycle containing `VSS_VAL_INSTANCE`, `inst->fields`, `VSS_VAL_LIST`, and `VSS_VAL_BOUND_NATIVE`).
   - **Root Cause:** `vss_value_new_class()` buffered `klass->methods` into `gc_roots`. During `gc_release_external_from_white_node(inst)`, releasing `inst->klass` freed `klass->methods`, but `gc_unbuffer()` returned early because `gc_collecting == true`, leaving a freed pointer in `gc_roots[]` that caused a heap-use-after-free write at `vss_gc_collect()` line 368.
   - **Fix:** Updated `gc_unbuffer()` to call `gc_clear_root_entry(ptr)` (`gc_roots[i].ptr = NULL`) when `gc_collecting == true`.

## 3. Allocation Failure Behavior
- In `gc_gather_white()` (`vss/src/value.c:217-229`), if `realloc(g_white_nodes, ...)` returns `NULL` on OOM, the node is skipped rather than crashing; there is no recoverable OOM retry/abort path in `vss_gc_collect()` (an OOM during collection leaves those `WHITE` nodes uncollected/leaked rather than corrupting memory).
