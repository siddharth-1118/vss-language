# PR #20.2 — Final Regression Report

**Comparison Baseline:** PR #20.1 (`5567276f2f0`)

| Check | PR #20.1 | PR #20.2 (Windows MSVC) | PR #20.2 (WSL Linux GCC) |
| :--- | :---: | :---: | :---: |
| 17 VSS Test Suites (`core_test` .. `value_methods_test`) | 17/17 PASS | **17/17 PASS** | **17/17 PASS** |
| `tests/c_memory_tests.c` (5 tests) | 5/5 PASS | **5/5 PASS** (`/Od`) | **5/5 PASS** (ASan+UBSan) |
| `tests/c_gc_stress_tests.c` | 12 + 450 graphs | **22 + 1,000 graphs + 4T PASS** | **22 + 1,000 graphs + 4T PASS** (ASan+UBSan) |
| `tests/c_pqc_tests.c` (4 tests) | 4/4 PASS | **4/4 PASS** | **4/4 PASS** |
| `vss lint tests/value_methods_test.vss` | 0 errors, 0 warnings | **0 errors, 0 warnings** | **0 errors, 0 warnings** |
| `vss --explore-json tests/value_methods_test.vss` | PASS | — | **PASS** |
| `vss build` + `.vssc` execution | PASS | — | **PASS** |

No existing tests were removed or weakened. No regressions were introduced.
