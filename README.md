<p align="center">
  <img src="assets/logo.jpg" alt="VSS Logo" width="120" />
</p>

<h1 align="center">VSS — Built to Resume.</h1>

<p align="center">
  <strong>Your program stopped. Your progress didn't.</strong><br/>
  An experimental open-source programming language with built-in durable execution for recoverable local automation.
</p>

<p align="center">
  <img src="docs/assets/vss_hero.png" alt="VSS — Built to Resume Launch Hero" width="100%" />
</p>

---

## Demonstration

<p align="center">
  <img src="docs/assets/vss_demo.gif" alt="VSS Built to Resume Launch Film Demo" width="320" />
</p>

*The promotional animation above was programmed in VSS itself using the Prism graphics and audio package (`examples/flagship/vss_launch_film/`).*

---

## Benchmark Summary

In our deterministic local workload benchmark (`1,000,000` records computing `id * id`, batch size `5,000`, `100` forced OS process terminations via `TerminateProcess`):

| Metric | Run A: Phase 17 Baseline | Run B: Launch Verification (`2026-12-20`) |
|---|---|---|
| **Records Processed** | `1,000,000` | `1,000,000` |
| **Forced Process Terminations** | `100` | `100` |
| **Missing / Duplicate / Incorrect** | `0 / 0 / 0` | `0 / 0 / 0` |
| **100-Crash Stress Total Time** | `14.49 s` | `16.51 s` |
| **Final Resume Latency** | `213.87 ms` | `423.99 ms` |

> **Scope:** These are **deterministic local workload benchmarks** under forced process termination (`Process.Kill()`). Forced process termination is **not equivalent to physical power-loss testing**. Full methodology and raw outputs are in [`docs/benchmarks/durable-1m/`](docs/benchmarks/durable-1m/README.md).

---

## Quick Installation

### Windows x64 (Prebuilt / Source)
`vss.exe` ships with **SQLite 3.47.2 (`static-amalgamation`)** compiled directly into the executable — no external `sqlite3.dll` or third-party database installation is required.

1. Download the release archive (containing `vss.exe` and `packages/`) or build from source with MSVC (`vcvars64.bat`):
   ```powershell
   cd vss
   nmake /f Makefile.win BUILD=release
   ```
2. Verify your installation:
   ```powershell
   .\vss\vss.exe version
   .\vss\vss.exe doctor
   ```

---

## First VSS Program

Save as `hello.vss`:

```vss
note First VSS program
make name becomes "VSS"
say "Hello from " + name + " -- Built to Resume."
```

Run it:

```powershell
.\vss\vss.exe run hello.vss
```

---

## First Durable VSS Program

Save as `squares.vss`:

```vss
note Durable squares job (1,000 items, checkpoint every 100 items)
durable task compute_squares needs ids
    repeat each id in ids
        emit id, id * id
        checkpoint every 100 items
    finish
finish

compute_squares(range(1, 1000))
```

Run it:

```powershell
.\vss\vss.exe run squares.vss
```

---

## Interrupted Execution & Resume

Every `durable task` execution receives a unique Run ID backed by WAL-mode SQLite transactions and OS kernel locks (`LockFileEx` on Windows, `flock` on POSIX).

```powershell
# Run a durable job
.\vss\vss.exe run examples/durable/squares.vss

# List all recorded runs
.\vss\vss.exe history

# Inspect committed records and recovery eligibility
.\vss\vss.exe inspect <run-id>

# Resume an interrupted run from its last committed checkpoint
.\vss\vss.exe resume <run-id>
```

---

## Reproduce the Million-Record Benchmark

Run the 1,000,000-record / 100-interruption stress test (requires `vss_durable_test.exe` and `sqlite3.exe` for independent SQL verification):

```powershell
powershell -ExecutionPolicy Bypass -File tests/durable/stress_1m.ps1
```

Or run the 20-scenario durable acceptance suite:

```powershell
powershell -ExecutionPolicy Bypass -File tests/durable/run_acceptance.ps1
```

---

## How the Launch Animation Was Programmed in VSS

The official 45-second launch film (`examples/flagship/vss_launch_film/`) was authored in VSS:
- **VSS** authored all 11 scene timelines, easing functions, color interpolation, responsive layouts (`9:16`, `16:9`, `4:5`), terminal UI, 10×10 stress matrix, vector VSS logo, and procedural stereo audio composition.
- **Prism** (`packages/prism.vss`) provided the `FrameBuffer`, `Font`, and `AudioBuffer` abstractions, backed by generic native C primitives (`vss/src/prism_native.c`, `stb_truetype.h`, `stb_image.h`) for high-throughput 1080p rendering and WAV export.
- **FFmpeg** was used strictly for final H.264/AAC encoding, GIF palette generation, and `ffprobe` verification.

See [`examples/flagship/vss_launch_film/README.md`](examples/flagship/vss_launch_film/README.md) for full details and reproduction commands.

---

## Compiler Architecture

VSS combines a bytecode virtual machine, a static systems checker/compiler, and a durable execution engine:
- **Frontend**: Lexer (`lexer.c`), recursive-descent Parser (`parser.c`), AST (`ast.c`), Semantic pass (`semantic.c`).
- **Bytecode VM**: Stack-based VM (`vm.c`, `compiler.c`, `chunk.c`, `value.c`) with cycle-detecting GC, closures, generators, and `grab` module resolution.
- **Systems & Native Backend**: Type checker, MIR builder/CFG, ownership & borrow checker (`vss/src/systems/`), and Cranelift native codegen bridge (`vss/cranelift_bridge/`).
- **Durable Engine**: SQLite WAL run store (`run_store.c`), atomic batch checkpointing (`checkpoint.c`), `R1001` effect-safety pass & SHA-256 fingerprinting (`durable.c`), and CLI recovery (`recovery.c`).

---

## Systems Programming Capabilities

Run static ownership and borrow checking with:

```powershell
.\vss\vss.exe check-systems <file.vss>
```

The systems pipeline verifies memory safety, move-out diagnostics (`E0316`), static bounds (`E0215`), and MIR lowering (`M1–M11.1`).

---

## Standard Library

Standard library modules live in `packages/` and are imported with `grab "packages/<name>"`:
- `prism` — 2D/3D graphics, TrueType fonts, VFX, BMP/PNG/WAV/AVI/GIF export
- `filesystem`, `filepath` — File I/O, directory traversal, streaming handles
- `math`, `stats`, `dataframe`, `autograd`, `embeddings` — Numerics and ML utilities
- `string`, `json`, `csv`, `html`, `dom`, `ui` — Text, structured data, and web UI
- `http`, `net`, `crypto`, `auth`, `database`, `lockfile`, `cli`, `flags` — Networking, PQC/crypto, and CLI tooling

---

## Current Limitations

- **No arbitrary program recovery**: Only deterministic `durable task` loops over explicit input ranges are recoverable.
- **No guaranteed exactly-once external effects**: Arbitrary filesystem writes and network calls inside `durable task` bodies are rejected at compile time by rule `R1001`.
- **Process termination vs. physical power loss**: Tested against forced OS process termination (`TerminateProcess`), not physical disk/power-cut hardware.
- **Platform verification**: Windows x64 is the primary verified release target; WASM Explorer requires `emcc` (not installed on host) and macOS hardware was not tested.

---

## Documentation

- [Durable Execution Design](docs/phase17/DURABLE_EXECUTION_DESIGN.md)
- [Recovery Contract & Safety](docs/phase17/RECOVERY_CONTRACT.md)
- [1M Benchmark Evidence](docs/benchmarks/durable-1m/README.md)
- [Launch Film Project](examples/flagship/vss_launch_film/README.md)

---

## Contribution Guidelines

We welcome contributions! Please read [CONTRIBUTING.md](CONTRIBUTING.md), [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md), and [SECURITY.md](SECURITY.md) before opening a pull request.

---

## Public Roadmap

See [ROADMAP.md](ROADMAP.md) for upcoming milestones (Phase 18+ durable artifacts, Linux/macOS CI verification, and tooling).

---

## Founder & License

Created by **Vooka Sai Siddharth**.  
Released under the **MIT License** ([LICENSE](LICENSE)).
