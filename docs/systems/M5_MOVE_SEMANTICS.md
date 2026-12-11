# M5 Move Semantics & Function Boundaries

**Document Status:** Milestone M5 Move & Copy Specification

---

## 1. `Copy` vs. Move Eligibility (`vss_sys_type_is_copy`)

| Type | `Copy`? | Behavior on Use/Pass/Return |
|---|---|---|
| Primitives (`i8`..`i64`, `u8`..`u64`, `f32`, `f64`, `Bool`, `Char`, `Empty`) | **Yes** | `VSS_MIR_OP_COPY` (source stays `INIT`) |
| Function pointers (`task(...) -> R`) | **Yes** | `VSS_MIR_OP_COPY` |
| `[T; N]` and `(T1, ..., Tn)` | **Iff all elements `Copy`** | `OP_COPY` if `Copy`, else `OP_MOVE` |
| `Option[T]` / `Result[T, E]` | **Iff all type args `Copy`** | `OP_COPY` if `Copy`, else `OP_MOVE` |
| `Text` (owned UTF-8) | **No** | `VSS_MIR_OP_MOVE` (source becomes `MOVED`) |
| `Slice[T]`, `Shape`, `Choices` | **No (by default)** | `VSS_MIR_OP_MOVE` |

---

## 2. Function Call & Return Ownership Transfer

- **Caller -> Callee (`VSS_MIR_TERM_CALL`):**
  - Each argument is lowered as `OP_COPY` (if `Copy`) or `OP_MOVE` (if non-`Copy`).
  - Passing a non-`Copy` local (e.g., `consume(s)` where `s: Text`) transitions `s` to `MOVED` in the caller; subsequent use of `s` in the caller is rejected with `E0301`.
  - The call destination `dest` transitions to `INIT` in `next_bb`.
- **Callee Parameters:**
  - All parameters start in `VSS_OWN_INIT` at `entry_bb`.
- **Return (`send expr` -> `VSS_MIR_TERM_RETURN`):**
  - `expr` is moved/copied into `_ret`, active local scopes are dropped in reverse declaration order (skipping moved `_ret` source), and ownership transfers to the caller's `dest`.

---

## 3. Diagnostic Catalog (M5)

| Code | Meaning |
|---|---|
| `E0301` | Use of moved or possibly moved value |
| `E0302` | Use of uninitialized or dropped value |
| `E0303` | Attempted `OP_COPY` of a non-`Copy` type |
| `E0400` | Unsupported AST construct in MIR lowering |
