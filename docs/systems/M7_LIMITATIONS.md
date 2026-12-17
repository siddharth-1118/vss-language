# M7 Known Limitations & Deferred Work

**Document Status:** Milestone M7 Limitations Register

---

1. **`task drop` Body MIR Lowering:** `shape` member tasks (including `task drop`) are type-checked in `type_check.c` and trigger `has_drop` drop-check enforcement at call/drop sites, while lowering member task bodies into standalone MIR functions (`Shape::drop`) is deferred to M9 codegen/monomorphization.
2. **Mixed `[ 'a, T ]` Type + Lifetime Parameters:** `task` and `shape` parameter lists currently support explicit lifetime lists (`['a, 'b]`); mixing generic type parameters `[T]` with `'a` in the same declaration belongs to M9 monomorphization.
3. **Outlives Graph Stack Cap:** Transitive `where` outlives search (`region_outlives_pairs`) uses a 64-entry DFS stack per function signature.
4. **Polonius-Style Conditional Return Borrows:** Returning a borrow from one branch while dropping/re-borrowing in another (`if c { return &x; } ...`) uses standard CFG liveness NLL rather than full Polonius origin-subset point constraints.
