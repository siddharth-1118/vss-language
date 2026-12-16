# PR #20.1 — VM Callback & Compatibility Report

**Scope:** `vss_vm_invoke_value()`, `VSS_OP_GET_FIELD`, `VSS_OP_CALL`, `VSS_OP_RETURN`, `vss_vm_free()`, and `interpreter.c`.

## 1. Investigation & Fix: `VSS_VAL_CLASS` in `vss_vm_invoke_value()`
- **Finding:** In ordinary code (`VSS_OP_CALL`), `MyClass(arg)` constructs an instance and invokes `create`. Previously, `vss_vm_invoke_value()` rejected `VSS_VAL_CLASS` with `"Callback value is not callable."`, creating an inconsistency when passing a class constructor to `[3, 7].map(BoxedVal)`.
- **Fix (`vss/src/vm.c`):** Added `VSS_VAL_CLASS` handling in `vss_vm_invoke_value()` matching `VSS_OP_CALL` semantics (instantiates `VSS_ObjInstance`, looks up `create` along inheritance chain, binds `receiver`, invokes via `vss_vm_invoke_value()`, or enforces `arg_count == 0` when `create` is absent).
- **Verification:** Section 6g of `tests/value_methods_test.vss` (`[3, 7].map(BoxedVal)` -> `[BoxedVal(6), BoxedVal(14)]`) passes on MSVC, GCC, and ASan+UBSan.

## 2. Compatibility & Re-entrancy Matrix
- Nested callbacks (`map` -> `map`, `filter` -> `reduce`), recursive `task` callbacks, closure-returning callbacks, and upvalue mutations (`each`) all pass.
- Callback errors propagate cleanly into outer `attempt ... rescue` blocks without stderr spam (`suppress_error_print`).
- All 9 tested user-defined map key names (`length`, `is_empty`, `keys`, `values`, `entries`, `get`, `set`, `remove`, `copy`) shadow built-in methods cleanly.
- `grab` module namespaces and `"Map key '<k>' not found."` error behavior remain unchanged.
