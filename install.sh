#!/usr/bin/env sh
# VSS Installer for Linux and macOS (user-local, HTTPS + SHA256 verified)
# Default release: prerelease v3.4.0-phase17-rc2 (override with VSS_VERSION=...)

set -eu

VSS_VERSION="${VSS_VERSION:-3.4.0-phase17-rc2}"
INSTALL_DIR="${VSS_INSTALL_DIR:-$HOME/.local/share/vss}"
BIN_DIR="${VSS_BIN_DIR:-$HOME/.local/bin}"
BASE_URL="https://github.com/siddharth-1118/vss-language/releases/download/v${VSS_VERSION}"

OS_RAW="$(uname -s)"
ARCH_RAW="$(uname -m)"

case "$OS_RAW" in
    Linux)  OS_TAG="linux" ;;
    Darwin) OS_TAG="macos" ;;
    *)
        echo "[x] Unsupported OS: $OS_RAW" >&2
        exit 1
        ;;
esac

case "$ARCH_RAW" in
    x86_64|amd64)  ARCH_TAG="x64" ;;
    arm64|aarch64) ARCH_TAG="arm64" ;;
    *)
        echo "[x] Unsupported architecture: $ARCH_RAW" >&2
        exit 1
        ;;
esac

ARCHIVE="vss-${VSS_VERSION}-${OS_TAG}-${ARCH_TAG}.tar.gz"
ARCHIVE_URL="${BASE_URL}/${ARCHIVE}"
SUMS_URL="${BASE_URL}/SHA256SUMS.txt"

echo "[*] Installing VSS ${VSS_VERSION} (${OS_TAG}-${ARCH_TAG})..."
TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

if ! curl -fsSL "$ARCHIVE_URL" -o "$TMP_DIR/$ARCHIVE"; then
    echo "[x] Failed to download $ARCHIVE_URL" >&2
    exit 1
fi

if ! curl -fsSL "$SUMS_URL" -o "$TMP_DIR/SHA256SUMS.txt"; then
    echo "[x] Failed to download $SUMS_URL for checksum verification" >&2
    exit 1
fi

EXPECTED_SHA="$(grep "  ${ARCHIVE}\$" "$TMP_DIR/SHA256SUMS.txt" | awk '{print $1}' | head -n 1)"
if [ -z "$EXPECTED_SHA" ]; then
    echo "[x] Checksum entry for $ARCHIVE not found in SHA256SUMS.txt" >&2
    exit 1
fi

if command -v sha256sum >/dev/null 2>&1; then
    ACTUAL_SHA="$(sha256sum "$TMP_DIR/$ARCHIVE" | awk '{print $1}')"
elif command -v shasum >/dev/null 2>&1; then
    ACTUAL_SHA="$(shasum -a 256 "$TMP_DIR/$ARCHIVE" | awk '{print $1}')"
else
    echo "[x] Neither sha256sum nor shasum found; cannot verify download integrity." >&2
    exit 1
fi

if [ "$ACTUAL_SHA" != "$EXPECTED_SHA" ]; then
    echo "[x] SHA256 verification failed for $ARCHIVE!" >&2
    echo "    Expected: $EXPECTED_SHA" >&2
    echo "    Actual:   $ACTUAL_SHA" >&2
    exit 1
fi
echo "[+] SHA256 verified ($ACTUAL_SHA)."

mkdir -p "$INSTALL_DIR" "$BIN_DIR"
# Preserve any existing durable state databases; only update runtime/packages/binary
tar -xzf "$TMP_DIR/$ARCHIVE" -C "$INSTALL_DIR"
chmod +x "$INSTALL_DIR/vss"
ln -sf "$INSTALL_DIR/vss" "$BIN_DIR/vss"

PATH_LINE='export PATH="$HOME/.local/bin:$PATH"'
for RC in "$HOME/.zshrc" "$HOME/.bashrc" "$HOME/.profile"; do
    if [ -f "$RC" ] && ! grep -F "$BIN_DIR" "$RC" >/dev/null 2>&1; then
        printf '\n# VSS Programming Language\n%s\n' "$PATH_LINE" >> "$RC"
    fi
done

echo "[OK] VSS ${VSS_VERSION} installed to $INSTALL_DIR"
echo "     Symlinked at $BIN_DIR/vss"
echo "     Run: export PATH=\"$BIN_DIR:\$PATH\" && vss version && vss doctor"
