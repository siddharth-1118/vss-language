# PR #20.4 — Thread Concurrency Contract Verification

**Repository:** `siddharth-1118/vss-language`  
**PR:** #20 (`feat/builtin-value-methods`)  
**Head SHA:** `82c985304bc5c342875cc2b4e4b67408060eb48f`

---

## 1. Explicit Concurrency Contract

1. **VM Thread Confinement:** A `VSS_VM` instance and its `current_vm_instance`, `vss_resume_vm`, `vss_yield_target`, and `module_cache` (`vss/src/vm.c`) are `VSS_THREAD_LOCAL` and strictly confined to a single OS thread.
2. **GC-Managed Object Cross-Thread Sharing:** GC-managed objects (`VSS_ObjList`, `VSS_ValMap`, `VSS_ObjInstance`, `VSS_ObjClosure`, `VSS_ObjBoundNative`) use non-atomic `ref_count` and `VSS_THREAD_LOCAL` GC buffers (`gc_roots`, `g_white_nodes`). **Objects must not cross OS thread boundaries** except through serialized/copied channels.
3. **API Enforcement vs Documentation:** The runtime enforces isolation between independent VMs via `VSS_THREAD_LOCAL` VM/GC/module-cache state, while **cross-thread object non-sharing is a documented contract** (non-atomic `ref_count` is used for single-thread VM performance).
4. **Concurrent Independent VMs:** Multiple independent VMs can safely parse/compile sequentially under `vss_compile_lock()`/`vss_compile_unlock()` (`g_compile_mutex` in `vss/src/builtins.c`) and then execute `vss_vm_run`, `vss_env_release`, and `vss_gc_collect` **concurrently** on separate OS threads. Verified by `test_multithreaded_independent_gc` (4 threads × 100 cycles) and `test_multithreaded_independent_vm` (4 threads × 5 VM runs) under TSan (`c_gc_tsan` on `ubuntu-latest`) and ASan+UBSan.
5. **Compiler Global State:** `current_compiler` and `current_loop` (`vss/src/compiler.c`) are process-global and consistently protected by `vss_compile_lock()`/`vss_compile_unlock()` in both `vss_worker_thread_fn` (`vss/src/builtins.c`) and `VSS_OP_GRAB` (`vss/src/vm.c`).
6. **CLI Profiling Globals:** `vss_vm_profile_enabled`, `g_prof_entries`, and `g_prof_count` (`vss/src/vm.c:64-73`) are process-global and restricted to single-threaded CLI `--profile` invocations.
