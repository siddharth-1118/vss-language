# VSS Phase 17 — Remaining Work (Deferred Roadmap)

Preserved from the long-term VSS roadmap and Phase 17 scope boundaries:

1. **Systems Compiler & Native Backend (M12–M16):**
   - M12: C Interop (`extern "C"`, `repr(C)`, `Ptr[T]`/`MutPtr[T]`, header binding generator)
   - M13: Standard library expansion (`core`, `alloc`, `io`, `fs`, `net` with TLS, `sync`, `time`, `process`)
   - M14: Rich multi-span diagnostics, full `vss lsp` for Systems, AST-based `vss format` & `vss lint`
   - M15: Self-hosting bootstrap (`stage0` C11 -> `stage1` VSS -> `stage2` VSS)
   - M16: Benchmarks vs C/C++/Rust, optional LLVM `-O3`/LTO backend, formal security/soundness audit
   - Deferred Systems features: `Slice[T]`, `Result[T, E]`, `None`, payload `Choices`, `match`, `task drop` lowering, partial moves (`E0304`), `Shape['a]` `GENERIC_APP` layout, `RwLock`/`Weak`/`SyncWeak`/`async`/`await`, Cranelift `opt_level` & DWARF/PDB debug info.
2. **Compiler & Runtime Hardening:**
   - `vss/src/systems/type_check.c:1354` `default: return true;` cleanup
   - `vss/src/systems/mir_builder.c` `is_temp` drops and non-Copy reassignment drops
   - `vss/src/compiler.c` `keep` immutability, `leave`/`skip` loop-local cleanup, `always` on early `send`
   - General VM/compiler/AST OOM `malloc`/`realloc` checks (`SRC-05`)
   - Native TLS HTTP client replacing `curl` subprocesses in `builtin_http_request` and `vss package`
   - Migrating remaining legacy hex PQC builtins to `SecretBuffer`, plus SLH-DSA 192/256 & HashML-DSA
3. **Long-Term Durable Execution ("Built to Resume"):**
   - Named durable steps & stored outputs
   - Controlled retries & persistent waits
   - Verified file-output recovery (stage -> publish -> reconcile)
   - Persistent variables with explicit scope/commit semantics
   - Standalone packaging, version migration, and parallel/distributed recovery
4. **Platform Verification:**
   - End-to-end macOS x86_64/ARM64 execution and Emscripten WASM Explorer build (`emcc`).
