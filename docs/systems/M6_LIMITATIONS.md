# M6 Known Limitations & Soundness Register

**Document Status:** Milestone M6 Limitations Register

---

1. **No NLL or Explicit `'a` Lifetimes (M7):** Loans currently expire lexically at `STORAGE_DEAD(ref_local)` rather than at last use in the CFG. Valid NLL patterns (e.g., mutating `x` after the last use of `r` in the same block) are conservatively rejected until M7.
2. **64-Loan Per-Function Bitmask Cap:** `BorrowState` uses a 64-bit bitmask (`VSS_MAX_LOANS = 64`) per function in M6; M7 will generalize to a dynamically sized bitset if functions exceed 64 borrow sites.
3. **Whole-Local Partial Moves Unchanged:** Per-field partial moves remain deferred; `p.x` and `p.y` are field-disjoint for *borrowing*, while whole-struct moves check for any active field loan.
4. **References Stored Inside Structs/Collections:** Storing `view`/`edit` inside `shape` fields or `Vec`/`[T; N]` requires explicit `'a` lifetime parameters (M7).
5. **Reborrowing Chains (`edit` -> `view`):** Multi-hop reborrowing (`make r2 = view *r1`) tracks provenance conservatively; full reborrow-stack modeling belongs to M7.
