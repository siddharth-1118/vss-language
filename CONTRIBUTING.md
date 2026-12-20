# Contributing to VSS

Welcome to **VSS (Very Simple Syntax)**! We welcome bug reports, documentation improvements, tests, and code contributions.

## Getting Started
1. Build VSS on Windows x64 (`vcvars64.bat`):
   ```powershell
   cd vss
   nmake /f Makefile.win BUILD=release
   ```
2. Run the test suite:
   ```powershell
   .\vss\vss.exe test
   ```
3. Run `.\vss\vss.exe doctor` to verify SQLite and runtime diagnostics.

## Beginner-Friendly Contribution Opportunities
1. **Documentation Examples**: Add runnable, tested `.vss` snippets to `examples/` and link them in docs.
2. **Standard Library Tests**: Expand unit tests in `tests/` for `packages/string.vss`, `packages/math.vss`, `packages/json.vss`, and `packages/csv.vss`.
3. **Error Message Improvements**: Improve clarity and source-location context in `vss/src/parser.c`, `vss/src/semantic.c`, and `vss/src/systems/borrow_diag.c`.
4. **Installation Documentation**: Improve setup guides for Windows PowerShell/CMD and source builds.
5. **Cross-Platform Verification**: Test and report `Makefile` (Linux/macOS) builds, `vss test`, and `tests/durable/` results on Ubuntu/Debian/macOS.
6. **Durable Execution Tutorials**: Write step-by-step guides for `durable task`, `checkpoint every N items`, `vss inspect`, and `vss resume`.
7. **Prism Graphics Examples**: Create small 2D/3D/audio demos in `examples/` showcasing `packages/prism.vss`.
8. **CLI Usability**: Enhance `--help`, `--json` formatting, and diagnostic messages in `vss/src/cli.c` and `vss/src/recovery.c`.
9. **Benchmark Reproducibility**: Add Linux/macOS bash equivalents for `tests/durable/stress_1m.ps1` and `tests/durable/run_acceptance.ps1`.
10. **Editor Syntax Highlighting**: Contribute TextMate / VS Code / Vim / Tree-sitter grammar files for `.vss` syntax (`durable task`, `needs`, `becomes`, `finish`, `when`, `during`).

## Pull Request Guidelines
- Keep changes focused and include tests under `tests/`.
- Run `.\vss\vss.exe test` and `.\vss\vss.exe check-systems` before submitting.
- Never claim unverified platform support or untested benchmark numbers.
