# PR #21 — Performance & Resource Overhead Report

**Compiler:** `gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0`, `-std=c99 -O2`  
**Clock:** `clock_gettime(CLOCK_MONOTONIC)` · **Warm-up:** `5` iterations · **Measured:** `30` iterations

| Benchmark | Min (us) | Median (us) | Max (us) | Notes |
|---|---:|---:|---:|---|
| Compile + AST free + Function release (`box + closure + dup string`) | `7.72` | `9.06` | `15.19` | `20` compiles averaged per iteration; 0 leaked bytes |
| 10 cyclic lists + `vss_gc_thread_cleanup()` | `0.86` | `1.34` | `3.71` | Full cycle collection + `gc_roots` free |

`vss_gc_thread_cleanup()` and `gc_roots` reclamation add ~1.34 us median overhead per collection cycle while eliminating unbounded per-thread buffer retention.
