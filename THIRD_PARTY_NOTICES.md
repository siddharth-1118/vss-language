# Third-Party Notices & Licenses

VSS incorporates and distributes the following third-party components and open-source assets, each retaining its original license and copyright:

## 1. SQLite (`vss/third_party/sqlite3/`)
- **License**: Public Domain (SQLite Consortium)
- **Version**: `3.47.2` (amalgamation statically compiled into `vss.exe`)

## 2. `stb_truetype.h` & `stb_image.h` (`vss/third_party/stb/`)
- **Author**: Sean Barrett and contributors
- **License**: Public Domain (Unlicense) / MIT dual-licensed

## 3. Rust & Cranelift Backend Dependencies (`vss/cranelift_bridge/`)
- **License**: Apache-2.0 with LLVM Exception / MIT (per `Cargo.toml` and `Cargo.lock`, including `cranelift-codegen`, `cranelift-frontend`, `cranelift-module`, `cranelift-object`, `target-lexicon`).

## 4. Launch Film Fonts (`examples/flagship/vss_launch_film/assets/fonts/`)
- **Poppins Bold (`Poppins-Bold.ttf`)**: SIL Open Font License 1.1 (Indian Type Foundry / Google Fonts)
- **Inter (`Inter-Regular.ttf`)**: SIL Open Font License 1.1 (Rasmus Andersson)
- **JetBrains Mono (`JetBrainsMono-Regular.ttf`, `JetBrainsMono-Bold.ttf`)**: SIL Open Font License 1.1 (JetBrains)
- **Space Grotesk (`SpaceGrotesk-Bold.ttf`)**: SIL Open Font License 1.1 (Florian Karsten)

## 5. External Tools Used During Release Media Encoding (Not Bundled)
- **FFmpeg / FFprobe**: Used externally for final H.264/AAC MP4 encoding and GIF palette generation; not distributed inside the VSS compiler binary or zip package.
