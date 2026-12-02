#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEST_DIR="$1"
SDK_DIR="$2"
DEPS_DIR="$3"
EXE_FILE="$4"
ICON_FILE="$5"

mkdir -p "$DEST_DIR"

# Clean stale DLLs
rm -f "$DEST_DIR"/*.dll

# Main binary & assets
if [ -n "$EXE_FILE" ] && [ -f "$EXE_FILE" ]; then
    cp -f "$EXE_FILE" "$DEST_DIR/"
fi
if [ -n "$ICON_FILE" ] && [ -f "$ICON_FILE" ]; then
    cp -f "$ICON_FILE" "$DEST_DIR/"
    SRC_ROOT="$(dirname "$ICON_FILE")"
    if [ -d "$SRC_ROOT/templates" ]; then
        mkdir -p "$DEST_DIR/templates"
        cp -rf "$SRC_ROOT/templates"/* "$DEST_DIR/templates/" 2>/dev/null || true
    fi
fi
if [ -f "$SCRIPT_DIR/LICENSE" ]; then
    cp -f "$SCRIPT_DIR/LICENSE" "$DEST_DIR/LICENSE"
fi

# SDK DLLs
cp -f "$SDK_DIR"/*.dll "$DEST_DIR/" 2>/dev/null || true
rm -f "$DEST_DIR"/Now2Media.SDK.dll \
      "$DEST_DIR"/now2sdk.net.dll \
      "$DEST_DIR"/now2media.sdk.dll \
      "$DEST_DIR"/libnow2sdk.dll \
      "$DEST_DIR"/now2sdk_gtk.dll \
      "$DEST_DIR"/libnow2sdk_gtk.dll 2>/dev/null || true

# Qt plugins
for plugin_dir in platforms styles tls imageformats iconengines; do
    rm -rf "${DEST_DIR:?}/$plugin_dir"
    mkdir -p "$DEST_DIR/$plugin_dir"
    if [ -d "$DEPS_DIR/share/qt6/plugins/$plugin_dir" ]; then
        find "$DEPS_DIR/share/qt6/plugins/$plugin_dir" -maxdepth 1 -type f -name "*.dll" -exec cp -f {} "$DEST_DIR/$plugin_dir/" \;
    fi
done

# Collect runtime DLLs
ROOT_PE_FILES=()
[ -f "$DEST_DIR/now2mix.exe" ] && ROOT_PE_FILES+=("$DEST_DIR/now2mix.exe")
for f in "$DEST_DIR"/*.dll "$DEST_DIR"/*/*.dll; do
    [ -f "$f" ] && ROOT_PE_FILES+=("$f")
done

if [ ${#ROOT_PE_FILES[@]} -gt 0 ]; then
    python3 "$SCRIPT_DIR/collect_win_libs.py" \
        --search-dir "$SDK_DIR" \
        --search-dir "$DEPS_DIR/bin" \
        --search-dir "/usr/x86_64-w64-mingw32/bin" \
        --dest "$DEST_DIR" \
        "${ROOT_PE_FILES[@]}"
fi

# Remove stray tools
for f in "$DEST_DIR"/*.exe; do
    [ -f "$f" ] || continue
    fname="$(basename "$f")"
    if [ "$fname" != "now2mix.exe" ]; then
        rm -f "$f"
    fi
done

rm -rf "$DEST_DIR/header" "$DEST_DIR"/*.a "$DEST_DIR"/*.lib "$DEST_DIR"/*.def "$DEST_DIR"/*.bat "$DEST_DIR"/c_rehash "$DEST_DIR"/*-config 2>/dev/null || true
