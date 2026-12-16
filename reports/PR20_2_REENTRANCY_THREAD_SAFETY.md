# PR #20.2 — Reentrancy and Thread-Safety Audit

**Scope:** `VSS_THREAD_LOCAL` GC state (`gc_roots`, `g_white_nodes`, `gc_collecting`, `gc_collected_count`) in `vss/src/value.c` and `vss_vm_invoke_value()` in `vss/src/vm.c`.

## 1. Reentrancy Analysis
- `vss_gc_collect()` guards entry with `if (gc_collecting || gc_roots_count == 0) return 0;`.
- `gc_possible_root()` returns immediately when `gc_collecting == true`.
- `gc_unbuffer()` nulls the slot via `gc_clear_root_entry(ptr)` when `gc_collecting == true`, preventing array compaction from invalidating the `gc_roots` loop index.
- VSS has no user-defined finalizer destructors that execute arbitrary bytecode during `vss_value_release()`; destruction only runs deterministic C refcount decrements.

## 2. Newly Discovered & Fixed Thread-Safety Defect
1. **Non-Thread-Local `gc_collected_count` (`vss/src/value.c:197`):**
   - **Reproduction:** `test_multithreaded_independent_gc()` (4 concurrent threads each creating and collecting 4-node cycles) failed `assert(vss_gc_collect() == 4)` under Linux GCC ASan.
   - **Root Cause:** `static size_t gc_collected_count = 0;` lacked `VSS_THREAD_LOCAL`, causing concurrent threads to overwrite and race on `gc_collected_count`.
   - **Fix:** Changed to `static VSS_THREAD_LOCAL size_t gc_collected_count = 0;`.

## 3. Thread-Safety Assumptions & Limitations
- Each OS thread (`thread.spawn`) runs an isolated `VSS_VM` and `VSS_Env` and communicates only via serialized strings (`thread.channel_*`); `VSS_Value` reference counts are non-atomic and **must not** be shared across threads.
- `gc_roots` is a per-thread heap buffer (`VSS_THREAD_LOCAL`); a worker thread that buffers purple roots without calling `vss_gc_collect()` before thread exit will not automatically free `gc_roots` on OS thread teardown.
