# PR #21 — Thread-Local GC Resource Lifecycle Design

**Repository:** `siddharth-1118/vss-language`  
**Branch:** `feat/runtime-memory-lifecycle`

---

## 1. Inventory of Thread-Local GC Resources (`vss/src/value.c`)

| Resource | Declaration | Allocation | Growth / Realloc | Previous Cleanup |
|---|---|---|---|---|
| `gc_roots` / `gc_roots_count` / `gc_roots_capacity` | `static VSS_THREAD_LOCAL` (`value.c:37-39`) | `realloc` in `gc_possible_root` (`value.c:95`) | `64` entries, doubles on overflow | Reset `gc_roots_count = 0` in `vss_gc_collect()`, **never freed** |
| `g_white_nodes` / `g_white_count` / `g_white_cap` | `static VSS_THREAD_LOCAL` (`value.c:212-214`) | `realloc` in `gc_gather_white` (`value.c:224`) | `64` entries, doubles on overflow | Freed at end of `vss_gc_collect()` (`value.c:362-365`) |
| `gc_collecting` | `static VSS_THREAD_LOCAL bool` (`value.c:40`) | Static TLS scalar | N/A | Reset `false` at end of `vss_gc_collect()` |
| `gc_collected_count` | `static VSS_THREAD_LOCAL size_t` (`value.c:197`) | Static TLS scalar | N/A | Reset `0` at start of `vss_gc_collect()` |

---

## 2. Cleanup Design

1. **Immediate buffer reclamation in `vss_gc_collect()` (`vss/src/value.c`):**
   - At the end of `vss_gc_collect()`, once `gc_roots_count` is reset to `0`, free `gc_roots`, set `gc_roots = NULL`, and set `gc_roots_capacity = 0` (matching `g_white_nodes` cleanup on line 362).
   - **Invariant:** Only runs when `!gc_collecting` and all surviving roots have had `gc_buffered = false` cleared. Any future `gc_possible_root()` cleanly allocates a fresh `64`-entry buffer on demand.
2. **Explicit `vss_gc_thread_cleanup()` API (`vss/include/value.h`, `vss/src/value.c`):**
   - Runs `vss_gc_collect()` to reclaim any remaining thread-local cyclic roots, then if `!gc_collecting`, frees `gc_roots` and `g_white_nodes` and resets their counts/capacities to `0`.
   - Called at the end of `vss_worker_thread_fn` (`vss/src/builtins.c`) and in worker threads (`tests/c_gc_stress_tests.c`) so thread-local GC buffers are deterministically reclaimed before OS thread exit across Windows MSVC, Windows MinGW, Linux GCC/Clang, and macOS Clang without relying on C11 `_Thread_local` destructors or platform-specific `FlsAlloc`/`pthread_key_create` hooks.
3. **Requirements Verification:**
   - Executes idempotently at most once per thread exit (or safely multiple times).
   - Never invalidates live objects or accesses destroyed runtime state.
   - Works after normal VM destruction and runtime errors, without global locks.
