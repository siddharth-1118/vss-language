# VSS Tutorial: Building a Multi-File Project

## 1. Initialize a Project
```sh
mkdir hello_vss
cd hello_vss
vss init
```
This creates `vss.json` and `main.vss`.

## 2. Add a Local Module
Create `greeter.vss`:
```vss
note Greets a user by name
task hello needs name
    send "Hello, " + name + "!"
finish
```

Update `main.vss`:
```vss
grab greeter
say greeter.hello("Developer")
```

Run it:
```sh
vss run main.vss
```

## 3. Manage Dependencies
Add a `"dependencies"` block to `vss.json`:
```json
{
  "name": "hello_vss",
  "version": "0.1.0",
  "entry": "main.vss",
  "dependencies": {
    "json": "^1.0.0"
  }
}
```
Resolve, verify integrity, and build:
```sh
vss package resolve
vss package verify
vss build --release
vss run build/release/main.vssc
```

## 4. Format, Lint, Docs, and Profile
```sh
vss format main.vss
vss lint main.vss
vss docs greeter.vss
vss profile main.vss
```

## 5. Interactive REPL, Test Runner, and LSP
```sh
vss repl                     # Supports .vars, .load <file>, .clear, .help
vss test tests --filter core # Discover and run *_test.vss / test_*.vss suites
vss lsp                      # Start stdio JSON-RPC Language Server
```
