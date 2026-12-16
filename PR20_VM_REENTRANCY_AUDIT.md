# PR #20 — VM Re-entrancy & Callback Correctness Audit

**Scope:** `vss_vm_invoke_value()`, `VSS_OP_GET_FIELD`, `VSS_OP_CALL`, `VSS_OP_RETURN`, `vss_vm_free()`, `dispatch_error_to_trap()`, and `interpreter.c`.

## 1. Call Path & Stack Isolation
- `vss_vm_invoke_value()` handles `VSS_VAL_NATIVE`, `VSS_VAL_BOUND_NATIVE`, and `VSS_VAL_CLOSURE`.
- **Native / Bound Native:** Invoked directly on the caller's `current_vm_instance` (restored after call) with zero child VM allocation.
- **Closure:** Allocates an isolated child `VSS_VM` (`sub`) sharing `caller_vm->globals`, sets `sub->suppress_error_print = true`, validates arity (`min_param_count`, `param_count`, `has_gather`) and `VSS_STACK_MAX` bounds, saves/restores `vss_yield_target`, executes `vss_vm_run(NULL, NULL)`, steals the return value from `sub->stack_top`, calls `vss_vm_free(sub)`, and restores `current_vm_instance = caller_vm`.
- **Open Upvalues:** Capturing outer locals inside callbacks (e.g., `base_nums.each({ x -> acc_total becomes acc_total + x })`) mutates the outer VM's stack slot directly via `upvalue->location` while the outer frame is suspended. `vss_vm_free()` now calls `close_upvalues(vm, vm->stack)` before popping the stack so inner closures created during a callback cannot hold dangling stack pointers.
- **Top-Frame Stack Cleanup:** `VSS_OP_RETURN` on `vm.frame_count == 0` now pops `while (vm.stack_top > frame->slots)` instead of a single `pop()`, releasing all parameter slots of invoked closures.

## 2. Error Propagation & Defect F-03
- **Nested Error State:** `sub->last_error` captures the innermost runtime error message without printing to `stderr` (`suppress_error_print = true`). On return to `vss_vm_invoke_value`, `*out_error = true` and `*out_error_msg` propagate the message to `VSS_OP_CALL`, which invokes `raise_runtime_error()` on `caller_vm`—preserving `attempt ... rescue` matching (e.g., `rescue ZeroDivisionError`) and outer `last_error`.
- **Defect F-03 (Fixed):** `dispatch_error_to_trap()` previously called `vss_explorer_vm_abort()` even when `vm->suppress_error_print` was true, aborting Explorer runs on caught callback errors. Guarding with `!vm->suppress_error_print` preserves caught-error unwinding in Explorer mode.

## 3. Verified Scenarios (`tests/value_methods_test.vss`)
- `map` calling `map` (`nested_in.map({ row -> row.map(...) })`)
- `filter` calling `reduce`
- `map` returning closures capturing iteration values
- Recursive `task` callbacks (`rec_fact`)
- Upvalue mutation in `each`
- Callback mutation of the iterated list (`each` appending to original list, bounded by initial `limit`)
- Callback `ZeroDivisionError` caught by outer `attempt ... rescue`
