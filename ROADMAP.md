# VSS Public Roadmap

> **Status:** Experimental (`3.4.0-phase17`). Priorities may evolve based on community feedback.

## Current Milestone: Phase 17 (Complete / Launch Candidate)
- Bytecode VM + cycle-detecting GC + standard library (`packages/`)
- Static Systems compiler (`check-systems`, ownership/borrow checking, MIR, Cranelift native backend)
- Built-in Durable Execution Engine (`durable task`, SQLite WAL `static-amalgamation`, `R1001` safety pass, `vss history` / `inspect` / `resume`)
- Prism graphics, TrueType font, and audio engine (`packages/prism.vss`)

## Upcoming (Phase 18+)
- **Cross-Platform CI & Verification**: Automated Linux x64 and macOS arm64 builds, durable test verification, and release binaries.
- **Durable Artifact Support**: Safe transactional tracking for declared output artifacts.
- **Package Manager & Registry UX**: Streamlined `grab` dependency management and lockfile ergonomics.
- **Editor Tooling**: Official VS Code extension, LSP enhancements, and `.vss` syntax highlighting.
- **WASM Explorer**: Automated `emcc` build pipeline for browser-based experimentation.
