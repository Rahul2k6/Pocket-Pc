#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST_DIR="$ROOT_DIR/out/wine-android-arm64"
DEPS_DIR="$ROOT_DIR/out/ndk-deps"
FEX_DIR="$ROOT_DIR/out/fex"
VULKAN_DIR="$ROOT_DIR/out/vulkan"
AUDIO_DIR="$ROOT_DIR/out/audio"
DXVK_DIR="$ROOT_DIR/out/dxvk"
STAGE_DIR="$ROOT_DIR/build/wine-staged"
ASSET_DIR="$ROOT_DIR/app/src/main/assets"
OUT_TARBALL="$ASSET_DIR/wine-arm64.tgz"

ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
NDK_DIR="${NDK_DIR:-$ANDROID_HOME/ndk/30.0.16248370}"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"
NDK_STRIP="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
PE_STRIP_ARM64="$LLVM_MINGW/bin/aarch64-w64-mingw32-strip"
PE_STRIP_I686="$LLVM_MINGW/bin/i686-w64-mingw32-strip"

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

if [[ -d /usr/share/X11/xkb ]]; then
    echo "=== Bundling XKB keyboard definitions ==="
    mkdir -p "$STAGE_DIR/share/X11"
    cp -rL /usr/share/X11/xkb "$STAGE_DIR/share/X11/xkb"
fi

if [[ -d "$DEPS_DIR/lib" ]]; then
    echo "=== Bundling NDK X11 & FreeType shared libs ==="
    mkdir -p "$STAGE_DIR/arm64-v8a/lib"
    cp -a "$DEPS_DIR/lib/"*.so "$STAGE_DIR/arm64-v8a/lib/"
fi

if [[ -f "$VULKAN_DIR/libvulkan.so" ]]; then
    echo "=== Bundling Android X11 Vulkan WSI shim ==="
    mkdir -p "$STAGE_DIR/arm64-v8a/lib"
    cp -f "$VULKAN_DIR/libvulkan.so" "$STAGE_DIR/arm64-v8a/lib/libvulkan.so"
fi

if [[ -f "$AUDIO_DIR/wineoss.so" ]]; then
    echo "=== Bundling Android AAudio Wine driver ==="
    mkdir -p "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-unix"
    cp -f "$AUDIO_DIR/wineoss.so" "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-unix/wineoss.so"
fi

# Drop static/import libs (not used at runtime), keep share/wine/winmd (needed by wine.inf)
find "$STAGE_DIR/arm64-v8a/lib/wine" -maxdepth 2 -name '*.a' -delete

echo "=== Stripping debug symbols ==="
if [[ -x "$NDK_STRIP" ]]; then
    find "$STAGE_DIR/arm64-v8a/bin" "$STAGE_DIR/arm64-v8a/lib" \
        -maxdepth 3 -type f ! -type l \( -name '*.so' -o -path '*/bin/*' -o -path '*/aarch64-unix/*' \) \
        -exec "$NDK_STRIP" --strip-debug {} +
fi

if [[ -d "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-windows" && -x "$PE_STRIP_ARM64" ]]; then
    find "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-windows" \
        -type f ! -type l -exec "$PE_STRIP_ARM64" --strip-debug {} +
fi

if [[ -d "$STAGE_DIR/arm64-v8a/lib/wine/i386-windows" && -x "$PE_STRIP_I686" ]]; then
    find "$STAGE_DIR/arm64-v8a/lib/wine/i386-windows" \
        -type f ! -type l -exec "$PE_STRIP_I686" --strip-debug {} +
fi

if [[ -f "$FEX_DIR/libarm64ecfex.dll" && -f "$FEX_DIR/libwow64fex.dll" ]]; then
    echo "=== Bundling FEX-Emu x86/x86_64 emulation DLLs ==="
    cp -f "$FEX_DIR/libarm64ecfex.dll" "$FEX_DIR/libwow64fex.dll" \
        "$STAGE_DIR/arm64-v8a/lib/wine/aarch64-windows/"
    sed -i \
        -e 's|HKLM,Software\\Microsoft\\Wow64\\amd64,,[0-9]*,"xtajit64\.dll"|HKLM,Software\\Microsoft\\Wow64\\amd64,,0,"libarm64ecfex.dll"|' \
        -e 's|HKLM,Software\\Microsoft\\Wow64\\x86,,[0-9]*,"xtajit\.dll"|HKLM,Software\\Microsoft\\Wow64\\x86,,0,"libwow64fex.dll"|' \
        "$STAGE_DIR/share/wine/wine.inf"
fi

if [[ -d "$DXVK_DIR/x64" && -d "$DXVK_DIR/x32" ]]; then
    echo "=== Bundling DXVK DirectX -> Vulkan DLLs ==="
    mkdir -p "$STAGE_DIR/share/dxvk/x64" "$STAGE_DIR/share/dxvk/x32"
    cp -f "$DXVK_DIR/x64/"*.dll "$STAGE_DIR/share/dxvk/x64/"
    cp -f "$DXVK_DIR/x32/"*.dll "$STAGE_DIR/share/dxvk/x32/"
fi

echo "Staged size:"
du -sh "$STAGE_DIR" "$STAGE_DIR/arm64-v8a" "$STAGE_DIR/share"

echo "=== Packing $OUT_TARBALL ==="
tar --format=ustar -czf "$OUT_TARBALL" -C "$STAGE_DIR" arm64-v8a share
ls -lh "$OUT_TARBALL"
