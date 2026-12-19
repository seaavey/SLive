#!/usr/bin/env bash
# Build an AppImage for Seaavey LIVE.
#
# Usage: packaging/build-appimage.sh [OUTPUT_DIR]
#
# Requirements:
#   - meson, ninja, pkg-config and the build dependencies listed in README.md
#   - appimagetool on PATH, or APPIMAGETOOL=/path/to/appimagetool
#
# The AppImage bundles only the application binary, desktop entry and icon.
# GTK4, GStreamer and PulseAudio are taken from the host system on purpose:
# bundling them would drag in driver stacks (VA-API, Mesa, PipeWire) and bloat
# the image far beyond what a streaming client should be.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${1:-$ROOT/dist}"
BUILD_DIR="$ROOT/_build-release"
APPDIR="$OUT_DIR/SeaaveyLIVE.AppDir"
VERSION="$(sed -n 's/.*SL_VERSION "\(.*\)"/\1/p' "$ROOT/src/version.h")"
ARCH="$(uname -m)"
TOOL="${APPIMAGETOOL:-appimagetool}"

if ! command -v "$TOOL" >/dev/null 2>&1; then
  echo "appimagetool not found. Set APPIMAGETOOL=/path/to/appimagetool or install appimagetool." >&2
  exit 1
fi

echo "==> Release build ($VERSION)"
if [ ! -d "$BUILD_DIR" ]; then
  meson setup "$BUILD_DIR" "$ROOT" --buildtype=release
fi
ninja -C "$BUILD_DIR"

echo "==> Assembling AppDir"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin" \
         "$APPDIR/usr/share/applications" \
         "$APPDIR/usr/share/icons/hicolor/scalable/apps" \
         "$APPDIR/usr/share/icons/hicolor/256x256/apps" \
         "$APPDIR/usr/share/metainfo"

install -m755 "$BUILD_DIR/seaavey-live" "$APPDIR/usr/bin/seaavey-live"
install -m644 "$ROOT/data/id.seaavey.Live.desktop" "$APPDIR/usr/share/applications/"
install -m644 "$ROOT/data/icons/id.seaavey.Live.svg" "$APPDIR/usr/share/icons/hicolor/scalable/apps/"
install -m644 "$ROOT/data/id.seaavey.Live.appdata.xml" "$APPDIR/usr/share/metainfo/"
install -m644 "$ROOT/LICENSE" "$APPDIR/LICENSE"

# Top-level entries required by the AppImage spec.
cp "$APPDIR/usr/share/applications/id.seaavey.Live.desktop" "$APPDIR/"
cp "$APPDIR/usr/share/icons/hicolor/scalable/apps/id.seaavey.Live.svg" "$APPDIR/"
if command -v rsvg-convert >/dev/null 2>&1; then
  rsvg-convert -w 256 -h 256 "$ROOT/data/icons/id.seaavey.Live.svg" \
    -o "$APPDIR/usr/share/icons/hicolor/256x256/apps/id.seaavey.Live.png"
  cp "$APPDIR/usr/share/icons/hicolor/256x256/apps/id.seaavey.Live.png" "$APPDIR/"
fi
cat > "$APPDIR/AppRun" <<'EOF'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
export PATH="$HERE/usr/bin:$PATH"
exec "$HERE/usr/bin/seaavey-live" "$@"
EOF
chmod 755 "$APPDIR/AppRun"

echo "==> Building AppImage"
if command -v appstreamcli >/dev/null 2>&1; then
  appstreamcli validate --no-net "$APPDIR/usr/share/metainfo/id.seaavey.Live.appdata.xml"
fi
mkdir -p "$OUT_DIR"
ARCH="$ARCH" "$TOOL" --no-appstream "$APPDIR" "$OUT_DIR/SeaaveyLIVE-${VERSION}-${ARCH}.AppImage"
echo "Done: $OUT_DIR/SeaaveyLIVE-${VERSION}-${ARCH}.AppImage"
