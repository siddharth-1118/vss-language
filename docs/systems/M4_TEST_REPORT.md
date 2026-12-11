# M4 Test & Regression Report

**Document Status:** Milestone M4 Verification Evidence

---

## 1. Source-Level Integration & Unit Suites

- **M3 Suite (`tests/c_systems_type_tests.c`):** **12 / 12 PASSED** (0 warnings on `vss/src/systems/*.c`).
- **M4 Source-Level Integration Suite (`tests/c_systems_m4_integration_tests.c`):** **All PASSED**:
  - Positive pipeline: primitives, `1.0` vs `1`, local inference (`i64`, `f64`), arrays `[i32; 3]`, tuples `(i32, Bool)`, `Option[T]`, explicit `as` casts, `task f(a: T) -> R` & `task f needs a: T sends R`.
  - Nested generics: `Option[Option[i32]]`, `Result[Text, i32]`, `Slice[u8]`.
  - Negative diagnostics verified: `E0102`, `E0103`, `E0201`, `E0203`, `E0204`, `E0206`, `E0207`, `E0245`.
  - Malformed input recovery: parser recovers cleanly with `had_error == true` and zero crashes/leaks.

## 2. CLI `vss check-systems` Verification

- `.\vss\vss.exe check-systems tests\systems\valid_systems.vss`: **exit code 0**, zero stdout (confirmed `say sum` was **not** executed).
- `.\vss\vss.exe check-systems tests\systems\invalid_systems.vss`: **exit code 1**, emitted `error[E0207]: line 4, col 5: Return type mismatch: expected 'i64', got 'Bool'.`

## 3. VSS Standard Regression Suite (`.\vss\vss.exe test`)

- **Result:** **40 passed, 1 failed** (`auth_security_test.vss` — pre-existing M1 baseline failure `Table not found` in `execute_params()`), confirming **zero regressions** to VSS Standard.
