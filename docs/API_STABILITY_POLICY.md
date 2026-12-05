# VSS API Stability & Compatibility Policy

## Semantic Versioning (`MAJOR.MINOR.PATCH`)
- **MAJOR:** Breaking syntax, bytecode format, or standard library signature changes.
- **MINOR:** Backward-compatible new language features, stdlib modules, or CLI flags.
- **PATCH:** Bug fixes, security patches, and performance improvements with zero breaking changes.

## Stability Tiers
1. **Stable:** Core syntax (`make`, `keep`, `task`, `when`, `during`, `repeat`, `object`, `attempt/rescue/raise`, `grab`), CLI commands (`run`, `build`, `test`, `format`, `lint`, `docs`, `package`, `doctor`, `version`), and stdlib (`json`, `math`, `string`, `filesystem`, `net`, `thread`, `ffi`, `database`, `buffer`).
2. **Experimental:** `__explorer` WASM JSON trace schema, `lsp` extended capabilities, `vss profile` output format.

## Deprecation Policy
- Stable APIs will not be removed without a deprecation warning for at least one MINOR release cycle.
- `.vssc` bytecode format changes bump `lockfileVersion` / bytecode header checks cleanly.
