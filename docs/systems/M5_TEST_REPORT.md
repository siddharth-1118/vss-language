# M5 Test & Regression Report

**Document Status:** Milestone M5 Verification Evidence

---

## 1. M5 MIR & Ownership Test Suite (`tests/c_systems_m5_mir_ownership_tests.c`)

- **Compiler:** MSVC `cl.exe` (`/std:c11 /W4 /D_CRT_SECURE_NO_WARNINGS`) — 0 warnings in `mir.c`, `mir_cfg.c`, `mir_builder.c`, `ownership.c`.
- **All M5 Tests PASSED:**
  1. MIR lowering (`__main__` + `task`), `SWITCH_BOOL` (`when`/`otherwise`), loop `during` CFG, `CALL` / `RETURN`, `vss_mir_cfg_validate()`, source-location preservation.
  2. Unsupported construct diagnostic (`repeat 3 times` -> `E0400`) without crash or leak.
  3. Valid move, use-after-move (`E0301`), and valid reinitialization after move.
  4. `Copy` semantics (`i64`, `(i32, Bool)`) and invalid `OP_COPY` on `Text` (`E0303`).
  5. Function argument ownership move (`E0301` after `consume(s)`) and return ownership transfer (`make_msg() -> Text`).
  6. Branch-dependent move (`E0301` "possibly moved"), branch join reinit (valid), and loop-dependent move fixed-point (`E0301`).
  7. Lattice join unit checks and uninitialized local access (`E0302`).

## 2. M3, M4 & CLI Suites

- **M3 (`tests/c_systems_type_tests.c`):** **12 / 12 PASSED**.
- **M4 (`tests/c_systems_m4_integration_tests.c`):** **All PASSED**.
- **CLI `check-systems`:** `valid_systems.vss` exited **0**; `invalid_systems.vss` exited **1** (`E0207`).

## 3. VSS Standard Regression Suite (`.\vss\vss.exe test`)

- **Result:** **40 passed, 1 failed** (`auth_security_test.vss` — pre-existing M1 baseline failure), confirming **zero regressions** to VSS Standard.
