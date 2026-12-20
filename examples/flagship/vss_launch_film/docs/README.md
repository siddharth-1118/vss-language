# VSS Official Launch Film — "BUILT TO RESUME"

**Animation programmed in VSS** using the Prism graphics & audio engine.

## Quick Reproduce

```powershell
# 1. Synthesize audio, render stills, and render all 3 aspect ratios + teasers
powershell -ExecutionPolicy Bypass -File examples/flagship/vss_launch_film/scripts/render.ps1

# 2. Encode web/social-compatible H.264/AAC MP4s and demo GIF
powershell -ExecutionPolicy Bypass -File examples/flagship/vss_launch_film/scripts/encode.ps1
```

## Deliverables (`output/`)
- `VSS_Built_To_Resume_9x16.mp4` (1080×1920, 30 FPS, 45s — Reels / Shorts)
- `VSS_Built_To_Resume_16x9.mp4` (1920×1080, 30 FPS, 45s — YouTube / X / GitHub)
- `VSS_Built_To_Resume_4x5.mp4` (1080×1350, 30 FPS, 45s — LinkedIn / IG Feed)
- `VSS_Built_To_Resume_No_Voice.mp4` (1080×1920, M&E only)
- `VSS_Built_To_Resume_Teaser_15s.mp4` (1080×1920, 15s)
- `VSS_Built_To_Resume_Teaser_8s.mp4` (1080×1920, 8s)
- `VSS_Built_To_Resume_Demo.gif` (GitHub README demo)
- `stills/` (6 responsive social media PNG posters)
