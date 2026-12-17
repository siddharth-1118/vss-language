# VSS Systems Architecture & Language Design Decisions (ADR Log)

**Document Status:** Milestone M2 — Updated Decision Records  
**Principle:** Every major design decision is recorded with context, alternatives considered, rationale, and open risks.

---

## ADR-001: Dual-Profile Strategy (VSS Standard vs. VSS Systems)

- **Status:** Accepted (M1, Reaffirmed M2)
- **Decision:** Maintain two profiles sharing the lexer/parser frontend: **VSS Standard** (existing VM + dynamic semantics) and **VSS Systems** (opt-in static typing, ownership/borrowing, native compilation).

## ADR-002: Native Compilation Backend — Cranelift (Primary) vs. LLVM (Future/Release Tier)

- **Status:** Accepted for M10 (Cranelift primary behind `VSS_CodegenBackend`; LLVM evaluated in M16).

## ADR-003: Memory Model — Ownership + Borrowing + Explicit Opt-In `Shared[T]` / `SyncShared[T]`

- **Status:** Accepted (M2 Formalized)
- **Rationale:** Ownership + borrowing provides zero-cost deterministic safety by default. Opt-in `Shared[T]` (`!Send`, `!Sync`) and `SyncShared[T]` (`Send + Sync` iff `T: Send + Sync`) are sufficiently distinct because non-atomic RC never pays atomic overhead and is statically prevented from crossing thread boundaries.

## ADR-004: MIR-Based Borrow & Lifetime Checking (NLL)

- **Status:** Accepted (M2 Formalized)
- **Rationale:** Lowering HIR to CFG MIR enables sound NLL liveness/region analysis, partial-move tracking, and drop elaboration without AST-level false positives.

## ADR-005: Reentrant Compiler Context & Arena Allocation

- **Status:** Accepted

## ADR-006: Explicit `unsafe` Blocks for Raw FFI and Pointer Operations

- **Status:** Accepted

## ADR-007: Profile-Gated Keywords for 100% Standard Backward Compatibility

- **Status:** Accepted (M2)
- **Context:** `vss/src/lexer.c` currently uses a single global keyword table. Reserving `view`, `edit`, `unsafe`, `as`, `try`, `extern`, `public`, `static`, `implement`, `where`, `dyn` globally would break existing VSS Standard scripts using those words as identifiers.
- **Decision:** Recognize Systems-only keywords **only** when `profile systems` is active. In VSS Standard mode, they lex as `VSS_TOKEN_IDENTIFIER`.

## ADR-008: Generic Call Disambiguation (`::[T]`) & `[T]` Type Syntax

- **Status:** Accepted (M2)
- **Context:** VSS uses `[` `]` for lists and indexing. In type position (`: Vec[i32]`, `sends Result[T, E]`), `[T]` is LL(1) unambiguous. In expression position, `foo[i32](x)` conflicts with array indexing `arr[idx](x)`.
- **Decision:** Use `[T]` in all type positions and `foo::[i32](x)` (turbofish) when explicit type arguments are needed in expression position.

## ADR-009: Error Handling in VSS Systems — `Result[T, E]` + `?` (No Unchecked Exceptions)

- **Status:** Accepted (M2)
- **Context:** VSS Standard uses `attempt`/`rescue`/`raise` via VM `setjmp`/`longjmp` traps. Zero-cost native systems code and C FFI cannot safely/cheaply rely on implicit stack unwinding everywhere.
- **Decision:** VSS Systems uses `Result[T, E]` + `?` propagation as its primary error-handling mechanism. Unrecoverable logic/bounds bugs trap/panic cleanly.

## ADR-010: Unconstrained Integer Literal Default (`i64`)

- **Status:** Accepted (M2)
- **Decision:** Unconstrained integer literals default to `i64` (matching 64-bit systems and avoiding silent 32-bit overflow surprises for VSS Standard users migrating from `double`).

---

## Remaining Open Questions (For M3–M4 Prototyping)

1. **String SSO vs. Heap-Only `Text`:** Whether `Text` should use a 24-byte `(ptr, len, cap)` heap layout (simple, predictable C-interop) or Small-String Optimization.
2. **Integer Overflow Mode:** Debug-trap + release-wrap vs. trap-always by default with explicit `.wrapping_add()`.
3. **Operator Overloading Interfaces:** Exact naming of `Add`, `Eq`, `Ord`, `Index` interfaces in `core`.
4. **Module System & `vss.json` Profile Mixing:** How a `profile standard` package depends on a `profile systems` native package (likely via C ABI / native module shim).
