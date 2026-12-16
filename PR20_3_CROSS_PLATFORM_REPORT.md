# PR #20.3 — Cross-Platform & Benchmark Integrity Report

**Repository:** `siddharth-1118/vss-language`  
**Pull Request:** #20 (`feat/builtin-value-methods`)

---

## 1. Local Verification Matrix (After Final Code Edit)

| Platform / Compiler | Build Flags | Suites Executed | Result |
|---|---|---|---|
| **Windows MSVC** (`cl.exe`) | `/nologo /O2 /W3 /Iinclude /D_CRT_SECURE_NO_WARNINGS` | `nmake /f Makefile.win`, `c_memory_tests`, `c_pqc_tests`, `c_gc_stress_tests`, all 17 `.vss` suites, `lint`, `--explore-json`, `build` + `.vssc` | **PASS** (0 failures) |
| **Linux WSL2 GCC 11.4.0** | `-std=c99 -O2 -Wall -Wextra -Werror` | `c_memory_tests`, `c_pqc_tests`, all 17 `.vss` suites, `lint`, `--explore-json`, `build` + `.vssc` | **PASS** (0 warnings, 0 failures) |
| **Linux WSL2 GCC ASan+UBSan** | `-std=c99 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror` (`ASAN_OPTIONS=detect_leaks=0`) | `c_memory_tests`, `c_gc_stress_tests`, `value_methods_test.vss`, `phase1_regression_test.vss`, `core_test.vss` | **PASS** (0 ASan/UBSan errors) |

---

## 2. GitHub Actions CI Matrix (`.github/workflows/vss_ci.yml` — Run `49710133538`)

All three CI matrix runners completed and passed on commit `14c9af0169b`:
- **Ubuntu (`ubuntu-latest`, 1m28s):** GCC C99 (`-Wall -Wextra -Werror`), Clang C99 (`-Wall -Wextra -Werror`), Clang ASan+UBSan (`c_mem_asan`, `c_gc_asan`, `vss_asan`), Clang ThreadSanitizer (`c_gc_tsan`), and 17 VSS suites — **PASS**.
- **macOS (`macos-latest`, 17s):** Clang C99 (`-Wall -Wextra -Werror`), C unit/GC/PQC tests, and 17 VSS suites — **PASS**.
- **Windows (`windows-latest`, 1m5s):** MinGW GCC C99 (`-Wall -Wextra -Werror`), C unit/GC/PQC tests, and 17 VSS suites — **PASS**.

---

## 3. Stringification Benchmark Integrity (`DEEP(18)`)

Verified from the PR #20.2 benchmark methodology (`30` measured iterations after warm-up, monotonic clock, byte-for-byte `strcmp` equivalence check, `volatile uint64_t g_sink` consumer):

| Case | Old Median | Old Allocs | New (`VssToStrBuf`) Median | New Allocs | Output Len |
|---|---:|---:|---:|---:|---:|
| `DEEP(18)` | `55,638.84 us` | `524,287` | `2.71 us` | `2` | `38` |
| `FLAT(5000)` | `3,260.51 us` | `10,001` | `1,018.77 us` | `11` | `28,890` |
| `MAP(1000)` | `674.51 us` | `2,001` | `207.51 us` | `10` | `14,787` |
| `MIXED(200)` | `275.92 us` | `2,801` | `59.94 us` | `10` | `9,590` |

**Why `DEEP(18)` shows a ~20,530x speedup:**  
The legacy `vss_value_to_string()` traversed each child twice per nesting level (once to compute `total_len`, once to `strcat`), yielding $2^{D+1} - 1 = 524{,}287$ heap allocations and $O(2^D)$ time for depth $D=18$. `VssToStrBuf` performs a single pass in $O(D)$ time with 2 heap allocations while producing byte-for-byte identical output (`len=38`).
