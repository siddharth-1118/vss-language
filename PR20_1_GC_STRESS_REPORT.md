# PR #20.1 — Adversarial Cycle GC Stress Report

**Test Suite:** `tests/c_gc_stress_tests.c`

## 1. Defects Discovered & Fixed During GC Stress Testing
1. **Use-After-Free in `gc_collect_white()` (`vss/src/value.c`):**
   - **Discovery:** Caught by Linux GCC ASan (`heap-use-after-free READ of size 1 at src/value.c:248`) during `test_randomized_gc_graphs`.
   - **Root Cause:** Recursive `gc_collect_white()` freed `WHITE` children during DFS traversal, so diamond/multi-edge graphs (`A -> B -> C` and `A -> C`) read `*gc_get_color(C)` after `C` was freed.
   - **Fix:** Replaced recursive collection with a 3-step flat pipeline using `VSS_THREAD_LOCAL VssWhiteNode *g_white_nodes`:
     1. `gc_gather_white()` gathers all `WHITE` nodes once (guarded by `0x40` bit) without freeing anything.
     2. `gc_release_external_from_white_node()` releases non-containers and strictly `BLACK` children while all `WHITE` nodes are still valid.
     3. `gc_free_white_node()` frees every `WHITE` node in a flat loop.
2. **Stale `gc_buffered` Flag on Surviving `BLACK` Roots (`vss/src/value.c`):**
   - **Discovery:** Caught by Scenario 11 (`test_targeted_gc_scenarios` line 134: `assert(vss_gc_collect() == 1)` failed).
   - **Root Cause:** Surviving `BLACK` nodes in `gc_roots` retained `gc_buffered = true` after `gc_roots_count = 0`, preventing `gc_possible_root()` from re-buffering them when later detached.
   - **Fix:** Clear `*gc_get_buffered(v) = false` on all remaining `gc_roots` entries before resetting `gc_roots_count = 0`.

## 2. Stress Test Coverage & Results
- **12 Targeted Scenarios (`test_targeted_gc_scenarios`):**
  1. Self-referential list (`collected=1`)
  2. Self-referential map (`collected=1`)
  3. 2-node & 5-node mixed list/map cycles (`collected=5`)
  4. Multiple incoming references & shared child between live and dead cycles (`collected=2`, live `shared->ref_count == 1`)
  5. Bound method stored in own map receiver (`collected=2`)
  6. Multi-bound-native mixed cycle (`collected=5`)
  7. Repeated collection with changing reachability (`0` while anchored, `1` after detach)
  8. VM shutdown (`vss_vm_run` + `vss_env_release`) with reachable and unreachable cycles (`vm_collected=2`)
- **450 Randomized Deterministic-Seed Graphs (`test_randomized_gc_graphs`, seeds `0x12345678`, `0xCAFEBABE`, `0xDEADBEEF`):**
  - `450` graphs, `6,947` total nodes (lists, maps, bound natives), `4,912` cyclic nodes reclaimed, `0` leaks among kept nodes, all kept nodes verified stringifiable and usable after collection.
- **Sanitizers:** Passed under Linux GCC ASan+UBSan (`detect_leaks=0`) and Windows MSVC `/O2`. (Note: under `detect_leaks=1`, the 12th scenario's `vss_register_builtins` reports 1,224 bytes of pre-existing `stdlib_source` compiler constant retention unrelated to GC; all pure GC graphs have 0 leaks.)
