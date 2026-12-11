# M5 Known Limitations & Deferred Work

**Document Status:** Milestone M5 Limitations & Soundness Register

---

1. **No Borrow Checking or Lifetimes (M6–M7):** `view` / `edit` references, aliasing XOR mutability, and NLL lifetimes are not implemented or claimed in M5.
2. **Whole-Local Ownership Granularity:** `VSS_MirPlace` supports `FIELD`/`INDEX` projections in the IR, but M5 tracks ownership at whole-local granularity rather than per-field partial initialization (`PartiallyMoved`).
3. **Unsupported Loop Forms:** `repeat N times`, `repeat each`, and `match` lowering are not yet implemented in `mir_builder.c` and explicitly emit `E0400`.
4. **No User-Defined `Drop` Destructors Yet:** `DROP` statements are emitted in reverse declaration order and elided on `MOVED` locals, but user-defined `Drop` trait dispatch and stack drop-flag codegen belong to M7/M9.
5. **Conservative Loop Fixed-Point:** Moving an outer variable inside a loop even on a dynamically unreachable branch (e.g. `when no`) is conservatively flagged as `MAYBE_MOVED` (`E0301`).
6. **Direct Field Mutation (`p.x = 1.0`):** `VSS_STMT_SET_FIELD` / `VSS_STMT_SET_ITEM` lowering will be added alongside M6 mutable borrowing.
