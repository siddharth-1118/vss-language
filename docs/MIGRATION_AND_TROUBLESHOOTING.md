# Migration & Troubleshooting Guide

## Upgrading from Earlier VSS 3.x Builds
1. **Division/Modulo by Zero Literals:** Previously, `10 / 0` was constant-folded to `0` at compile time. It now raises `ZeroDivisionError` at runtime as expected. Wrap literal divisions that may be zero in `attempt ... rescue ZeroDivisionError as err`.
2. **Cross-Frame Exceptions:** `attempt ... rescue` now unwinds call frames properly when an error originates inside a called `task`.
3. **FFI Floating-Point Arguments:** Use `ffi.invoke_typed(fn, "double", ["double", ...], [...])` when calling C functions that take `double` parameters.
4. **Lockfile Format (`vss.lock` v2):** Lockfiles now use `sha256-<hex>` integrity hashes instead of `fnv1a-...`. Run `vss package update` in existing projects to regenerate `vss.lock`.

## Common Troubleshooting
- **`vss doctor` says `gcc: Not Found`:** Add your MinGW/TDM-GCC `bin` directory (e.g., `C:\TDM-GCC-64\bin`) to `PATH`. This is optional for running `.vss` / `.vssc` on the VM, and required only for building from C source or compiling C FFI libraries.
- **`Integrity mismatch` on `vss package verify`:** A file in `.vss_modules/` was modified or corrupted. Run `vss package update` to restore from the locked/configured source.
- **Database `database.open` uses mock mode:** Ensure `sqlite3.dll` (Windows) or `libsqlite3.so` / `libsqlite3.dylib` (Linux/macOS) is on the system library search path, and always call `database.close(db)` when done.
