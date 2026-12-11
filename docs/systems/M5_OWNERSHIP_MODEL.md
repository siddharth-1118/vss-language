# M5 Ownership Model & CFG Dataflow Analysis

**Document Status:** Milestone M5 Ownership Specification  
**Implementation:** `vss/include/systems/ownership.h`, `vss/src/systems/ownership.c`

---

## 1. Ownership-State Lattice

Every local variable in a `VSS_MirFunction` has an abstract ownership state at each CFG point:

| State | Meaning |
|---|---|
| `VSS_OWN_UNINIT` | Uninitialized or `StorageDead` |
| `VSS_OWN_INIT` | Initialized and currently owned |
| `VSS_OWN_MOVED` | Ownership transferred out; invalid to read/move/drop again |
| `VSS_OWN_MAYBE_MOVED` | Join of conflicting paths (e.g., `INIT ⊔ MOVED`); conservatively invalid to read/move, valid to reinitialize |
| `VSS_OWN_DROPPED` | Destroyed at scope exit |

### Lattice Join (`join(a, b)`)
- `X ⊔ X = X`
- `INIT ⊔ MOVED = MAYBE_MOVED`
- `INIT ⊔ UNINIT = MAYBE_MOVED`
- `INIT ⊔ DROPPED = MAYBE_MOVED`
- `MOVED ⊔ DROPPED = MOVED`
- `MAYBE_MOVED ⊔ _ = MAYBE_MOVED`

---

## 2. State Transitions

| Operation | Pre-State | Post-State | Diagnostic on Violation |
|---|---|---|---|
| Entry (param) | — | `INIT` | — |
| Entry (non-param) / `StorageLive` | — | `UNINIT` | — |
| `ASSIGN(local = rvalue)` | any | `INIT` (after RHS evaluated) | — |
| `OP_MOVE(local)` | `INIT` | `MOVED` | `E0301` (if `MOVED`/`MAYBE_MOVED`), `E0302` (if `UNINIT`/`DROPPED`) |
| `OP_COPY(local)` | `INIT` | `INIT` | `E0303` (if `!Copy`), `E0301`/`E0302` if not `INIT` |
| `DROP(local)` | `INIT` / `MAYBE_MOVED` | `DROPPED` | No-op if `MOVED`/`DROPPED`/`UNINIT` (prevents double-free) |

---

## 3. Branch & Loop Analysis Rules

- **Two-Phase RPO Fixed-Point Solver:**
  1. Phase 1 iterates over reachable blocks in Reverse Postorder (RPO), joining predecessor `out_state`s into `in_state[bb]` until fixed point.
  2. Phase 2 emits deterministic diagnostics once using converged `in_state[bb]`.
- **Loops:** Because `out_state[body]` flows back to `in_state[header]`, moving an outer variable inside a `during` loop without reinitializing it turns `in_state[header]` into `MAYBE_MOVED` on iteration 2, and Phase 2 rejects the move/use with `E0301`.

---

## 4. Destruction & Drop Preparation

- Scope exit emits `DROP` + `STORAGE_DEAD` in **reverse declaration order** of locals in that scope.
- `send` emits `DROP` + `STORAGE_DEAD` for all active enclosing scopes before `RETURN`.
- `DROP` on `VSS_OWN_MOVED` is statically elided (no double destruction); `DROP` on `VSS_OWN_MAYBE_MOVED` prepares for stack drop-flag emission in M9/M10.
