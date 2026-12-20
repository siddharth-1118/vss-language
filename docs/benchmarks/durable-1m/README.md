# VSS Durable Execution — 1,000,000-Record / 100-Interruption Benchmark

This directory contains the reproducible benchmark evidence for VSS's built-in SQLite-backed durable execution engine (`durable task`).

> **Scope & Honesty Notice:**  
> All measurements here are **deterministic local workload benchmarks** (`id * id` over `range(1, 1000000)`) under **forced OS process termination** (`TerminateProcess` via `Process.Kill()`). Forced process termination is **not equivalent to physical power-loss testing** (e.g., disk write-cache / controller power-cut testing).

## Two Separate Verified Runs (Never Combined)

| Metric | Run A: Phase 17 Baseline | Run B: Dev Verification | Run C: RC1 Publication Build (`2026-12-20`) |
|---|---|---|---|
| **Workload** | `1,000,000` (`id * id`), batch `5,000` | `1,000,000` (`id * id`), batch `5,000` | `1,000,000` (`id * id`), batch `5,000` |
| **Random Seed / Kills** | `20261220` / `100` | `20261220` / `100` | `20261220` / `100` |
| **Committed / Distinct** | `1,000,000` / `1,000,000` | `1,000,000` / `1,000,000` | `1,000,000` / `1,000,000` |
| **Missing / Dup / Wrong** | `0` / `0` / `0` | `0` / `0` / `0` | `0` / `0` / `0` |
| **Uninterrupted Time** | `6.30 s` (`158,643 rec/s`) | `243.68 s` *(host I/O)* | `5.57 s` (`179,626 rec/s`) |
| **100-Crash Stress Total** | `14.49 s` | `16.51 s` | `12.91 s` |
| **Final Resume Latency** | `213.87 ms` | `423.99 ms` | `118.88 ms` |
| **SQLite DB Size** | `89.11 MB` | `86.87 MB` | `89.12 MB` |

*Note on Run B uninterrupted time:* During Run B's initial clean pass, Windows host background I/O/AV scanning caused `243.68 s` on the first run while the immediately following 100-crash stress run completed in `16.51 s`. Both runs are reported separately without cherry-picking.

## Files
- [benchmark_results.json](file:///e:/projects/vss-language/docs/benchmarks/durable-1m/benchmark_results.json) — Machine-readable summary of both runs
- [environment.md](file:///e:/projects/vss-language/docs/benchmarks/durable-1m/environment.md) — Hardware, OS, compiler, and SQLite runtime details
- [methodology.md](file:///e:/projects/vss-language/docs/benchmarks/durable-1m/methodology.md) — Fault-injection and independent SQLite verification design
- [reproduction.md](file:///e:/projects/vss-language/docs/benchmarks/durable-1m/reproduction.md) — One-command reproduction instructions
- `raw_results/` — Captured raw outputs from both runs
