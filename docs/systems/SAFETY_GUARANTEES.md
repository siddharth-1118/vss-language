# VSS Systems Safety Guarantees & Verification Model (M2)

**Document Status:** Milestone M2 — Formalized Safety & Verification Specification  
**Principle:** *"Safety before convenience; evidence before marketing."*

---

## 1. Compile-Time Guarantees (Safe VSS Systems)

For any program in **VSS Systems** containing **no `unsafe` blocks** (and linking only sound stdlib/FFI wrappers), the compiler statically enforces:

| Hazard | Enforcement Mechanism | Verification Stage |
|---|---|---|
| **Null Pointer Dereference** | No `null` in safe code; optionality modeled via `Option[T]` with exhaustive `match`. | Type Checker (M4) |
| **Use-After-Free (UAF)** | Ownership + move tracking + NLL lifetime containment (`borrow` cannot outlive owner). | MIR Ownership & Lifetime Check (M5–M7) |
| **Double Free** | Single-owner affine/linear drop semantics; moved-from bindings statically marked `Moved`. | MIR Ownership & Drop Elaboration (M5) |
| **Dangling References** | Region inference ensures no reference escapes its referent's scope or `task` frame. | Lifetime Checker (M7) |
| **Aliased Mutable State** | XOR Mutability (`view T` *or* `edit T`, never both simultaneously on overlapping places). | Borrow Checker (M6) |
| **Data Races** | `Send`/`Sync` marker traits + `Shared[T]` (`!Send`) vs. `SyncShared[T]` (`T: Send + Sync`) + `Mutex[T]`. | Type + Concurrency Checker (M4, M11) |
| **Type Confusion** | Strict static typing, no `"any"` escape hatch, no implicit lossy casts. | Type Checker (M4) |
| **Secret Leakage** | `SecretBytes` is `!Copy`, `!Display`, zeroized on `Drop`, and blocked from safe FFI. | Type + Drop Semantics (M4–M5) |

---

## 2. Runtime Safety Checks (Explicitly Bounded)

1. **Bounds Checking:** Indexing `Slice[T]`, `Vec[T]`, and `[T; N]` performs runtime bounds checks and traps cleanly on out-of-bounds access.
2. **Division by Zero:** Traps cleanly at runtime.
3. **Dynamic Interior Mutability:** `RefCell[T]` tracks borrow counts at runtime and traps on conflicting `borrow_mut()`.

---

## 3. The `unsafe` Contract

`unsafe ... finish` does **not** disable the type checker or borrow checker. It unlocks **exactly five capabilities**:
1. Dereferencing raw pointers (`Ptr[T]`, `MutPtr[T]`).
2. Calling `extern "C"` or `unsafe task` functions.
3. Accessing or mutating `static make` global mutable variables.
4. Implementing `unsafe interface`s (such as manual `Send`/`Sync`).
5. Reading fields of `untagged union`s (for C ABI interop).

Every `unsafe` block must document its **Safety Invariant** (`note SAFETY: ...`). Safe abstractions wrapping `unsafe` must uphold soundness for **all** safe inputs.

---

## 4. C11 Bootstrap Compiler Hardening

- Compile and test the C11 compiler under `-Wall -Wextra` and **AddressSanitizer + UndefinedBehaviorSanitizer (`-fsanitize=address,undefined`)** in CI.
- Fuzz lexer, parser, type checker, and MIR borrow checker with malformed/adversarial inputs.
- Maintain a negative test suite (`tests/systems/compile_fail/*.vss`) verifying that every invalid example in `LANGUAGE_SPEC.md` fails with its expected diagnostic code (`E0101`–`E0601`).
