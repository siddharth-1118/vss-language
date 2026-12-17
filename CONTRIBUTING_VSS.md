# Contributing to VSS Language & Runtime

## Code Standards
1. **ISO C99 & Zero Warnings:** All C code in `vss/src/` and `vss/include/` must compile cleanly under `-std=c99 -O2 -Wall -Wextra -Werror` on GCC/Clang and `/W3` on MSVC.
2. **Platform Isolation:** OS-specific APIs (WinSock2, POSIX sockets, threads, mutexes, filesystem) belong in `vss/include/platform.h` and `vss/src/platform.c` with WASM stubs.
3. **Memory Discipline:** Every `vss_value_retain` must have a matching `vss_value_release`; run `tests/c_memory_tests.c` after any `value.c`/`object.c`/`env.c`/`vm.c` change.
4. **Testing:** Every PR must include positive and negative tests in `tests/` and pass `vss test` with 0 failures.

## Code Review Checklist
- [ ] Zero compiler warnings (`-Wall -Wextra -Werror`).
- [ ] No hardcoded mocks or placeholders for real behavior.
- [ ] Package/CLI inputs validated against path traversal and command injection.
- [ ] Thread-safety preserved (`VSS_THREAD_LOCAL` / `vss_compile_lock()`).
- [ ] Documentation and reports updated if behavior changed.
