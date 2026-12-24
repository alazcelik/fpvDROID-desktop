#!/usr/bin/env bash
# Builds fpvDROID Linux x64 desktop GUI (fpvdroid, fpvdroid_sim) + CLI tools and stages dist/fpvdroid-linux-x64/.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD="$ROOT/build/linux"
DIST="$ROOT/dist/fpvdroid-linux-x64"

if [[ "${1:-}" == "--with-tests" ]]; then
  "$ROOT/scripts/build-desktop.sh"
fi

cmake -S "$ROOT/desktop" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DFPVDROID_BUILD_SIM=ON
cmake --build "$BUILD" -j "$(nproc)"

rm -rf "$DIST"
mkdir -p "$DIST"
cp "$BUILD/fpvdroid" "$BUILD/fpvdroid_sim" "$BUILD/kp_live" "$BUILD/kp_replay" "$BUILD/hdz_replay" "$BUILD/kp_gen" "$DIST/"
cp "$ROOT/scripts/linux-setup-adapter.sh" "$DIST/"
cp "$ROOT/docs/desktop.md" "$DIST/README.md" 2>/dev/null || true
chmod +x "$DIST/linux-setup-adapter.sh"

echo "Staged Linux x64 build in $DIST"
ls -lh "$DIST"
