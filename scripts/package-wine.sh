#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="$ROOT_DIR/out/wine-android-arm64"
STAGE_DIR="$ROOT_DIR/build/wine-staged"
ASSET_DIR="$ROOT_DIR/app/src/main/assets"
OUT_TARBALL="$ASSET_DIR/wine-arm64.tgz"

ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
NDK_DIR="${NDK_DIR:-$ANDROID_HOME/ndk/30.0.16248370}"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"
NDK_STRIP="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
PE_STRIP="$LLVM_MINGW/bin/aarch64-w64-mingw32-strip"

if [[ ! -d "$DIST_DIR/arm64-v8a" || ! -d "$DIST_DIR/share/wine" ]]; then
    echo "ERROR: Wine output not found in $DIST_DIR. Run ./scripts/build-wine.sh first." >&2
    exit 1
fi

echo "=== Staging Wine runtime into $STAGE_DIR ==="
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR" "$ASSET_DIR"

cp -a "$DIST_DIR/arm64-v8a" "$STAGE_DIR/"
mkdir -p "$STAGE_DIR/share"
cp -a "$DIST_DIR/share/wine" "$STAGE_DIR/share/"

# Drop static/import libs (not used at runtime), keep share/wine/winmd (needed by wine.inf)
rm -f "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-windows/"*.a

echo "=== Stripping debug symbols ==="
if [[ -x "$NDK_STRIP" ]]; then
    find "$STAGE_DIR/arm64-v8a/bin" "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-unix" \
        -type f ! -type l -exec "$NDK_STRIP" --strip-debug {} +
fi

if [[ -x "$PE_STRIP" ]]; then
    find "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-windows" \
        -type f ! -type l -exec "$PE_STRIP" --strip-debug {} +
elif [[ -x "$NDK_STRIP" ]]; then
    find "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-windows" \
        -type f ! -type l -exec "$NDK_STRIP" --strip-debug {} +
fi

echo "Staged size:"
du -sh "$STAGE_DIR" "$STAGE_DIR/arm64-v8a" "$STAGE_DIR/share"

echo "=== Packing $OUT_TARBALL ==="
tar --format=ustar -czf "$OUT_TARBALL" -C "$STAGE_DIR" arm64-v8a share
ls -lh "$OUT_TARBALL"
