#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LLVM_MINGW="${LLVM_MINGW:-$HOME/toolchains/llvm-mingw}"
WORK_DIR="$ROOT_DIR/build/audio-test"
PKG="com.pocketpc.app"
WINE_DIR="/data/user/0/$PKG/files/wine"

mkdir -p "$WORK_DIR"

cat > "$WORK_DIR/audio_test.c" << 'EOF'
#include <windows.h>
#include <mmsystem.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>

int main(void) {
    WAVEFORMATEX wfx = {0};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2;
    wfx.nSamplesPerSec = 48000;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 4;
    wfx.nAvgBytesPerSec = 48000 * 4;

    HWAVEOUT hwo = NULL;
    MMRESULT res = waveOutOpen(&hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL);
    printf("waveOutOpen=%u devs=%u\n", (unsigned)res, (unsigned)waveOutGetNumDevs());
    if (res != MMSYSERR_NOERROR) return 1;

    const int frames = 48000 * 2; /* 2 seconds */
    int16_t *pcm = (int16_t *)HeapAlloc(GetProcessHeap(), 0, frames * 4);
    for (int i = 0; i < frames; i++) {
        double t = i / 48000.0;
        double env = (i < 2400) ? (i / 2400.0) : ((frames - i < 4800) ? (frames - i) / 4800.0 : 1.0);
        double s = 0.20 * (sin(2 * 3.14159265 * 440.0 * t)
                         + sin(2 * 3.14159265 * 554.37 * t)
                         + sin(2 * 3.14159265 * 659.25 * t)) * env;
        int16_t v = (int16_t)(s * 32767.0);
        pcm[i * 2] = v;
        pcm[i * 2 + 1] = v;
    }

    WAVEHDR hdr = {0};
    hdr.lpData = (LPSTR)pcm;
    hdr.dwBufferLength = (DWORD)(frames * 4);
    waveOutPrepareHeader(hwo, &hdr, sizeof(hdr));
    waveOutWrite(hwo, &hdr, sizeof(hdr));
    while (!(hdr.dwFlags & WHDR_DONE)) Sleep(20);
    waveOutUnprepareHeader(hwo, &hdr, sizeof(hdr));
    waveOutClose(hwo);
    HeapFree(GetProcessHeap(), 0, pcm);
    printf("Audio playback finished!\n");
    return 0;
}
EOF

"$LLVM_MINGW/bin/x86_64-w64-mingw32-clang" -O2 "$WORK_DIR/audio_test.c" -lwinmm -lm -o "$WORK_DIR/audio_x64.exe"
"$LLVM_MINGW/bin/i686-w64-mingw32-clang" -O2 "$WORK_DIR/audio_test.c" -lwinmm -lm -o "$WORK_DIR/audio_x86.exe"

adb push "$WORK_DIR/audio_x64.exe" "$WORK_DIR/audio_x86.exe" /data/local/tmp/ >/dev/null
adb shell chmod 644 /data/local/tmp/audio_x64.exe /data/local/tmp/audio_x86.exe

if ! adb shell "run-as $PKG test -f $WINE_DIR/arm64-v8a/lib/wine/aarch64-unix/wineoss.so"; then
    echo "ERROR: wineoss.so not extracted in app yet. Open Pocket-Pc and tap '1. Wine Version' once first." >&2
    exit 1
fi

for arch_exe in audio_x64.exe audio_x86.exe; do
    echo "=== Running $arch_exe on phone ==="
    adb shell "run-as $PKG sh -c '
W=$WINE_DIR
export HOME=/data/user/0/$PKG/files/home
export TMPDIR=/data/user/0/$PKG/files/tmp
export WINEPREFIX=/data/user/0/$PKG/files/wineprefix
export WINESERVER=\$W/arm64-v8a/bin/wineserver
export WINEDLLPATH=\$W/arm64-v8a/lib/wine/aarch64-windows:\$W/arm64-v8a/lib/wine/i386-windows:\$W/arm64-v8a/lib/wine/aarch64-unix
export LD_LIBRARY_PATH=\$W/arm64-v8a/lib/wine/aarch64-unix:\$W/arm64-v8a/lib
export WINEDEBUG=+aaudio,+err
cp /data/local/tmp/$arch_exe \$HOME/$arch_exe
\$W/arm64-v8a/bin/wine \$HOME/$arch_exe
'"
done
