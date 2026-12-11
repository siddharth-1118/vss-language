# VSS Systems Static Type System (M2 Formalization)

**Document Status:** Milestone M2 — Formal Type Rules & Inference Specification

---

## 1. Type Universe

Every expression `e` and binding `x` in VSS Systems has a statically resolved canonical type `τ` (no `"any"` type exists):

```
τ ::= Prim                         (i8, i16, i32, i64, isize, u8, u16, u32, u64, usize, f32, f64, bool, char, Empty, Never)
    | Text | TextView              (owned UTF-8 string, borrowed UTF-8 slice)
    | [τ; N]                       (fixed-size stack array, N: usize constant)
    | Slice[τ] | MutSlice[τ]       (fat pointer (ptr, len) views)
    | (τ₁, ..., τₙ)                (tuple, n >= 2)
    | view 'a τ | edit 'a τ        (immutable / mutable borrow with region 'a)
    | Ptr[τ] | MutPtr[τ]           (raw const / mut pointer)
    | task(τ₁, ..., τₙ) -> τᵣ      (function pointer)
    | Name[τ₁, ..., τₖ]            (nominal shape or choices instantiation)
    | dyn Interface[τ₁, ...]       (fat-pointer trait object)
    | α                            (type parameter / inference variable)
```

---

## 2. Typing Judgments (Core Rules)

Let `Γ` be the typing environment mapping bindings to `(τ, mutability, init_state)`.

1. **Variable Binding (`keep` / `make`):**
   - If annotated (`keep x: T becomes e`): check `Γ ⊢ e : τ_e` and unify `τ_e ≡ T`. Bind `x : (T, immut)`.
   - If unannotated (`make x becomes e`): infer `Γ ⊢ e : τ_e`; bind `x : (τ_e, mut)`.
2. **Assignment (`p becomes e`):**
   - `p` must resolve to a mutable `Place` (`make` binding or `*edit_ref` or field thereof).
   - Check `Γ ⊢ e : τ_e` and `τ_e ≡ type(p)`.
3. **Borrowing (`view p` / `edit p`):**
   - `Γ ⊢ view p : view 'r τ` where `p : τ`.
   - `Γ ⊢ edit p : edit 'r τ` where `p : τ` and `p` is mutable.
4. **Dereference (`*e`):**
   - If `e : view 'r τ` or `e : edit 'r τ`, then `*e : τ` (safe).
   - If `e : Ptr[τ]` or `e : MutPtr[τ]`, then `*e : τ` **only inside `unsafe`** (`E0501` otherwise).
5. **Explicit Cast (`e as T`):**
   - Permitted only for well-defined primitive numeric casts (`i32 as i64`, `u8 as usize`, `f64 as i32` truncating), pointer-to-pointer casts (`MutPtr[T] as Ptr[T]`), and `Ptr[T] as usize` (inside `unsafe` for `usize as Ptr[T]`).
   - Implicit widening/narrowing (e.g., `i32` passed where `i64` is expected) is **rejected** (`E0201`).
6. **Control Flow (`when` / `match`):**
   - Condition of `when` / `during` must have type `bool` (no truthiness coercion of integers/strings).
   - In `when` / `match` used as an expression, all branches must unify to the same type `τ` (with `Never` unifying with any `τ`).
   - `match` must be **exhaustive** over the scrutinee's type (`E0220`).
7. **Error Propagation (`e?`):**
   - `e` must have type `Result[T, E]` (or `Option[T]`).
   - Enclosing `task` must return `Result[_, E2]` where `E: Into[E2]` (or `Option[_]`).
   - Evaluates to `T` on `Ok(v)` / `Some(v)`, or returns `Err(e.into())` / `None` from the enclosing `task`.

---

## 3. Generics, Interfaces & Coherence

- **Monomorphization:** Generic `task`s, `shape`s, and `choices` are type-checked **once** against their declared `interface` bounds (no C++-style post-instantiation template errors), then monomorphized during MIR lowering (M9).
- **Coherence (Orphan Rule):** An `implement I for T` block is valid only if `I` or `T` is defined in the current package. Overlapping `implement` blocks for the same `(I, T)` are rejected (`E0241`).
- **Object Safety (`dyn Interface`):** An `interface` is object-safe only if its methods do not return `Self`, do not have generic type parameters on individual methods, and take `mine: view Self` or `mine: edit Self` as receiver.

---

## 4. Marker Interfaces (`Copy`, `Send`, `Sync`, `Sized`)

| Trait | Derivation Rule |
|---|---|
| `Copy` | Explicit opt-in (`implement Copy for T` or `derive(Copy)`); valid iff all fields are `Copy` and `T` does not implement `Drop`. |
| `Send` | Auto-derived iff all fields are `Send`. Opt-out: `Shared[T]`, `Ptr[T]`, `MutPtr[T]`, `MutexGuard[T]`. |
| `Sync` | Auto-derived iff all fields are `Sync` (`T: Sync` ⟺ `view T: Send`). Opt-out: `Cell[T]`, `RefCell[T]`, `Shared[T]`, raw pointers. |
| `Sized` | Auto-derived for all types except `dyn Interface` and `Slice[T]` (unsized DSTs, usable only behind `view`/`edit`/`Box`). |

---

## 5. Type Inference Scope & Limits

- **Local-Only Inference:** Type inference is strictly intra-procedural (within a single `task` body). All `task` signatures (`needs` / `sends`), `shape` fields, `choices` payloads, and `static` declarations require explicit types.
- **Numeric Literal Defaults:** An integer literal `42` creates an `{integer}` inference variable that unifies with any signed/unsigned integer type in context, defaulting to `i64` if unconstrained. A float literal `3.14` creates `{float}`, defaulting to `f64`.
