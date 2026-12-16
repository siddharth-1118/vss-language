# PR #20 — Adversarial Compatibility, VM Correctness & Memory-Safety Audit

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat(vm,builtins,value): add first-class built-in value methods and cycle-safe formatting`)  
**Branch:** `feat/builtin-value-methods`  
**Baseline Commit:** `f649b56b15d`  

## Executive Summary & Verdict

**Verdict:** **CONDITIONAL PASS**

During the adversarial audit of PR #20, **6 defects** (2 High, 3 Medium, 1 Low) were identified, fixed, and verified with new C and VSS regression tests, AddressSanitizer, and the full 17-suite test matrix. A **PASS** is withheld in favor of **CONDITIONAL PASS** because:
1. Buffer `u32`/`f64` serialization uses host endianness, string methods operate on UTF-8 bytes/ASCII case, and callbacks in `vss_vm_invoke_value()` do not invoke `VSS_VAL_CLASS` constructors directly.
2. Linux/macOS GCC `-std=c99 -Wall -Wextra -Werror` CI has not been executed locally (only Windows MSVC `/O2 /W3` and `/fsanitize=address` were run).

---

## Confirmed Findings & Remediations

| ID | Severity | Area | Location | Status |
| :--- | :--- | :--- | :--- | :--- |
| **F-01** | **High** | Cycle GC white-to-black reference leak & UAF/double-free | `vss/src/value.c` (`gc_release_from_white`, `gc_collect_white`) | **Fixed & Verified** |
| **F-02** | **High** | Negative/overflowing buffer offsets bypassing bounds checks | `vss/src/builtins.c` (`parse_buffer_offset`, `builtin_buffer_*`) | **Fixed & Verified** |
| **F-03** | **Medium** | Explorer abort triggered on caught callback errors | `vss/src/vm.c` (`dispatch_error_to_trap`) | **Fixed & Verified** |
| **F-04** | **Medium** | Unchecked `malloc`/`realloc` in OOM paths | `vss/src/value.c`, `vss/src/builtins.c` | **Fixed & Verified** |
| **F-05** | **Medium** | `list.sort()` UB on `NaN` & unbounded loop on self-appending callbacks | `vss/src/builtins.c` (`method_list_sort`, `method_list_*`) | **Fixed & Verified** |
| **F-06** | **Low** | Undocumented UTF-8 byte vs code-point and host-endianness semantics | `docs/LANGUAGE_REFERENCE.md` | **Fixed & Verified** |

---

## Detailed Findings

### F-01 (High): Cycle GC White-to-Black Reference Leak & Double-Free Hazard
- **Location:** `vss/src/value.c` (`gc_collect_white`, `vss_gc_collect`)
- **Reproduction:** Create a garbage cycle `A` holding `B.push` where `B` is still alive externally (`B->ref_count == 2`), then run `vss_gc_collect()`; or run `tests/phase1_regression_test.vss` when a single-pass `gc_collect_white` sets `*color = VSS_GC_BLACK` before freeing and then checks `!= VSS_GC_WHITE` on siblings.
- **Root Cause:** Initially `gc_collect_white` skipped releasing `gc_is_container(recv)`, leaking live `BLACK` receivers (`B->ref_count` stayed `2`). A naive single-pass fix checking `!= VSS_GC_WHITE` caused `phase1_regression_test.vss` to crash with heap corruption (`0xC0000374`) because already-freed `WHITE` nodes had their `gc_color` set to `VSS_GC_BLACK` before siblings checked them.
- **Fix:** Split collection into two phases in `vss_gc_collect()`: Step 4 (`gc_release_from_white`) walks `WHITE` nodes (guarded by `0x40` bit) and releases only non-containers and strictly `BLACK` containers while all `WHITE` nodes remain unfreed; Step 5 (`gc_collect_white`) frees all `WHITE` structs/arrays without calling `vss_value_release()`.
- **Verification:** `test_gc_live_receiver_and_mutual_bound_cycles` in `tests/c_memory_tests.c` (verifies `collected == 2` and `b.as.list->ref_count == 1`), `tests/phase1_regression_test.vss`, and ASan `c_mem_asan.exe` + `vss_asan.exe`.

### F-02 (High): Negative/Overflowing Buffer Offsets Bypassing Bounds Checks
- **Location:** `vss/src/builtins.c` (`builtin_buffer_get_u8`, `builtin_buffer_set_u8`, `builtin_buffer_get_u32`, `builtin_buffer_set_u32`, `builtin_buffer_get_f64`, `builtin_buffer_set_f64`, `builtin_buffer_slice`, `method_buf_slice`)
- **Reproduction:** Call `b4.get_u32(-4)` or `b4.set_f64(-8, 1.5)` on a 4-byte buffer, or `b4.slice(2, -1)`.
- **Root Cause:** Negative doubles cast to `size_t` wrapped to `SIZE_MAX`-range values, and `offset + 4` / `start + len` overflowed `size_t` past `<= buf->size`.
- **Fix:** Added `parse_buffer_offset(raw, width, buf_size, ...)` rejecting non-finite/negative values and checking `width <= buf_size - offset`, and clamped negative/non-finite slice arguments in `builtin_buffer_slice` and `method_buf_slice`.
- **Verification:** Section 6d of `tests/value_methods_test.vss` (`b4.get_u8(-1)`, `b4.get_u32(-4)`, `b4.set_f64(-8, 1.5)`, `b4.slice(2, -1)`), executed under both MSVC `/O2` and ASan.

### F-03 (Medium): Explorer Mode Abort on Caught Callback Errors
- **Location:** `vss/src/vm.c` (`dispatch_error_to_trap`)
- **Reproduction:** Run `[1, 0].map({ x -> 10 / x })` inside `attempt ... rescue` while `vss_explorer_is_active()` is true.
- **Root Cause:** `dispatch_error_to_trap` called `vss_explorer_vm_abort(...)` unconditionally when `sub->trap_count == 0`, ignoring `vm->suppress_error_print`.
- **Fix:** Guarded `vss_explorer_vm_abort(...)` with `if (!vm->suppress_error_print)` so errors inside `vss_vm_invoke_value` propagate cleanly to the caller VM's `attempt ... rescue`.
- **Verification:** Callback error propagation test in `tests/value_methods_test.vss` and `vss.exe --explore-json tests/value_methods_test.vss`.

### F-04 (Medium): Unchecked Allocation Failures
- **Location:** `vss/src/value.c` (`vss_value_new_bound_native`), `vss/src/builtins.c` (`map_set_entry`, `builtin_buffer_to_string`, `lookup_method_in_table`)
- **Root Cause:** `malloc`/`realloc` returns were dereferenced or assigned directly without `NULL` checks.
- **Fix:** Added `NULL` guards in `vss_value_new_bound_native` (returning `empty` on OOM), safe temporary pointer in `map_set_entry` returning `bool`, `NULL` check in `builtin_buffer_to_string`, and `out_bound->type == VSS_VAL_BOUND_NATIVE` check in `lookup_method_in_table`.
- **Verification:** Code inspection and MSVC `/O2` + ASan runs.

### F-05 (Medium): `list.sort()` `NaN` UB & Unbounded Self-Appending Callbacks
- **Location:** `vss/src/builtins.c` (`method_list_sort`, `method_list_map`, `method_list_filter`, `method_list_reduce`, `method_list_any`, `method_list_all`, `method_list_each`)
- **Reproduction:** Call `[1, 2, 3].each({ x -> lst.push(x) })` or pass `NaN` to `list.sort()`.
- **Root Cause:** `qsort` comparator violated strict weak ordering on `NaN`, and callback loops re-read growing `l->count` on every iteration.
- **Fix:** Reject `NaN` in `method_list_sort` and snapshot `size_t limit = l->count` (`i < limit && i < l->count`) in all higher-order list methods.
- **Verification:** Section 6b of `tests/value_methods_test.vss`.

### F-06 (Low): Ambiguous String Byte vs Code-Point and Buffer Endianness Docs
- **Location:** `docs/LANGUAGE_REFERENCE.md`
- **Fix:** Explicitly documented UTF-8 byte indexing/length, ASCII-only `upper()`/`lower()`, and host-endian `u32`/`f64` buffer operations.
