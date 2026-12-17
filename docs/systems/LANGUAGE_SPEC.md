# VSS Systems Language Specification (M2 Final Draft)

**Document Status:** Milestone M2 — Finalized Language & Stdlib Interface Specification  
**Motto:** *"The Power of C with the Simplicity of English"*  
**Normative Grammar:** [GRAMMAR.ebnf](file:///e:/projects/vss-language/docs/systems/GRAMMAR.ebnf)

---

## 1. Dual-Profile Rule & Lexical Compatibility

1. **`profile systems`:** Must appear as the first non-comment statement in a Systems source file (or be configured in `vss.json`). Files without `profile systems` compile under **VSS Standard** with 100% existing VM semantics.
2. **Contextual/Profile-Gated Keywords:** `profile`, `systems`, `standard`, `view`, `edit`, `unsafe`, `extern`, `as`, `try`, `public`, `static`, `implement`, `where`, `dyn` are reserved **only** when `profile systems` is active. Existing VSS Standard programs using these as identifiers remain valid.

---

## 2. Feature-by-Feature Specification

Every feature below specifies: **(1) Syntax, (2) Semantics, (3) Type-Checking, (4) Ownership, (5) Invalid Usage, (6) Diagnostic Expectation, (7) Valid & Invalid Examples**.

### 2.1 `make` and `keep` (Bindings)
- **Syntax:** `keep <pat>[: <Type>] becomes <expr>` / `make <pat>[: <Type>] becomes <expr>`.
- **Semantics:** `keep` creates an immutable binding; `make` creates a mutable binding. Both require an initializer.
- **Type Checking:** Infers `<Type>` if omitted; otherwise unifies `<Type>` with `<expr>`'s type. No implicit `"any"`.
- **Ownership:** Takes ownership of `<expr>` (moves non-`Copy` values, copies `Copy` values).
- **Invalid Usage:** Missing initializer; reassigning `keep`; undeclared `x becomes 1`; reading moved-from binding.
- **Diagnostics:** `E0101` (cannot assign to immutable `keep`), `E0201` (type mismatch), `E0301` (use of moved value).

```vss
note Valid
keep port: u16 becomes 8080
make count becomes 0
count becomes count + 1

note Invalid
keep x: i32 becomes 5
x becomes 6                 note E0101: cannot reassign immutable 'keep x'
y becomes 10                note E0102: undeclared variable 'y' in Systems mode
make z: i32 becomes "hi"    note E0201: expected i32, found Text
```

### 2.2 `view` and `edit` (Borrowing)
- **Syntax:** Type: `view T`, `edit T` (or `view 'a T`, `edit 'a T`). Expression: `view place`, `edit place`. Dereference: `*expr` (or auto-deref on `.field` / method call).
- **Semantics:** `view` creates a shared immutable reference; `edit` creates an exclusive mutable reference.
- **Type Checking:** `view expr` has type `view T` where `expr: T`. `edit expr` requires `expr` to be a mutable `make` binding (or deref of `edit`).
- **Ownership:** Does not move `expr`. Subject to XOR mutability (`MEMORY_MODEL.md`).
- **Invalid Usage:** `edit` of a `keep` binding; simultaneous `view` and `edit`; two simultaneous `edit`s; returning borrow to local.
- **Diagnostics:** `E0310` (cannot borrow immutable binding as `edit`), `E0311` (conflicting borrow), `E0320` (borrowed value does not live long enough).

```vss
note Valid
make n: i32 becomes 10
keep r1 becomes view n
keep r2 becomes view n
say *r1 + *r2               note last use of r1, r2
make w becomes edit n
*w becomes 20

note Invalid
keep c: i32 becomes 10
make bad becomes edit c     note E0310: cannot take 'edit' of immutable 'keep c'

make x: i32 becomes 1
keep a becomes view x
make b becomes edit x       note E0311: cannot borrow 'x' as 'edit' while 'view' is active
say *a

task leak sends view i32
    keep local: i32 becomes 5
    send view local         note E0320: 'local' dropped at end of task
finish
```

### 2.3 `shape` (Value-Semantic Structs)
- **Syntax:** `shape Name[T] ... field: Type ... finish` (optional `repr(C)` or `repr(packed)`).
- **Semantics:** Stack/inline product type with deterministic layout. Methods defined inside `shape` or `implement Name ... finish`.
- **Type Checking:** All fields must be initialized in `Name { field: expr }`. No inheritance (`extends` is disallowed on `shape`).
- **Ownership:** Owns its fields; `Copy` only if explicitly derived/implemented and all fields are `Copy`. Supports partial field moves.
- **Invalid Usage:** Missing fields in literal; recursive `shape` without indirection (`Box[Node]` / `Shared[Node]`); accessing private fields outside module.
- **Diagnostics:** `E0210` (missing field), `E0211` (infinite-size recursive `shape`), `E0401` (private field access).

```vss
note Valid
shape Vec2
    x: f64
    y: f64
finish
keep v becomes Vec2 { x: 1.0, y: 2.0 }
shape Node
    val: i32
    next: Option[Box[Node]]
finish

note Invalid
keep bad1 becomes Vec2 { x: 1.0 }       note E0210: missing field 'y'
shape Infinite
    self_ref: Infinite                  note E0211: recursive type has infinite size
finish
keep bad2 becomes Vec2 { x: 1, y: 2 }   note E0201: expected f64, found integer (unless float)
```

### 2.4 `choices` (Tagged Unions / Sum Types) & `match`
- **Syntax:** `choices Name[T] ... Variant | Variant(T) | Variant { f: T } ... finish`.
- **Semantics:** Discriminated union whose tag + payload are stored inline. `match` binds variant payloads by move or borrow.
- **Type Checking:** `match` must be **exhaustive** over all variants/values; all arm blocks (in `match` expressions) must unify to the same type.
- **Ownership:** Matching by value moves non-`Copy` payloads; matching `view expr` binds payload fields as `view`.
- **Invalid Usage:** Non-exhaustive `match`; unreachable arm; mismatched arm types.
- **Diagnostics:** `E0220` (non-exhaustive match), `E0221` (unreachable pattern).

```vss
note Valid
choices Status
    Idle
    Running(u32)
finish
keep s becomes Status.Running(42)
match s
    case Status.Idle
        say "idle"
    case Status.Running(pid)
        say pid
finish

note Invalid
match s
    case Status.Idle
        say "idle"          note E0220: missing variant Status.Running
finish
match s
    case _
        say "any"
    case Status.Idle        note E0221: unreachable pattern
        say "idle"
finish
```

### 2.5 `Option[T]` and `Result[T, E]`
- **Syntax:** Standard library `choices` types (`Some(T)` / `None`, `Ok(T)` / `Err(E)`) plus postfix `?` (or prefix `try`) propagation inside tasks returning `Result`/`Option`.
- **Semantics:** Explicit absence and recoverable errors with zero unwinding overhead.
- **Type Checking:** `?` requires enclosing `task` return type to be compatible `Result[_, E]` (or `Option[_]`).
- **Invalid Usage:** Using `?` in a `task` returning `i32`; ignoring a `Result` without `#[must_use]` handling (warning/error).
- **Diagnostics:** `E0230` (`?` used in incompatible return type).

### 2.6 `interface` & Generics
- **Syntax:** `interface Name[T] ... task sig ... finish`, `implement Name for Type ... finish`, generic bounds `[T: A + B]`.
- **Semantics:** Static monomorphized dispatch by default; `dyn Interface` for explicit vtable trait objects.
- **Type Checking:** Coherence (orphan rule: either `interface` or `Type` must belong to the current crate/package); all required methods must match signatures.
- **Invalid Usage:** Missing interface method; unsatisfied bound at call site; non-object-safe method in `dyn Interface`.
- **Diagnostics:** `E0240` (trait bound not satisfied), `E0241` (orphan impl), `E0242` (missing interface method).

### 2.7 `unsafe` & `extern "C"`
- **Syntax:** `unsafe ... finish`, `unsafe task ...`, `unsafe interface ...`, `extern "C" task ...`.
- **Semantics:** Unlocks raw pointer deref, `extern "C"` calls, `static make` access, `unsafe` task/interface calls, and union field reads. Type checking and borrow checking remain **active**.
- **Invalid Usage:** Dereferencing `Ptr[T]` or calling `extern "C"` outside `unsafe`.
- **Diagnostics:** `E0501` (`unsafe` operation outside `unsafe` block).

### 2.8 `Shared[T]`, `SyncShared[T]`, `Send`, `Sync`
- **Syntax:** `Shared.new(val)`, `SyncShared.new(val)`, `Weak[T]`, `SyncWeak[T]`.
- **Semantics:** Explicit opt-in reference counting (non-atomic vs. atomic). `Send` and `Sync` are auto-derived marker traits.
- **Invalid Usage:** Sending `Shared[T]` or `Ptr[T]` across `thread.spawn` (`!Send`); mutating through `SyncShared[T]` without `Mutex[T]`.
- **Diagnostics:** `E0601` (`T` does not implement `Send` / `Sync`).

---

## 3. Minimum Standard Library & Interoperability Interfaces (M11–M13 Target)

| Domain | Minimum Required Interfaces / Types |
|---|---|
| **Memory Allocation** | `Box[T]`, `Shared[T]`, `Weak[T]`, `SyncShared[T]`, `SyncWeak[T]`, `Allocator` interface (`alloc`, `dealloc`, `realloc`) |
| **Strings & Slices** | `Text` (owned UTF-8), `TextView` (`view` UTF-8 slice), `Slice[T]`, `MutSlice[T]`, `SecretBytes` (`Drop` + zeroize) |
| **Collections** | `Vec[T]` (`push`, `pop`, `get`, `len`, `as_slice`), `HashMap[K, V]` (`insert`, `get`, `remove`), `RingBuffer[T]` |
| **File Operations** | `std.fs.File` (`open`, `create`, `read`, `write`, `sync_all`, closed deterministically on `Drop`), `Path`, `PathView` |
| **Networking** | `std.net.TcpListener`, `TcpStream`, `UdpSocket`, `SocketAddr` (returning `Result[_, IoError]`) |
| **Error Handling** | `Option[T]`, `Result[T, E]`, `Error` interface, `IoError` `choices` |
| **Threads & Sync** | `thread.spawn`, `JoinHandle[T]`, `Mutex[T]`, `RwLock[T]`, `Channel.mpsc[T]()` (`Sender[T]`, `Receiver[T]`), `AtomicU64`, `AtomicBool` |
| **C Interop** | `repr(C)`, `extern "C" task`, `Ptr[T]`, `MutPtr[T]`, `CStrView`, fixed C types (`c_int`, `c_size_t`, `c_void`) |
