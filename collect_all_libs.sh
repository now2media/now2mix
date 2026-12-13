#!/bin/bash
if [ -d "$1" ]; then
    DEST="$1"
    shift
    TARGETS=("$@")
else
    TARGETS=("$1")
    DEST="$2"
fi

mkdir -p "$DEST"

# Blacklist of system/UI libraries we should NOT copy next to the binary
BLACKLIST='(ld-linux|libc\.so|libm\.so|libdl\.so|libpthread\.so|librt\.so|libresolv\.so|libnss_|libnsl\.so|libanl\.so|libutil\.so|libBrokenLocale\.so|libstdc\+\+\.so|libgcc_s\.so|libGL\.so|libEGL\.so|libGLX|libGLdispatch|libOpenGL|libGLES|libglapi|libgbm|libdrm\.so|libnvidia|libcuda|libwayland-|libva\.so|libva-drm|libva-x11|libvdpau|libX11|libxcb|libglib|libgio|libgobject|libgthread|libgmodule|libdbus|libasound|libpulse|libudev|libsystemd|libpam|libcap|libselinux|libfreetype\.so|libfontconfig\.so|cairo|pango|gtk|gdk|harfbuzz|vulkan|avahi|json-glib|graphene|libc\+\+)'

PROCESSED_FILE=$(mktemp)

copy_lib_recursive() {
    local lib_path="$1"
    [ -f "$lib_path" ] || return

    local real_path
    real_path=$(readlink -f "$lib_path")
    local lib_name
    lib_name=$(basename "$real_path")

    if ! grep -qxF "$lib_name" "$PROCESSED_FILE"; then
        echo "$lib_name" >> "$PROCESSED_FILE"

        local dest_abs
        dest_abs=$(readlink -f "$DEST")
        local src_dir_abs
        src_dir_abs=$(dirname "$real_path")

        if [ "$src_dir_abs" != "$dest_abs" ]; then
            echo "Copying library: $real_path -> $DEST/$lib_name"
            cp -Lf "$real_path" "$DEST/$lib_name"

            local sym_name
            sym_name=$(basename "$lib_path")
            if [ "$sym_name" != "$lib_name" ]; then
                cp -d "$lib_path" "$DEST/$sym_name" 2>/dev/null || ln -sf "$lib_name" "$DEST/$sym_name"
            fi
        fi

        ldd "$real_path" 2>/dev/null | awk '{print $3}' | grep -E '^/' | while read -r dep; do
            local dep_name
            dep_name=$(basename "$dep")

            if echo "$dep_name" | grep -qE "$BLACKLIST"; then
                continue
            fi

            copy_lib_recursive "$dep"
        done
    fi
}

for target in "${TARGETS[@]}"; do
    [ -f "$target" ] || continue
    ldd "$target" 2>/dev/null | awk '{print $3}' | grep -E '^/' | while read -r dep; do
        dep_name=$(basename "$dep")
        if echo "$dep_name" | grep -qE "$BLACKLIST"; then
            continue
        fi
        copy_lib_recursive "$dep"
    done
done

rm -f "$PROCESSED_FILE"
