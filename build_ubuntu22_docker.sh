#!/bin/bash
set -euo pipefail

APP_NAME="now2mix"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
UBUNTU_IMAGE="${UBUNTU_IMAGE:-ubuntu:22.04}"
IMAGE_TAG="now2apps-${UBUNTU_IMAGE//[:\/]/_}:latest"
DOCKER_CMD="${DOCKER_CMD:-docker}"

echo "Ensuring shared Docker build environment ($IMAGE_TAG from $UBUNTU_IMAGE)..."
TMP_CTX="$(mktemp -d)"
trap 'rm -rf "$TMP_CTX"' EXIT

cat << EOF > "$TMP_CTX/Dockerfile"
FROM ${UBUNTU_IMAGE}
ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates cmake ninja-build g++ pkg-config python3 \
    qt6-base-dev qt6-base-dev-tools libqt6svg6-dev libqt6opengl6-dev \
    qt6-multimedia-dev qt6-wayland qt6-l10n-tools \
    libssl-dev libavcodec-dev libavformat-dev libavutil-dev \
    libswscale-dev libswresample-dev \
    libxcb-cursor0 libxcb-cursor-dev libgl1-mesa-dev \
    libgl-dev libglx-dev libopengl-dev libxkbcommon-dev libvulkan-dev \
    libva-dev libvdpau-dev libasound2-dev libpulse-dev \
    libjack-jackd2-dev libcairo2-dev libavahi-client-dev libsdl2-dev \
    patchelf curl tar unzip zstd file binutils && \
    rm -rf /var/lib/apt/lists/*

RUN apt-get update && apt-get install -y --no-install-recommends libarchive-dev && \
    rm -rf /var/lib/apt/lists/*
EOF
"$DOCKER_CMD" build -t "$IMAGE_TAG" "$TMP_CTX"
rm -rf "$TMP_CTX"
trap - EXIT

mkdir -p "$SCRIPT_DIR/build/$APP_NAME"
"$DOCKER_CMD" run --rm \
    -v "$SCRIPT_DIR:/work" \
    -e "APP_NAME=$APP_NAME" \
    -e "HOST_UID=${SUDO_UID:-$(id -u)}" \
    -e "HOST_GID=${SUDO_GID:-$(id -g)}" \
    "$IMAGE_TAG" \
    bash -c '
set -euo pipefail
WS="/tmp/${APP_NAME}-work"
rm -rf "$WS"
mkdir -p "$WS"
tar -C /work \
    --exclude="./build*" \
    --exclude="./dist" \
    --exclude="./win_deps" \
    --exclude="./win_SDK" \
    --exclude="./macos_SDK*" \
    --exclude="./.git" \
    -cf - . | tar -C "$WS" -xf -

cd "$WS"
chmod +x deploy_linux_libs.sh collect_all_libs.sh deploy_libs.sh 2>/dev/null || true
cmake -B "$WS/build" -S "$WS" -G Ninja -DCMAKE_BUILD_TYPE=Release -DAUTO_BUILD_WIN64=OFF
cmake --build "$WS/build" -j"$(nproc)"

OUT_DIR="/work/build/${APP_NAME}"
rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR"
cp -a "$WS/build/${APP_NAME}/." "$OUT_DIR/"

if ls "$OUT_DIR"/ld-linux* "$OUT_DIR"/libresolv.so* "$OUT_DIR"/libGLdispatch* "$OUT_DIR"/libGLX* "$OUT_DIR"/libOpenGL* "$OUT_DIR"/libgbm* "$OUT_DIR"/libwayland-* >/dev/null 2>&1; then
    echo "ERROR: host GLIBC/GL/Wayland library leaked into bundle" >&2
    exit 1
fi

test -f "$OUT_DIR/platforms/libqxcb.so"
readelf -d "$OUT_DIR/${APP_NAME}.bin" | grep -q "libQt6OpenGL"

for target in "$OUT_DIR/${APP_NAME}.bin" "$OUT_DIR/libnow2sdk.so" "$OUT_DIR/libnow2sdk_qt.so" "$OUT_DIR/platforms/libqxcb.so"; do
    [ -f "$target" ] || continue
    MISSING="$(LD_LIBRARY_PATH="$OUT_DIR" ldd "$target" | grep "not found" || true)"
    if [ -n "$MISSING" ]; then
        echo "ERROR: Missing shared libraries for $target:" >&2
        echo "$MISSING" >&2
        exit 1
    fi
done

max_g="$(objdump -T "$OUT_DIR/${APP_NAME}.bin" 2>/dev/null | grep -oE "GLIBC_[0-9.]+" | sort -V | tail -n 1 || true)"
echo "Max GLIBC on ${APP_NAME}.bin: ${max_g}"
chown -R "${HOST_UID}:${HOST_GID}" "$OUT_DIR"
echo "Ubuntu 22.04 bundle ready at: build/${APP_NAME}"
'
