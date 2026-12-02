#!/bin/bash
set -e

BUILD_DIR="$1"
SDK_DIR="$2"
SOURCE_DIR="$3"
BIN_FILE="$4"
LAUNCHER_FILE="$5"
DEST_DIR="$BUILD_DIR/now2mix"

echo "Creating clean Linux standalone bundle in $DEST_DIR..."
mkdir -p "$DEST_DIR"

# Remove stale .so files
rm -f "$DEST_DIR"/*.so "$DEST_DIR"/*.so.*

# Main binary and launcher
if [ -f "$BIN_FILE" ]; then
    cp -Lf "$BIN_FILE" "$DEST_DIR/now2mix.bin"
fi
if [ -f "$LAUNCHER_FILE" ]; then
    cp -Lf "$LAUNCHER_FILE" "$DEST_DIR/now2mix"
    chmod +x "$DEST_DIR/now2mix"
fi

# Icons and assets
cp -Lf "$SOURCE_DIR/icon-mix.png" "$DEST_DIR/icon-mix.png" 2>/dev/null || true
cp -Lf "$SOURCE_DIR/icon-mix.png" "$DEST_DIR/now2mix.png" 2>/dev/null || true
cp -Lf "$SOURCE_DIR/logo-mix.png" "$DEST_DIR/logo-mix.png" 2>/dev/null || true
cp -Lf "$SOURCE_DIR/2mix.png" "$DEST_DIR/2mix.png" 2>/dev/null || true
cp -Lf "$SOURCE_DIR/now2mix.xml" "$DEST_DIR/now2mix.xml" 2>/dev/null || true
if [ -f "$SOURCE_DIR/LICENSE" ]; then
    cp -Lf "$SOURCE_DIR/LICENSE" "$DEST_DIR/LICENSE"
fi
if [ -d "$SOURCE_DIR/templates" ]; then
    mkdir -p "$DEST_DIR/templates"
    cp -rLf "$SOURCE_DIR/templates"/* "$DEST_DIR/templates/" 2>/dev/null || true
fi
if [ -f "$BUILD_DIR/now2mix.desktop" ]; then
    cp -Lf "$BUILD_DIR/now2mix.desktop" "$DEST_DIR/now2mix.desktop"
fi

# SDK libraries (GTK plugin & stale SDK Qt libs unused; matching Qt6 is collected below)
cp -Lf "$SDK_DIR"/*.so* "$DEST_DIR/" 2>/dev/null || true
rm -f "$DEST_DIR"/libnow2sdk_gtk.so* "$DEST_DIR"/libQt6*.so* 2>/dev/null || true

# Qt plugins
QT_PLUGINS_DIR="$(qtpaths6 --query QT_INSTALL_PLUGINS 2>/dev/null || qmake6 -query QT_INSTALL_PLUGINS 2>/dev/null || true)"
if [ -z "$QT_PLUGINS_DIR" ] || [ ! -d "$QT_PLUGINS_DIR" ]; then
    if [ -d /usr/lib/qt6/plugins ]; then
        QT_PLUGINS_DIR="/usr/lib/qt6/plugins"
    elif [ -d /usr/lib/x86_64-linux-gnu/qt6/plugins ]; then
        QT_PLUGINS_DIR="/usr/lib/x86_64-linux-gnu/qt6/plugins"
    fi
fi

mkdir -p "$DEST_DIR/platforms" "$DEST_DIR/tls" "$DEST_DIR/imageformats" "$DEST_DIR/iconengines" "$DEST_DIR/xcbglintegrations" "$DEST_DIR/wayland-graphics-integration-client"
if [ -n "$QT_PLUGINS_DIR" ] && [ -d "$QT_PLUGINS_DIR" ]; then
    cp -rLf "$QT_PLUGINS_DIR"/platforms/* "$DEST_DIR/platforms/" 2>/dev/null || true
    cp -rLf "$QT_PLUGINS_DIR"/tls/* "$DEST_DIR/tls/" 2>/dev/null || true
    cp -rLf "$QT_PLUGINS_DIR"/imageformats/* "$DEST_DIR/imageformats/" 2>/dev/null || true
    cp -rLf "$QT_PLUGINS_DIR"/iconengines/* "$DEST_DIR/iconengines/" 2>/dev/null || true
    cp -rLf "$QT_PLUGINS_DIR"/xcbglintegrations/* "$DEST_DIR/xcbglintegrations/" 2>/dev/null || true
    cp -rLf "$QT_PLUGINS_DIR"/wayland-graphics-integration-client/* "$DEST_DIR/wayland-graphics-integration-client/" 2>/dev/null || true
fi

# dlopen dependency of libqxcb
cp -Lf /usr/lib/libxcb-cursor.so* "$DEST_DIR/" 2>/dev/null || true
cp -Lf /usr/lib/x86_64-linux-gnu/libxcb-cursor.so* "$DEST_DIR/" 2>/dev/null || true

# Collect .so dependencies
ROOT_ELF_FILES=("$DEST_DIR/now2mix.bin")
for f in "$DEST_DIR"/libnow2sdk*.so* \
         "$DEST_DIR"/platforms/*.so \
         "$DEST_DIR"/tls/*.so \
         "$DEST_DIR"/imageformats/*.so \
         "$DEST_DIR"/iconengines/*.so \
         "$DEST_DIR"/xcbglintegrations/*.so \
         "$DEST_DIR"/wayland-graphics-integration-client/*.so; do
    [ -f "$f" ] && ROOT_ELF_FILES+=("$f")
done

"$SOURCE_DIR/collect_all_libs.sh" "$DEST_DIR" "${ROOT_ELF_FILES[@]}"

# RPATH fixups and system library cleanup
"$SOURCE_DIR/deploy_libs.sh" "$DEST_DIR"

echo "Linux standalone bundle ready at: $DEST_DIR"
