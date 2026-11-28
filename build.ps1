<#
.SYNOPSIS
    Build script for the VSS Compiler Explorer WebAssembly module (Windows PowerShell).
.DESCRIPTION
    Compiles the ISO C99 VSS bytecode compiler, VM, and JSON explorer pipeline
    with Emscripten into explorer/vss_explorer.js and explorer/vss_explorer.wasm.
#>

$ErrorActionPreference = "Stop"

# Always run from the repository root so relative paths stay predictable
Set-Location -Path $PSScriptRoot

# Ensure Emscripten (emcc) is installed and activated in the current terminal
if (-not (Get-Command emcc -ErrorAction SilentlyContinue)) {
    Write-Error "Error: 'emcc' was not found on PATH. Activate emsdk first (e.g. '.\emsdk_env.ps1') and try again."
    exit 1
}

$OutDir = "explorer"
if (-not (Test-Path -Path $OutDir)) {
    New-Item -ItemType Directory -Path $OutDir | Out-Null
}

# We omit cli.c, main.c, and legacy interpreter.c so the browser bundle
# contains only the bytecode path and the single exported C entry point.
$CoreSrcs = @(
    "vss/src/ast.c",
    "vss/src/builtins.c",
    "vss/src/chunk.c",
    "vss/src/compiler.c",
    "vss/src/env.c",
    "vss/src/explorer.c",
    "vss/src/json.c",
    "vss/src/lexer.c",
    "vss/src/object.c",
    "vss/src/parser.c",
    "vss/src/platform.c",
    "vss/src/semantic.c",
    "vss/src/token.c",
    "vss/src/value.c",
    "vss/src/vm.c"
)

# -DVSS_EXPLORER_WASM disables desktop-only OS headers (WinSock, dlfcn, subprocess pipes).
# -sEXPORTED_FUNCTIONS exposes only _vss_explore_source_json(source, step_limit).
$Flags = @(
    "-std=c99",
    "-O2",
    "-Wall",
    "-Wextra",
    "-DVSS_EXPLORER_WASM",
    "-Ivss/include"
)

$LinkFlags = @(
    "-o", "$OutDir/vss_explorer.js",
    "-lm",
    "-sEXPORTED_FUNCTIONS=_vss_explore_source_json",
    "-sEXPORTED_RUNTIME_METHODS=ccall,cwrap",
    "-sALLOW_MEMORY_GROWTH=1",
    "-sMODULARIZE=1",
    "-sEXPORT_NAME=createVssExplorer",
    "-sENVIRONMENT=web",
    "-sNO_EXIT_RUNTIME=1"
)

Write-Host "Building VSS Compiler Explorer WebAssembly module..."
& emcc @Flags @CoreSrcs @LinkFlags
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

Write-Host "Done: generated $OutDir/vss_explorer.js and $OutDir/vss_explorer.wasm"
