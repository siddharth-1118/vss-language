# VSS Systems Architecture & Existing Compiler Audit

**Document Status:** Milestone M1 — Initial Audit & Architecture Proposal  
**Target:** Evolving VSS (`Very Simple Syntax`) into a dual-profile language (**VSS Standard** + **VSS Systems**)  
**Baseline Audited:** `vss/` C99/C11 codebase (`vss.exe` test suite: 40 passed, 1 failed — `tests/auth_security_test.vss` failed at runtime with `Table not found` in `execute_params()`)

---

## 1. Audit of Existing VSS Compiler & Runtime

Inspection of `vss/Makefile`, `vss/include/*.h`, and `vss/src/*.c` establishes the actual implemented pipeline as of this audit:

```
Source (.vss)
  │
  ▼
Lexer (src/lexer.c) ──► Tokens (include/token.h)
  │
  ▼
Recursive-Descent Parser (src/parser.c) ──► Heap-Allocated AST (src/ast.c, include/ast.h)
  │
  ▼
Semantic Analyzer (src/semantic.c) ──► Gradual string-tag checks + class/enum/interface tables
  │
  ├──► Bytecode Compiler (src/compiler.c) ──► VSS_Chunk (src/chunk.c) ──► Stack VM (src/vm.c)
  │                                               ▲
  │                                               │ (vss build -> .vssc serialized bytecode)
  │
  └──► Legacy Tree-Walk Interpreter (src/interpreter.c) [compiled into CLI, largely superseded by VM]
```

### 1.1 Implemented vs. Documented / Stubbed Capabilities

| Capability | Actual Implementation Status | Evidence in Codebase |
|---|---|---|
| **Lexer & Parser** | **Implemented.** Hand-written lexer (`lexer.c`) and recursive-descent parser (`parser.c`) supporting English-like syntax, numeric bases (`0x`, `0b`, `0o`, scientific), OOP (`object`, `extends`, `implements`, `interface`, `choices`), closures, comprehensions, `portion`/`rear`, `gather` variadics, default args, and `attempt`/`rescue`/`always`/`raise`. | `vss/include/token.h`, `vss/src/parser.c` |
| **Bytecode VM** | **Implemented.** Stack-based VM (`VSS_VM`, `VSS_STACK_MAX=1024`, `VSS_FRAMES_MAX=256`, `VSS_TRAPS_MAX=32`) with upvalues/closures, `.vssc` bytecode serialization, and `setjmp`/`longjmp` runtime error trapping. | `vss/include/vm.h`, `vss/src/vm.c`, `vss/src/cli.c` |
| **Memory Management** | **Implemented (Single-Thread RC + Cycle GC).** Non-atomic `int ref_count` on heap objects (`VSS_ValString`, `VSS_ValList`, `VSS_ValMap`, `VSS_ObjInstance`, `VSS_ValBuffer`, etc.) plus a thread-local trial-decrement cycle-detecting GC (`VSS_GC_BLACK/GRAY/WHITE/PURPLE`) for lists, maps, and instances. | `vss/include/value.h`, `vss/src/value.c` |
| **Contiguous Buffers & SecretMemory** | **Implemented.** `VSS_ValBuffer` wraps `uint8_t *data` with `size`, `capacity`, and `is_secret` flag (blocking FFI leakage of secret buffers). | `vss/include/value.h`, `vss/src/builtins.c` |
| **Type Checking** | **Minimal / Gradual Only.** `semantic.c` uses string type names (`"number"`, `"text"`, `"boolean"`, `"list"`, `"map"`, `"decimal"`, `"any"`). Unannotated variables/calls/closures default to `"any"`, and `types_compatible()` accepts `"any"` anywhere and conflates `"number"` and `"decimal"`. | `vss/src/semantic.c` |
| **OS Worker Threads** | **Isolated VM-per-Thread Only.** `__thread_spawn` spawns an OS thread that compiles and runs a separate VSS source string in a fresh `VSS_Env` with a global `vss_compile_lock()`. No shared-memory data structures or thread-safe RC. | `vss/src/builtins.c`, `vss/src/platform.c` |
| **Channels (`channel.vss`)** | **Not Thread-Safe.** `vss/packages/channel.vss` is a single-threaded `map`-backed FIFO queue, not a synchronized MPSC/MPMC concurrency primitive. | `vss/packages/channel.vss` |
| **`async` / `await`** | **Stubbed.** `await <expr>` compiles to a call to global `__await`. | `vss/src/compiler.c`, `vss/src/builtins.c` |
| **`shape`** | **Stubbed.** `VSS_STMT_SHAPE` emits an empty `VSS_OP_CLASS` in `compiler.c` without field layout or structural enforcement. | `vss/src/compiler.c` |
| **Dynamic C FFI** | **Implemented (Untyped/Unsafe).** `__ffi_load`, `__ffi_find`, `__ffi_call` (up to 6 args via `uintptr_t`/`double` masks), `__ffi_close`. No compile-time ABI/type verification. | `vss/src/builtins.c`, `vss/packages/ffi.vss` |
| **Native Codegen** | **Not Implemented.** `vss build` emits `.vssc` bytecode chunks, not native machine code or object files. | `vss/src/cli.c` |

### 1.2 Architectural Limitations of the Current Compiler

1. **Global Mutable Compiler State:** `compiler.c` (`current_compiler`, `current_loop`) and `semantic.c` (`interfaces`, `enums`, `classes`) rely on process-global mutable statics, requiring `vss_compile_lock()` even for isolated worker threads and preventing parallel compilation.
2. **Non-Thread-Safe Reference Counting:** `ref_count` is a plain `int` incremented/decremented non-atomically (`vss_value_retain` / `vss_value_release`). Sharing any `VSS_Value` across threads would cause data races and use-after-free.
3. **Boxed Dynamic Values Everywhere:** `VSS_Value` is a tagged union (`VSS_ValueType` + 8-byte union) with heap-allocated containers (`VSS_ValList`, `VSS_ValMap`) and `double` as the sole numeric representation—unsuitable for zero-cost systems abstractions, deterministic memory layout, or hardware-level bit/integer semantics.
4. **Individual `malloc()` Per AST Node:** Poor cache locality and manual cleanup burden (`ast.c`) as the compiler grows.
5. **No IR or Optimization Pipeline:** `compiler.c` emits stack-VM bytecode directly from the AST (`VSS_Stmt`/`VSS_Expr`), leaving no SSA/CFG representation for borrow checking, lifetime/NLL analysis, escape analysis, or native code generation.
6. **C99 Build Default:** `vss/Makefile` uses `-std=c99` by default, while `include/common.h` conditionally uses `_Thread_local` under C11 (`__STDC_VERSION__ >= 201112L`).

---

## 2. Preserving VSS Standard Compatibility

VSS will maintain **two explicitly distinct but front-end-compatible profiles** inside the same `vss` toolchain:

| Dimension | **VSS Standard** (Default) | **VSS Systems** (Opt-In Profile) |
|---|---|---|
| **Activation** | Default for `.vss` files (or `profile standard`) | File/module header `profile systems` or CLI `--profile systems` (and `.vsss` if desired) |
| **Execution Target** | Existing Stack VM (`vm.c`) & `.vssc` bytecode | Native machine code via IR + Cranelift/LLVM backend |
| **Typing** | Dynamic / gradual (`"any"` allowed) | Strict static typing (no implicit `any`) |
| **Memory Model** | Non-atomic RC + cycle-detecting GC | Compile-time ownership, moves, borrows, lifetimes (zero GC) |
| **Runtime Libraries** | 100% preserved (`vss/packages/*`, `builtins.c`) | Systems stdlib (`core`, `alloc`, `sync`, `io`, `net`, `ffi`) |
| **Syntax** | Existing English-like syntax | Shared core syntax + explicit type/ownership/lifetime/unsafe annotations |

### Compatibility Guarantees
- `vss/src/vm.c`, `vss/src/value.c`, `vss/src/builtins.c`, and existing `.vss` / `.vssc` behavior remain untouched for **VSS Standard**.
- Lexer (`token.h`/`lexer.c`) and Parser (`ast.h`/`parser.c`) are shared and extended cleanly with Systems-profile constructs (opt-in keywords/annotations) so Standard programs never break.
- **Unavoidable Profile Differences:**
  1. Unannotated `assign` to an undeclared variable is valid in Standard (creates a dynamic `"any"` binding) and **rejected** in Systems.
  2. Implicit `number` ↔ `text` `+` concatenation and `"number"`/`"decimal"` conflation in Standard are **rejected** in Systems; explicit conversions are required.
  3. Cyclic object graphs are collected by GC in Standard; in Systems, cycles require explicit `Shared` + `Weak` or arena/index handles (no tracing/cycle GC).

---

## 3. Proposed VSS Systems Compiler Architecture

The Systems compiler will be implemented as a **reentrant, arena-allocated, context-struct-driven pipeline** (no global mutable compiler state) alongside the existing C11 bootstrap compiler:

```
Source (.vss)
  │
  ▼
[1. Lexer & 2. Parser]  (Shared frontend, arena-allocated AST + SourceSpan diagnostics)
  │
  ├─► (Profile == Standard) ──► Existing semantic.c ──► compiler.c ──► VSS_Chunk ──► VM
  │
  └─► (Profile == Systems)
        │
        ▼
[3. Name Resolution & Desugaring]  (Module graph, symbol tables, HIR)
        │
        ▼
[4. Static Type Checker]           (Hindley-Milner-inspired local inference, generics, traits)
        │
        ▼
[5. MIR Lowering (CFG)]            (Control-Flow Graph of basic blocks + explicit Drops/Moves)
        │
        ▼
[6. Ownership, Move, Borrow & Lifetime Analysis]  (Dataflow / NLL-style region & alias checks)
        │
        ▼
[7. Optimization & Backend IR Lowering]           (Monomorphization, DCE, Cranelift/LLVM IR)
        │
        ▼
[8. Native Codegen & Linker Integration]          (Object file .o/.obj + system linker -> native binary)
```

### Key Architectural Principles
1. **Context Isolation:** Every pass takes an explicit `VSS_CompileCtx *` (arena, diagnostic sink, interner, target triple). This eliminates `vss_compile_lock()` bottlenecks and prepares for incremental/parallel compilation.
2. **MIR Before Borrow Checking:** Borrow checking and lifetime analysis operate on a **Mid-level IR (MIR)** Control-Flow Graph (rather than directly on the AST), because move tracking, partial initialization, loop-carried borrows, and non-lexical lifetimes (NLL) require explicit control-flow edges and drop points.
3. **Self-Hosting Readiness:** Keeping AST, HIR, Type Table, and MIR as clean, serializable data structures with minimal C-macro magic ensures each pass can later be ported module-by-module into VSS Systems itself (Milestone M15).

---

## 4. Unresolved Questions & Risks

1. **Legacy `interpreter.c` Removal/Isolation:** `interpreter.c` is still compiled into the CLI binary. Should it be deprecated and removed from `Makefile` once verified unused by tests, to reduce maintenance surface?
2. **Header/Profile Detection:** Should `profile systems` be mandatory at the top of Systems files, or also selectable per-package via `vss.json`?
3. **Mixed-Profile Interop:** If a VSS Standard script calls a compiled VSS Systems library, should interop go through a C ABI boundary (`extern "C"`) first, or direct VM native-module registration?
4. **C11 Standard Upgrade:** Updating `Makefile` from `-std=c99` to `-std=c11` gives standardized `<stdatomic.h>` and `_Static_assert` across GCC/Clang/MSVC, but Windows MinGW/MSVC edge cases must be verified in CI.
