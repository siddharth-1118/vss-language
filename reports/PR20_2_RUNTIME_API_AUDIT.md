# PR #20.2 — Runtime API Compatibility Audit

**Scope:** `vss_vm_invoke_value()` (`vss/src/vm.c:1898-2068`) vs `VSS_OP_CALL` (`vss/src/vm.c:690-883`).

## Callable Type Parity Matrix
| Callable Type | `VSS_OP_CALL` | `vss_vm_invoke_value()` | Verified In |
| :--- | :---: | :---: | :--- |
| `VSS_VAL_CLOSURE` (tasks, lambdas, defaults, `gather`, upvalues) | Supported | Supported | `tests/value_methods_test.vss` (Sections 2, 6a, 6b) |
| `VSS_VAL_NATIVE` (`__to_number`, etc.) | Supported | Supported | `tests/value_methods_test.vss` (Section 7) |
| `VSS_VAL_BOUND_NATIVE` (`"a".repeat`, etc.) | Supported | Supported | `tests/value_methods_test.vss` (Section 7) |
| `VSS_VAL_CLASS` (with `create`, without `create`, ctor errors) | Supported | Supported | `tests/value_methods_test.vss` (Sections 6g, 7) |
| Invalid callables (`123`, strings, lists, maps) | Runtime error | `*out_error = true` -> VM error | `tests/value_methods_test.vss` (Section 7) |
| Wrong argument counts | Runtime error | `*out_error = true` -> VM error | `tests/value_methods_test.vss` (Section 7) |

## Error Propagation & Stack Integrity
- Uncaught errors inside `vss_vm_invoke_value()` set `*out_error = true`, copy `sub->last_error`, free `sub` (`vss_vm_free(sub)`), restore `current_vm_instance = caller_vm`, and raise on `caller_vm` via `VSS_OP_CALL`, allowing `attempt ... rescue` to catch and unwind cleanly.
- `VSS_VAL_FUNCTION` is an internal compile-time constant only; neither `VSS_OP_CALL` nor `vss_vm_invoke_value()` accepts raw `VSS_VAL_FUNCTION` directly.
