# M3 Static Type System Implementation Report

**Document Status:** Milestone M3 Completion Report  
**Engineering Principle:** *"Prove that the type system works before building ownership and borrowing on top of it."*

---

## 1. Implemented Features

- **Type Representation (`type.h` / `type.c`):**
  - `Empty` (`Unit`), `Bool`, `i8`/`i16`/`i32`/`i64`, `u8`/`u16`/`u32`/`u64`, `f32`/`f64`, `Char`, `Text`.
  - Literal inference placeholders: `{integer}` (`VSS_SYS_TYPE_INT_LIT`, resolves to `i64`) and `{float}` (`VSS_SYS_TYPE_FLOAT_LIT`, resolves to `f64`).
  - Composites: fixed arrays `[T; N]`, slices `Slice[T]`, tuples `(T1, ..., Tn)`, function types `task(P1, ...) -> Ret`.
  - Nominal & generic types: `shape`, `choices`, `VSS_SYS_TYPE_GENERIC_PARAM`, `VSS_SYS_TYPE_GENERIC_APP`, plus built-in `Option[T]` and `Result[T, E]`.
  - Type equality (`vss_sys_type_equals`), literal unification (`vss_sys_type_unify`), generic substitution (`vss_sys_type_substitute`), and explicit cast validation (`vss_sys_type_is_cast_valid`).
- **Lexical Type Environment (`type_env.h` / `type_env.c`):**
  - Nested lexical scopes (`push_scope` / `pop_scope`), shadowing in inner scopes, duplicate declaration rejection in the same scope, undefined identifier detection, and full context isolation.
- **Diagnostics (`type_diag.h` / `type_diag.c`):**
  - Deterministic structured diagnostics with M2 codes (`E0101`–`E0103`, `E0200`–`E0245`), line/column, expected/actual type strings, and source line context.
- **Type Checker (`type_check.h` / `type_check.c`):**
  - Local type inference (`make`/`keep`), strict assignment checking, arithmetic/comparison/logical operator rules, `when`/`during` boolean condition enforcement, array literal homogeneity & indexing, `shape` literal & field access, `send` return checking, `as` cast checking, and `Option[T]`/`Result[T, E]` generic arity checking.

---

## 2. Unsupported Features (Deferred to M4–M7)

- Ownership, move tracking, `view`/`edit` borrow checking, and NLL lifetimes (M5–M7 — **no ownership or borrow-checking claims are made in M3**).
- User-defined generic `task`/`shape` body checking with trait bounds and exhaustive `match` checking (M4).
- Parser extensions for `task` parameter/return annotations, `as` casts, and tuple expressions (M4).

---

## 3. Complexity & Memory Management

- **Type Arena:** $O(1)$ bump allocation for type nodes; type interning currently uses a linear scan over `arena->all_types` ($O(N)$ per new composite type), which is fast for prototype sizes and can be upgraded to a hash table in M4 if needed.
- **Scope Lookup:** $O(\text{symbols in scope chain})$ linear scan; sufficient for function-local scopes and easily replaced with a per-scope hash map if module-level symbol counts grow large.
