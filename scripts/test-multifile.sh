#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK_DIR="$ROOT_DIR/build/multifile-test"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"
PHONE_DIR="/sdcard/Download/pocketpc_multi_test"

mkdir -p "$WORK_DIR/assets"

cat > "$WORK_DIR/helper.c" << 'EOF'
#include <windows.h>

__declspec(dllexport) const char *pocketpc_helper_msg(void) {
    return "Loaded side-by-side DLL OK!";
}
EOF

cat > "$WORK_DIR/multi_game.c" << 'EOF'
#include <windows.h>
#include <stdio.h>

__declspec(dllimport) const char *pocketpc_helper_msg(void);

int WINAPI WinMain(HINSTANCE h, HINSTANCE p, LPSTR cmd, int show) {
    char cwd[512] = {0};
    GetCurrentDirectoryA(sizeof(cwd), cwd);

    char asset_buf[256] = "MISSING assets\\config.txt";
    FILE *f = fopen("assets\\config.txt", "rb");
    if (f) {
        size_t n = fread(asset_buf, 1, sizeof(asset_buf) - 1, f);
        asset_buf[n] = '\0';
        fclose(f);
    }

    int saved = 0;
    FILE *out = fopen("save_test.txt", "wb");
    if (out) {
        fprintf(out, "Save OK from %s\n", cwd);
        fclose(out);
        saved = 1;
    }

    char msg[1024];
    snprintf(msg, sizeof(msg),
             "DLL: %s\nCWD: %s\nAsset: %s\nSave write: %s",
             pocketpc_helper_msg(),
             cwd,
             asset_buf,
             saved ? "save_test.txt written OK!" : "FAILED");

    MessageBoxA(NULL, msg, "Pocket-Pc Multi-File Game Test", MB_OK | MB_ICONINFORMATION);
    return 0;
}
EOF

cat > "$WORK_DIR/assets/config.txt" << 'EOF'
PocketPcAsset=OK_123
EOF

"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 -shared "$WORK_DIR/helper.c" \
    -Wl,--out-implib,"$WORK_DIR/libhelper.a" -o "$WORK_DIR/pocketpc_helper.dll"
"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 -mwindows "$WORK_DIR/multi_game.c" \
    -L"$WORK_DIR" -lhelper -o "$WORK_DIR/multi_game_x64.exe"

adb shell "mkdir -p $PHONE_DIR/assets"
adb push "$WORK_DIR/multi_game_x64.exe" "$PHONE_DIR/multi_game_x64.exe"
adb push "$WORK_DIR/pocketpc_helper.dll" "$PHONE_DIR/pocketpc_helper.dll"
adb push "$WORK_DIR/assets/config.txt" "$PHONE_DIR/assets/config.txt"

echo "Ready! Open Pocket-Pc -> Choose Windows EXE -> Download/pocketpc_multi_test/multi_game_x64.exe"
