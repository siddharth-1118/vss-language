# M6 Borrow Checker Architecture

**Document Status:** Milestone M6 Architecture Specification  
**Modules Implemented:**
- `vss/include/systems/borrow.h`, `vss/src/systems/borrow.c`
- `vss/include/systems/borrow_diag.h`, `vss/src/systems/borrow_diag.c`
- Reference type & AST/MIR extensions in `type.h/.c`, `ast.h/.c`, `parser.c`, `type_check.c`, `mir.h/.c`, `mir_builder.c`

---

## 1. Pipeline

```
Source (.vss) -> Lexer -> Parser -> AST -> Type Checker (M4/M6) -> MIR Lowering -> Ownership (M5) -> Borrow Checker (M6) -> Diagnostics
```

---

## 2. Loan & Provenance Representation

- **`VSS_Loan`:** `{ id, is_mut, borrowed_place, origin_local, owner_scope_depth, line, col }`, collected from all `VSS_MIR_RVAL_REF` sites in a `VSS_MirFunction`.
- **Active Loan Set:** 64-bit bitmask (`active_loans`) propagated forward in RPO fixed-point order over `VSS_MirCfg` (union `|=` at CFG join points).
- **Reference Provenance (`prov[local]`):** Per-local bitmask of `loan_id`s plus `PROV_PARAM_BIT` (bit 63) for input reference parameters. Provenance propagates across `ASSIGN(dst = USE(src))` and expires on `STORAGE_DEAD(ref_local)` (and for temporary call arguments at `TERM_CALL` exit).
- **Integrated Ownership State:** `own[local]` (`VSS_OwnershipState`) is tracked alongside `active_loans` so uninitialized, moved, maybe-moved, and dropped values cannot be borrowed (`E0313`).

---

## 3. M7 NLL Readiness

`VSS_SYS_TYPE_REF` already carries `uint32_t region_id`, and `VSS_Loan` separates loan creation from `STORAGE_DEAD` expiration—allowing M7 to replace `STORAGE_DEAD`-based lexical expiration with MIR liveness-based NLL loan killing without replacing the MIR or borrow-conflict engine.
