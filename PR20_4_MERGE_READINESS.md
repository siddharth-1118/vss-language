# PR #20.4 — Merge Readiness Report

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods` → `main`)  
**Exact PR Head SHA:** `82c985304bc5c342875cc2b4e4b67408060eb48f`

---

## Final Verdict: **READY TO MERGE**

A human maintainer can safely approve and merge PR #20.

---

## Summary of Evidence

1. **Exact Head Verified:** PR #20 (`OPEN`, `MERGEABLE`) is at `82c985304bc5c342875cc2b4e4b67408060eb48f`. Between code commit `14c9af0169b` and `82c985304bc`, only the three PR #20.3 audit markdown reports changed.
2. **CI Verification on Exact Head (`49710422969`):** `windows-latest` (MinGW), `ubuntu-latest` (GCC C99, Clang C99, Clang ASan+UBSan, Clang TSan `c_gc_tsan`), and `macos-latest` (Clang C99) all **succeeded** with `0` failures and `0` cancelled jobs.
3. **Local Regression Verification:** Windows MSVC (`/O2 /W3`) and Linux WSL2 GCC 11.4.0 (`-std=c99 -Wall -Wextra -Werror` and ASan+UBSan) passed all 17 VSS suites, `c_memory_tests`, `c_pqc_tests`, `c_gc_stress_tests`, `lint`, `--explore-json`, and `.vssc` bytecode build/execution.
4. **Known Bounded Limitations (Non-Blocking):**
   - GC-managed objects are thread-confined (non-atomic refcounts + `VSS_THREAD_LOCAL` GC/VM/module-cache state).
   - CLI `--profile` globals (`vss_vm_profile_enabled`, `g_prof_entries`, `g_prof_count`) are single-threaded only.
   - Pre-existing compiler constant retention (`vss_chunk_add_constant` in `vss/src/chunk.c`) and bounded 1-per-thread `gc_roots`/`g_white_nodes` scratch buffers remain excluded via `ASAN_OPTIONS=detect_leaks=0`.

## Recommended Post-Merge Follow-Up Work

- Clean up `vss_chunk_add_constant()` caller ownership in `compiler.c` and add optional thread-exit cleanup for `gc_roots`/`g_white_nodes` in a separate maintenance PR so `detect_leaks=1` can be enabled cleanly.
