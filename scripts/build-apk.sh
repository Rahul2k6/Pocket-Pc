#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
GRADLE_HOME="${GRADLE_HOME:-$HOME/toolchains/gradle}"
TARBALL="$ROOT_DIR/app/src/main/assets/wine-arm64.tgz"
OLD_TARBALL="$ROOT_DIR/app/src/main/assets/wine-arm64.tar.gz"
APK_PATH="$ROOT_DIR/app/build/outputs/apk/debug/app-debug.apk"

if [[ -z "${JAVA_HOME:-}" ]]; then
    for jvm in /usr/lib/jvm/java-21-openjdk /usr/lib/jvm/java-17-openjdk /usr/lib/jvm/java-25-openjdk; do
        if [[ -d "$jvm" ]]; then
            export JAVA_HOME="$jvm"
            break
        fi
    done
fi

export ANDROID_HOME
export PATH="${JAVA_HOME:+$JAVA_HOME/bin:}$GRADLE_HOME/bin:$ANDROID_HOME/platform-tools:$PATH"

if [[ ! -f "$TARBALL" && -f "$OLD_TARBALL" ]]; then
    mv "$OLD_TARBALL" "$TARBALL"
fi

NTDLL_SO="$ROOT_DIR/out/wine-android-arm64/arm64-v8a/lib/wine/aarch64-unix/ntdll.so"
WINEX11_SO="$ROOT_DIR/out/wine-android-arm64/arm64-v8a/lib/wine/aarch64-unix/winex11.so"
PKG_SCRIPT="$ROOT_DIR/scripts/package-wine.sh"
if [[ ! -f "$TARBALL" || ( -f "$NTDLL_SO" && "$NTDLL_SO" -nt "$TARBALL" ) || ( -f "$WINEX11_SO" && "$WINEX11_SO" -nt "$TARBALL" ) || "$PKG_SCRIPT" -nt "$TARBALL" ]]; then
    echo "=== Packaging updated Wine runtime ==="
    bash "$PKG_SCRIPT"
fi

echo "=== Building Pocket-Pc debug APK ==="
cd "$ROOT_DIR"
gradle assembleDebug

echo "=== APK built: $APK_PATH ==="
ls -lh "$APK_PATH"

if [[ "${1:-}" == "--install" ]]; then
    echo "=== Installing & launching on device ==="
    adb devices
    adb install -r "$APK_PATH"
    adb shell am start -n com.pocketpc.app/.MainActivity
fi
