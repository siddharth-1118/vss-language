# PR #20 — Test & Validation Report

**Branch:** `feat/builtin-value-methods`  
**Toolchain:** Windows x64 MSVC (`cl.exe` / `nmake /f Makefile.win`, VS BuildTools 18)

## 1. Build & Sanitizer Verification
- **Release Build (`nmake /f Makefile.win`, `/O2 /W3`):** Clean build of `vss/vss.exe`; zero new compiler warnings in modified files.
- **AddressSanitizer (`cl /O1 /W3 /fsanitize=address`):**
  - `c_mem_asan.exe` (`tests/c_memory_tests.c`): **5/5 PASSED**, 0 ASan errors.
  - `vss_asan.exe` (`tests/value_methods_test.vss`, `tests/phase1_regression_test.vss`, `tests/core_test.vss`): **3/3 PASSED**, 0 ASan errors.

## 2. C Unit Tests
- `tests/c_memory_tests.c`: **5/5 PASSED** (`test_closure_receiver_refcount`, `test_cycle_gc_collection`, `test_env_hash_table`, `test_bound_native_refcount_and_cycle_gc`, `test_gc_live_receiver_and_mutual_bound_cycles`).
- `tests/c_pqc_tests.c`: **4/4 PASSED**.

## 3. VSS Language & Regression Suites (17/17 PASSED)
- `tests/core_test.vss`: **PASSED**
- `tests/phase1_regression_test.vss`: **PASSED**
- `tests/pqc_test.vss`: **PASSED**
- `tests/pqc_pure_test.vss`: **PASSED**
- `tests/thread_sync_test.vss`: **PASSED**
- `tests/errors_test.vss`: **PASSED**
- `tests/stdlib_test.vss`: **PASSED**
- `tests/packages_test.vss`: **PASSED**
- `tests/lockfile_test.vss`: **PASSED**
- `tests/go_features_test.vss`: **PASSED**
- `tests/go_stdlib_test.vss`: **PASSED**
- `tests/vss34_upcoming_test.vss`: **PASSED**
- `tests/comprehension_membership_test.vss`: **PASSED**
- `tests/destructure_and_multireturn_test.vss`: **PASSED**
- `tests/gather_and_defaults_test.vss`: **PASSED**
- `tests/portion_and_rear_test.vss`: **PASSED**
- `tests/value_methods_test.vss` (Sections 1–6 including adversarial regressions): **PASSED**

## 4. Tooling & Bytecode Checks
- `vss.exe lint tests/value_methods_test.vss`: **PASSED** (`0 error(s), 0 warning(s)`, `No issues found!`).
- `vss.exe build tests/value_methods_test.vss` + `vss.exe run tests/value_methods_test.vssc`: **PASSED**.
