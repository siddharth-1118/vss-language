# PR #21 — Baseline Audit

**Repository:** `siddharth-1118/vss-language`  
**Remote URL:** `https://github.com/siddharth-1118/vss-language.git`  
**Base Branch:** `main`  
**Verified Base SHA:** `3bf684f58996fa5a324f9ec26df5c60e99869636` (PR #20 merge commit)  
**Working Branch:** `feat/runtime-memory-lifecycle` (isolated worktree at `E:\projects\vss-language\.pr21_worktree`)

---

## 1. Environment & Compiler Versions

- **Windows MSVC:** `Microsoft (R) C/C++ Optimizing Compiler Version 19.52.37032 for x64`
- **Linux WSL2 GCC:** `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0`

---

## 2. Baseline LeakSanitizer Capture (`ASAN_OPTIONS=detect_leaks=1`)

1. **`c_memory_tests`:** **PASS** (0 leaks).
2. **`c_gc_stress_tests`:** **FAIL (`detect_leaks=1`)**:
   - `Direct leak of 4096 byte(s) in 4 object(s)` from `gc_possible_root` (`src/value.c:95`) in `thread_vm_worker`.
   - `Direct leak of 4096 byte(s) in 4 object(s)` from `gc_possible_root` (`src/value.c:95`) in `thread_gc_worker`.
   - Multiple `vss_value_new_string` leaks (`1280` bytes, `960` bytes, `640` bytes, etc.) from `compiler.c` (`vss_compile_program`) in `thread_vm_worker` and `vss_register_builtins`.
3. **`vss_asan run tests/core_test.vss`:** **FAIL (`vss_lsan_exit=1`)**:
   - `SUMMARY: AddressSanitizer: 1103 byte(s) leaked in 95 allocation(s).` — string constants allocated in `compiler.c` and retained by `vss_chunk_add_constant` without caller release.
