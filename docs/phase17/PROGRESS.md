# VSS Phase 17 — Execution Progress

| Task ID | Problem | Status | Summary / Notes |
|---|---|---|---|
| **17.0** | Baseline & Repository Verification | `TESTED` | Captured git state, toolchains, and `40/41` baseline in `docs/phase17/BASELINE.md`. |
| **17.1** | Build System & CI Stabilization | `TESTED` | Unified `Makefile`, `Makefile.win`, `vss_ci.yml`, `release.yml`, `backend.c` aarch64, `vm.c` package resolution, removed stale root `vss.exe`, fixed silent-pass/assertion-free tests (`tests/phase17_1_verify.ps1` PASS). |
| **17.2** | Compiler & Runtime Correctness | `TESTED` | Fixed `auth_security_test.vss` (`:memory:` mock DB), `%` fractional/zero crash in `ast.c`/`vm.c`/`interpreter.c`, `VSS_OP_GRAB` cleanup, `json.c` TLS/`\uXXXX`, `value.c` cycle/OOM, `borrow.c` 64-cap/projections, `backend.c` `say` widening, `vss_native_rt.c` test-hook gating, and `packages/*.vss` bugs. Full suite: **42/42 PASS**. |
| **17.3** | VSS Durable Execution Engine | `TESTED` | Implemented `run_store.{h,c}`, `checkpoint.{h,c}`, `durable.{h,c}`, `recovery.{h,c}`, contextual `durable task` / `emit` / `checkpoint` parser support, and `history`/`inspect`/`resume`/`run` CLI. |
| **17.4** | Recovery Safety & 1M Stress Test | `TESTED` | Implemented `R1001` effect analyzer; passed **20/20** durable acceptance tests (`tests/durable/run_acceptance.ps1`) and **1,000,000-record / 100-crash stress test** (`tests/durable/stress_1m.ps1`: 0 missing, 0 duplicates, 0 wrong). |
