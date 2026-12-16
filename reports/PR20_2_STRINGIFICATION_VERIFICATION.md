# PR #20.2 — Stringification Benchmark Verification

**Environment:** Linux x64 (WSL Ubuntu 22.04), `gcc 11.4.0 -std=c99 -O2`, `CLOCK_MONOTONIC`  
**Protocol:** 5 warm-up iterations + 30 measured iterations; byte-for-byte output equality (`strcmp(old, new) == 0`) verified on every iteration.

## Measured Results
| Workload | Impl | Median (us) | Mean (us) | Min (us) | Max (us) | Heap Allocs | Bytes | Output Identical |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **DEEP(18)** | Old | `55,638.84` | `59,735.89` | `48,585.29` | `86,176.14` | `524,287` | `38` | — |
| **DEEP(18)** | New | `2.71` | `2.98` | `1.68` | `7.50` | `2` | `38` | **Yes** |
| **FLAT(5000)** | Old | `3,260.51` | `3,358.13` | `3,070.36` | `4,262.65` | `10,001` | `28,890` | — |
| **FLAT(5000)** | New | `1,018.77` | `1,043.77` | `953.82` | `1,340.12` | `11` | `28,890` | **Yes** |
| **MAP(1000)** | Old | `674.51` | `729.41` | `641.15` | `1,379.62` | `2,001` | `14,787` | — |
| **MAP(1000)** | New | `207.51` | `229.52` | `202.25` | `431.76` | `10` | `14,787` | **Yes** |
| **MIXED(200)** | Old | `275.92` | `290.09` | `271.91` | `423.49` | `2,801` | `9,590` | — |
| **MIXED(200)** | New | `59.94` | `61.82` | `59.17` | `81.20` | `10` | `9,590` | **Yes** |

## Boundary Depth & Cycle Checks
- `DEPTH(63)`: formats completely without truncation (`]]]]]]]]]]`).
- `DEPTH(65)`: truncates at `depth >= 64` with `"[...]"` (`DEPTH_65_HAS_TRUNC=1`).
- `MIXED(200)` includes UTF-8 strings (`"café \"vss\""`), booleans, and numbers with byte-identical output.
