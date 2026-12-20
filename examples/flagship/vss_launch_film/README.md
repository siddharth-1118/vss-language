# VSS Official Launch Film — "BUILT TO RESUME"

**This promotional animation was programmed in VSS.**

## Architecture & Attribution
- **VSS (`examples/flagship/vss_launch_film/`)**: Authored all 11 scene timelines, easing functions, color interpolation, responsive layouts (`9:16`, `16:9`, `4:5`), terminal UI, 10×10 stress matrix, vector VSS logo animation, particles, and procedural 48 kHz stereo audio composition.
- **Prism (`packages/prism.vss`)**: Provided `FrameBuffer`, `Font`, and `AudioBuffer` abstractions.
- **Generic Native Primitives (`vss/src/prism_native.c`)**: Accelerated pixel/SDF drawing, TrueType glyph rasterization (`stb_truetype.h`), image loading (`stb_image.h`), BMP/PNG export, and WAV mixing. No marketing-specific animation logic is hardcoded in C.
- **FFmpeg**: Used strictly for final H.264/AAC encoding (`yuv420p`, 30 FPS constant, `+faststart`), GIF palette generation, and `ffprobe` verification.
- **Resumable Rendering**: `renderer.vss` implements **application-level frame reuse** (verifying exact expected BMP byte size before skipping completed frames), which is distinct from VSS's transactional SQLite `durable task` execution (`R1001` disallows arbitrary filesystem writes inside `durable task` bodies).

## System Requirements & External Dependencies
- **VSS**: Built from `vss/` (`vss.exe` Release x64).
- **FFmpeg / FFprobe**: Required only for final MP4/GIF encoding (`scripts/encode.ps1`).
- **Disk Space**: ~20 GB temporary space if rendering all 3 aspect ratios simultaneously as uncompressed BMP sequences.
- **Fonts (`assets/fonts/`)**: SIL OFL 1.1 (`Poppins-Bold.ttf`, `Inter-Regular.ttf`, `JetBrainsMono-Regular.ttf`, `JetBrainsMono-Bold.ttf`, `SpaceGrotesk-Bold.ttf`). See [docs/ASSET_LICENSES.md](docs/ASSET_LICENSES.md).

## Reproduce
```powershell
# 1. Synthesize audio, render stills, and render all aspect ratios + teasers in VSS
powershell -ExecutionPolicy Bypass -File examples/flagship/vss_launch_film/scripts/render.ps1

# 2. Encode H.264/AAC MP4s and GitHub Demo GIF via FFmpeg
powershell -ExecutionPolicy Bypass -File examples/flagship/vss_launch_film/scripts/encode.ps1
```
