# M4 Known Limitations & Deferred Work

**Document Status:** Milestone M4 Limitations Register

---

1. **Reserved Standard Keywords as Identifiers:** Existing Standard keywords in `lexer.c` (such as `add` for file append) remain reserved globally; M5+ may gate Standard-only keywords if desired.
2. **Tuple Indexing & Destructuring (`t.0`, `make (a, b) = t`):** Tuple expressions and types are checked in M4; tuple destructuring patterns and `.0` indexing are deferred.
3. **`Result` `Ok`/`Err` & `None` Constructors:** `Some(x)` and `Result[T, E]` type annotations are supported in M4; `Ok(x)`/`Err(e)`/`None` variant constructors and exhaustive `match` checking will be completed alongside full `choices` ADT pattern matching.
4. **Generic `task` Definitions & Trait Bounds:** Type-level generic applications (`Option[T]`, `Result[T, E]`, `Slice[T]`) are checked; user-defined generic `task foo[T: Bound]` and `interface` checking are deferred.
5. **No Ownership, Borrowing, MIR, or Native Codegen:** Explicitly out of scope for M4 (M5–M10).
6. **Makefile Header Dependencies:** `vss/Makefile.win` does not track `.h` dependencies automatically; use `nmake /f Makefile.win clean && nmake /f Makefile.win` after header edits.
