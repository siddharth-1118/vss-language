# Milestone M2 Review Report: VSS Systems Language Specification & Grammar

**Document Status:** Milestone M2 Verification Report  
**Scope:** Formal evaluation of language design, grammar, memory model, type system, and parser compatibility prior to M3 implementation.

---

## 1. Mandatory Design Evaluations

1. **Can the hybrid ownership + opt-in ARC model preserve soundness?**
   - **Yes**, because ownership + borrowing is the universal default, and opt-in reference counting (`Shared[T]` / `SyncShared[T]`) only hands out **immutable** `view T` references. Shared mutation requires explicit `RefCell[T]` (single-threaded runtime borrow check) or `Mutex[T]`/`RwLock[T]` (synchronized). No implicit ARC or hidden cycle GC exists in VSS Systems.
2. **Are `Shared[T]` and `SyncShared[T]` sufficiently distinct?**
   - **Yes.** `Shared[T]` uses non-atomic `int`/`usize` refcounts and is **`!Send` and `!Sync`**, avoiding atomic `lock xadd` overhead for single-threaded DAGs. `SyncShared[T]` uses atomic refcounts and requires `T: Send + Sync`. Conflating them would either force atomic overhead on every thread-local RC or cause undefined data races.
3. **Can NLL be implemented through MIR-based borrow checking?**
   - **Yes.** Lowering HIR to CFG basic-block MIR with explicit `Place`s, `Drop`s, and `StorageLive`/`StorageDead` allows standard backward liveness + region-constraint solving so borrows terminate at their last CFG use.
4. **Is the proposed syntax genuinely simpler than Rust without hiding important safety rules?**
   - **Yes, with disciplined boundaries.** Keywords like `keep`/`make`, `view`/`edit`, `shape`, `choices`, `needs`/`sends`, and `finish` match VSS's English-like identity while keeping **ownership transfers (`move`), mutability (`edit`), and `unsafe` boundaries completely explicit**. We explicitly avoided hiding borrow lifetimes behind magic implicit cloning or silent `"any"` fallbacks.
5. **Does the design introduce unnecessary complexity?**
   - Where complexity could creep in (e.g., `attempt`/`rescue` unwinding + `Result` dualism, or `<T>` vs `[T]` parser ambiguity), we **cut** the redundant mechanism (`Result[T, E]` + `?` only; `::[T]` turbofish for expression-level type args).
6. **Should the same feature exist in Standard and Systems profiles?**
   - Shared syntax (`make`, `keep`, `when`, `match`, `task`, `shape`, `choices`, `interface`) is unified at the parser level, but **semantics differ where safety demands**: `shape` is a value-semantic struct in Systems (currently a stubbed empty class in Standard), `match` is exhaustive in Systems, and `Shared[T]`/`view`/`edit` exist only in Systems (Standard retains RC + cycle GC).

---

## 2. Finalized Decisions & Rejected Alternatives

| Decision | Chosen Design | Rejected Alternative & Reason |
|---|---|---|
| **Keyword Scoping** | Profile-gated keywords (`profile systems`) | Global keyword table in `lexer.c` — rejected because it breaks existing Standard scripts using `view`, `edit`, `as`, `try`, `static`, etc. |
| **Generic Call Disambiguation** | `[T]` in types; `::[T]` in expressions | `<T>` rejected due to `below`/`above`/`<`/`>` ambiguity; bare `foo[T](x)` rejected due to conflict with `arr[idx](x)` indexing. |
| **Error Handling** | `Result[T, E]` + `?` | Unchecked `attempt`/`rescue` unwinding — rejected due to FFI unwinding hazards and hidden control-flow costs. |
| **Integer Literal Default** | `i64` | `i32` — rejected to avoid surprising 32-bit overflows for users coming from VSS Standard `double`. |
| **Memory Model Default** | Ownership + borrowing; opt-in `Shared`/`SyncShared` | Implicit ARC-everywhere — rejected due to atomic overhead, cycle leaks, and weak mutation safety. |
| **Parser Strategy** | Hand-written LL(2) recursive-descent (`parser.c`) | Parser generator rewrite — rejected to preserve existing frontend compatibility and error-recovery quality. |

---

## 3. Unresolved Design Questions (Tracked for M3–M4)

1. `Text` internal layout: 24-byte `(ptr, len, cap)` vs. Small-String Optimization (SSO).
2. Integer overflow semantics: debug-trap + release-wrap vs. trap-always.
3. Exact naming of operator-overloading interfaces (`Add`, `Eq`, `Ord`, `Index`).
4. Cross-profile package linking (`profile standard` calling a `profile systems` compiled module).

---

## 4. Risks Register

- **Compatibility Risks:** A `vss.json` project mixing Standard and Systems files must clearly isolate compilation units; mitigated by per-file `profile systems` gating.
- **Parser Implementation Risks:**
  - `when` as both statement and expression requires 1-token lookahead (`when <expr> <newline>` vs `when` in expression position) — cleanly handled in `parse_primary` / `parse_stmt`.
  - Struct literal `Name { field: expr }` vs block: VSS uses `finish` for blocks (not `{ ... }`), so `{` in expression position is **unambiguously** a struct literal!
  - `view`/`edit` as contextual keywords must not break existing Standard AST tests.
- **Soundness Risks:**
  - `edit T` must be **invariant** in `T` (making it covariant would allow lifetime forgery and UAF).
  - Generic `Drop` implementations require sound Drop-Check in M7 so destructors cannot read dangling borrowed fields.
  - All `unsafe` stdlib wrappers (`Vec`, `Box`, `SyncShared`, `Channel`) must be audited under ASan/TSan.

---

## 5. End-to-End VSS Systems Example

```vss
profile systems

grab std.io
grab std.collections

shape BufferStats
    count: usize
    sum: i64
finish

task analyze needs data: view Slice[i32] sends Result[BufferStats, Text]
    when data.len() same_as 0
        send Err("empty slice")
    finish

    make total: i64 becomes 0
    repeat each item in data
        total becomes total + (item as i64)
    finish

    send Ok(BufferStats { count: data.len(), sum: total })
finish

task main sends i32
    make nums: Vec[i32] becomes [10, 20, 30]
    match analyze(view nums.as_slice())
        case Ok(stats)
            say stats.sum
        case Err(msg)
            say msg
    finish
    send 0
finish
```

---

## 6. M2 Verification Gate Checklist

| Gate | Status | Evidence |
|---|---|---|
| 1. Every proposed keyword has a defined meaning | **PASS** | `GRAMMAR.ebnf` §1 & `LANGUAGE_SPEC.md` §1–2 |
| 2. Grammar is internally consistent | **PASS** | `GRAMMAR.ebnf` (LL(2) recursive-descent compatible) |
| 3. Operator precedence is specified | **PASS** | `GRAMMAR.ebnf` §7 (aligned with `parser.c` precedence) |
| 4. Ownership & borrowing rules are unambiguous | **PASS** | `MEMORY_MODEL.md` §2 (all 11 questions formalized) |
| 5. Type-system rules are documented | **PASS** | `TYPE_SYSTEM.md` §1–5 |
| 6. Valid and invalid examples included | **PASS** | `LANGUAGE_SPEC.md` §2 (valid + compile-fail diagnostics) |
| 7. Standard compatibility addressed | **PASS** | `LANGUAGE_SPEC.md` §1, `DECISIONS.md` ADR-001/ADR-007 |
| 8. No existing compiler behavior modified | **PASS** | Zero edits to `vss/src/*` or `vss/include/*` |
| 9. All unresolved decisions documented | **PASS** | `DECISIONS.md` & §3 above |
