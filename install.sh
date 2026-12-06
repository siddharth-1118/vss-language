#!/usr/bin/env sh
# VSS Installer for macOS and Linux
# Supports prebuilt release binaries (no compiler needed) with local source fallback.

set -eu

INSTALL_DIR="$HOME/.vss"
BIN_DIR="$INSTALL_DIR"
PKG_DIR="$INSTALL_DIR/packages"
SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" 2>/dev/null && pwd || pwd)"
OS_NAME="$(uname -s)"

echo "[*] Installing VSS Programming Language for $OS_NAME..."

build_and_install_from_dir() {
    REPO_DIR="$1"
    echo "[*] Building VSS from $REPO_DIR/vss..."
    if command -v cc >/dev/null 2>&1; then
        (cd "$REPO_DIR/vss" && make CC=cc)
    elif command -v clang >/dev/null 2>&1; then
        (cd "$REPO_DIR/vss" && make CC=clang)
    elif command -v gcc >/dev/null 2>&1; then
        (cd "$REPO_DIR/vss" && make CC=gcc)
    else
        echo "[x] Error: No C compiler found (install Xcode Command Line Tools on macOS or gcc/clang on Linux)." >&2
        exit 1
    fi

    mkdir -p "$PKG_DIR"
    cp -f "$REPO_DIR/vss/vss" "$BIN_DIR/vss"
    chmod +x "$BIN_DIR/vss"
    cp -f "$REPO_DIR/packages/"*.vss "$PKG_DIR/"
}

install_prebuilt_release() {
    if [ "$OS_NAME" = "Darwin" ]; then
        ASSET="vss-macos.tar.gz"
    else
        ASSET="vss-linux-x64.tar.gz"
    fi
    URL="https://github.com/siddharth-1118/vss-language/releases/latest/download/$ASSET"
    TMP_DIR="$(mktemp -d)"
    trap 'rm -rf "$TMP_DIR"' EXIT
    echo "[*] Downloading prebuilt binary ($ASSET)..."
    if curl -fsSL "$URL" -o "$TMP_DIR/$ASSET"; then
        mkdir -p "$INSTALL_DIR"
        tar -xzf "$TMP_DIR/$ASSET" -C "$INSTALL_DIR"
        chmod +x "$BIN_DIR/vss"
        return 0
    fi
    return 1
}

if [ -f "$SCRIPT_DIR/vss/Makefile" ] && [ -d "$SCRIPT_DIR/packages" ]; then
    build_and_install_from_dir "$SCRIPT_DIR"
elif ! install_prebuilt_release; then
    TMP_DIR="$(mktemp -d)"
    trap 'rm -rf "$TMP_DIR"' EXIT
    echo "[*] Prebuilt release not available; building from source..."
    git clone --depth 1 https://github.com/siddharth-1118/vss-language.git "$TMP_DIR/vss-language"
    build_and_install_from_dir "$TMP_DIR/vss-language"
fi

if [ -d "/usr/local/bin" ] && [ -w "/usr/local/bin" ]; then
    ln -sf "$BIN_DIR/vss" "/usr/local/bin/vss"
fi

PATH_LINE='export PATH="$HOME/.vss:$PATH"'
for RC in "$HOME/.zshrc" "$HOME/.bashrc"; do
    if [ -f "$RC" ]; then
        if ! grep -F "$INSTALL_DIR" "$RC" >/dev/null 2>&1; then
            printf '\n# VSS Programming Language\n%s\n' "$PATH_LINE" >> "$RC"
        fi
    elif [ "$RC" = "$HOME/.zshrc" ] && [ "$OS_NAME" = "Darwin" ]; then
        printf '# VSS Programming Language\n%s\n' "$PATH_LINE" > "$RC"
    fi
done

echo "[OK] VSS installed globally to $INSTALL_DIR"
echo "     Restart your terminal (or run: export PATH=\"$HOME/.vss:\$PATH\") and test with: vss version"
