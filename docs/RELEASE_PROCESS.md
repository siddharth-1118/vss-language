# VSS Release Process

1. **Pre-Release Verification:**
   - Build with `-std=c99 -O2 -Wall -Wextra -Werror` on Windows, Linux, and macOS (via `.github/workflows/vss_ci.yml`).
   - Run `c_memory_tests` (3/3), `vss test` (35/35), flagship tests (`vss_server`, `vss_flow`, `vss_build`), and third-party standalone project verification.
2. **Version Bump:**
   - Update `VERSION` in `vss/Makefile` and installer scripts (`vss_installer_3.4.0.iss`).
3. **Artifacts & Checksums:**
   - Build release binaries (`vss-windows-x64.exe`, `vss-linux-x64`, `vss-macos-arm64`) with `-DVSS_VERSION_STRING="<tag>" -DVSS_BUILD_TYPE="Release"`.
   - Generate `SHA256SUMS` for all release archives.
4. **Reports & Tagging:**
   - Synchronize `VSS_IMPLEMENTATION_REPORT.md`, `VSS_TEST_REPORT.md`, and `VSS_ROADMAP.md`.
   - Tag `v<MAJOR>.<MINOR>.<PATCH>` and publish GitHub Release.
