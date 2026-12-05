# VSS Architectural Gaps & Subsystem Evolution Plan
**Project:** Very Simple Syntax (VSS) Programming Language  
**Target Architecture:** VSS Compiler, VM & Standard Library (C Implementation)  
**Author / Maintainer:** Vooka Sai Siddharth  
**Document Version:** 1.0.0 (Milestone 1 Compiler Audit)  
**Date:** 2026-11-08  

---

## 1. Subsystem Architecture Overview

The VSS codebase is structured as a modular C pipeline:

```
[ Source Text (.vss) ]
         │
         ▼
[ Lexer / Tokenizer (lexer.c) ]
         │
         ▼
[ Recursive-Descent Parser (parser.c) ] ──▶ [ Abstract Syntax Tree (ast.c) ]
                                                            │
                     ┌──────────────────────────────────────┴──────────────────────┐
                     ▼                                                             ▼
     [ Bytecode Compiler (compiler.c) ]                              [ Tree-Walk Interpreter (interpreter.c) ]
                     │                                                             │
                     ▼                                                             ▼
         [ Bytecode Chunk (chunk.c) ]                                  [ Environment Scopes (env.c) ]
                     │                                                             │
                     ▼                                                             ▼
           [ Stack VM (vm.c) ] ◀─────── [ Native C Builtins (builtins.c) ] ────────┘
                     │                               ▲
                     ▼                               │
        [ Platform Abstraction ] ────────────────────┘
             (platform.c)
```

---

## 2. Comprehensive Subsystem Audit & Bottlenecks

### A. Lexer & Tokenizer (`lexer.c`, `include/lexer.h`)

#### Current Implementation
- Hand-written single-character lookahead scanner.
- Keyword lookup table mapping 53 keywords to `VSS_TokenType`.
- Clean token emission with line and column tracking.

#### Architectural Gaps
1. **UTF-8 Multi-Byte Character Handling:**
   - The scanner operates primarily on single-byte characters (`char`). Non-ASCII Unicode characters (e.g., emojis, international variable names, mathematical symbols) can cause tokenization errors or split byte sequences.
2. **String Escape Sequences:**
   - Handles standard escapes (`\n`, `\t`, `\"`, `\\`), but lacks Unicode codepoint escapes (`\uXXXX`, `\UXXXXXXXX`) and raw multi-line string literals.
3. **Number Lexing Limitations:**
   - Numbers are parsed as base-10 floats or integers. No support for binary (`0b1010`), octal (`0o755`), hex (`0xFF`), scientific exponent notation (`1e-5`), or complex number suffixes (`3.5j`).

#### Proposed Evolution
- Add full UTF-8 codepoint decoding in `advance_char`.
- Support hex, binary, and exponential numeric literals.
- Introduce raw/multiline string tokens (`"""..."""` or `raw "..."`).

---

### B. Parser & AST (`parser.c`, `ast.c`, `include/parser.h`, `include/ast.h`)

#### Current Implementation
- Full recursive-descent parser producing tree nodes (`VSS_Stmt`, `VSS_Expr`).
- Robust error recovery reporting file line and column positions.

#### Architectural Gaps
1. **Rigid Parameter & Argument Grammar:**
   - `task` definitions strictly require positional parameter identifiers. There is no grammar support for default values (`name becomes default`), variadic parameters (`...rest`), or keyword arguments.
2. **Map Literal Delimiter Inconsistency:**
   - In `parser.c` lines 741–755, map entries require strictly alternating string keys and colon-separated expressions without optional commas. If a developer includes commas (e.g., `map [ "a": 1, "b": 2 ]`), the parser fails.
3. **AST Node Memory Fragmentation:**
   - Every AST expression and statement is allocated individually via `malloc()`. In large codebases, this results in high memory fragmentation and poor cache locality during parsing.

#### Proposed Evolution
- **Arena-Based AST Allocation:** Allocate AST nodes in a contiguous linear memory pool (`VSS_Arena`) freed in one call after compilation.
- **Tolerant Grammar:** Update `parse_map_literal` to gracefully accept optional commas between entries.
- **Enhanced Task Declarations:** Allow default expressions in parameter lists and capture remainder arguments.

---

### C. Bytecode Compiler & Stack VM (`compiler.c`, `chunk.c`, `vm.c`)

#### Current Implementation
- Stack-based virtual machine operating on opcodes (`VSS_OpCode`).
- Local variable slot resolution, upvalue closures for nested functions, and jump patchups for conditionals and loops.
- Module import handling via `VSS_OP_GRAB`.

#### Architectural Gaps
1. **Instruction Set Incompleteness:**
   - Missing dedicated opcodes for sequence slicing (`VSS_OP_SLICE`), variable unpacking (`VSS_OP_UNPACK`), bitwise operations (`AND`, `OR`, `XOR`, `SHL`, `SHR`), and multi-argument native calls.
2. **Missing Type Specialization in Hot Paths:**
   - Arithmetic opcodes (`VSS_OP_ADD`, `VSS_OP_MUL`) inspect `VSS_ValueType` dynamically on every step. There are no specialized integer/float instruction paths.
3. **Exception Handling Limitations:**
   - `VSS_OP_ATTEMPT` catches general runtime errors, but does not provide typed exception dispatch or unwinding handlers (`finally` blocks).
4. **Asynchronous Scheduling Execution Gap:**
   - Opcodes `VSS_OP_YIELD` exist, but there is no central event loop or scheduler in the VM to resume suspended coroutines based on I/O readiness.

#### Proposed Evolution
- Implement `VSS_OP_SLICE`, `VSS_OP_UNPACK`, and bitwise bytecodes.
- Add an asynchronous task queue in `VSS_VM` with non-blocking I/O polling via `select` / `epoll` / `IOCP`.
- Add an exception stack frame unwinder that tracks active protected blocks.

---

### D. Memory Model & Object Lifetime (`value.c`, `object.c`)

#### Current Implementation
- Reference counting via `vss_value_retain(v)` and `vss_value_release(v)`.
- Heap objects (`VSS_ValString`, `VSS_ValList`, `VSS_ValMap`, `VSS_ValTask`, `VSS_ObjClass`, `VSS_ObjInstance`) carry a 32-bit `ref_count`.

#### Architectural Gaps
1. **Cyclic Reference Leaks:**
   - When object $A$ holds a field pointing to object $B$, and $B$ holds a reference back to $A$, neither object reaches a ref count of 0, resulting in permanent memory leaks.
2. **Lack of Raw Contiguous Buffers:**
   - No native typed buffer for contiguous binary data (integers/floats). Everything is boxed into `VSS_Value` structs (consuming 16–24 bytes per value instead of 4 or 8 bytes).
3. **Lack of Mutex / Thread-Safety:**
   - Reference counting operations are non-atomic (`ref_count++`). Multithreaded tasks or parallel workers will cause race conditions and heap corruption without atomic increments (`InterlockedIncrement` / `stdatomic.h`).

#### Proposed Evolution
- **Generational Cycle Detector:** Run a cycle-detection pass on suspicious container objects during idle VM cycles.
- **Atomic Reference Counts:** Switch `ref_count` increments and decrements to C11 `atomic_int`.
- **Introduce `VSS_ValBuffer`:** Dedicated contiguous typed memory structure for numeric arrays and binary buffers.

---

### E. Native C Builtins & Platform Layer (`builtins.c`, `platform.c`)

#### Current Implementation
- Native C functions registered in global environments via `vss_register_builtins()`.
- Builtins for math, strings, JSON, SQLite, HTTP, crypto, and filesystem.

#### Architectural Gaps
1. **Static Hardcoding vs. Dynamic Extensibility:**
   - Every builtin is baked into `builtins.c`. Adding external libraries requires modifying the core compiler binary.
2. **Platform Layer Portability:**
   - HTTP requests in `builtins.c` are tied to Windows Sockets / WinINet. POSIX platforms (Linux/macOS) need unified socket abstraction or `libcurl` backends.
3. **Lack of High-Speed Binary I/O:**
   - Filesystem builtins (`__read`, `__write`) treat all file data as null-terminated C strings, corrupting binary files containing `\0` bytes.

#### Proposed Evolution
- Implement binary read/write builtins (`__read_bytes`, `__write_bytes`) operating on `VSS_ValBuffer`.
- Create a cross-platform socket abstraction in `platform.c` supporting both Winsock (Windows) and POSIX sockets (Linux/macOS).

---

### F. Module & Package Resolution (`grab`)

#### Current Implementation
- When `grab module_name` is executed, VSS checks:
  1. `module_name.vss`
  2. `packages/module_name.vss`
  3. `examples/module_name.vss`
  4. Global `~/.vss/packages/module_name.vss`
- Successfully loaded modules export their symbols into a module map and the caller's global environment.

#### Architectural Gaps
1. **No Versioning or Dependency Manifests:**
   - `grab` resolves only by filename without semver checks, allowing incompatible versions to collide.
2. **Namespace Collision Risk:**
   - Unwrapping single-entry exports into the global environment can silently overwrite local variables.
3. **Lack of Subdirectory / Relative Module Resolution:**
   - A package cannot cleanly import adjacent private helper files (`grab ./helpers/utils`).

#### Proposed Evolution
- Add hierarchical and relative module paths (`grab "utils/math"`).
- Keep all imported module symbols strictly inside their module namespace map unless explicit wildcard export is requested.
