# Independent Developer Onboarding Guide

Welcome to **VSS (Very Simple Syntax)**. This guide gets you from zero to building and running your own multi-file VSS project without modifying the compiler.

## 1. Setup
- Place `vss.exe` (Windows) or `vss` (Linux/macOS) in a directory alongside `packages/` (or `../packages/`), and add that directory to your `PATH`.
- Verify with:
  ```sh
  vss version
  vss doctor
  ```

## 2. Create & Run a Project Anywhere
```sh
mkdir my_app
cd my_app
vss init
```
Edit `vss.json` to declare dependencies (from stdlib or local `file:` paths), then:
```sh
vss package resolve
vss package verify
vss lint main.vss
vss format main.vss
vss build --release
vss run build/release/main.vssc
```

## 3. Explore Flagship Examples
- Concurrent HTTP server: `examples/flagship/vss_server/`
- Streaming & concurrent data pipeline: `examples/flagship/vss_flow/`
- DAG build & task runner: `examples/flagship/vss_build/`
