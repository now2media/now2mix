#!/bin/bash
TARGET_DIR="$1"
cd "$TARGET_DIR" || exit 1

# Strip system libraries that must come from host
rm -f ld-linux* libresolv.so* libnss_* libnsl.so* libanl.so* libutil.so* libBrokenLocale.so* libGL.so* libEGL.so* libGLX* libGLdispatch* libOpenGL* libGLES* libglapi* libgbm* libdrm* libnvidia* libcuda* libwayland-* libva* libvdpau* libfreetype.so* libfontconfig.so* libcairo* libgtk* libvulkan* libpango* libgdk* libglib* libgio* libgobject* libgraphene* libharfbuzz* libjson-glib* libavahi*

for file in *.so*; do
    if [ -f "$file" ] && [ ! -L "$file" ]; then
        SONAME=$(readelf -d "$file" | grep SONAME | awk '{print $5}' | tr -d '[]')
        if [ -n "$SONAME" ] && [ "$SONAME" != "$file" ]; then
            cp -f "$file" "$SONAME"
        fi

        BASENAME=$(echo "$file" | sed -E 's/(\.so).*$/\1/')
        if [ -n "$BASENAME" ] && [ "$BASENAME" != "$file" ] && [ "$BASENAME" != "$SONAME" ]; then
            cp -f "$file" "$BASENAME"
        fi
    fi
done

cat > qt.conf <<EOF
[Paths]
Prefix = .
Plugins = .
EOF

if [ -d "platforms" ]; then
    echo "Platform eklentilerinin RPATH'leri ayarlaniyor..."
    for lib in platforms/*.so* tls/*.so* imageformats/*.so* iconengines/*.so* xcbglintegrations/*.so* wayland-graphics-integration-client/*.so*; do
        [ -f "$lib" ] && [ ! -L "$lib" ] || continue
        patchelf --force-rpath --set-rpath '$ORIGIN:$ORIGIN/..' "$lib" 2>/dev/null || true
    done
fi

echo "Kütüphanelerin RPATH'leri ayarlaniyor..."
for lib in *.so*; do
    [ -f "$lib" ] && [ ! -L "$lib" ] || continue
    patchelf --force-rpath --set-rpath '$ORIGIN' "$lib" 2>/dev/null || true
done
