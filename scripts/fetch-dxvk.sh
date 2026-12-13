#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DL_DIR="$ROOT_DIR/build/dxvk"
OUT_DIR="$ROOT_DIR/out/dxvk"
DXVK_VERSION="${DXVK_VERSION:-}"

for cmd in curl python3 tar; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "ERROR: Missing required tool: $cmd" >&2
        exit 1
    fi
done

mkdir -p "$DL_DIR" "$OUT_DIR"

if [[ -n "$DXVK_VERSION" ]]; then
    URL="https://github.com/doitsujin/dxvk/releases/download/v${DXVK_VERSION#v}/dxvk-${DXVK_VERSION#v}.tar.gz"
    TAR_NAME="dxvk-${DXVK_VERSION#v}.tar.gz"
else
    echo "=== Resolving latest DXVK release from GitHub ==="
    META_JSON="$(curl -fsSL https://api.github.com/repos/doitsujin/dxvk/releases/latest)"
    URL="$(printf '%s' "$META_JSON" | python3 -c '
import json, sys
data = json.load(sys.stdin)
for a in data.get("assets", []):
    name = a.get("name", "")
    if name.startswith("dxvk-") and name.endswith(".tar.gz") and "native" not in name:
        print(a["browser_download_url"])
        break
')"
    if [[ -z "$URL" ]]; then
        echo "ERROR: Could not find dxvk-*.tar.gz in latest GitHub release." >&2
        exit 1
    fi
    TAR_NAME="$(basename "$URL")"
fi

TAR_PATH="$DL_DIR/$TAR_NAME"
if [[ ! -f "$TAR_PATH" ]]; then
    echo "=== Downloading $TAR_NAME ==="
    curl -fL "$URL" -o "$TAR_PATH"
else
    echo "=== Using cached $TAR_PATH ==="
fi

EXTRACT_DIR="$DL_DIR/extracted"
rm -rf "$EXTRACT_DIR" "$OUT_DIR/x64" "$OUT_DIR/x32"
mkdir -p "$EXTRACT_DIR" "$OUT_DIR/x64" "$OUT_DIR/x32"

tar -xzf "$TAR_PATH" -C "$EXTRACT_DIR" --strip-components=1
cp -a "$EXTRACT_DIR/x64/"*.dll "$OUT_DIR/x64/"
cp -a "$EXTRACT_DIR/x32/"*.dll "$OUT_DIR/x32/"

echo "=== DXVK DLLs ready in $OUT_DIR ==="
ls -lh "$OUT_DIR/x64" "$OUT_DIR/x32"
