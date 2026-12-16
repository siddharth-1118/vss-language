# PR #20 — Method Semantics & Differential Compatibility Audit

## 1. Strings (`vss/src/builtins.c`)
- **Unit Semantics:** `length()`, `find()`, `substring()`, `slice()`, `chars()`, `pad_left()`, and `pad_right()` operate on **UTF-8 bytes** (matching `size of str` and `packages/string.vss`). Verified: `"é".length() == 2`.
- **Case Conversion:** `upper()` and `lower()` use ASCII `toupper`/`tolower` (C locale).
- **Edge Cases Verified:**
  - `"".is_empty() == yes`, `"   ".split() == []`, `"a,b,c".split(",") == ["a", "b", "c"]`, `"xyz".chars() == ["x", "y", "z"]`.
  - `"abc".replace("", "x") == "abc"`, `"abc".find("") == 0`.
  - `"abcdef".slice(-3, -1) == "de"`, `"abcdef".substring(2) == "cdef"`.
  - `"ab".repeat(0) == ""`; negative `repeat` or `repeat` > 16 MiB raises an error.
  - `"  3.5 ".to_number() == 3.5`; `""` and `"12abc"` raise errors.

## 2. Lists (`vss/src/builtins.c`)
- **In-Place vs Pure:** `push`, `pop`, `insert`, `remove_at`, `clear`, `reverse`, and `sort` mutate in-place (`push`/`insert`/`clear`/`reverse`/`sort` return the list). `slice`, `copy`, `map`, `filter` return new lists.
- **Defect F-05 (Fixed):** `sort()` rejects mixed types and `NaN` floats; `map`/`filter`/`reduce`/`any`/`all`/`each` snapshot `limit = l->count` (`i < limit && i < l->count`) so appending inside a callback cannot loop infinitely.
- **Empty & Negative Bounds:** `pop()`, `first()`, `last()`, and single-arg `reduce(fn)` error cleanly on empty lists; `insert` and `remove_at` normalize negative indices consistently with `portion`.

## 3. Maps & Differential Compatibility (`vss/src/vm.c`, `vss/src/interpreter.c`)
- **Precedence:** `m->entries` is always searched **before** `vss_lookup_builtin_method()`.
- **Verified Shadowing:** User-defined map keys named `length`, `is_empty`, `keys`, `values`, `entries`, `get`, `set`, `remove`, and `copy` all return the map's own stored value rather than built-in methods.
- **Module Namespaces & Errors:** `grab` module namespaces (`json`, `string`, `math`, `web`, etc.) are unchanged, and accessing a non-existent, non-method key on a map still raises `"Map key '<key>' not found."`.

## 4. Buffers (`vss/src/builtins.c`)
- **Defect F-02 (Fixed):** `parse_buffer_offset()` rejects negative, `NaN`, `Inf`, and overflowing offsets (`width <= buf_size - offset`), eliminating out-of-bounds memory access in `get_u8`, `set_u8`, `get_u32`, `set_u32`, `get_f64`, `set_f64`, `builtin_buffer_slice`, and `method_buf_slice`.
- **Alignment & Endianness:** Multi-byte `u32` and `f64` reads/writes use `memcpy` (alignment-safe) in host endianness.
- **SecretBuffer:** `length()` and `is_secret()` are allowed; `to_string()`, `to_hex()`, `slice()`, `get_*`, and `set_*` are blocked on `SecretBuffer`.
