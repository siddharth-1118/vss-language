# PR #20.1 — Buffer Portability & Correctness Report

**Scope:** `get_u8`, `set_u8`, `get_u32`, `set_u32`, `get_f64`, `set_f64`, `slice`, `to_string`, `to_hex` in `vss/src/builtins.c`.

## 1. Bounds, Alignment & Overflow Verification
- `parse_buffer_offset()` validates `!isfinite(raw) || raw < 0.0 || raw > 9007199254740991.0` and checks `width <= buf_size - offset`, eliminating `size_t` wraparound on negative or overflowing offsets.
- Multi-byte `u32` and `f64` accesses use `memcpy` rather than pointer casts, avoiding unaligned-access UB on strict-alignment architectures (verified by unaligned `b8.set_u32(1, 305419896)` / `b8.get_u32(1)` under UBSan).
- **Verified Edge Cases (`tests/value_methods_test.vss` Sections 4 & 6d & 6f):**
  - Empty buffer (`__buffer_alloc(0)`): `length() == 0`, `is_empty() == yes`, `to_string() == ""`, `to_hex() == ""`, `slice(0, 0).length() == 0`.
  - Boundary-sized buffer (`__buffer_alloc(3)`): `get_u32(0)` cleanly raises out-of-bounds error.
  - Negative/large offsets (`get_u8(-1)`, `get_u32(-4)`, `set_f64(-8, 1.5)`, `get_u8(1000000000000)`, `slice(2, -1)`): all safely rejected or clamped.
  - `SecretBuffer`: `length()` and `is_secret()` permitted; `to_string()`, `to_hex()`, `slice()`, and `get_*`/`set_*` blocked.

## 2. Architecture-Dependent Serialization
- `get_u32`, `set_u32`, `get_f64`, and `set_f64` use **host byte order** (little-endian on x86/x64/ARM64 Windows/Linux/macOS) and IEEE-754 `double` layout.
- If cross-architecture portable binary wire formats are needed in a future milestone, explicit-endian methods (`get_u32_le`/`get_u32_be`, `get_f64_le`/`get_f64_be`) should be added rather than changing existing `get_u32`/`get_f64` semantics.
