#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT_DIR/native/wine_aaudio/wineoss_aaudio.c"
OUT_DIR="$ROOT_DIR/out/audio"
WINE_SRC="$ROOT_DIR/wine-master"
WINE_BUILD="$ROOT_DIR/build/wine-android-arm64"
NTDLL_SO="$ROOT_DIR/out/wine-android-arm64/arm64-v8a/lib/wine/aarch64-unix/ntdll.so"

ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
NDK_DIR="${NDK_DIR:-$ANDROID_HOME/ndk/30.0.16248370}"
API_LEVEL="${API_LEVEL:-28}"
CC="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android${API_LEVEL}-clang"

if [[ ! -x "$CC" ]]; then
    echo "ERROR: Missing NDK clang at $CC" >&2
    exit 1
fi
if [[ ! -f "$NTDLL_SO" ]]; then
    echo "ERROR: Missing Wine ntdll.so at $NTDLL_SO" >&2
    exit 1
fi
if [[ ! -d "$WINE_BUILD/include" ]]; then
    echo "ERROR: Missing Wine generated headers in $WINE_BUILD/include" >&2
    exit 1
fi

mkdir -p "$OUT_DIR"

echo "=== Building Android AAudio Wine driver (wineoss.so) ==="
"$CC" -O2 -shared -fPIC -fvisibility=hidden \
    -D__WINESRC__ -DWINE_UNIX_LIB \
    -Wall -Wno-unused-function -Wno-deprecated-declarations \
    -I"$WINE_BUILD/include" \
    -I"$WINE_SRC/include" \
    -I"$WINE_SRC/dlls/mmdevapi" \
    -Wl,-Bsymbolic -Wl,-soname,wineoss.so -Wl,-z,defs \
    "$SRC" \
    "$NTDLL_SO" \
    -laaudio -lm \
    -o "$OUT_DIR/wineoss.so"

ls -lh "$OUT_DIR/wineoss.so"
