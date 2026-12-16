# PR #20.2 — Portability and Sanitizer Report

## 1. Local & CI Verification Matrix
| Environment | Compiler / Flags | Sanitizers | Result |
| :--- | :--- | :--- | :--- |
| **Windows x64** | MSVC (`cl.exe`, `/Od /W3` & `/O2 /W3`) | — | **PASSED** (`c_memory_tests`, `c_gc_stress_tests`, `c_pqc_tests`, 17/17 VSS suites, `vss lint`) |
| **Linux x64 (WSL Ubuntu 22.04)** | `gcc 11.4.0` (`-std=c99 -O2 -Wall -Wextra -Werror`) | — | **PASSED** (`c_memory_tests`, `c_pqc_tests`, 17/17 VSS suites, `vss lint`, `--explore-json`, `.vssc`) |
| **Linux x64 (WSL Ubuntu 22.04)** | `gcc 11.4.0` (`-std=c99 -O1 -g`) | ASan + UBSan | **PASSED** (`c_mem_asan` 5/5, `c_gc_asan` 22+1000+4T, `vss_asan` 3 suites) |
| **Linux x64 (WSL Ubuntu 22.04)** | `gcc 11.4.0` (`-std=c99 -O1 -g`) | ThreadSanitizer (`-fsanitize=thread`) | **UNAVAILABLE IN WSL2** (`FATAL: ThreadSanitizer: unexpected memory mapping`) |
| **GitHub Actions CI (Run `49703010214`)** | `macos-latest` Clang, `ubuntu-latest` GCC+Clang, `windows-latest` MinGW (`-std=c99 -O2 -Wall -Wextra -Werror`) | Linux Clang ASan + UBSan | **PASSED** on `5567276f2f0` (prior to local uncommitted fixes in `value.c` / `tests/`) |

## 2. Portability Observations
- **Thread-Local Storage (`VSS_THREAD_LOCAL`):** Resolves to `_Thread_local` (C11), `__declspec(thread)` (MSVC), or `__thread` (GCC/Clang C99); expands to empty on `VSS_EXPLORER_WASM` / Emscripten (single-threaded).
- **Pointer Alignment & Buffer Access:** `get_u32`/`set_u32`/`get_f64`/`set_f64` use `memcpy`, passing UBSan alignment checks on unaligned offsets (`b8.set_u32(1, ...)`).
- **Leak Detection Note:** `c_mem_asan` passes with `ASAN_OPTIONS=detect_leaks=1` (0 leaks). Full VM runs (`vss_asan`, `c_gc_asan` with `vss_register_builtins`) use `detect_leaks=0` due to pre-existing `stdlib_source` compiler constant retention at exit.
