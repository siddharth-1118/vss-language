# VSS Phase 17.2 — Runtime Reliability Report

**Date:** 2026-12-20

---

## 1. Confirmed Runtime Defects Fixed & Verified

| ID | Component | Root Cause | Fix | Verification |
|---|---|---|---|---|
| **17.2-R1** | `vss/src/builtins.c` (`mock_db_*`) | `auth_security_test.vss` failed on Windows (`Table not found`) because `orm.connect(":memory:")` triggered `fopen(":memory:", "wb")`, which fails on NTFS (`:` invalid filename char). | Added `VSS_Value mock_mem_state` to `VssDatabase`, handled `:memory:` in `mock_load_state`/`mock_save_state`, and released it in `builtin_db_close`. | `tests/auth_security_test.vss` **PASS** (`ALL AUTH SECURITY REGRESSION TESTS PASSED`). |
| **17.2-R2** | `vss/src/json.c` | `g_json_parse_depth` was a non-thread-local global; `\uXXXX` escapes were not decoded. | Changed to `VSS_THREAD_LOCAL int g_json_parse_depth`; added UTF-8 `\uXXXX` decoding + OOM NULL checks. | `tests/phase17_2_regression_test.vss` (`\u0041` -> `"A"`). |
| **17.2-R3** | `vss/src/value.c` | `vss_value_new_secret_buffer` read `v.as.buffer` without checking `v.type == VSS_VAL_BUFFER`; `vss_value_to_string` lacked cycle/depth guard. | Added `v.type == VSS_VAL_BUFFER` guard and `depth >= 64` recursion guard in `vss_value_to_string_depth`. | `tests/secret_memory_test.vss` + full suite. |
| **17.2-R4** | `vss/src/builtins.c` (`builtin_http_request`) | Empty HTTP response bodies leaked `res_body_str` (`if (strlen(...) > 0) free(...)`). | Replaced with unconditional `free(res_body_str)`. | Compiled and verified. |
| **17.2-R5** | `vss/runtime/vss_native_rt.c`, `tests/vss_native_rt.c` | Fault-injection and alloc/drop telemetry hooks were compiled unconditionally into production `vss_native_rt.lib`. | Gated test hooks behind `#ifdef VSS_RT_TEST_HOOKS`; enabled `VSS_RT_TEST_HOOKS` in `tests/vss_native_rt.c`. | Production `vss_native_rt.lib` builds cleanly without test hooks. |
| **17.2-R6** | `packages/vault.vss` | Header claimed encrypted secret manager while storing plaintext JSON. | Updated documentation to accurately state local JSON secret store (not encrypted at rest) and fixed `vault.mask` substring bounds. | `tests/phase17_2_regression_test.vss` (`sk-1...cdef`). |

---

## 2. Full Test Suite After Phase 17.2
- **`.\vss\vss.exe test`:** **42 passed, 0 failed (42 total)** (up from 40/41 baseline).
- **Remaining non-blocking runtime items:** `builtin_http_request` still uses `curl` subprocess (native TLS deferred); general compiler/AST/VM OOM checks (`SRC-05` partial).
