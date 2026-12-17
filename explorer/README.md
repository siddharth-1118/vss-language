# VSS Compiler Explorer

An interactive browser playground for the **VSS (Very Simple Syntax) Programming Language**.

The explorer compiles and executes VSS source code directly inside the browser using WebAssembly. It visualizes the program as it progresses through the **nine compilation stages**, with **cross-stage linked highlighting** across tokens, AST nodes, bytecode instructions, chunk layout, and virtual machine execution steps.

---

## The Nine Compilation Stages

The compiler processes VSS programs through nine sequential stages:

1. **Source Reading**: Reads the in-memory source string, calculates total character length, and indexes line boundaries with byte offsets.
2. **Lexical Analysis (`lexer.c`)**: Tokenizes the input stream into tokens. Every token is assigned a stable, sequential ID (`0, 1, 2, ...`) before parsing so lookaheads never alter IDs.
3. **Parsing (`parser.c`)**: Builds the Abstract Syntax Tree (AST). Each statement and expression gets a unique node `id` and retains `token_id`, `token_start_id`, and `token_end_id`.
4. **Symbol Collection (`semantic.c`, pass 1)**: Collects blueprints, interfaces, objects, and shapes into symbol tables.
5. **Inheritance and Interface Checks (`semantic.c`, pass 2)**: Verifies inheritance chains (cycles, missing parents) and ensures objects implement all required interface tasks with matching arity.
6. **Type Checking (`semantic.c`, pass 3)**: Validates declared vs. inferred types for constants (`keep`), variables (`make`), assignments, task parameters, return statements, and `say` expressions.
7. **Bytecode Generation (`compiler.c`)**: Compiles the validated AST into bytecode instructions. Each instruction records its origin `ast_id`, `token_id`, and source line.
8. **Constant Pool and Chunk Layout (`chunk.c`)**: Lays out chunk byte sequences, constant pools, sizes, and parallel provenance arrays (`ast_ids`, `token_ids`).
9. **VM Execution (`vm.c`)**: Executes the bytecode with an instruction step cap (default `100,000` steps). Output from `say` statements is captured in memory rather than written to stdout. A step trace and list of `say_events` record the runtime path.

If an error occurs in any stage (syntax, semantic type mismatch, or VM step limit exceeded), execution stops immediately at that first error. Earlier completed stages are preserved, failing and subsequent stages are set to `null`, and a detailed `error` object is returned.

---

## Stage JSON Structure

The WebAssembly module exports a single C function:
```c
const char *vss_explore_source_json(const char *source, int step_limit);
```

It returns a JSON object with this exact shape:

```json
{
  "Source Reading": {
    "source": "make x becomes 10\nsay x + 5\n",
    "length": 28,
    "lines": [
      { "line": 1, "start_offset": 0, "length": 17, "text": "make x becomes 10" },
      { "line": 2, "start_offset": 18, "length": 9, "text": "say x + 5" }
    ],
    "line_count": 2
  },
  "Lexical Analysis (lexer.c)": {
    "token_count": 11,
    "tokens": [
      { "id": 0, "type": "VSS_TOKEN_MAKE", "lexeme": "make", "line": 1, "column": 1, "offset": 0, "length": 4 }
    ]
  },
  "Parsing (parser.c)": {
    "statement_count": 2,
    "statements": [
      { "id": 1, "kind": "Make", "token_id": 0, "token_start_id": 0, "token_end_id": 3, "line": 1, "column": 1, "name": "x", "initializer": { ... } }
    ]
  },
  "Symbol Collection (semantic.c, pass 1)": {
    "symbols": [
      { "kind": "object", "name": "Greeter", "detail": "1 method(s)", "ast_id": 4, "token_id": 12, "line": 5, "column": 1 }
    ]
  },
  "Inheritance and Interface Checks (semantic.c, pass 2)": {
    "checks": [
      { "kind": "interface_task", "class": "Greeter", "target": "Speaker.speak", "passed": true, "detail": "implemented with matching arity", "ast_id": 4, "token_id": 12 }
    ]
  },
  "Type Checking (semantic.c, pass 3)": {
    "checks": [
      { "kind": "make", "name": "x", "declared_type": "inferred", "inferred_type": "number", "compatible": true, "ast_id": 1, "token_id": 0, "line": 1, "column": 1 }
    ]
  },
  "Bytecode Generation (compiler.c)": {
    "function_count": 1,
    "functions": [
      {
        "func_id": 0,
        "name": "__main__",
        "param_count": 0,
        "instructions": [
          { "offset": 0, "opcode": "OP_CONSTANT", "operand": "const[0] (10)", "line": 1, "ast_id": 0, "token_id": 3 }
        ]
      }
    ]
  },
  "Constant Pool and Chunk Layout (chunk.c)": {
    "chunk_count": 1,
    "chunks": [
      {
        "func_id": 0,
        "name": "__main__",
        "constants": [
          { "index": 0, "type": "number", "value": "10" }
        ],
        "layout": [
          { "offset": 0, "size": 2, "opcode": "OP_CONSTANT", "operand": "const[0] (10)", "line": 1, "ast_id": 0, "token_id": 3 }
        ]
      }
    ]
  },
  "VM Execution (vm.c)": {
    "output": "15\n",
    "steps_executed": 8,
    "step_limit": 100000,
    "completed": true,
    "say_events": [
      { "text": "15", "line": 2, "offset": 10, "ast_id": 5, "token_id": 5 }
    ],
    "trace": [
      { "step": 1, "func": "__main__", "offset": 0, "opcode": "OP_CONSTANT", "line": 1, "ast_id": 0, "token_id": 3 }
    ]
  },
  "error": null
}
```

---

## How to Install Emscripten (`emsdk`)

### On Windows (PowerShell)
```powershell
# 1. Clone the official Emscripten SDK repository
git clone https://github.com/emscripten-core/emsdk.git C:\emsdk
cd C:\emsdk

# 2. Download and install the latest toolchain
.\emsdk.bat install latest

# 3. Activate the toolchain
.\emsdk.bat activate latest

# 4. Set the environment variables in your current terminal
.\emsdk_env.ps1

# 5. Verify the compiler is available
emcc --version
```

### On Linux / macOS / WSL (Bash)
```bash
git clone https://github.com/emscripten-core/emsdk.git ~/emsdk
cd ~/emsdk
./emsdk install latest
./emsdk activate latest
source ./emsdk_env.sh
emcc --version
```

---

## How to Build the WebAssembly Module

From the repository root:

- **Windows (PowerShell):**
  ```powershell
  .\build.ps1
  ```
- **Linux / macOS (Bash):**
  ```bash
  chmod +x build.sh
  ./build.sh
  ```
- **Using Makefile:**
  ```bash
  cd vss
  make wasm
  ```

This generates:
- `explorer/vss_explorer.js`: The Emscripten JavaScript runtime glue.
- `explorer/vss_explorer.wasm`: The compiled WebAssembly binary containing the VSS compiler and VM.

---

## How to Run the Explorer Locally

Because browsers do not allow WebAssembly or `fetch()` over `file://` URLs due to CORS restrictions, serve the `explorer/` directory with any static web server:

```bash
# Option 1: Python built-in HTTP server
cd explorer
python -m http.server 8080

# Option 2: Node.js http-server or npx serve
npx serve explorer
```

Then open your browser to:
[http://localhost:8080](http://localhost:8080)

---

## Linked Highlighting Usage

1. Paste or type VSS code in the left editor panel (or pick an example from the dropdown).
2. Switch tabs on the right to inspect any of the nine compilation stages.
3. Hover or click on any token chip, AST node, symbol row, or bytecode instruction.
4. Matching elements in every other stage panel will automatically light up with a yellow highlight (`.vss-hl`), showing exactly how that source token/node moves through all nine stages!
