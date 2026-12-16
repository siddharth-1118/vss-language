# PR #20.1 — Stringification Benchmark Report

**Environment:** Linux x64 (WSL Ubuntu 22.04), `gcc 11.4.0 -std=c99 -O2`, `CLOCK_MONOTONIC`  
**Methodology:** 5 warmup iterations + 30 measured iterations per workload; every output verified byte-identical (`strcmp(old, new) == 0`) and consumed via `volatile uint64_t g_sink`.

## Results (30 Measured Iterations)

| Workload | Impl | Median (us) | Min (us) | Max (us) | StdDev (us) | Heap Allocs | Output Bytes |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **DEEP(18)** | Old (2-pass) | `50,247.02` | `44,446.39` | `65,667.14` | `5,269.42` | `524,287` | `38` |
| **DEEP(18)** | New (`VssToStrBuf`) | `2.68` | `1.74` | `25.90` | `4.23` | `2` | `38` |
| **FLAT(5000)** | Old (2-pass) | `3,073.04` | `2,852.34` | `5,536.71` | `710.44` | `10,001` | `28,890` |
| **FLAT(5000)** | New (`VssToStrBuf`) | `1,015.37` | `947.21` | `1,919.95` | `244.77` | `11` | `28,890` |
| **MAP(1000)** | Old (2-pass) | `631.07` | `600.27` | `860.96` | `76.27` | `2,001` | `14,787` |
| **MAP(1000)** | New (`VssToStrBuf`) | `194.00` | `189.52` | `289.91` | `24.01` | `10` | `14,787` |

## Conclusions
- **DEEP(18):** `~18,749x` median speedup (`50.25 ms` -> `2.68 us`) by eliminating $O(2^D)$ recursive re-traversal.
- **FLAT(5000) & MAP(1000):** `~3.03x` and `~3.25x` median speedups by eliminating $O(N^2)$ `strcat` scans and per-element `malloc`/`free` churn (`10,001 -> 11` and `2,001 -> 10` allocations).
- **DAG vs Cycle:** `test_gc_live_receiver_and_mutual_bound_cycles` confirms shared DAG `[leaf, leaf]` formats as `"[[1, 2], [1, 2]]"`, while self-cycle `[cyc]` formats as `"[[...]]"`.
