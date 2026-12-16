# PR #20.3 — Shared State Inventory

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods`)

---

## Classification Legend

1. **Thread-local (`VSS_THREAD_LOCAL`)**: Isolated per OS thread (`_Thread_local` in C11, `__declspec(thread)` on MSVC, `__thread` on GCC/Clang C99, empty on WASM/Emscripten per `vss/include/common.h`).
2. **Synchronized**: Protected by an explicit mutex/critical section (`g_compile_mutex` via `vss_compile_lock()`/`vss_compile_unlock()`).
3. **Atomic**: Lock-free atomic state.
4. **Safely immutable**: Read-only constant/table initialized at compile time or before thread spawn.
5. **Unsafe under concurrent access**: Unsynchronized mutable process-global state (must be confined to single-threaded mode or serialized externally).

---

## Inventory

| Symbol | File | Category | Read/Write Paths & Contract |
|---|---|---|---|
| `gc_roots`, `gc_roots_count`, `gc_roots_capacity` | `vss/src/value.c` | Thread-local | Mutated in `gc_possible_root`, `gc_unbuffer`, `gc_clear_root_entry`, `vss_gc_collect`. Per-thread isolation requires objects not be shared across threads. |
| `gc_collecting` | `vss/src/value.c` | Thread-local | Set `true` during `vss_gc_collect()`, checked by `gc_unbuffer()` and reentrancy guard (`if (gc_collecting \|\| gc_roots_count == 0) return 0;`). |
| `gc_collected_count` | `vss/src/value.c` | Thread-local | Reset and incremented per thread in `vss_gc_collect()` / `gc_free_white_node()`. Fixed in PR #20.2. |
| `g_white_nodes`, `g_white_count`, `g_white_cap` | `vss/src/value.c` | Thread-local | Flat temporary buffer used by `gc_gather_white`, `gc_release_external_from_white_node`, `gc_free_white_node` during `vss_gc_collect()`. |
| `current_vm_instance` | `vss/src/vm.c` | Thread-local | Active VM pointer per OS thread; pushed/restored via `vm->prev_vm_instance` across nested `vss_vm_run` and `vss_vm_invoke_value`. |
| `vss_resume_vm`, `vss_yield_target` | `vss/src/vm.c` | Thread-local | Async/generator resume/yield state per OS thread. |
| `module_cache`, `module_cache_count` | `vss/src/vm.c` | Thread-local | Per-thread `grab` module cache cleared on top-level VM exit (`vm.prev_vm_instance == NULL`) or `vss_vm_clear_module_cache()`. |
| `g_compile_mutex` (`vss_compile_lock` / `vss_compile_unlock`) | `vss/src/builtins.c` | Synchronized | Serializes `vss_register_builtins`, `vss_parse_program`, `vss_compile_program` across worker threads (`vss_worker_thread_fn`, `VSS_OP_GRAB`). |
| `g_threading_init` | `vss/src/builtins.c` | Unsafe if uninitialized before spawn | Initialized lazily in `ensure_threading_init()` (non-atomic `if (!g_threading_init)`). Safe when `vss_register_builtins()` or `vss_compile_lock()` is initialized before spawning concurrent workers. |
| `current_compiler`, `current_loop` | `vss/src/compiler.c` | Synchronized by `g_compile_mutex` | Must only be accessed while holding `vss_compile_lock()`. |
| `vss_vm_profile_enabled`, `g_prof_entries`, `g_prof_count` | `vss/src/vm.c` | Unsafe under concurrent access | Intended strictly for single-threaded CLI `--profile` mode; do not enable `--profile` with concurrent OS threads. |
| `ref_count`, `gc_refs`, `gc_color`, `gc_buffered` | `vss/include/value.h` (`VSS_Obj*`) | Thread-confined | Non-atomic fields; safe because GC-managed heap objects are thread-confined per VM/thread. |
