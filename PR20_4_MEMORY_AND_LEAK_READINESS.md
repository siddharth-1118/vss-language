# PR #20.4 — Memory & Leak Readiness

**Repository:** `siddharth-1118/vss-language`  
**PR:** #20 (`feat/builtin-value-methods`)  
**Head SHA:** `82c985304bc5c342875cc2b4e4b67408060eb48f`

---

## 1. Investigation of Known LSan Exclusions

Running `tests/c_gc_stress_tests.c` with `ASAN_OPTIONS=detect_leaks=1` on Linux GCC 11.4.0 identified two distinct categories of retained allocations at process exit:

1. **Compiler Constant Retention (`vss/src/chunk.c:52-80`, `vss/src/compiler.c`):**
   - **Root cause:** `compiler.c` allocates constant `VSS_Value` strings (`ref_count = 1`) and passes them to `vss_chunk_add_constant()`, which calls `vss_value_retain(value)` (`ref_count = 2`) without releasing the caller's initial reference.
   - **Scope:** Pre-existing behavior on `main` across all compiled VSS scripts and stdlib compilation; not introduced by PR #20.
   - **Action:** Left untouched in PR #20 to avoid altering compiler ownership semantics outside PR scope; tracked as a bounded pre-existing compiler cleanup item.

2. **Per-Thread `gc_roots` / `g_white_nodes` Buffers (`vss/src/value.c`):**
   - **Root cause:** `gc_roots` and `g_white_nodes` are `VSS_THREAD_LOCAL` scratch buffers grown via `realloc` and reused across `vss_gc_collect()` calls. Worker threads that exit without an explicit thread-exit destructor leave their `1`-per-thread buffer (`4096` bytes across `4` worker threads in `c_gc_stress_tests`) until process exit.
   - **Scope:** Strictly bounded ($O(1)$ buffer per OS thread, not proportional to object count or iterations).

---

## 2. Sanitizer & Memory-Safety Evidence

- **ASan + UBSan (`ASAN_OPTIONS=detect_leaks=0`):** Zero heap-buffer-overflow, stack-use-after-return, use-after-free, double-free, or undefined-behavior findings across `c_memory_tests`, `c_gc_stress_tests`, `value_methods_test.vss`, `phase1_regression_test.vss`, and `core_test.vss` on both local Linux GCC and CI `ubuntu-latest` Clang.
- **Exact GC Accounting:** `15,428` generated nodes = `10,890` GC-collected (`842` Pass 1 + `10,048` Pass 2) + `4,538` immediate refcount-freed; `0` premature reclamations; `0` double-frees.
