# M7 Test & Regression Report

**Document Status:** Milestone M7 Verification Evidence

---

## 1. M7 Lifetime Analysis Suite (`tests/c_systems_m7_lifetime_tests.c`)

- **Compiler:** MSVC `cl.exe` (`/std:c11 /W4 /D_CRT_SECURE_NO_WARNINGS`) — **0 warnings** across all `vss/src/systems/*.c`.
- **All 4 M7 Test Suites PASSED:**
  1. **NLL CFG Liveness:** same-block reuse after last use, multi-`view` -> `edit` transition (`LANGUAGE_SPEC.md` §2.2), branch-sensitive early release & conflict (`E0314`), loop-local NLL vs. loop back-edge conflict (`E0314`), and direct MIR early `DROP` before `STORAGE_DEAD`.
  2. **Explicit `'a` Lifetimes & Outlives:** `task pick_first['a, 'b]` call-site precision (unrelated arg released while returned borrow active), `E0323` outlives violation, `where 'b: 'a` satisfaction, `E0322` undeclared lifetime, `'static` subtyping, and `E0320` local-escape rejection.
  3. **Drop-Check Soundness & `shape['a]`:** trivial `shape Wrapper['a]` early NLL expiration vs. `shape Guard['a]` with `task drop(mine: edit Self)` (`E0314`), scope escape (`E0320`), and functions returning `Wrapper['a]`.
  4. **Reborrowing & >64-Loan Dynamic Bitset:** `edit` -> `view` reborrow expiration + parent resumption, parent/owner conflict while reborrow live (`E0314`), invalid `edit *view_ref` (`E0310`), and 80-loan per-function stress test.

## 2. Previous Milestones, CLI & VSS Standard Regression

- **M3 (`tests/c_systems_type_tests.c`):** **12 / 12 PASSED**.
- **M4 (`tests/c_systems_m4_integration_tests.c`):** **All PASSED**.
- **M5 (`tests/c_systems_m5_mir_ownership_tests.c`):** **All PASSED**.
- **M6 (`tests/c_systems_m6_borrow_tests.c`):** **All 6 PASSED** (updated 6 non-NLL snippets to include trailing reference reads matching `LANGUAGE_SPEC.md` §2.2).
- **CLI `check-systems`:** `tests/systems/valid_systems.vss` exited **0**; `tests/systems/invalid_systems.vss` exited **1** (`E0207`).
- **VSS Standard (`.\vss\vss.exe test`):** **40 passed, 1 failed** (`auth_security_test.vss` — pre-existing M1 baseline failure).
