#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ ! -f "$SCRIPT_DIR/win_SDK/header/now2sdk.h" ]; then
    echo "Notice: win_SDK/ is empty (now2sdk.h not found). Skipping Windows cross-build."
    exit 0
fi

if ! command -v x86_64-w64-mingw32-g++ &> /dev/null; then
    echo "Notice: x86_64-w64-mingw32-g++ not found. Skipping Windows cross-build."
    exit 0
fi

# Download Qt6 Windows dependencies if not present
if [ ! -d "$SCRIPT_DIR/win_deps/mingw64/lib/cmake/Qt6" ]; then
    "$SCRIPT_DIR/download_win_qt_deps.sh"
fi

mkdir -p "$SCRIPT_DIR/build_win64"

export PKG_CONFIG="x86_64-w64-mingw32-pkg-config"
export PKG_CONFIG_PATH_CUSTOM="$SCRIPT_DIR/win_deps/mingw64/lib/pkgconfig:/usr/x86_64-w64-mingw32/lib/pkgconfig"

echo "Configuring CMake for Windows x64 Cross-Compilation..."
cmake -S "$SCRIPT_DIR" -B "$SCRIPT_DIR/build_win64" \
    -DCMAKE_TOOLCHAIN_FILE="$SCRIPT_DIR/mingw_w64_toolchain.cmake" \
    -DCMAKE_PREFIX_PATH="$SCRIPT_DIR/win_deps/mingw64;/usr/x86_64-w64-mingw32" \
    -DQT_HOST_PATH=/usr \
    -DCMAKE_AUTOMOC_EXECUTABLE=/usr/lib/qt6/moc \
    -DCMAKE_AUTOUIC_EXECUTABLE=/usr/lib/qt6/uic \
    -DCMAKE_AUTORCC_EXECUTABLE=/usr/lib/qt6/rcc \
    -DCMAKE_BUILD_TYPE=Release

echo "Building now2mix.exe..."
BUILD_JOBS=$(( $(nproc) / 2 ))
[ "$BUILD_JOBS" -lt 2 ] && BUILD_JOBS=2
nice -n 10 cmake --build "$SCRIPT_DIR/build_win64" -j"$BUILD_JOBS"

# Optional Authenticode signing
SSL_DIR="$SCRIPT_DIR/ssl"
TARGET_EXE="$SCRIPT_DIR/build_win64/now2mix/now2mix.exe"
SSL_HAS_FILES=""
if [ -d "$SSL_DIR" ]; then
    SSL_HAS_FILES="$(find "$SSL_DIR" -maxdepth 1 -type f ! -name '.*' -print -quit 2>/dev/null)"
fi

if [ -z "$SSL_HAS_FILES" ]; then
    echo "Notice: ssl/ directory is empty. Skipping SSL code signing."
else
    PFX_FILE="$SSL_DIR/now2media.pfx"
    if [ ! -f "$PFX_FILE" ]; then
        PFX_FILE="$(find "$SSL_DIR" -maxdepth 1 -type f -name '*.pfx' | head -n 1)"
    fi

    if [ -z "$PFX_PASS" ] && [ -f "$SSL_DIR/pfx_pass.txt" ]; then
        PFX_PASS="$(tr -d '\r\n' < "$SSL_DIR/pfx_pass.txt")"
    fi

    if [ -n "$PFX_FILE" ] && [ -f "$PFX_FILE" ] && [ -f "$TARGET_EXE" ]; then
        if command -v osslsigncode &> /dev/null; then
            echo "Signing now2mix.exe with $(basename "$PFX_FILE")..."
            if [ -z "$PFX_PASS" ]; then
                if [ -t 0 ]; then
                    read -s -p "Enter PFX Password: " PFX_PASS
                    echo ""
                fi
            fi

            if [ -n "$PFX_PASS" ]; then
                osslsigncode sign \
                    -pkcs12 "$PFX_FILE" \
                    -pass "$PFX_PASS" \
                    -h sha256 \
                    -ts http://timestamp.sectigo.com \
                    -in "$TARGET_EXE" \
                    -out "${TARGET_EXE}.signed"

                mv "${TARGET_EXE}.signed" "$TARGET_EXE"
                echo "now2mix.exe successfully signed!"
            else
                echo "Notice: PFX_PASS not configured. Skipping code signing."
            fi
        else
            echo "Warning: osslsigncode not found. Skipping code signing. (Install with: sudo pacman -S osslsigncode)"
        fi
    else
        echo "Notice: No .pfx certificate found in ssl/. Skipping SSL code signing."
    fi
fi

echo "Windows build complete! Binaries are in build_win64/now2mix/"
