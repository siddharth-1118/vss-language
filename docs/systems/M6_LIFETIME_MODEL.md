# M6 Conservative Lexical Lifetime & Function Boundary Model

**Document Status:** Milestone M6 Lifetime Specification

---

## 1. Lexical Scope Enforcement

- Every `VSS_Loan` records `owner_scope_depth` from `fn->locals[owner].scope_depth`.
- A reference local `r` holds provenance bitmask `prov[r]` until `STORAGE_DEAD(r)` (or overwrite).
- Assigning a borrow of an inner-scope local (`scope_depth = D_inner`) to an outer-scope reference (`scope_depth = D_outer < D_inner`) is rejected with `E0320`.
- Nested scopes where `r` is declared and `STORAGE_DEAD` inside the inner scope expire cleanly before outer-scope mutations or drops.

---

## 2. Function-Boundary Rules

1. **Arguments:** `view T` (`Copy`) and `edit T` (non-`Copy`, exclusive) parameters are validated at `CALL`. Conflicting borrows in the same call (`two(view n, edit n)`) are rejected (`E0311`). Temporary call-site borrows expire when the call returns (unless captured into a returned reference).
2. **Return Values:**
   - Returning a reference whose provenance includes any local `VSS_Loan` is rejected (`E0320`).
   - Returning a reference with `PROV_PARAM_BIT` when `ref_param_count <= 1` is accepted (M2 single-input lifetime elision).
   - Returning a reference when `ref_param_count > 1` is conservatively rejected (`E0321`) until M7 explicit `'a` lifetime parameters.
