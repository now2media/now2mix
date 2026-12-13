#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PATH="/opt/local/bin:/opt/local/libexec/qt6/bin:/opt/homebrew/opt/qt@6/bin:/opt/homebrew/bin:/usr/local/opt/qt@6/bin:/usr/local/bin:$PATH"

ARCH="$(uname -m)"
if [ "$ARCH" = "arm64" ] || [ "$ARCH" = "aarch64" ]; then
    ARCH_DIR="arm"
else
    ARCH_DIR="intel"
fi
BUILD_DIR="$SCRIPT_DIR/build_macos/$ARCH_DIR"
APP_BUNDLE="$BUILD_DIR/now2mix.app"
if [ -n "${NOW2SDK_DIR:-}" ] && [ -d "$NOW2SDK_DIR" ]; then
    SDK_DIR="$NOW2SDK_DIR"
elif [ "$ARCH" = "arm64" ] || [ "$ARCH" = "aarch64" ]; then
    SDK_DIR="$SCRIPT_DIR/macos_SDKarm"
else
    SDK_DIR="$SCRIPT_DIR/macos_SDKintel"
fi
if [ ! -f "$SDK_DIR/libnow2sdk.dylib" ]; then
    echo "ERROR: Local macOS SDK not found in $SDK_DIR" >&2
    exit 1
fi
mkdir -p "$BUILD_DIR"
rm -rf "$APP_BUNDLE"

if [ -z "${QT_PREFIX:-}" ]; then
    for cand in /opt/local/libexec/qt6 /opt/homebrew/opt/qt@6 /usr/local/opt/qt@6; do
        if [ -d "$cand" ]; then
            QT_PREFIX="$cand"
            break
        fi
    done
fi

cmake -B "$BUILD_DIR" -S "$SCRIPT_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$QT_PREFIX" \
    -DNOW2SDK_DIR="$SDK_DIR"

NCPU="$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"
cmake --build "$BUILD_DIR" -j"$NCPU"

ICON_SRC="$SCRIPT_DIR/icon-mix.png"
[ ! -f "$ICON_SRC" ] && ICON_SRC="$SCRIPT_DIR/now2mix.png"
if [ -f "$ICON_SRC" ]; then
    ICONSET_DIR="$BUILD_DIR/now2mix.iconset"
    rm -rf "$ICONSET_DIR"
    mkdir -p "$ICONSET_DIR" "$APP_BUNDLE/Contents/Resources"
    for sz in 16 32 128 256 512; do
        sips -z "$sz" "$sz" "$ICON_SRC" --out "$ICONSET_DIR/icon_${sz}x${sz}.png" >/dev/null
        sz2=$((sz * 2))
        sips -z "$sz2" "$sz2" "$ICON_SRC" --out "$ICONSET_DIR/icon_${sz}x${sz}@2x.png" >/dev/null
    done
    iconutil -c icns "$ICONSET_DIR" -o "$APP_BUNDLE/Contents/Resources/now2mix.icns"
    chmod u+w "$APP_BUNDLE/Contents/Info.plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Delete :CFBundleIconFile" "$APP_BUNDLE/Contents/Info.plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Add :CFBundleIconFile string now2mix" "$APP_BUNDLE/Contents/Info.plist"
    rm -rf "$ICONSET_DIR"
fi

macdeployqt "$APP_BUNDLE" -always-overwrite -no-strip

cat << 'QTEOF' > "$APP_BUNDLE/Contents/Resources/qt.conf"
[Paths]
Plugins = PlugIns
Imports = Resources/qml
Qml2Imports = Resources/qml
QTEOF

mkdir -p "$APP_BUNDLE/Contents/Frameworks"
cp -a "$SDK_DIR"/*.dylib "$APP_BUNDLE/Contents/Frameworks/"

MAIN_BIN="$APP_BUNDLE/Contents/MacOS/now2mix"
chmod u+w "$MAIN_BIN"
for ref in $(otool -L "$MAIN_BIN" | awk '/@loader_path\//{print $1}'); do
    base="$(basename "$ref")"
    install_name_tool -change "$ref" "@rpath/$base" "$MAIN_BIN"
done

for SDK_QT_DYLIB in "$APP_BUNDLE/Contents/Frameworks"/libnow2sdk_qt.*.dylib; do
    [ -f "$SDK_QT_DYLIB" ] && [ ! -L "$SDK_QT_DYLIB" ] || continue
    chmod u+w "$SDK_QT_DYLIB"
    for fw in QtCore QtGui QtWidgets QtOpenGL QtOpenGLWidgets; do
        NEW_REF="@loader_path/${fw}.framework/Versions/A/${fw}"
        for OLD_BASE in /opt/local/libexec/qt6/lib /opt/homebrew/opt/qt@6/lib /usr/local/opt/qt@6/lib; do
            install_name_tool -change "${OLD_BASE}/${fw}.framework/Versions/A/${fw}" "$NEW_REF" "$SDK_QT_DYLIB" 2>/dev/null || true
        done
    done
done

if [ -d "$SCRIPT_DIR/templates" ]; then
    mkdir -p "$APP_BUNDLE/Contents/Resources/templates"
    cp -a "$SCRIPT_DIR/templates"/. "$APP_BUNDLE/Contents/Resources/templates/"
fi

SIGN_ID="${SIGN_IDENTITY:--}"
codesign --force --deep --sign "$SIGN_ID" "$APP_BUNDLE"
codesign --verify --deep --strict "$APP_BUNDLE"

if otool -L "$APP_BUNDLE/Contents/MacOS/now2mix" | grep -E "/opt/local|/opt/homebrew|/usr/local"; then
    echo "WARNING: External library reference still present!"
    exit 1
else
    echo "Verification PASSED: now2mix.app is 100% self-contained!"
fi

touch "$APP_BUNDLE"
echo "Done! Standalone bundle ready: $APP_BUNDLE"
