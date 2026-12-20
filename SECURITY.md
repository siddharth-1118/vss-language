# Security Policy

## Supported Versions
VSS is currently an **experimental** release (`3.4.0-phase17`). Security fixes are applied to the active development branch.

## Reporting a Vulnerability
Please **do not** open a public GitHub issue for suspected security vulnerabilities (such as memory safety bugs in `vss/src/`, SQLite injection, `SecretBuffer` leaks, or PQC implementation issues).

Instead, report vulnerabilities privately to the maintainer (Vooka Sai Siddharth) via GitHub Security Advisories (`github.com/siddharth-1118/vss-language/security/advisories`).

Please include:
- A minimal `.vss` reproduction or C stack trace
- VSS version (`vss version`) and OS/architecture
- Impact assessment
