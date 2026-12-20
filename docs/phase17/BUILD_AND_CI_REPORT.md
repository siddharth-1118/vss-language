# VSS Phase 17.1 — Build & CI Stabilization Report

**Date:** 2026-12-20  
**Authoritative Binary:** `vss/vss.exe` (Windows x64), `vss/vss` (POSIX)

---

## 1. Summary of Changes

1. **Unified Native Build Configuration (`vss/Makefile`, `vss/Makefile.win`, `vss/src/cli.c`):**
   - Added explicit build configurations: `BUILD=debug|release`, `ENABLE_SYSTEMS=1|0` (`-DVSS_NO_SYSTEMS`), `ENABLE_CRANELIFT=1|0` (`-DVSS_NO_CRANELIFT`).
   - Added `src/systems/layout.c`, `src/systems/backend.c`, `runtime/vss_native_rt.c` (`libvss_native_rt.a` / `vss_native_rt.lib`), and automatic `cargo build --release --locked --manifest-path cranelift_bridge/Cargo.toml` dependency rules.
   - Separated `CORE_VM_SRCS` from `SYSTEMS_FE_SRCS` / `SYSTEMS_BE_SRCS` so WASM Explorer builds (`make wasm`, `build.ps1`, `build.sh`) never pull in native-only backend code.
   - Guarded `check-systems`, `target-info`, `compile-native`, and `profile systems` in `vss/src/cli.c` so reduced builds compile cleanly and emit clear runtime unavailability diagnostics instead of failing at link time.
   - Extended `vss version` to report active features (`VM, Systems, Cranelift`).

2. **Platform & Toolchain Discovery (`vss/src/systems/backend.c`, `tests/find_vcvars.ps1`, `tests/m*.ps1`):**
   - Fixed `vss_backend_detect_host_target()` for Linux ARM64 (`__aarch64__` / `__arm64__` -> `aarch64-unknown-linux-gnu`) and explicit `VSS_ARCH_UNKNOWN` diagnostic on unsupported hosts.
   - Added `linux-arm64` / `linux-aarch64` target alias in `vss_backend_parse_target()`.
   - Removed hardcoded Visual Studio paths (`E:\microsoft visual\...`) and repo paths from `tests/m9_*.ps1`, `tests/m10_1_bench.ps1`, `tests/m11_bench.ps1`, `tests/m11_1_bench.ps1` using `tests/find_vcvars.ps1` (`vswhere.exe` discovery).

3. **Single Authoritative Package Source (`packages/`, `vss/src/vm.c`):**
   - Root `packages/` (61 `.vss` files) confirmed as authoritative; synced `vss/packages/` from `packages/` and added `sync-packages` targets to `Makefile` and `Makefile.win`.
   - Fixed `VSS_OP_GRAB` precedence in `vss/src/vm.c`: project modules → `.vss_modules/` → `VSS_STDLIB_DIR` → `exe_dir/../packages/` → `exe_dir/packages/` → CWD fallbacks.

4. **Executable Consistency:**
   - Removed untracked stale root `vss.exe`.
   - Updated `vss_installer_3.4.0.iss`, `run_browser.bat`, `run_three_tests.bat`, and `launch_visible.ps1` to reference `vss\vss.exe`.

5. **CI & Test Quality (`.github/workflows/vss_ci.yml`, `.github/workflows/release.yml`, `tests/`):**
   - Fixed Windows MinGW & POSIX CI builds to use `Makefile` / `Makefile.win` with Rust (`dtolnay/rust-toolchain@stable`) + MSVC (`ilammy/msvc-dev-cmd@v1`), plus alternate config verification (`ENABLE_SYSTEMS=0`, `ENABLE_CRANELIFT=0`).
   - Expanded CI test discovery to all `tests/*.vss` (failing on non-zero exit OR `^FAIL[:\s]` output) and Systems C suites (`c_systems_*.c`).
   - Fixed silent-pass behavior in `tests/packages_sys_test.vss` and added non-empty assertion to `tests/test_read_syntax.vss`.

---

## 2. Verification Results

| Check | Platform | Result | Notes |
|---|---|---|---|
| `nmake /f Makefile.win clean all` | Windows x64 (MSVC 19.52 + Rust 1.100.1) | **PASS** | Built `vss/vss.exe` (`3.4.0-phase17`, `VM, Systems, Cranelift`) + `vss_native_rt.lib` |
| `make -C vss ENABLE_CRANELIFT=0 clean all` | Linux x86_64 (WSL2 Ubuntu-22.04, GCC 11.4) | **PASS** | `cargo` not installed in WSL; `VM + Systems` build verified |
| `tests/phase17_1_verify.ps1` | Windows x64 | **PASS** | `version`, `target-info`, and all 5 package resolution contexts (`database.execute_params` resolved) |
| `vss/vss.exe run tests/packages_sys_test.vss` | Windows x64 | **PASS** | Exits `0` on success, `1` on failure |
| `vss/vss.exe run tests/test_read_syntax.vss` | Windows x64 | **PASS** | Verifies non-empty `user_data/pages/system_style.css` (`4926` bytes) |
| WASM Explorer (`emcc`) | Host | **BLOCKED** | `emcc` not installed on host; `vss/Makefile` `wasm` target synced with `build.{ps1,sh}` |
| macOS x86_64 / ARM64 execution | — | **NOT TESTED** | No Apple hardware on host; CI updated |
