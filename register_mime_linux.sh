#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo "Registering Now2Mix MIME types and icons for Linux..."

# Install XML MIME type definition
MIME_PACKAGES_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/mime/packages"
mkdir -p "$MIME_PACKAGES_DIR"
cp "$SCRIPT_DIR/now2mix.xml" "$MIME_PACKAGES_DIR/"

# Update MIME database
update-mime-database "${XDG_DATA_HOME:-$HOME/.local/share}/mime" 2>/dev/null || true

# Install MIME icons into hicolor and Breeze themes
THEMES=("hicolor" "breeze" "breeze-dark")
SIZES=("16x16" "22x22" "32x32" "48x48" "64x64" "128x128" "256x256")

for theme in "${THEMES[@]}"; do
    THEME_BASE="${XDG_DATA_HOME:-$HOME/.local/share}/icons/$theme"

    mkdir -p "$THEME_BASE/scalable/mimetypes"
    if [ -f "$SCRIPT_DIR/mimetypes/application-x-now2mix-project.svg" ]; then
        cp "$SCRIPT_DIR/mimetypes/application-x-now2mix-project.svg" "$THEME_BASE/scalable/mimetypes/"
    fi

    for size in "${SIZES[@]}"; do
        mkdir -p "$THEME_BASE/$size/mimetypes"
        if [ -f "$SCRIPT_DIR/mimetypes/application-x-now2mix-project.png" ]; then
            cp "$SCRIPT_DIR/mimetypes/application-x-now2mix-project.png" "$THEME_BASE/$size/mimetypes/"
        fi
    done

    if [ "$theme" != "hicolor" ]; then
        for bsize in 16 22 32 48 64 128 256; do
            mkdir -p "$THEME_BASE/mimetypes/$bsize"
            cp "$SCRIPT_DIR/mimetypes/application-x-now2mix-project.png" "$THEME_BASE/mimetypes/$bsize/" 2>/dev/null || true
        done
        mkdir -p "$THEME_BASE/mimetypes/scalable"
        cp "$SCRIPT_DIR/mimetypes/application-x-now2mix-project.svg" "$THEME_BASE/mimetypes/scalable/" 2>/dev/null || true
    fi

    gtk-update-icon-cache -f -t "$THEME_BASE" 2>/dev/null || true
done

# Update KDE Sycoca cache
kbuildsycoca6 --noincremental 2>/dev/null || kbuildsycoca5 --noincremental 2>/dev/null || true

# Set default application if desktop file is installed
if [ -f "${XDG_DATA_HOME:-$HOME/.local/share}/applications/now2mix.desktop" ]; then
    xdg-mime default now2mix.desktop application/x-now2mix-project 2>/dev/null || true
fi

echo "MIME registration completed successfully."
