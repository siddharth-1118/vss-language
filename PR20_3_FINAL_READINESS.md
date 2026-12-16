# PR #20.3 — Final Readiness Report

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods`, OPEN targeting `main`)  
**Starting Commit:** `5567276f2f0e2370a16c555b81e799c3e1888f75`

---

## 1. Summary of Changes Prepared for Commit

| File | Change |
|---|---|
| `vss/src/value.c` | PR #20.2 fixes: `gc_unbuffer()` calls `gc_clear_root_entry(ptr)` when `gc_collecting == true`; `gc_collected_count` marked `VSS_THREAD_LOCAL`. |
| `vss/src/vm.c` | PR #20.3 fixes: removed duplicate `vss_value_retain(val)` after `vss_env_get()` in `VSS_OP_GET_GLOBAL`; added missing `vss_value_retain(exports)` on `module_cache` hit in `VSS_OP_GRAB`. |
| `tests/c_gc_stress_tests.c` | Reconciled GC accounting (`pass1_gc`, `pass2_gc`, `total_gc`, `refcount_freed`); added `test_multithreaded_independent_vm` (`4` threads x `5` VM runs). |
| `.github/workflows/vss_ci.yml` | Added `c_gc_tsan` (`clang -std=c99 -O1 -g -fsanitize=thread`) to `Linux Clang & Sanitizer Verification` on `ubuntu-latest`. |
| `PR20_3_*.md` | Six PR #20.3 audit deliverables (`GC_CONCURRENCY_AUDIT`, `SHARED_STATE_INVENTORY`, `RACE_DETECTION_REPORT`, `GC_ACCOUNTING_REPORT`, `CROSS_PLATFORM_REPORT`, `FINAL_READINESS`). |

---

## 2. Remaining Risks & Bounded Limitations

1. **Thread-confinement requirement:** GC-managed objects (`VSS_ObjList`, `VSS_ValMap`, `VSS_ObjInstance`, `VSS_ObjClosure`, `VSS_ObjBoundNative`) use non-atomic reference counts and `VSS_THREAD_LOCAL` GC root buffers; sharing mutable GC objects directly across OS threads without serialization is unsupported.
2. **CLI `--profile` state:** `vss_vm_profile_enabled`, `g_prof_entries`, and `g_prof_count` (`vss/src/vm.c`) are process-global and intended only for single-threaded CLI `--profile` mode.
3. **LSan (`detect_leaks=1`) baseline:** Pre-existing compiler/stdlib constant retention and un-freed per-thread `gc_roots` buffers on thread exit are excluded via `ASAN_OPTIONS=detect_leaks=0` in CI.
4. **Native Linux TSan & macOS CI:** Pending GitHub Actions completion after push.

---

## 3. Readiness Verdict

**CONDITIONAL PASS (Pending CI TSan & macOS Verification)** — All local Windows MSVC and Linux GCC C99 + ASan/UBSan regressions, multi-threaded GC/VM stress tests, and exact GC accounting checks pass with zero defects; ready to commit, push to `feat/builtin-value-methods`, and validate on GitHub Actions CI.
