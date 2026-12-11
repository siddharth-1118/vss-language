# VSS Systems Formal Memory Model (M2)

**Document Status:** Milestone M2 — Formalized Ownership, Borrowing & Lifetime Rules  
**Principle:** Every memory rule must be statically checkable on a Control-Flow Graph (MIR) with deterministic runtime semantics.

---

## 1. Evaluation of Memory Models

| Model | Runtime Cost | Cycle Leaks | Data-Race Prevention | Decision |
|---|---|---|---|---|
| **Ownership + Borrowing** | Zero runtime overhead | Impossible for acyclic owned trees | Static (`Send`/`Sync` + XOR) | **Default for all values** |
| **ARC-Only** | Atomic inc/dec on every copy/drop | Leaks without manual `weak` | Weak (allows shared mutability unless locked) | **Rejected as default** |
| **RC + Cycle GC (VSS Standard)** | Non-atomic RC + stop-the-world local scan | Collected at runtime | Thread-unsafe (`ref_count` non-atomic) | **Retained for VSS Standard only** |
| **Hybrid (Ownership + Explicit `Shared[T]`/`SyncShared[T]`)** | Zero by default; RC only when opted in | Explicit `Weak[T]` / `SyncWeak[T]` | Enforced (`Shared[T]` is `!Send`, `SyncShared[T]` requires `T: Send + Sync`) | **Selected for VSS Systems** |

---

## 2. Explicit, Testable Memory Rules (Resolving All 11 Core Questions)

### 2.1 What exactly happens when a value is moved?
- **Compile-Time State Transition:** In MIR, every local place `P` has an initialization state `{Initialized, Moved, PartiallyMoved(fields)}`. Moving `P` transitions `P` from `Initialized` to `Moved` (no destructor `Drop` runs on `P` at scope exit; a stack drop-flag is cleared if conditional).
- **Runtime Semantics:** A bitwise shallow copy of `P`'s stack representation (`sizeof(T)` bytes) is placed into the destination slot; the source slot is never read or dropped again.
- **Invalid Usage:** Any subsequent read, borrow, or move of `P` along a reachable CFG path before `P` is reinitialized is rejected with `E0301 (use of moved value)`.

### 2.2 When is a value copied?
- A value of type `T` is **implicitly copied** (source remains `Initialized`) **if and only if** `T` implements the `Copy` marker interface.
- `Copy` is implemented only for: primitives (`i8`–`i64`, `u8`–`u64`, `f32`, `f64`, `bool`, `char`, `Empty`), immutable borrows (`view T`), raw pointers (`Ptr[T]`, `MutPtr[T]`), function pointers, and `shape`/`choices` whose fields are all `Copy` and that explicitly opt in (and do **not** implement `Drop`).
- `edit T` (mutable borrow) is **never `Copy`** (it is moved/reborrowed instead to preserve uniqueness).

### 2.3 Can multiple immutable references coexist?
- **Yes.** Any number of `view P` borrows may be active simultaneously over overlapping CFG regions, provided **no `edit` borrow** of `P` (or any overlapping prefix/suffix place of `P`) is active at the same program point.

### 2.4 Can a mutable reference coexist with another reference?
- **No (XOR Mutability Law).** While an `edit P` borrow is live:
  - No other `edit P` or `view P` may be created or used.
  - `P` itself cannot be read, written, or moved directly; all access must go through the active `edit` reference (or a temporary *reborrow* of it, which suspends the parent `edit` until the reborrow's last use).
- **Disjoint Field Splitting:** Borrowing `edit s.x` and `edit s.y` simultaneously **is** permitted when `s` is a `shape` and `x`, `y` are distinct fields (checked via MIR place-projection disjointness).

### 2.5 When does a borrow end? (Non-Lexical Lifetimes — NLL)
- A borrow's region `'r` is the minimal set of CFG points starting at the borrow expression and containing every point from which the reference is **live** (i.e., may be read, dereferenced, or passed before being overwritten or going out of scope), plus any points required by subtyping/return constraints.
- Consequently, a borrow ends **immediately after its last use** in the CFG, not at the closing `finish` of the lexical block.
- **Drop Exception:** If the reference type is stored inside a value with a non-trivial `Drop` destructor, the reference remains live until that `Drop` executes at scope exit.

### 2.6 How are returned references handled?
- A `task` may return `view 'a T` or `edit 'a T` **only** if lifetime `'a` is bound to an input parameter (or `'static`).
- Returning a `view`/`edit` to a local variable or temporary created inside the `task` is rejected (`E0320`), because the local's lifetime ends at `task` return (`'local` cannot outlive `'a`).
- **Elision Rules:**
  1. Each elided borrow parameter gets a distinct lifetime `'0`, `'1`, ...
  2. If there is exactly one input borrow parameter (or `mine: view Self` / `edit Self`), its lifetime is assigned to all elided output borrows.
  3. Otherwise, explicit `'a` annotations are required (`E0321`).

### 2.7 How are closures allowed to capture references?
- **Default (`task ... finish`):** Captures each referenced outer variable by the *least-restrictive* mode required by the closure body:
  1. `view x` if only read,
  2. `edit x` if mutated,
  3. `move x` if moved/consumed by value.
- **Explicit `move` (`move task ... finish`):** Forces ownership move (or `Copy`) of all captured variables into the closure struct—mandatory when the closure outlives the current stack frame (e.g., `thread.spawn` or returned closures).
- **Borrow Lifetime:** A non-`move` closure's type carries an implicit lifetime bounded by every variable it borrows, preventing it from escaping the borrowed scope.

### 2.8 How are recursive data structures represented?
- Direct value recursion (`shape Node; next: Node; finish`) has infinite size and is rejected (`E0211`).
- Recursive structures **must** use explicit indirection with finite pointer size:
  - **Tree / Owned DAG:** `Option[Box[Node]]` (unique ownership, deterministic drop).
  - **Shared DAG:** `Option[Shared[Node]]` (acyclic) or `Weak[Node]` for back-edges (breaks cycles).
  - **Arena / Index Graph:** `Vec[Node]` storing `usize` / typed `NodeId` indices (zero borrow-checker friction, cache-friendly, no cycles to leak).

### 2.9 How are resources destroyed?
- Types holding OS handles, heap memory, or secrets implement `Drop` (`task drop needs mine: edit Self`).
- **Deterministic Drop Order:** Locals are dropped in **reverse declaration order** at block exit (or immediately on `leave`/`skip`/`send` unwinding from that block). Struct/tuple fields are dropped in **declaration order** after the parent's `drop` method runs.
- **No Double-Free:** Moved-from places are excluded from `Drop` statically (or via a stack boolean drop-flag when moved conditionally on one branch of a `when`).

### 2.10 How does ownership interact with FFI?
- Calling `extern "C"` functions requires an `unsafe` block (`E0501`).
- **Transferring Ownership to C:** Passing `Box.into_raw(b)` or `Vec.into_raw_parts()` explicitly relinquishes VSS `Drop` responsibility; C is responsible for freeing via the matching allocator or returning the pointer to `Box.from_raw(ptr)`.
- **Borrowing Across C:** Passing `slice.as_ptr()` + `slice.len()` borrows the VSS owner only for the call's duration; C **must not** retain the pointer past the call or mutate through a `Ptr[T]` (`const T*`).
- **`SecretBytes`:** Cannot be passed to raw FFI without explicit `unsafe` opt-in; the compiler/stdlib blocks accidental exposure.

### 2.11 How does `Shared[T]` interact with concurrency?
- `Shared[T]` uses **non-atomic** reference counting and is explicitly **`!Send` and `!Sync`**. Attempting to move or borrow `Shared[T]` into `thread.spawn` is a **compile-time error (`E0601`)**.
- `SyncShared[T]` uses **atomic** reference counting (`Acquire`/`Release` on clone, `AcqRel` + fence on drop) and implements `Send + Sync` **if and only if** `T: Send + Sync`.
- Because `SyncShared[T]` only yields `view T` (`&T`), shared mutable state across threads requires pairing with `SyncShared[Mutex[T]]` or `SyncShared[RwLock[T]]` or `Atomic*` types.
