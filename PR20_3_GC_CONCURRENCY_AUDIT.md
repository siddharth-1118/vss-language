# PR #20.3 — GC Concurrency Audit

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods`)  
**Starting Commit:** `5567276f2f0e2370a16c555b81e799c3e1888f75`

---

## 1. PR #20.2 Fix Verification

Two PR #20.2 fixes were present in `vss/src/value.c` and independently verified:

1. **`gc_unbuffer()` root-entry clearing during collection (`vss/src/value.c:103-118`):**
   - When `vss_value_release()` drops an object's `ref_count` to `0` while `gc_collecting == true` (e.g., during phase 4 external-reference release or phase 5 node destruction), `gc_unbuffer(ptr)` clears `gc_roots[i]` via `gc_clear_root_entry(ptr)` instead of leaving a dangling pointer in the active `gc_roots` array.
   - Verified under scenarios 13–22 of `tests/c_gc_stress_tests.c` on both Windows MSVC and Linux GCC ASan+UBSan (`ASAN_OPTIONS=detect_leaks=0`).

2. **Thread-local `gc_collected_count` (`vss/src/value.c:197`):**
   - `gc_collected_count` is declared `static VSS_THREAD_LOCAL size_t gc_collected_count = 0;`, eliminating the data race when independent OS threads run `vss_gc_collect()` concurrently.

---

## 2. Additional Runtime Refcount Defects Discovered & Fixed in PR #20.3

During multi-threaded VM stress testing (`test_multithreaded_independent_vm` in `tests/c_gc_stress_tests.c`), a previously hidden reference-counting pair of bugs in `vss/src/vm.c` was uncovered and fixed:

1. **Duplicate retain on `VSS_OP_GET_GLOBAL` (`vss/src/vm.c:442-446`):**
   - `vss_env_get(vm.globals, name, &val)` already calls `vss_value_retain(*out_value)` (`vss/src/env.c:166`).
   - `VSS_OP_GET_GLOBAL` called `vss_value_retain(val)` a second time before `push(val)`, leaking `+1` reference count on every global variable read.
   - Because of that leak, cyclic globals (`c` and `m` in `thread_vm_worker`) kept `ref_count > 1` after `vss_env_release(env)`, causing `vss_gc_collect()` to return `0` instead of reclaiming the 3 cyclic objects (`c`, `c.push`, `m`).
   - **Fix:** Removed the redundant `vss_value_retain(val)` in `VSS_OP_GET_GLOBAL`.

2. **Missing retain on `VSS_OP_GRAB` cache hit (`vss/src/vm.c:1598-1603`):**
   - Removing the `VSS_OP_GET_GLOBAL` leak immediately exposed a latent use-after-free in `tests/go_stdlib_test.vss` (and `tests/pqc_pure_test.vss`) under both Windows MSVC (`0xC0000374`) and Linux GCC ASan (`heap-use-after-free` in `vss_value_retain` via `vss_env_get`).
   - Root cause: When `grab` hit `module_cache` (`if (cached)`), it assigned `exports = cached->exports;` without calling `vss_value_retain(exports)`, yet the shared epilogue at `vss/src/vm.c:1725` unconditionally called `vss_value_release(exports)`. Repeated `grab` calls on a cached module (e.g., `grab string` inside `filepath.vss`) decremented `module_cache`'s own reference count until `exports` was freed while still referenced by `vm.globals` and `module_cache`.
   - **Fix:** Added `vss_value_retain(exports);` in the `if (cached)` branch of `VSS_OP_GRAB`.

---

## 3. Thread-Confinement Contract

VSS does **not** support sharing mutable GC-managed objects (`VSS_ObjList`, `VSS_ValMap`, `VSS_ObjInstance`, `VSS_ObjClosure`, `VSS_ObjBoundNative`) across OS threads without explicit channel/serialization boundaries:

1. **Per-thread GC heaps & root buffers:** All cycle-collector state (`gc_roots`, `gc_roots_count`, `gc_roots_capacity`, `gc_collecting`, `gc_collected_count`, `g_white_nodes`, `g_white_count`, `g_white_cap`) is `VSS_THREAD_LOCAL` (`vss/src/value.c`). An object allocated and buffered on Thread A must only be released and collected on Thread A.
2. **Per-thread VM state:** `current_vm_instance`, `vss_resume_vm`, `vss_yield_target`, `module_cache`, and `module_cache_count` are `VSS_THREAD_LOCAL` (`vss/src/vm.c`).
3. **Serialized compilation boundary:** Compiler globals (`current_compiler`, `current_loop` in `vss/src/compiler.c`) are process-global and non-thread-local; worker threads in `vss/src/builtins.c` (`vss_worker_thread_fn`) and `tests/c_gc_stress_tests.c` (`thread_vm_worker`) serialize `vss_register_builtins` + `vss_parse_program` + `vss_compile_program` under `vss_compile_lock()` / `vss_compile_unlock()` (`g_compile_mutex`) before running `vss_vm_run`, `vss_env_release`, and `vss_gc_collect` concurrently on isolated thread-local VMs.
4. **Known non-thread-local CLI profiling state:** `vss_vm_profile_enabled`, `g_prof_entries`, and `g_prof_count` (`vss/src/vm.c:64-73`) are process-global and intended only for single-threaded CLI `--profile` runs.

---

## 4. Verdict

With the `VSS_OP_GET_GLOBAL` and `VSS_OP_GRAB` fixes in place alongside the PR #20.2 `gc_unbuffer()` and `VSS_THREAD_LOCAL gc_collected_count` fixes, the cycle collector is sound under both single-threaded reentrant workloads and thread-confined multi-VM execution.
