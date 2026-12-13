#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST_DIR="$ROOT_DIR/build/fex-test"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"

mkdir -p "$TEST_DIR"

cat > "$TEST_DIR/fex_test.c" << 'EOF'
#include <stdio.h>
#include <windows.h>

int main(void) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    printf("Arch=%u ptr=%zu bytes (FEX works!)\n",
           si.wProcessorArchitecture, sizeof(void *));
    return 0;
}
EOF

cat > "$TEST_DIR/gui_x64.c" << 'EOF'
#include <windows.h>

int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR cmd, int show) {
    MessageBoxA(NULL,
                "x86_64 GUI running via FEX-Emu on Android!",
                "Pocket-Pc FEX x64",
                MB_OK | MB_ICONINFORMATION);
    return 0;
}
EOF

"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 "$TEST_DIR/fex_test.c" -o "$TEST_DIR/hello_x64.exe"
"$LLVM_MINGW/bin/i686-w64-mingw32-clang" -O2 "$TEST_DIR/fex_test.c" -o "$TEST_DIR/hello_x86.exe"
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 -mwindows "$TEST_DIR/gui_x64.c" -o "$TEST_DIR/gui_x64.exe"

adb push "$TEST_DIR/hello_x64.exe" "$TEST_DIR/hello_x86.exe" /data/local/tmp/
adb shell chmod 644 /data/local/tmp/hello_x64.exe /data/local/tmp/hello_x86.exe
adb push "$TEST_DIR/gui_x64.exe" /sdcard/Download/

adb shell 'run-as com.pocketpc.app sh -c "
W=/data/user/0/com.pocketpc.app/files/wine
export HOME=/data/user/0/com.pocketpc.app/files/home
export TMPDIR=/data/user/0/com.pocketpc.app/files/tmp
export WINEPREFIX=/data/user/0/com.pocketpc.app/files/wineprefix
export WINESERVER=\$W/arm64-v8a/bin/wineserver
export WINEDLLPATH=\$W/arm64-v8a/lib/wine/aarch64-windows:\$W/arm64-v8a/lib/wine/i386-windows:\$W/arm64-v8a/lib/wine/aarch64-unix
export LD_LIBRARY_PATH=\$W/arm64-v8a/lib/wine/aarch64-unix:\$W/arm64-v8a/lib
export WINEDEBUG=+err
cp /data/local/tmp/hello_x64.exe /data/local/tmp/hello_x86.exe \$HOME/
echo \"--- Testing x86_64 ---\"
\$W/arm64-v8a/bin/wine \$HOME/hello_x64.exe
echo \"--- Testing x86 (32-bit) ---\"
\$W/arm64-v8a/bin/wine \$HOME/hello_x86.exe
"'
