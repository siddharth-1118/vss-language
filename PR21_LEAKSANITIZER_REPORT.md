# PR #21 — LeakSanitizer Report

**Compiler:** `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0`  
**Flags:** `-std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Werror`  
**Environment:** `ASAN_OPTIONS=detect_leaks=1`

---

## Before vs. After (`detect_leaks=1`)

| Target | Baseline (PR #20 Merge) | After PR #21 Fixes |
|---|---|---|
| `c_memory_tests` | PASS (0 leaks) | **PASS** (0 leaks, including 2 new leak tests) |
| `c_gc_stress_tests` | **FAIL** (`gc_possible_root` 8,192 B + compiler strings) | **PASS** (0 leaks, 1,000 graphs + 4-thread GC/VM) |
| `vss_asan run tests/core_test.vss` | **FAIL** (`1,103` B in `95` allocs) | **PASS** (0 leaks) |
| `vss_asan run tests/value_methods_test.vss` | Not run (`detect_leaks=0` in CI) | **PASS** (0 leaks) |
| `vss_asan run tests/phase1_regression_test.vss` | Not run (`detect_leaks=0` in CI) | **PASS** (0 leaks) |

Zero suppressions are used for any of the above targets.
