# VSS Package Ecosystem Specification & Management Plan
**Project:** Very Simple Syntax (VSS) Programming Language  
**Target Architecture:** VSS Package Manager & Registry System  
**Author / Maintainer:** Vooka Sai Siddharth  
**Document Version:** 1.0.0 (Milestone 1 Ecosystem Design)  
**Date:** 2026-11-08  

---

## 1. Vision & Architecture

To reach developer capability parity with Python's PyPI/pip and Rust's Cargo, VSS requires a modern, secure, deterministic package ecosystem.

The current VSS package manager (`vss package install <name>`) downloads single unversioned `.vss` files over HTTP from a GitHub repository. While simple, this does not scale to multi-package projects with nested dependencies, native binaries, version constraints, or cryptographic integrity requirements.

### Core Ecosystem Components:
```
┌────────────────────────────────────────────────────────────────────────┐
│                        VSS PACKAGE ECOSYSTEM                           │
├──────────────────────┬───────────────────────┬─────────────────────────┤
│    Package Format    │   Dependency Engine   │    Registry & Security  │
│  - vss.json Manifest │  - PubGrub Resolver   │  - Central Registry API │
│  - vss.lock Tree     │  - SemVer Solver      │  - SHA-256 Hashes       │
│  - .vsspkg Archive   │  - Transitive Tree    │  - Ed25519 Signatures   │
└──────────────────────┴───────────────────────┴─────────────────────────┘
```

---

## 2. Package Manifest Specification: `vss.json`

Every VSS package or application contains a root `vss.json` file defining its metadata, dependencies, scripts, and target configuration.

### Example `vss.json`
```json
{
  "name": "my-web-service",
  "version": "1.0.0",
  "description": "High-performance web API built with VSS",
  "author": "Vooka Sai Siddharth <siddharth.1118@gmail.com>",
  "license": "Apache-2.0",
  "repository": "https://github.com/my-org/my-web-service",
  "entry": "server.vss",
  "vss_version": ">=3.4.0",
  "dependencies": {
    "web": "^2.1.0",
    "json": "^1.5.0",
    "database": "^1.2.0"
  },
  "dev_dependencies": {
    "testkit": "^1.0.0"
  },
  "native_dependencies": {
    "sqlite3": {
      "windows_x64": "bin/win64/sqlite3.dll",
      "linux_x64": "bin/linux64/libsqlite3.so",
      "macos_arm64": "bin/darwin_arm64/libsqlite3.dylib"
    }
  },
  "scripts": {
    "start": "vss run server.vss",
    "test": "vss run tests/test_runner.vss",
    "build": "vss build server.vss"
  }
}
```

---

## 3. Deterministic Lockfile Specification: `vss.lock`

The lockfile records the exact version, source URL, and SHA-256 cryptographic hash of every direct and transitive dependency to guarantee reproducible builds across all developer machines and CI/CD pipelines.

### Example `vss.lock`
```json
{
  "lockfile_version": 1,
  "vss_version": "3.4.0",
  "packages": {
    "web": {
      "version": "2.1.0",
      "resolved": "https://pkg.vss-lang.org/packages/web-2.1.0.vsspkg",
      "integrity": "sha256-a94f8fe5ccb19ba61c4c0873d391e987982fbbd3d0f7a755d91dfc5b8b92813c",
      "dependencies": {
        "filesystem": "1.1.0",
        "string": "1.3.0"
      }
    },
    "filesystem": {
      "version": "1.1.0",
      "resolved": "https://pkg.vss-lang.org/packages/filesystem-1.1.0.vsspkg",
      "integrity": "sha256-78b191c9bc451bda8287ff27d2c129e9cb4529b28b749321ef0fa3b96317d7b2",
      "dependencies": {}
    },
    "string": {
      "version": "1.3.0",
      "resolved": "https://pkg.vss-lang.org/packages/string-1.3.0.vsspkg",
      "integrity": "sha256-01828f731a54b9d09e821b0287319eac892718290bc98371982c7a9182371928",
      "dependencies": {}
    }
  }
}
```

---

## 4. Dependency Resolution: The PubGrub Algorithm

VSS adopts the **PubGrub** algorithm (used by Dart/Flutter and Rust's cargo/uv) for dependency resolution:
- **Constraint Solving:** Solves complex semver ranges (`^1.2.0`, `>=2.0.0, <3.0.0`).
- **Conflict Resolution:** Produces human-readable error messages explaining the exact chain of dependencies causing a conflict.
- **Cycle Detection:** Automatically detects circular dependency loops between packages.

---

## 5. Local Package Isolation (`.vss_modules/`)

To eliminate the "global environment pollution" common in older Python setups, VSS implements local project isolation:
1. When `vss package install` runs, dependencies are installed into a local `.vss_modules/` folder in the project root.
2. The VSS runtime prioritizes module lookup:
   - `./.vss_modules/<name>/`
   - `./packages/<name>.vss`
   - Global cache `~/.vss/cache/<name>/<version>/`
3. This provides isolated virtual environments out of the box without requiring separate tools like Python's `venv` or `virtualenv`.

---

## 6. CLI Command Workflow

| Command | Action |
| :--- | :--- |
| `vss package init` | Create an interactive starter `vss.json` in the current directory |
| `vss package add <name> [@version]` | Add dependency to `vss.json`, resolve tree, and update `vss.lock` |
| `vss package remove <name>` | Remove package from `vss.json` and purge unused transitive packages |
| `vss package install` | Install all dependencies listed in `vss.lock` reproducibly |
| `vss package update [name]` | Update dependency versions within `vss.json` semver constraints |
| `vss package publish` | Package, sign, and upload a `.vsspkg` tarball to the registry |
| `vss package audit` | Scan installed packages against known security vulnerability CVE databases |

---

## 7. Package Security & Integrity
- **Checksum Verification:** Every downloaded archive is verified against its SHA-256 integrity hash before extraction.
- **Ed25519 Digital Signatures:** Package maintainers sign releases with private keys; the package manager verifies signatures against verified public keys in the registry.
- **Malicious Script Prevention:** Package installation contains no arbitrary pre/post-install shell execution scripts. Native compilation steps must be explicitly declared and sandboxed.
