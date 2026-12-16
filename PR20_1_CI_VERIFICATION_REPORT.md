# PR #20.1 — CI Verification Report

**Workflow:** `.github/workflows/vss_ci.yml`

## 1. CI Matrix Updates
- **POSIX (`ubuntu-latest`, `macos-latest`):**
  - Builds `vss` with `gcc` on Linux and `clang` on macOS using `-std=c99 -O2 -Wall -Wextra -Werror`.
  - Builds and runs `c_memory_tests`, `c_gc_stress_tests`, and `c_pqc_tests` with `-std=c99 -O2 -Wall -Wextra -Werror`.
- **Linux Clang & Sanitizer Job (`ubuntu-latest`):**
  - Builds `vss_clang` with `clang -std=c99 -O2 -Wall -Wextra -Werror`.
  - Builds `c_mem_asan`, `c_gc_asan`, and `vss_asan` with `clang -std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Werror`.
  - Runs `value_methods_test.vss` and `phase1_regression_test.vss` under ASan + UBSan.
- **Windows (`windows-latest`):**
  - Builds `vss.exe` with MinGW `gcc -std=c99 -O2 -Wall -Wextra -Werror`.
  - Builds and runs `c_memory_tests.exe`, `c_gc_stress_tests.exe`, and `c_pqc_tests.exe`.
- **VSS Test Suite (all 3 OS runners):**
  - Runs 12 CI suites including `tests/value_methods_test.vss`.

## 2. Pre-Push Baseline CI Run
- Run `49700443824` on commit `3c5d9f72f10` passed on `windows-latest` (42s), `macos-latest` (29s), and `ubuntu-latest` (31s).
- A new CI run will be triggered automatically when the PR #20.1 commit is pushed.
