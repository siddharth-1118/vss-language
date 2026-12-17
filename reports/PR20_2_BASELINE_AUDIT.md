# PR #20.2 — Baseline and Repository Integrity Audit

**Repository:** `siddharth-1118/vss-language`  
**Branch:** `feat/builtin-value-methods`  
**HEAD Commit:** `5567276f2f0e2370a16c555b81e799c3e1888f75`  
**PR #20 Status:** `OPEN` (`MERGEABLE`, `baseRefName: main`, `headRefName: feat/builtin-value-methods`)  
**Working Tree:** Clean at Phase 0 start (`git status -s` empty).

## 1. Commit Ancestry
- `5567276f2f0` — `test(gc,vm,ci): complete PR #20.1 cross-platform verification, GC stress tests, and CI matrix`
- `3c5d9f72f10` — `fix(gc,builtins,vm): remediate PR #20 audit findings and add regression tests`
- `f649b56b15d` — `feat(vm,builtins,value): add first-class built-in value methods and cycle-safe formatting`
- `464692be439` — `docs: add Homebrew and vss upgrade instructions` (`vss/main`)

## 2. CI & Sanitizer Baseline
- **GitHub Actions Run `49703010214`:** Passed on `macos-latest` (28s), `ubuntu-latest` (1m56s, GCC + Clang + ASan/UBSan), and `windows-latest` (1m9s, MinGW).
- **Configured Sanitizers:** Linux Clang `-fsanitize=address,undefined` in `.github/workflows/vss_ci.yml` (`ASAN_OPTIONS=detect_leaks=0` for `vss_asan`, `c_mem_asan`, `c_gc_asan`).
- **Existing GC Test Coverage:** `tests/c_memory_tests.c` (5 tests) and `tests/c_gc_stress_tests.c` (12 targeted scenarios + 450 randomized graphs).

## 3. Verified Implementation Symbols
- `gc_gather_white`, `gc_release_external_from_white_node`, `gc_free_white_node`, `gc_get_buffered`: confirmed in `vss/src/value.c` (lines 211–374), using `VSS_THREAD_LOCAL VssWhiteNode *g_white_nodes`.
- `vss_vm_invoke_value` and `VSS_VAL_CLASS` constructor handling: confirmed in `vss/src/vm.c` (lines 1898–2068), matching `VSS_OP_CALL` semantics.
