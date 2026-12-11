# VSS Systems Compiler Roadmap (M1 – M16)

**Document Status:** Milestone M1 Master Plan  
**Rule:** No milestone is marked complete without passing positive tests, negative (compile-fail) tests, sanitizer checks, and regression verification on VSS Standard.

---

## Phase 1: Specification & Static Frontend (M1 – M4)

| Milestone | Scope & Deliverables | Exit Criteria |
|---|---|---|
| **M1 — Existing Compiler Audit & Architecture** | Audit `vss/` C codebase; separate implemented vs. stubbed features; write `docs/systems/*.md` (`ARCHITECTURE`, `LANGUAGE_SPEC`, `MEMORY_MODEL`, `TYPE_SYSTEM`, `SAFETY_GUARANTEES`, `DECISIONS`, `COMPILER_ROADMAP`). | All 7 spec documents reviewed; baseline test status recorded (`40/41` passing in `vss.exe test`). |
| **M2 — VSS Systems Language Specification** | Finalize grammar for `profile systems`, type annotations, `view`/`edit`, `shape`, `choices` ADTs, `interface` bounds, `unsafe`, and error syntax. | Unambiguous grammar; zero conflicts with VSS Standard parser; spec examples parse cleanly. |
| **M3 — Static Type System Prototype** | Reentrant `VSS_CompileCtx` + `VSS_Arena`; `VSS_TypeArena` interning primitives, `shape`, `choices`, `Option`/`Result`, `Ptr`, slices, generics. | Prototype type representation + unit tests in C passing under ASan/UBSan. |
| **M4 — Type Checker Implementation** | Name resolution, HIR lowering, local type inference, trait/interface checking, exhaustive `match`, `unsafe` boundary checks. | Positive + negative (`compile-fail`) test suite; zero `"any"` leaks in Systems mode. |

---

## Phase 2: Ownership, Borrowing & Memory Safety (M5 – M8)

| Milestone | Scope & Deliverables | Exit Criteria |
|---|---|---|
| **M5 — Ownership & Move Semantics** | Lower HIR to CFG **MIR**; track `Owned`/`Moved`/`PartialMoved`; `Copy` vs. move; deterministic `Drop` elaboration. | Use-after-move and double-free tests rejected at compile time. |
| **M6 — Borrow Checker** | Implement XOR mutability (`view` vs. `edit`) over MIR places and projections (`x.field`, `arr[i]`). | Simultaneous mutable/immutable alias tests rejected at compile time. |
| **M7 — Lifetime Analysis** | Non-lexical lifetimes (NLL) liveness/region solver, lifetime elision, explicit `'a` parameters, drop-check soundness. | Dangling-return and outlived-borrow tests rejected; NLL early-drop cases pass. |
| **M8 — Memory Safety Test Suite** | Comprehensive adversarial compile-fail suite (UAF, double-free, aliasing, variance, drop-check, `SecretBytes`) + fuzzing of frontend/MIR. | 100% pass on safety matrix; zero ASan/UBSan errors in compiler. |

---

## Phase 3: Native Compilation & Runtime Systems (M9 – M12)

| Milestone | Scope & Deliverables | Exit Criteria |
|---|---|---|
| **M9 — Intermediate Representation** | Monomorphization of generics, MIR optimizations (DCE, copy propagation, constant folding), `VSS_CodegenBackend` LIR boundary. | Lowered LIR verified against MIR semantics. |
| **M10 — Native Compilation Backend** | Integrate **Cranelift** backend (`--profile systems` -> `.o`/native executable via system linker); debug & release builds; DWARF/PDB line info. | Native executables run without `vss.exe` VM; `vss test` passes native Systems tests. |
| **M11 — Concurrency Safety** | `Send`/`Sync` auto-derivation, `std.thread`, thread-safe `SyncShared[T]`, `Mutex[T]`, `RwLock[T]`, real MPSC `Channel[T]`, atomics; evaluate `async`/`await` state-machine lowering. | Multi-threaded stress tests pass under ThreadSanitizer (TSan) with zero data races. |
| **M12 — C Interoperability** | Static `extern "C"` declarations, C-ABI `shape` layout (`repr(C)`), `Ptr[T]`/`MutPtr[T]`, safe wrapper guidelines, optional C header binding generator. | Verified bi-directional calls with C libraries (and existing PQC/SQLite C code). |

---

## Phase 4: Ecosystem, Tooling & Self-Hosting (M13 – M16)

| Milestone | Scope & Deliverables | Exit Criteria |
|---|---|---|
| **M13 — Standard Library Expansion** | `core`, `alloc` (`Vec`, `Text`, `Map`, `Box`, `Shared`), `io`, `fs`, `net` (TCP/UDP/TLS), `sync`, `time`, `process`. | Cross-platform (Windows, Linux, macOS) stdlib tests passing. |
| **M14 — Diagnostics & Developer Tooling** | Rich error codes (`E0001`..), multi-span source snippets with fix-it hints, `vss lsp` integration for Systems types/borrows, `vss fmt`/`lint` updates. | Diagnostics match Rust/Elm clarity; LSP reports type/borrow errors live. |
| **M15 — Self-Hosting Research & Implementation** | Port Lexer, Parser, Type Checker, MIR, and Borrow Checker into VSS Systems; bootstrap stage0 (C11) -> stage1 (VSS) -> stage2 (VSS). | Stage1 and Stage2 produce bit-identical or semantically identical outputs. |
| **M16 — Benchmarks, Security Audits & Production Readiness** | Benchmark suite vs. C, C++, and Rust (compile time, runtime, RSS, binary size); evaluate optional LLVM `-O3`/LTO backend; formal security & soundness audit. | Reproducible benchmark methodology and verified results published; zero fabricated claims. |
