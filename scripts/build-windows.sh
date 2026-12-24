#!/usr/bin/env bash
# Cross-compiles fpvDROID Windows x64 desktop GUI (fpvdroid.exe) + CLI tools with MinGW-w64 (static runtime & libs).
# Stages dist/fpvdroid-windows-x64/.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEPS="$ROOT/build/win64-deps"
SDL_DIR="$DEPS/SDL"
BUILD="$ROOT/build/win64"
DIST="$ROOT/dist/fpvdroid-windows-x64"

mkdir -p "$DEPS"
if [[ ! -d "$SDL_DIR" ]]; then
  echo "Cloning SDL2 release-2.30.10..."
  git clone --depth 1 --branch release-2.30.10 https://github.com/libsdl-org/SDL.git "$SDL_DIR"
fi

cmake -S "$ROOT/desktop" -B "$BUILD" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/desktop/cmake/mingw-w64-x86_64.cmake" \
  -DCMAKE_BUILD_TYPE=Release \
  -DSDL2_SRC_DIR="$SDL_DIR" \
  -DFPVDROID_BUILD_SIM=OFF \
  -DFPVDROID_STATIC_WIN=ON

cmake --build "$BUILD" -j "$(nproc)"

rm -rf "$DIST"
mkdir -p "$DIST"
cp "$BUILD/fpvdroid.exe" "$BUILD/kp_live.exe" "$BUILD/kp_replay.exe" "$BUILD/hdz_replay.exe" "$BUILD/kp_gen.exe" "$DIST/"

cat >"$DIST/README-Windows.txt" <<'EOF'
fpvDROID Desktop for Windows (x64)
==================================

Supported RTL8812BU USB Wi-Fi adapters:
  - TP-Link Archer T4U v3    (2357:0115)
  - TP-Link Archer T5U Plus  (2357:0116)
  - TP-Link Archer T3U       (2357:012d)
  - TP-Link Archer T3U Plus  (2357:0138)
  - Generic RTL8812BU        (0bda:b812)

Automatic Driver Switching (WinUSB):
  1. Plug the adapter directly into a USB 3.0 port (avoid hubs).
  2. Run fpvdroid.exe and accept the Administrator prompt once.
  3. fpvdroid.exe automatically switches the adapter to WinUSB while open
     and automatically restores the original Windows Wi-Fi driver when closed.
  4. Adapters already permanently bound to WinUSB (e.g. via Zadig) are left alone.

Manual Fallback (optional, if Auto-WinUSB is turned off in Signal tab):
  1. Download Zadig from https://zadig.akeo.ie/
  2. Enable Options -> List All Devices.
  3. Select the adapter and confirm its USB ID matches one above.
  4. Choose WinUSB as the target driver and click Replace Driver.

Optional DVR Recording:
  Install ffmpeg and ensure ffmpeg.exe is on your PATH to record MP4 clips.

Keyboard Shortcuts:
  Esc / M       Toggle Menu
  F / DblClick  Toggle Fullscreen
  R             Start/Stop DVR Recording
  S             Scan All Bands
  H             Toggle Fullscreen Telemetry HUD
  G             Toggle Goggles Mode (side-by-side stereo)
  Left / Right  Previous / Next Channel
  1 - 8         Jump to Channel 1..8
EOF

echo "Staged Windows x64 build in $DIST"
ls -lh "$DIST"
echo "Checking PE imports for fpvdroid.exe:"
x86_64-w64-mingw32-objdump -p "$DIST/fpvdroid.exe" | grep "DLL Name" || true
