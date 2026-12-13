#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
FEX_SRC="$ROOT_DIR/external/FEX"
BUILD_EC="$ROOT_DIR/build/fex-arm64ec"
BUILD_WOW="$ROOT_DIR/build/fex-wow64"
OUT_DIR="$ROOT_DIR/out/fex"

LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"
JOBS="${JOBS:-$(nproc)}"
FEX_REPO="${FEX_REPO:-https://github.com/FEX-Emu/FEX.git}"
FEX_REF="${FEX_REF:-}"

# Put llvm-mingw first so CMake picks its clang, lld, and llvm-ar over host tools.
export PATH="$LLVM_MINGW/bin:$PATH"

check_prereqs() {
    local missing=0
    for bin in arm64ec-w64-mingw32-clang aarch64-w64-mingw32-clang cmake ninja git python3; do
        if ! command -v "$bin" >/dev/null 2>&1; then
            echo "ERROR: Missing command in PATH: $bin" >&2
            missing=1
        fi
    done
    if [[ "$missing" -ne 0 ]]; then
        exit 1
    fi
}

fetch_fex() {
    if [[ ! -d "$FEX_SRC/.git" ]]; then
        echo "=== Cloning FEX-Emu into $FEX_SRC ==="
        mkdir -p "$(dirname "$FEX_SRC")"
        if [[ -n "$FEX_REF" ]]; then
            git clone --depth=1 --branch "$FEX_REF" --recurse-submodules --shallow-submodules "$FEX_REPO" "$FEX_SRC"
        else
            git clone --depth=1 --recurse-submodules --shallow-submodules "$FEX_REPO" "$FEX_SRC"
        fi
    else
        echo "=== Using existing FEX checkout at $FEX_SRC ==="
        git -C "$FEX_SRC" submodule update --init --recursive --depth=1
    fi
}

build_target() {
    local build_dir="$1"
    local triple="$2"
    local target="$3"
    local dll_name="$4"

    echo "=== Building $dll_name ($triple) ==="
    mkdir -p "$build_dir"
    cmake -S "$FEX_SRC" -B "$build_dir" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$FEX_SRC/Data/CMake/toolchain_mingw.cmake" \
        -DMINGW_TRIPLE="$triple" \
        -DENABLE_LTO=False \
        -DBUILD_TESTING=False \
        -DENABLE_JEMALLOC_GLIBC_ALLOC=False \
        -DENABLE_CCACHE=False

    cmake --build "$build_dir" --target "$target" -j"$JOBS"

    local built_dll
    built_dll="$(find "$build_dir" -name "$dll_name" -type f | head -n 1)"
    if [[ -z "$built_dll" ]]; then
        echo "ERROR: Expected $dll_name not found in $build_dir" >&2
        exit 1
    fi
    cp -f "$built_dll" "$OUT_DIR/$dll_name"
    ls -lh "$OUT_DIR/$dll_name"
}

check_prereqs
fetch_fex
mkdir -p "$OUT_DIR"

build_target "$BUILD_EC"  "arm64ec-w64-mingw32" "arm64ecfex" "libarm64ecfex.dll"
build_target "$BUILD_WOW" "aarch64-w64-mingw32" "wow64fex"   "libwow64fex.dll"

echo "=== Done! FEX DLLs ready in $OUT_DIR ==="
ls -lh "$OUT_DIR"
