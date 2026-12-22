#!/usr/bin/env bash
# Build Lovelock for Wii U (Aroma homebrew) with devkitPro.
# Run from the devkitPro MSYS2 shell (or scripts/build_wiiu.ps1 on Windows).
#
# Usage: scripts/build_wiiu.sh [build-dir]
#   SIMEARTH_WIIU_CONTENT   staged content dir (SimEarth files) embedded into
#                           Lovelock.wuhb; defaults to work/wiiu/content.
#   SIMEARTH_WIIU_RPX_ONLY  set to 1 to build only Lovelock.rpx (no .wuhb).
#   JOBS                    parallel build jobs (default: nproc).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export DEVKITPPC="${DEVKITPPC:-$DEVKITPRO/devkitPPC}"
export PATH="$DEVKITPRO/portlibs/wiiu/bin:$DEVKITPRO/devkitPPC/bin:$DEVKITPRO/tools/bin:/usr/bin:/bin:$PATH"

if [ ! -d "$DEVKITPRO/wut/include" ] || [ ! -d "$DEVKITPRO/portlibs/wiiu/include/SDL2" ]; then
    echo "error: Wii U toolchain/SDL2 missing; in devkitPro MSYS2 run:" >&2
    echo "  pacman -S wiiu-dev wiiu-sdl2" >&2
    exit 1
fi
if [ ! -f "$ROOT/src/recomp/gen/recomp_all.h" ]; then
    echo "error: lifted code missing; run scripts/build_wiiu.ps1 (or py -3.14 tools/lift_simearth.py)" >&2
    exit 1
fi

BUILD_DIR="${1:-${WIIU_BUILD_DIR:-$ROOT/build/wiiu}}"
CMAKE_ARGS=(-S "$ROOT" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release)

# Generate deterministic icon/TV/DRC art when absent (optional; the WUHB
# still builds without splash images if no host Python is available).
ASSET_DIR="${SIMEARTH_WIIU_ASSET_DIR:-$ROOT/work/wiiu/assets}"
if [ ! -f "$ASSET_DIR/tv.png" ] || [ ! -f "$ASSET_DIR/icon.png" ] || [ ! -f "$ASSET_DIR/drc.png" ]; then
    for pyc in python3 python py; do
        if command -v "$pyc" >/dev/null 2>&1; then
            if [ "$pyc" = "py" ]; then
                "$pyc" -3 "$ROOT/tools/make_wiiu_art.py" --out "$ASSET_DIR" >/dev/null || true
            else
                "$pyc" "$ROOT/tools/make_wiiu_art.py" --out "$ASSET_DIR" >/dev/null || true
            fi
            break
        fi
    done
fi
CMAKE_ARGS+=("-DSIMEARTH_WIIU_ASSET_DIR=$ASSET_DIR")

if [ "${SIMEARTH_WIIU_RPX_ONLY:-0}" != "1" ]; then
    CONTENT="${SIMEARTH_WIIU_CONTENT:-$ROOT/work/wiiu/content}"
    if [ -d "$CONTENT" ]; then
        CMAKE_ARGS+=("-DSIMEARTH_WIIU_CONTENT=$CONTENT")
    else
        echo "note: content dir '$CONTENT' not found; building Lovelock.rpx only" >&2
    fi
else
    CMAKE_ARGS+=("-DSIMEARTH_WIIU_CONTENT=")
fi

powerpc-eabi-cmake "${CMAKE_ARGS[@]}"
cmake --build "$BUILD_DIR" -j "${JOBS:-$(nproc)}"

echo "Built: $BUILD_DIR/Lovelock.rpx"
if [ -f "$BUILD_DIR/Lovelock.wuhb" ]; then
    echo "Built: $BUILD_DIR/Lovelock.wuhb (Aroma WUHB bundle)"
fi
