#!/usr/bin/env sh
# Build script for the VSS Compiler Explorer WebAssembly module (Linux / macOS / Git Bash).
# Compiles only the ISO C99 bytecode compiler, VM, and JSON explorer pipeline with Emscripten.
# Outputs: explorer/vss_explorer.js and explorer/vss_explorer.wasm

set -eu

# Always run from the repository root so relative paths stay predictable
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
cd "$SCRIPT_DIR"

# Ensure Emscripten (emcc) is installed and activated in the current shell
if ! command -v emcc >/dev/null 2>&1; then
    echo "Error: 'emcc' was not found on PATH." >&2
    echo "Activate Emscripten first (e.g. 'source ~/emsdk/emsdk_env.sh') and try again." >&2
    exit 1
fi

OUT_DIR="explorer"
mkdir -p "$OUT_DIR"

# Notice: we omit cli.c, main.c, and legacy interpreter.c so the browser
# bundle contains only the bytecode path and the single exported C entry point.
CORE_SRCS="
vss/src/ast.c
vss/src/builtins.c
vss/src/chunk.c
vss/src/compiler.c
vss/src/env.c
vss/src/explorer.c
vss/src/json.c
vss/src/lexer.c
vss/src/object.c
vss/src/parser.c
vss/src/platform.c
vss/src/semantic.c
vss/src/token.c
vss/src/value.c
vss/src/vm.c
"

echo "Building VSS Compiler Explorer WebAssembly module..."
# -DVSS_EXPLORER_WASM disables desktop-only OS headers (WinSock, dlfcn, subprocess pipes).
# -sEXPORTED_FUNCTIONS exposes only _vss_explore_source_json(source, step_limit).
emcc -std=c99 -O2 -Wall -Wextra -DVSS_EXPLORER_WASM -Ivss/include \
    $CORE_SRCS \
    -o "$OUT_DIR/vss_explorer.js" \
    -lm \
    -sEXPORTED_FUNCTIONS=_vss_explore_source_json \
    -sEXPORTED_RUNTIME_METHODS=ccall,cwrap \
    -sALLOW_MEMORY_GROWTH=1 \
    -sMODULARIZE=1 \
    -sEXPORT_NAME=createVssExplorer \
    -sENVIRONMENT=web \
    -sNO_EXIT_RUNTIME=1

echo "Done: generated $OUT_DIR/vss_explorer.js and $OUT_DIR/vss_explorer.wasm"
