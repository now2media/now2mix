#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Remove dangling win_deps symlink if present on fresh checkout
if [ -L "$SCRIPT_DIR/win_deps" ] && [ ! -e "$SCRIPT_DIR/win_deps" ]; then
    rm -f "$SCRIPT_DIR/win_deps"
fi

DEPS_DIR="$SCRIPT_DIR/win_deps/mingw64"
mkdir -p "$DEPS_DIR"
cd "$DEPS_DIR"

REPO_URL="https://repo.msys2.org/mingw/ucrt64/"
echo "Resolving latest MSYS2 Windows Qt6 package versions..."
INDEX_HTML="$(curl -fsSL "$REPO_URL" 2>/dev/null || wget -qO- "$REPO_URL" 2>/dev/null || true)"

PACKAGE_NAMES=(
    "qt6-base"
    "qt6-svg"
    "double-conversion"
    "libb2"
    "zstd"
    "zlib"
    "pcre2"
    "md4c"
    "icu"
    "openssl"
    "libjpeg-turbo"
)

FALLBACK_PKGS=(
    "mingw-w64-ucrt-x86_64-qt6-base-6.12.1-1-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-qt6-svg-6.12.1-1-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-double-conversion-3.4.0-1-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-libb2-0.98.1-3-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-zstd-1.6.0-1-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-zlib-1.4-2-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-pcre2-10.49-2-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-md4c-0.6.0-1-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-icu-78.3-4-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-openssl-4.1.1-1-any.pkg.tar.zst"
    "mingw-w64-ucrt-x86_64-libjpeg-turbo-3.2.1-1-any.pkg.tar.zst"
)

for idx in "${!PACKAGE_NAMES[@]}"; do
    pkg_base="${PACKAGE_NAMES[$idx]}"
    pkg=""
    if [ -n "$INDEX_HTML" ]; then
        pkg="$(printf '%s\n' "$INDEX_HTML" | grep -oE "mingw-w64-ucrt-x86_64-${pkg_base}-[0-9][^-\"<> ]*-[0-9]+-any\.pkg\.tar\.zst" | sort -V | tail -n 1 || true)"
    fi
    if [ -z "$pkg" ]; then
        pkg="${FALLBACK_PKGS[$idx]}"
    fi

    if [ ! -f "$pkg" ]; then
        echo "Fetching $pkg..."
        wget -c --show-progress "${REPO_URL}${pkg}"
    fi
    echo "Extracting $pkg..."
    tar -xf "$pkg" --strip-components=1 ucrt64/
done

echo "Removing unnecessary executable files (.exe)..."
find "$DEPS_DIR" -type f -name "*.exe" -delete 2>/dev/null || true

echo "Patching CMake configuration paths..."
find lib/cmake/ -name "*.cmake" -exec sed -i "s|/ucrt64|$DEPS_DIR|g" {} + 2>/dev/null || true
find lib/pkgconfig/ -name "*.pc" -exec sed -i "s|prefix=/ucrt64|prefix=$DEPS_DIR|g" {} + 2>/dev/null || true

echo "Qt6 Windows dependencies successfully prepared in $DEPS_DIR"
