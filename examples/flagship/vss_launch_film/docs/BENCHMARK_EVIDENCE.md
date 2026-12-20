# Benchmark Verification Evidence

All numerical claims in the launch film are sourced from `data/benchmark_results.json`, captured by running the actual Phase 17 stress test on this host:

```powershell
powershell -ExecutionPolicy Bypass -File tests/durable/stress_1m.ps1
```

## Measured Results (2026-12-20)

| Metric | Verified Value |
|---|---|
| Git Revision | `dae2a357127c29b5b802e4c70f690ce288b459e4` |
| Operating System | Windows x64 |
| Compiler | MSVC `cl.exe` 19.52.37032 (x64, Release) |
| SQLite CLI (Verification) | `3.50.6` |
| Workload | `durable task stress_squares` (`id * id`), `range(1, 1000000)` |
| Batch Size | `5,000` |
| Random Seed | `20261220` |
| Forced Process Interruptions | `100` (`TerminateProcess` via `Process.Kill()`) |
| Total Committed Records | `1,000,000` |
| Distinct Committed Records | `1,000,000` |
| Missing Records | `0` |
| Duplicate Committed Results | `0` |
| Incorrect Values | `0` |
| 100-Crash Stress Total Time | `16.51 s` |
| Final Resume Latency | `423.99 ms` |
| Recomputed Uncommitted Estimate | `253,606` items |
| Clean / Stress SQLite DB Size | `86.87 MB` / `86.87 MB` |

Note: Prior baseline measurements in `docs/phase17/RECOVERY_BENCHMARKS.md` recorded `6.30 s` uninterrupted / `14.49 s` 100-crash / `213.87 ms` final resume latency. The film avoids unsupported comparative speed claims and presents the exact verified integrity counts (`1,000,000` records, `100` interruptions, `0` missing, `0` duplicates, `0` incorrect results) with explicit local-workload qualification.
