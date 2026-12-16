# PR #20 — Remaining Limitations

1. **UTF-8 & Locale Semantics:** String `length()`, `find()`, `substring()`, `slice()`, and `chars()` index UTF-8 bytes rather than Unicode code points; `upper()` and `lower()` perform ASCII-only case folding.
2. **Buffer Endianness:** `get_u32()`, `set_u32()`, `get_f64()`, and `set_f64()` use host byte order (`memcpy`).
3. **Class Constructors in Higher-Order List Methods:** `vss_vm_invoke_value()` supports `VSS_VAL_CLOSURE`, `VSS_VAL_NATIVE`, and `VSS_VAL_BOUND_NATIVE` callbacks; passing a `VSS_VAL_CLASS` constructor directly (e.g. `items.map(MyClass)`) is not supported without wrapping in a closure.
4. **POSIX/macOS CI Matrix:** Validation in this execution ran on Windows x64 MSVC (`/O2 /W3` and `/fsanitize=address`). Linux and macOS GCC `-std=c99 -Wall -Wextra -Werror` builds rely on GitHub Actions CI.
5. **Deeply Nested Stringification:** Containers nested deeper than 64 levels are truncated to `"[...]"` / `"map [ ... ]"` / `"<...>"` to bound C stack depth.
