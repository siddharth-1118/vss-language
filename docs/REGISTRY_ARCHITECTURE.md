# VSS Public Package Registry Architecture & Security Model

## 1. Registry Architecture
- **Index Format:** Static JSON index (`registry/index.json`) mapping `<package>` -> `{ versions: { "1.0.0": { url, sha256, dependencies } } }`.
- **Immutable Artifacts:** Each published package version produces `<name>-<version>.vss` + `<name>-<version>.manifest.json` via `vss package publish`, keyed by SHA-256 digest.
- **Resolution Flow:**
  1. `vss package resolve` reads `vss.json` (`dependencies`) and validates package names (`[a-zA-Z0-9_-]`) and semver constraints (`^`, `~`, `>=`, `<=`, `>`, `<`, `=`, `*`, or `file:`).
  2. Resolves from local `file:` paths, local `packages/`, `<exe_dir>/packages/`, or remote HTTPS registry.
  3. Writes deterministic `vss.lock` (lockfile v2) with `sha256-<hex>` integrity digests.
  4. `vss package verify` recomputes SHA-256 over `.vss_modules/*.vss` and fails non-zero on any mismatch.

## 2. Security Risks & Mitigations
| Risk | Threat | Mitigation Implemented / Required |
|---|---|---|
| **Path Traversal** | Package names like `../../etc/passwd` | `is_valid_package_name()` enforces `[a-zA-Z0-9_-]` (1–64 chars) in `resolve`, `install`, `remove`, and `publish`. |
| **Command Injection** | Shell metacharacters in `pkg_name` passed to `curl` | Blocked by `is_valid_package_name()`; future migration to native TLS HTTP client eliminates shell invocation entirely. |
| **Artifact Tampering / MITM** | Modified package in `.vss_modules/` or transit | `vss.lock` v2 stores SHA-256 digests; `vss package verify` enforces exact hash match; remote downloads use HTTPS (`curl -sSfL`). |
| **Malicious Package Code** | Arbitrary `grab` execution | Sandboxed WASM explorer mode disables FS/network/FFI/process; native mode relies on explicit `vss.lock` pinning and code review. |
