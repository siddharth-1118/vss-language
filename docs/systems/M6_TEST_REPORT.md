# M6 Test & Regression Report

**Document Status:** Milestone M6 Verification Evidence

---

## 1. M6 Borrow Checker Test Suite (`tests/c_systems_m6_borrow_tests.c`)

- **Compiler:** MSVC `cl.exe` (`/std:c11 /W4 /D_CRT_SECURE_NO_WARNINGS`) — 0 warnings in `borrow_diag.c`, `borrow.c`.
- **All 6 M6 Test Suites PASSED:**
  1. **Immutable borrowing:** multiple `view`s, `*first + *second` reads, invalid direct mutation (`E0314`), invalid deref mutation (`E0312`).
  2. **Mutable borrowing:** single `edit`, `*r = 25`, invalid second `edit` (`E0311`), invalid `view` during `edit` (`E0311`), invalid direct read during `edit` (`E0314`), invalid `edit` of `keep` (`E0310`).
  3. **Ownership + borrow interaction:** borrow after move (`E0313`), borrow after reinit (valid), move while borrowed (`E0314`), drop while borrowed (`E0315`).
  4. **Scope & lifetimes:** nested scope expiration before outer mutation (valid), scope escape (`E0320`), local reference return escape (`E0320`).
  5. **Function boundaries:** `edit` param mutation, single-param returned `view` (M2 elision), conflicting call args (`E0311`), ambiguous 2-param returned ref (`E0321`).
  6. **Aliasing & projections:** disjoint struct fields `view p.x` + `edit p.y` (valid), same field `view p.x` + `edit p.x` (`E0311`), dynamic array indices `edit arr item i` + `view arr item j` (`E0311`).

## 2. Previous Milestones & CLI Regression

- **M3 (`c_systems_type_tests.c`):** **12 / 12 PASSED**.
- **M4 (`c_systems_m4_integration_tests.c`):** **All PASSED**.
- **M5 (`c_systems_m5_mir_ownership_tests.c`):** **All PASSED**.
- **CLI `check-systems`:** `valid_systems.vss` exited **0**; `invalid_systems.vss` exited **1** (`E0207`).
