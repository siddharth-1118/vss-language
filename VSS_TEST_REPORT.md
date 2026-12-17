# VSS Test Report (`VSS_TEST_REPORT.md`)

**Date:** 2026-12-04  
**Phase:** Phase 1 — Technical Credibility  
**Binary Under Test:** `scratch/vss_gcc.exe` (GCC 10.3.0, `-std=c99 -O2 -Wall -Wextra -Werror`)

---

## Test Summary

| Test Suite | Command | Result | Details |
|---|---|---|---|
| **GCC Strict Build** | `gcc -std=c99 -O2 -Wall -Wextra -Werror ...` | **PASS** | 0 errors, 0 warnings across all 18 C files |
| **C Memory & Refcount Unit Tests** | `.\scratch\c_memory_tests.exe` | **PASS (3/3)** | `test_closure_receiver_refcount`, `test_cycle_gc_collection (collected=2)`, `test_env_hash_table` |
| **Existing VSS Suite (`vss test`)** | `.\scratch\vss_gcc.exe test` | **PASS** | `test_suite.vss` exited 0 |
| **All `tests/*.vss` (37 files)** | `.\scratch\vss_gcc.exe test` | **PASS (37/37)** | Built-in `vss test` discovery ran all 37 tests in `tests/` (including `net_test.vss`, `pqc_test.vss`, and `pqc_pure_test.vss`) |
| **Pure-VSS PQC Math & Interop** | `.\scratch\vss_gcc.exe run tests/pqc_pure_test.vss` | **PASS (3/3)** | Verified pure-VSS `sha3_256("")` against NIST vector, `sha3_256("abc")` vs C, pure-VSS ML-KEM-768 roundtrip, and bidirectional C99 (`pqc`) <-> Pure-VSS (`pqc_pure`) ML-KEM-768 byte-for-byte interop (`2252.8 ms` in suite, `2886.31 ms` standalone) |
| **C PQC Unit Tests** | `.\scratch\c_pqc_tests.exe` | **PASS (4/4)** | Verified FIPS 202 `SHA3-256("")` vector, FIPS 203 ML-KEM-768 encaps/decaps + tampered ct rejection, PQ-Sig sign/verify + tamper rejection, PQ-AEAD + AAD/ct tamper rejection |
| **PQC Package Signing** | `vss package keygen` + `vss package publish` | **PASS** | Generated `vss_pqc.pub`/`vss_pqc.key` and PQC-signed `dist/vss_project-0.1.0.manifest.json` (`FORS-WOTS+-SHAKE256`, `sha3_256`) |
| **Phase 2 Package & Build E2E** | `python scratch/test_m2.py` | **PASS** | Tested `package resolve`, `verify`, tamper detection (exit 1), `update`, `build --debug`, incremental skip (`Up to date:`), `build --release --force`, `.vssc` execution, and invalid semver (exit 1) |
| **Phase 2 Tooling E2E** | `python scratch/test_m3.py` | **PASS** | Tested `format` (4-space indentation), `docs`, `lint` (exit 0 valid / exit 1 invalid), `profile` (1973 calls), and `lsp` (exact line/col/msg diagnostic) |
| **Phase 3: VSS Server Load Test** | `python scratch/load_test_server.py` | **PASS (60/60)** | 8 concurrent client threads, 60 HTTP requests (`GET`/`POST`/`404`), 0 errors, `383.2 req/s`, `p50=7.2 ms`, `p95=81.4 ms` |
| **Phase 3: VSS Flow Pipeline** | `.\scratch\vss_gcc.exe run examples/flagship/vss_flow/flow.vss` | **PASS** | 20k rows generated in `58.64 ms`, streamed/transformed in `89.51 ms`, 4-thread concurrent scan in `46.46 ms` |
| **Phase 3: VSS Build Utility** | `.\scratch\vss_gcc.exe run vss_build.vss` (in `examples/flagship/vss_build`) | **PASS** | Executed 5-task DAG (`prepare -> lint -> compile -> test -> all`) in `109.24 ms`, exit 0 |
| **Phase 4: Third-Party & Security** | `python scratch/test_phase4_thirdparty.py` | **PASS** | Verified standalone external project (`init`, `package resolve/verify`, `lint`, `format`, `build --release`, `.vssc` run, `package publish`) + rejected `../evil`, `foo;calc`, `../../etc` (exit 1) |
| **FFI ABI & Negative Tests** | `.\scratch\vss_gcc.exe run tests/ffi_abi_test.vss` | **PASS** | Tested `scratch/ffi_test_lib.dll` (`add_doubles`, `mix_call` with `int/double/string/buffer/double`), `ucrtbase.dll` `pow(2,10)=1024`, null fn ptr & >6 args errors caught via `attempt/rescue` |
| **OS Threading Stress Test (10x)** | `1..10 \| ForEach-Object { .\scratch\vss_gcc.exe run tests/thread_sync_test.vss }` | **PASS (10/10)** | 4 OS worker threads x 25 messages = 100 messages per run, 10 consecutive runs |
| **Phase 1 Regression & Negative** | `.\scratch\vss_gcc.exe run tests/phase1_regression_test.vss` | **PASS** | Closures/upvalues, cycle GC (`__gc_collect`), cross-frame `attempt/rescue` unwinding, `ZeroDivisionError`, custom `raise`, type conversions |
| **REPL Error Recovery** | `"say 10 / 0\`nsay 42\`nexit" \| .\scratch\vss_gcc.exe repl` | **PASS** | REPL recovers after runtime error and evaluates subsequent expressions |
| **Stack Trace Diagnostic** | `.\scratch\vss_gcc.exe run scratch\test_stacktrace.vss` | **PASS (expected exit 1)** | Printed `runtime error line 2: Division by zero.` + 3-frame stack trace (`inner`, `outer`, `__main__`) |

## Known Limitations / Unverified Environments
- **Linux & macOS Builds:** Not executed in this Windows-only environment (`UNVERIFIED` on Linux/macOS; POSIX `platform.c` code paths were inspected and kept C99/POSIX-compliant).
- **AddressSanitizer / Valgrind:** TDM-GCC 10.3.0 on Windows does not ship `libasan` / `valgrind`; memory leak & refcount verification was performed via `tests/c_memory_tests.c` assertions and `gdb` debugging.
- **Top-Level Cycle GC:** In `tests/phase1_regression_test.vss`, cyclic lists created inside a `task` are collected by `__gc_collect()`, whereas top-level global cyclic lists cleared via `cyc_a becomes empty` returned `0` from `__gc_collect()` in one run — flagged for investigation in Phase 2/maintenance.
