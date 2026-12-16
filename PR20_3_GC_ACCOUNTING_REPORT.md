# PR #20.3 — GC Accounting Reconciliation Report

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods`)

---

## 1. Reconciliation of `test_randomized_gc_graphs` Counters

In PR #20.2, `test_randomized_gc_graphs` reported:
- `15,428` generated nodes
- `11,783` live-node checks
- `3,645` unreachable nodes identified
- `10,890` cumulative GC reclamation events

### Root Cause of `10,890 > 3,645`

`test_randomized_gc_graphs` performs **two** distinct reclamation passes per generated graph:
1. **Pass 1 (`vss_gc_collect()` while `keep[]` holds live roots):** Reclaims nodes unreachable from `keep[]` that are in reference cycles (`pass1_gc_reclaimed`).
2. **Pass 2 (`vss_gc_collect()` after releasing `keep[]`):** Reclaims the remaining formerly-live cyclic nodes (`pass2_gc_reclaimed`).
3. **Immediate refcount reclamation (`refcount_freed`):** Acyclic nodes freed immediately when `ref_count` drops to `0` without entering `vss_gc_collect()`.

The previous `total_reclaimed` counter summed **both** Pass 1 and Pass 2 GC collections (`10,890`), which exceeded the Pass 1 unreachable-only count (`3,645`) because Pass 2 also collected the formerly-live cyclic portion of the `11,783` `keep[]` nodes.

---

## 2. Exact Reconciled Accounting (Observed in PR #20.3)

`tests/c_gc_stress_tests.c` now tracks and reports each phase separately:

| Metric | Observed Count | Relationship |
|---|---:|---|
| Total generated nodes (`total`) | `15,428` | `live + unreach` (`11,783 + 3,645`) |
| Live nodes retained across Pass 1 (`live`) | `11,783` | `100%` verified intact before `keep[]` release |
| Unreachable nodes before Pass 1 (`unreach`) | `3,645` | `842` cyclic (Pass 1 GC) + `2,803` acyclic (refcount) |
| Pass 1 GC reclaimed (`pass1_gc`) | `842` | Cyclic unreachable nodes |
| Pass 2 GC reclaimed (`pass2_gc`) | `10,048` | Cyclic formerly-live nodes after `keep[]` release |
| Total GC reclaimed (`total_gc`) | `10,890` | `pass1_gc + pass2_gc` (`842 + 10,048`) |
| Immediate refcount freed (`refcount_freed`) | `4,538` | `total - total_gc` (`15,428 - 10,890`) |
| Unexpectedly reclaimed live nodes | `0` | Verified |
| Double-free / Sanitizer errors | `0` | Verified on MSVC and Linux GCC ASan+UBSan |

Every single generated node (`15,428`) is accounted for without overlap: `total_gc (10,890) + refcount_freed (4,538) = 15,428`.
