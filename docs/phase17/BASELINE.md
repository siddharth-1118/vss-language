# VSS Phase 17 — Stage 0 Baseline & Repository Verification

**Captured:** 2026-12-20  
**Host OS:** Windows (x64) with WSL2 (`Ubuntu-22.04`)  
**Branch:** `update-VSS.VSS-3.4.0`  
**HEAD Commit:** `dae2a357127c29b5b802e4c70f690ce288b459e4`

---

## 1. Repository Layout & Executable Status

| Artifact / Directory | Observed State | Notes |
|---|---|---|
| `vss.exe` (repo root) | `735,744 bytes` (`2026-12-07`) | **Stale** pre-Systems/Cranelift build |
| `vss/vss.exe` | `6,604,288 bytes` (`2026-12-14`) | **Authoritative** current binary (includes Systems + Cranelift) |
| `vss/src/` | 22 `.c` files | Core VM, compiler, lexer, parser, semantic, builtins, PQC, Argon2id, CLI |
| `vss/src/systems/` | 12 `.c` files | Type system, MIR, ownership, borrow/NLL, layout, Cranelift backend |
| `vss/runtime/vss_native_rt.c` | 1 `.c` file (702 lines) | Native runtime (`Text`, `Shared`, `SyncShared`, `Mutex`, `Channel`, threads, test hooks) |
| `vss/cranelift_bridge/` | Rust crate (`Cargo.toml`, `Cargo.lock`) | `lib.rs` (1,261 lines); prebuilt `target/release/vss_cranelift_bridge.lib` |
| `packages/` vs `vss/packages/` | `61` `.vss` files vs `47` `.vss` files | Out of sync; root `packages/` is newer/complete |
| `tests/` | `41` `.vss` + `23` `.c` (`17` `c_*.c`) | Plus `3` `.vss` under `tests/systems/` |
| `explorer/` | `index.html`, `README.md` | `vss_explorer.js` and `vss_explorer.wasm` **missing** on disk |
| `VSS-Agent-Handoff/` | `VSS-HANDOFF.md`, `recovery-lab/{job.vss,verify.py}` | Manual SQL durable-job POC only; no native durable runtime yet |

---

## 2. Installed Toolchains

| Toolchain | Availability | Version / Path |
|---|---|---|
| **MSVC (`cl.exe`, `nmake.exe`)** | Available (via `vcvars64.bat` / `vswhere.exe`) | `cl` `19.52.37032` (x64), `nmake` `14.52.37032.0` (`E:\microsoft visual`) |
| **Rust (`rustc`, `cargo`)** | Available on PATH | `rustc 1.100.1 (20ddd0171 2026-11-25)`, `cargo 1.100.1 (3acc79c0c 2026-11-05)` |
| **WSL2 (`Ubuntu-22.04`)** | Available | `/usr/bin/gcc`, `/usr/bin/make`, `/usr/bin/python3` |
| **Windows `gcc` / `clang` / `make`** | NOT FOUND on Windows PATH | — |
| **Emscripten (`emcc`)** | NOT FOUND (Windows or WSL) | Blocks live WASM compilation on this host |
| **Windows `sqlite3.dll`** | NOT FOUND on Windows PATH | `sqlite3.exe` CLI present under Android SDK; triggers mock DB fallback in `builtins.c` |
| **ASan / UBSan** | MSVC `/fsanitize=address` available; Linux GCC ASan/UBSan in WSL | To be verified per phase |

---

## 3. Baseline Test Execution (`.\vss\vss.exe test`)

```text
Running VSS tests in tests/...
  PASS all_new_features_test.vss            (8625.6 ms)
  FAIL auth_security_test.vss               (exit 1, 843.5 ms)
  ... (39 other tests PASS)
Test Summary: 40 passed, 1 failed (total 41)
```

### Failing Test Detail
Command: `.\vss\vss.exe tests\auth_security_test.vss` (exit code `1`):
```text
runtime error line 15: Table not found
  at execute_params() [line 15]
  at insert() [line 72]
  at register() [line 110]
  at __main__() [line 23]
```

### Test Quality Findings (Pre-Phase 17)
- **Silent-pass tests** (print `FAIL:` but exit `0`): `packages_sys_test.vss`, `test_webview2_version.vss`, `test_bridge_ffi.vss`, `buffer_ffi_ipc_test.vss`, `browser_full_test.vss`, `tensor_and_browser_test.vss`.
- **Assertion-free tests**: `test_read_syntax.vss`, `browser_app_test.vss`, `system_pages_test.vss`.
- **CI gaps (`.github/workflows/vss_ci.yml`)**: Runs 14/41 `.vss` tests, 5/17 `c_*.c` tests (4 on Windows), 0/12 `c_systems_*.c` tests.

---

## 4. Build System Blockers Identified
1. `vss/Makefile` omits `src/systems/layout.c`, `src/systems/backend.c`, `vss/runtime/vss_native_rt.c`, and `cranelift_bridge` linkage.
2. `.github/workflows/vss_ci.yml` Windows MinGW job compiles `src/*.c` only (0/12 `src/systems/*.c`).
3. `vss/Makefile.win` has no `cargo` build rule for `cranelift_bridge`.
4. `tests/m10_1_bench.ps1:70` hardcodes `E:\microsoft visual\VC\Auxiliary\Build\vcvars64.bat`.
5. `vss/src/systems/backend.c:2187-2213` defaults non-Windows/non-Apple targets to `x86_64-unknown-linux-gnu` without checking `__aarch64__`.
