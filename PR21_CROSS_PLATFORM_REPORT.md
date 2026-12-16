# PR #21 — Cross-Platform Verification Report

| Platform / Compiler | Build Flags | Suites Verified | Result |
|---|---|---|---|
| **Windows MSVC** (`19.52.37032`) | `/nologo /O2 /W3 /Iinclude /D_CRT_SECURE_NO_WARNINGS` | `nmake /f Makefile.win`, `c_memory_tests`, `c_gc_stress_tests`, `c_pqc_tests`, all 17 `.vss` suites, `lint`, `--explore-json`, `build` + `.vssc` | **PASS** |
| **Linux WSL2 GCC 11.4.0** | `-std=c99 -O2 -Wall -Wextra -Werror` | `c_memory_tests`, `c_gc_stress_tests`, `c_pqc_tests`, all 17 `.vss` suites, `lint`, `--explore-json`, `build` + `.vssc` | **PASS** |
| **Linux WSL2 GCC ASan+UBSan+LSan** | `-std=c99 -O1 -g -fsanitize=address,undefined` (`detect_leaks=1`) | `c_memory_tests`, `c_gc_stress_tests`, `core_test.vss`, `value_methods_test.vss`, `phase1_regression_test.vss` | **PASS** |
| **GitHub Actions CI (`windows-latest` MinGW, `ubuntu-latest` Clang ASan/UBSan/LSan/TSan, `macos-latest` Clang — Run `49830521570`)** | `-std=c99 -Wall -Wextra -Werror` | `macos-latest` (40s), `windows-latest` (1m16s), `ubuntu-latest` (1m38s, incl. `detect_leaks=1` & `c_gc_tsan`) | **PASS** |
