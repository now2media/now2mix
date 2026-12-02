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

REPO_URL="https://repo.msys2.org/mingw/mingw64/"
echo "Preparing MSYS2 Windows Qt6 dependencies..."

PACKAGE_NAMES=(
    "qt6-base"
    "qt6-svg"
    "double-conversion"
    "libb2"
    "zstd"
    "pcre2"
    "md4c"
    "icu"
    "openssl"
    "libjpeg-turbo"
)

PINNED_PKGS=(
    "mingw-w64-x86_64-qt6-base-6.12.0-1-any.pkg.tar.zst"
    "mingw-w64-x86_64-qt6-svg-6.12.0-1-any.pkg.tar.zst"
    "mingw-w64-x86_64-double-conversion-3.4.0-1-any.pkg.tar.zst"
    "mingw-w64-x86_64-libb2-0.98.1-3-any.pkg.tar.zst"
    "mingw-w64-x86_64-zstd-1.5.7-2-any.pkg.tar.zst"
    "mingw-w64-x86_64-pcre2-10.47-1-any.pkg.tar.zst"
    "mingw-w64-x86_64-md4c-0.6.0-1-any.pkg.tar.zst"
    "mingw-w64-x86_64-icu-78.3-4-any.pkg.tar.zst"
    "mingw-w64-x86_64-openssl-3.6.5-1-any.pkg.tar.zst"
    "mingw-w64-x86_64-libjpeg-turbo-3.2.0-1-any.pkg.tar.zst"
)

INDEX_HTML=""

for idx in "${!PACKAGE_NAMES[@]}"; do
    pkg_base="${PACKAGE_NAMES[$idx]}"
    pkg="${PINNED_PKGS[$idx]}"

    if [ ! -f "$pkg" ]; then
        echo "Fetching $pkg..."
        if ! wget -c --show-progress "${REPO_URL}${pkg}"; then
            rm -f "$pkg"
            if [ -z "$INDEX_HTML" ]; then
                INDEX_HTML="$(curl -fsSL "$REPO_URL" 2>/dev/null || wget -qO- "$REPO_URL" 2>/dev/null || true)"
            fi
            latest_pkg="$(printf '%s\n' "$INDEX_HTML" | grep -oE "mingw-w64-x86_64-${pkg_base}-[0-9][^-\"<> ]*-[0-9]+-any\.pkg\.tar\.zst" | sort -V | tail -n 1 || true)"
            if [ -n "$latest_pkg" ]; then
                pkg="$latest_pkg"
                echo "Pinned package unavailable; fetching $pkg..."
                wget -c --show-progress "${REPO_URL}${pkg}"
            else
                echo "Error: failed to fetch package for ${pkg_base}" >&2
                exit 1
            fi
        fi
    fi
    echo "Extracting $pkg..."
    tar -xf "$pkg" --strip-components=1 mingw64/
done

echo "Removing unnecessary executable files (.exe)..."
find "$DEPS_DIR" -type f -name "*.exe" -delete 2>/dev/null || true

echo "Patching CMake configuration paths..."
find lib/cmake/ -name "*.cmake" -exec sed -i "s|/mingw64|$DEPS_DIR|g" {} + 2>/dev/null || true
find lib/pkgconfig/ -name "*.pc" -exec sed -i "s|prefix=/mingw64|prefix=$DEPS_DIR|g" {} + 2>/dev/null || true

echo "Qt6 Windows dependencies successfully prepared in $DEPS_DIR"
