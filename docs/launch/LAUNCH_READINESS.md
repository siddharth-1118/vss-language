# VSS Official Public Launch — Readiness Report

**Date:** 2026-12-20  
**Target Release:** `v3.4.0-phase17-rc1` (Experimental)  
**Verdict:** **READY FOR EXPERIMENTAL PUBLIC LAUNCH** *(pending founder approval & pre-push housekeeping noted below)*

---

## 1. Current Local and Public Git Revisions
- **Local Branch:** `update-VSS.VSS-3.4.0`
- **Local `HEAD`:** `dae2a357127c29b5b802e4c70f690ce288b459e4`
- **Public `vss/main` (`https://github.com/siddharth-1118/vss-language.git`):** `757dc95910f1433888ed602c216b577cf7efab26`
- **Remote Note:** `origin` is configured to `https://github.com/siddharth-1118/winget-pkgs.git`, whereas `vss` is configured to `https://github.com/siddharth-1118/vss-language.git`. Push to `vss` (or update `origin`) before publishing.

## 2. Unpublished Changes Summary
- **Phase 17 Durable Execution Engine & Docs** (`docs/phase17/`, `vss/src/run_store.c`, `checkpoint.c`, `durable.c`, `recovery.c`, `tests/durable/`)
- **Prism Native Graphics & Audio Primitives** (`vss/include/prism_native.h`, `vss/src/prism_native.c`, `vss/third_party/stb/stb_truetype.h`, `stb_image.h`, `vss/src/builtins.c`, `vss/Makefile.win`, `packages/prism.vss`)
- **Official Launch Film Source** (`examples/flagship/vss_launch_film/` — 11 scenes, timeline, renderer, audio, fonts, scripts, docs)
- **Public Launch Documentation & Community Files** (`README.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `SECURITY.md`, `ROADMAP.md`, `docs/benchmarks/durable-1m/`, `docs/assets/vss_hero.png`, `docs/assets/vss_demo.gif`, `docs/launch/LAUNCH_READINESS.md`)

## 3. Build Status
- `nmake /f Makefile.win BUILD=release` (MSVC `cl.exe 19.52.37032` x64): **PASS** (`vss/vss.exe` built with `VM, Systems, Cranelift` and `SQLite 3.47.2 static-amalgamation`).

## 4. Test Status
- `.\vss\vss.exe test`: **42 / 42 PASS** (`0` failed, including `prism_full_test.vss` and `prism_3d_test.vss`).

## 5. Benchmark Status
- `tests/durable/stress_1m.ps1` (`1,000,000` records, `100` forced terminations, `seed=20261220`, `batch=5000`): **PASS** (`0` missing, `0` duplicate, `0` incorrect).
- Run A (Phase 17 baseline): `14.49 s` stress / `213.87 ms` final resume.
- Run B (Launch verification): `16.51 s` stress / `423.99 ms` final resume.
- Both runs are documented separately under `docs/benchmarks/durable-1m/`.

## 6. Installation Verification
- Verified both a clean directory copy and an extracted `release/vss-v3.4.0-phase17-rc1-windows-x64.zip` outside the repository with `VSS_SQLITE_LIB=""` (no Mosquitto, no external `sqlite3.dll`):
  - `vss.exe version` -> `3.4.0-phase17` (Release, Windows x64)
  - `vss.exe doctor` -> `SQLite 3.47.2 (static-amalgamation)`, `Checkpoint Schema: v2`
  - `vss.exe run`, `history`, `inspect`, `resume` -> **PASS**

## 7. Release Candidate Files (`release/`)
- `vss-v3.4.0-phase17-rc1-windows-x64.zip` (`SHA256: 435172957e9cc8a1553b3c8f544567841adf78c3b6ace522ec685ce574c189f9`)
- `VSS_Built_To_Resume_9x16.mp4`, `16x9.mp4`, `4x5.mp4`, `No_Voice.mp4`, `Teaser_15s.mp4`, `Teaser_8s.mp4`
- `RELEASE_NOTES.md`, `SHA256SUMS.txt`

## 8. README Verification
- `README.md` rewritten with all 20 required sections, hero image, demo GIF, honest limitations, and verified runnable VSS examples (`hello.vss`, `squares.vss`, `history`) executed against `vss/vss.exe`.

## 9. Animation Source Availability
- Full VSS animation source, scenes, audio synthesizer, fonts, and scripts are in `examples/flagship/vss_launch_film/` with `README.md` explaining VSS/Prism/native primitives/FFmpeg roles.
- All intermediate `.bmp` frames and `output/` artifacts are excluded via `.gitignore`.

## 10. Third-Party License Compliance
- Fonts (`assets/fonts/`): SIL Open Font License 1.1.
- `stb_truetype.h`, `stb_image.h`: Public Domain / MIT.
- SQLite amalgamation: Public Domain.
- Audio: 100% original procedural synthesis in VSS.
- **Note on root `LICENSE`**: Currently contains `MIT License` with `Copyright (c) Microsoft Corporation` (inherited from the `winget-pkgs` fork history). Recommend updating the copyright line to `Copyright (c) 2026 Vooka Sai Siddharth` before public announcement.

## 11. Repository Cleanliness
- `.gitignore` updated to ignore `vss/*.exe`, `*.obj`, `*.lib`, `vss/cranelift_bridge/target/`, `*.sqlite*`, `tests/_vss_*`, `examples/flagship/vss_launch_film/output/`, and `release/`.
- Temporary QA/proof frame folders and `tests/_vss_*` files removed.

## 12. Remaining Blockers / Pre-Push Housekeeping
- No technical blockers.
- **Housekeeping before push**:
  1. Review/update root `LICENSE` copyright line (`Vooka Sai Siddharth`).
  2. Push to the `vss` remote (`vss-language.git`), **not** `origin` (`winget-pkgs.git`).

## 13. Proposed Git Operations for Publication (Do Not Run Automatically)
```powershell
# 1. Stage all launch-readiness source, docs, and community files
git add .gitignore README.md CONTRIBUTING.md CODE_OF_CONDUCT.md SECURITY.md ROADMAP.md
git add vss/ packages/ tests/ docs/ examples/flagship/vss_launch_film/

# 2. Review staged diff
git status -s

# 3. Commit
git commit -m "release: prepare VSS 3.4.0-phase17-rc1 public launch, Prism native primitives, and launch film"

# 4. Push to vss-language remote and tag RC
git push vss update-VSS.VSS-3.4.0:main
git tag -a v3.4.0-phase17-rc1 -m "VSS v3.4.0-phase17-rc1 Experimental Launch"
git push vss v3.4.0-phase17-rc1
```
