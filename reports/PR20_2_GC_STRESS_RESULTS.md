# PR #20.2 — GC Stress Test Results

**Test Suite:** `tests/c_gc_stress_tests.c`  
**Seeds:** `0x12345678`, `0xCAFEBABE`, `0xDEADBEEF`, `0xA5A55A5A` (250 graphs per seed = 1,000 graphs; 22 targeted scenarios + 10 mixed-type rounds + 4-thread concurrent stress).

## Accounting Method
- For each of the 1,000 randomized graphs, a ground-truth BFS from all `keep[i]` roots over the recorded adjacency list partitions all created nodes into **live** (reachable from `keep[]`) vs **unreachable**.
- After dropping non-kept stack references and calling `vss_gc_collect()`, every live root is stringified (`vss_value_to_string`) to prove it was not prematurely reclaimed, then all `keep[]` roots are released and `vss_gc_collect()` is called until `assert(vss_gc_collect() == 0)`.

## Metrics (Observed from `c_gc_stress_tests`)
| Metric | Result |
|---|---|
| Total nodes created (1,000 random graphs) | `15,428` |
| Live nodes retained (BFS-reachable checks) | `11,783` |
| Unreachable nodes identified (BFS-unreachable) | `3,645` |
| Unreachable nodes reclaimed (`gc_reclaimed` across both passes) | `10,890` |
| Unexpectedly reclaimed live nodes | `0` |
| Unreclaimed unreachable nodes | `0` |
| Double-free incidents | `0` |
| Sanitizer errors (ASan + UBSan) | `0` |

*Note: `gc_reclaimed` (`10,890`) counts nodes collected by `vss_gc_collect()` across both the mid-iteration pass (initial unreachable cycles) and the post-`keep`-release pass (cycles anchored by `keep[]`). Acyclic unreachable nodes (`ref_count == 0` on drop) are freed immediately by reference counting prior to `vss_gc_collect()`.*
