# PR #20.4 — CI Head Verification

**Repository:** `siddharth-1118/vss-language`  
**PR:** #20 (`feat/builtin-value-methods`)  
**Exact Verified PR Head SHA:** `82c985304bc5c342875cc2b4e4b67408060eb48f`

---

## 1. GitHub Actions Run on Exact PR Head

- **Workflow:** `VSS Language CI`
- **Run ID:** `49710422969`
- **Head SHA:** `82c985304bc5c342875cc2b4e4b67408060eb48f`
- **Status / Conclusion:** `completed` / `success`

### Per-Job Breakdown

| Job | Runner | Result | Executed Steps (Non-Skipped) | Skipped Platform-Specific Steps |
|---|---|---|---|---|
| `build-and-test (windows-latest)` | `windows-latest` (MinGW GCC) | **success** | Build VSS (Windows MinGW), Build & Run C Unit Tests (Windows), Run Core & PQC VSS Test Suite | POSIX / Linux-only steps |
| `build-and-test (ubuntu-latest)` | `ubuntu-latest` (GCC + Clang) | **success** | Build VSS (POSIX), Build & Run C Unit Tests (POSIX), Linux Clang & Sanitizer Verification (`vss_clang`, `c_mem_asan`, `c_gc_asan`, `c_gc_tsan`, `vss_asan`), Run Core & PQC VSS Test Suite | Windows-only steps |
| `build-and-test (macos-latest)` | `macos-latest` (Clang) | **success** | Build VSS (POSIX), Build & Run C Unit Tests (POSIX), Run Core & PQC VSS Test Suite | Linux-only / Windows-only steps |

- **Failed jobs:** `0`
- **Cancelled jobs:** `0`

---

## 2. Local Platform Verification (Matching Code Commit `14c9af0169b` == `82c985304bc`)

- **Windows MSVC (`cl.exe /O2 /W3`):** `nmake /f Makefile.win`, `c_memory_tests`, `c_pqc_tests`, `c_gc_stress_tests`, all 17 `.vss` suites, `lint`, `--explore-json`, `build` + `.vssc` — **PASS**.
- **Linux WSL2 GCC 11.4.0 (`-std=c99 -Wall -Wextra -Werror` & ASan+UBSan):** `c_memory_tests`, `c_pqc_tests`, `c_gc_stress_tests`, all 17 `.vss` suites, `lint`, `--explore-json`, `build` + `.vssc` — **PASS**.
