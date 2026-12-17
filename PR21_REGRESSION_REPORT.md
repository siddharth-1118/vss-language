# PR #21 — Regression Report

All 17 VSS suites, C unit/GC/PQC tests, linter, `--explore-json`, and `.vssc` bytecode build/execution passed on both Windows MSVC and Linux WSL2 GCC C99 (`-Wall -Wextra -Werror`) with zero regressions:

- `core_test.vss`, `phase1_regression_test.vss`, `pqc_test.vss`, `pqc_pure_test.vss`, `thread_sync_test.vss`, `errors_test.vss`, `stdlib_test.vss`, `packages_test.vss`, `lockfile_test.vss`, `go_features_test.vss`, `go_stdlib_test.vss`, `vss34_upcoming_test.vss`, `comprehension_membership_test.vss`, `destructure_and_multireturn_test.vss`, `gather_and_defaults_test.vss`, `portion_and_rear_test.vss`, `value_methods_test.vss`.
- `c_memory_tests` (7/7), `c_gc_stress_tests` (1000 graphs + 4-thread GC/VM), `c_pqc_tests` (4/4).
