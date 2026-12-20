# Rendering Architecture & Resumability

## Bounded-Memory Frame Pipeline
- **Single Frame Buffer Reuse**: `renderer.vss` allocates one `FrameBuffer(w, h)` (~6.2 MB at 1080×1920 RGB24) and one cached background `FrameBuffer(w, h)` per sequence, reusing them across all 1,350 frames instead of buffering 1,350 frames (~8.4 GB raw) in RAM.
- **Incremental Disk Export**: Each frame is rendered, encoded directly via `__prism_encode_bmp` (`C` `fwrite`), and written to `output/frames_<fmt>_<mode>/frame_XXXX.bmp`.
- **Glyph Caching**: `prism_native.c` caches rasterized `stb_truetype` glyph bitmaps in a 1024-slot hash table so repeated text rendering across 1,350 frames incurs minimal CPU overhead.

## Application-Level Resumable Rendering
Because VSS's native `durable task` engine enforces `R1001` (prohibiting arbitrary filesystem side effects inside transactional SQLite `durable task` bodies), `renderer.vss` implements **application-level resumable rendering**:
1. Before rendering frame `i`, `is_valid_completed_frame(frame_path, expected_bytes)` checks whether `frame_XXXX.bmp` exists and matches the exact expected byte size (`54 + stride * h`).
2. Completed valid frames are skipped (`resumed_skipped`), and rendering resumes from the first missing or incomplete frame.
3. This is explicitly distinguished from VSS's native transactional SQLite `durable task` guarantee.

## Final Encoding
FFmpeg is used strictly for final H.264/AAC encoding (`yuv420p`, 30 FPS constant, 48 kHz AAC stereo, `+faststart`), LUFS audio inspection, and frame extraction for QA. All scene composition, easing, typography, vector graphics, and audio synthesis are programmed in VSS.
