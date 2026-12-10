#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WINE_SRC="$ROOT_DIR/wine-master"
TOOLS_BUILD_DIR="$ROOT_DIR/build/wine-tools"
ANDROID_BUILD_DIR="$ROOT_DIR/build/wine-android-arm64"
DIST_DIR="$ROOT_DIR/out/wine-android-arm64"

ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
NDK_DIR="${NDK_DIR:-$ANDROID_HOME/ndk/30.0.16248370}"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"
GRADLE_HOME="${GRADLE_HOME:-$HOME/toolchains/gradle}"
API_LEVEL="${API_LEVEL:-28}"
JOBS="${JOBS:-$(nproc)}"

NDK_BIN="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin"

if [[ -z "${JAVA_HOME:-}" ]]; then
    for jvm in /usr/lib/jvm/java-21-openjdk /usr/lib/jvm/java-17-openjdk /usr/lib/jvm/java-25-openjdk; do
        if [[ -d "$jvm" ]]; then
            export JAVA_HOME="$jvm"
            break
        fi
    done
fi

export ANDROID_HOME
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$LLVM_MINGW/bin:$GRADLE_HOME/bin:$NDK_BIN:$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/platform-tools:$PATH"

check_prereqs() {
    local missing=0
    for dir in "$WINE_SRC" "$NDK_BIN" "$LLVM_MINGW/bin"; do
        if [[ ! -d "$dir" ]]; then
            echo "ERROR: Missing directory: $dir" >&2
            missing=1
        fi
    done

    for cmd in make flex bison clang aarch64-w64-mingw32-clang gradle; do
        if ! command -v "$cmd" >/dev/null 2>&1; then
            echo "ERROR: Missing command in PATH: $cmd" >&2
            missing=1
        fi
    done

    if [[ "$missing" -ne 0 ]]; then
        exit 1
    fi
}

build_host_tools() {
    echo "=== [1/2] Building Wine host tools in $TOOLS_BUILD_DIR ==="
    mkdir -p "$TOOLS_BUILD_DIR"
    cd "$TOOLS_BUILD_DIR"

    if [[ ! -f Makefile ]]; then
        "$WINE_SRC/configure" \
            --enable-win64 \
            --without-x \
            --without-freetype \
            --without-mingw
    fi

    make -j"$JOBS" __tooldeps__ nls/all
}

build_android_wine() {
    echo "=== [2/2] Cross-compiling Wine (ARM64 Bionic) in $ANDROID_BUILD_DIR ==="
    mkdir -p "$ANDROID_BUILD_DIR" "$DIST_DIR"
    cd "$ANDROID_BUILD_DIR"

    local cc="$NDK_BIN/aarch64-linux-android${API_LEVEL}-clang"
    local cxx="$NDK_BIN/aarch64-linux-android${API_LEVEL}-clang++"
    local ar="$NDK_BIN/llvm-ar"
    local ranlib="$NDK_BIN/llvm-ranlib"
    local strip="$NDK_BIN/llvm-strip"

    if [[ ! -f Makefile ]]; then
        "$WINE_SRC/configure" \
            --host=aarch64-linux-android \
            --with-wine-tools="$TOOLS_BUILD_DIR" \
            --enable-archs=aarch64 \
            --without-x \
            --without-wayland \
            --without-freetype \
            --prefix="$DIST_DIR" \
            CC="$cc" \
            CXX="$cxx" \
            AR="$ar" \
            RANLIB="$ranlib" \
            STRIP="$strip"
    fi

    make -j"$JOBS"
    make -j"$JOBS" install
    echo "=== Done! Installed to $DIST_DIR ==="
}

usage() {
    echo "Usage: $0 [tools|wine|all]"
    exit 1
}

check_prereqs

case "${1:-all}" in
    tools) build_host_tools ;;
    wine)  build_android_wine ;;
    all)   build_host_tools && build_android_wine ;;
    *)     usage ;;
esac
