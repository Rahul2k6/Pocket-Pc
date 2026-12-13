#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT_DIR/native/vulkan_wsi/vulkan_x11_shim.cpp"
DEPS_DIR="$ROOT_DIR/out/ndk-deps"
OUT_DIR="$ROOT_DIR/out/vulkan"

ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
NDK_DIR="${NDK_DIR:-$ANDROID_HOME/ndk/30.0.16248370}"
API_LEVEL="${API_LEVEL:-28}"
CXX="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API_LEVEL}-clang++"

if [[ ! -x "$CXX" ]]; then
    echo "ERROR: Missing NDK clang++ at $CXX" >&2
    exit 1
fi
if [[ ! -f "$DEPS_DIR/lib/libxcb-dri3.so" || ! -f "$DEPS_DIR/lib/libxcb-present.so" ]]; then
    echo "ERROR: NDK XCB deps missing in $DEPS_DIR. Run ./scripts/build-deps.sh first." >&2
    exit 1
fi

mkdir -p "$OUT_DIR"

echo "=== Building Android X11 Vulkan WSI shim (libvulkan.so) ==="
"$CXX" -std=c++17 -O2 -shared -fPIC -static-libstdc++ \
    -Wl,-soname,libvulkan_wsi_shim.so \
    -I"$DEPS_DIR/include" \
    "$SRC" \
    -L"$DEPS_DIR/lib" \
    -lxcb -lxcb-dri3 -lxcb-present \
    -lnativewindow -llog -ldl \
    -o "$OUT_DIR/libvulkan.so"

ls -lh "$OUT_DIR/libvulkan.so"
