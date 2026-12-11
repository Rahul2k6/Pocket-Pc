#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC_CACHE="$ROOT_DIR/build/deps-src"
BUILD_ROOT="$ROOT_DIR/build/deps-build"
DEPS_DIR="$ROOT_DIR/out/ndk-deps"

ANDROID_HOME="${ANDROID_HOME:-$HOME/Android/Sdk}"
NDK_DIR="${NDK_DIR:-$ANDROID_HOME/ndk/30.0.16248370}"
API_LEVEL="${API_LEVEL:-28}"
JOBS="${JOBS:-$(nproc)}"
NDK_BIN="$NDK_DIR/toolchains/llvm/prebuilt/linux-x86_64/bin"

export CC="$NDK_BIN/aarch64-linux-android${API_LEVEL}-clang"
export CXX="$NDK_BIN/aarch64-linux-android${API_LEVEL}-clang++"
export AR="$NDK_BIN/llvm-ar"
export RANLIB="$NDK_BIN/llvm-ranlib"
export STRIP="$NDK_BIN/llvm-strip"
export CC_FOR_BUILD="/usr/bin/clang"
export CFLAGS_FOR_BUILD="-O2"
export LDFLAGS_FOR_BUILD=""
export CFLAGS="-O2 -fPIC -I$DEPS_DIR/include"
export CPPFLAGS="-I$DEPS_DIR/include"
export LDFLAGS="-L$DEPS_DIR/lib -Wl,-rpath-link,$DEPS_DIR/lib"
export PKG_CONFIG_PATH=""
export PKG_CONFIG_LIBDIR="$DEPS_DIR/lib/pkgconfig:$DEPS_DIR/share/pkgconfig"
export ac_cv_func_malloc_0_nonnull=yes

check_prereqs() {
    local missing=0
    for cmd in meson ninja make python3 pkg-config curl tar xz; do
        if ! command -v "$cmd" >/dev/null 2>&1; then
            echo "ERROR: Missing command: $cmd" >&2
            missing=1
        fi
    done
    if [[ ! -x "$CC" ]]; then
        echo "ERROR: Missing NDK compiler: $CC" >&2
        missing=1
    fi
    if [[ "$missing" -ne 0 ]]; then
        echo "Install missing build tools first (e.g. sudo pacman -S meson ninja)" >&2
        exit 1
    fi
}

# Fetch latest matching .tar.xz (or .tar.gz) from an Apache/directory index URL
fetch_latest() {
    local base_url="$1"
    local regex="$2"
    local filename
    filename="$(curl -fsSL "$base_url" | grep -oE "$regex" | sort -V | tail -n 1)"
    if [[ -z "$filename" ]]; then
        echo "ERROR: Could not find package matching '$regex' at $base_url" >&2
        exit 1
    fi
    local dest="$SRC_CACHE/$filename"
    if [[ ! -f "$dest" ]]; then
        echo "Downloading $base_url$filename ..." >&2
        curl -fL --retry 3 -o "$dest.tmp" "$base_url$filename"
        mv "$dest.tmp" "$dest"
    fi
    echo "$dest"
}

extract_pkg() {
    local tarball="$1"
    local name="$2"
    local work="$BUILD_ROOT/$name"
    rm -rf "$work"
    mkdir -p "$work"
    tar -xf "$tarball" -C "$work" --strip-components=1
    echo "$work"
}

build_autotools() {
    local name="$1"
    local tarball="$2"
    shift 2
    local stamp="$BUILD_ROOT/.done_$name"
    if [[ -f "$stamp" ]]; then
        echo "=== Skipping $name (already built) ==="
        return
    fi

    echo "=== Building $name ==="
    local work
    work="$(extract_pkg "$tarball" "$name")"
    cd "$work"

    # Android Bionic includes pthreads in libc; avoid linking -lpthread
    if [[ -f configure ]]; then
        sed -i 's/XTHREADLIB=-lpthread/XTHREADLIB=/g; s/XTHREADLIB="-lpthread"/XTHREADLIB=""/g' configure
    fi

    ./configure \
        --host=aarch64-linux-android \
        --prefix="$DEPS_DIR" \
        --enable-shared \
        --disable-static \
        "$@"

    make -j"$JOBS"
    make install
    touch "$stamp"
}

write_meson_cross_file() {
    local file="$BUILD_ROOT/meson-android-arm64.ini"
    cat > "$file" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = '$AR'
strip = '$STRIP'
pkg-config = 'pkg-config'

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF
    echo "$file"
}

build_xorgproto() {
    local name="xorgproto"
    local stamp="$BUILD_ROOT/.done_$name"
    if [[ -f "$stamp" ]]; then
        echo "=== Skipping $name (already built) ==="
        return
    fi

    local tarball
    tarball="$(fetch_latest "https://xorg.freedesktop.org/archive/individual/proto/" 'xorgproto-[0-9]+\.[0-9]+(\.[0-9]+)?\.tar\.xz')"
    echo "=== Building $name ==="
    local work
    work="$(extract_pkg "$tarball" "$name")"
    local cross_file
    cross_file="$(write_meson_cross_file)"

    if [[ -f "$work/meson.build" ]]; then
        meson setup "$work/_build" "$work" \
            --cross-file "$cross_file" \
            --prefix="$DEPS_DIR" \
            -Dlegacy=true
        ninja -C "$work/_build" -j"$JOBS"
        ninja -C "$work/_build" install
    else
        cd "$work"
        ./configure --host=aarch64-linux-android --prefix="$DEPS_DIR"
        make -j"$JOBS" install
    fi
    touch "$stamp"
}

check_prereqs
mkdir -p "$SRC_CACHE" "$BUILD_ROOT" "$DEPS_DIR"

XORG_PROTO="https://xorg.freedesktop.org/archive/individual/proto/"
XORG_LIB="https://xorg.freedesktop.org/archive/individual/lib/"
XORG_UTIL="https://xorg.freedesktop.org/archive/individual/util/"
FREETYPE_URL="https://download.savannah.gnu.org/releases/freetype/"

build_autotools "util-macros" "$(fetch_latest "$XORG_UTIL" 'util-macros-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')"
build_xorgproto
build_autotools "xtrans" "$(fetch_latest "$XORG_LIB" 'xtrans-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')"
build_autotools "libXau" "$(fetch_latest "$XORG_LIB" 'libXau-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')"
build_autotools "xcb-proto" "$(fetch_latest "$XORG_PROTO" 'xcb-proto-[0-9]+\.[0-9]+(\.[0-9]+)?\.tar\.xz')"
build_autotools "libxcb" "$(fetch_latest "$XORG_LIB" 'libxcb-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --disable-devel-docs --without-doxygen
build_autotools "libX11" "$(fetch_latest "$XORG_LIB" 'libX11-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --disable-malloc0returnsnull --disable-specs --without-xmlto --without-fop --without-xsltproc \
    --enable-unix-transport --enable-tcp-transport --enable-ipv6
build_autotools "libXext" "$(fetch_latest "$XORG_LIB" 'libXext-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --disable-malloc0returnsnull --disable-specs --without-xmlto --without-fop
build_autotools "libXfixes" "$(fetch_latest "$XORG_LIB" 'libXfixes-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')"
build_autotools "libXrender" "$(fetch_latest "$XORG_LIB" 'libXrender-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --disable-malloc0returnsnull
build_autotools "libXrandr" "$(fetch_latest "$XORG_LIB" 'libXrandr-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --disable-malloc0returnsnull
build_autotools "libXcursor" "$(fetch_latest "$XORG_LIB" 'libXcursor-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')"
build_autotools "libXi" "$(fetch_latest "$XORG_LIB" 'libXi-[0-9]+\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --disable-malloc0returnsnull --disable-specs --without-xmlto --without-asciidoc
build_autotools "freetype" "$(fetch_latest "$FREETYPE_URL" 'freetype-2\.[0-9]+\.[0-9]+\.tar\.xz')" \
    --with-zlib=yes --without-bzip2 --without-png --without-harfbuzz --without-brotli

echo "=== All NDK X11 & FreeType dependencies built in $DEPS_DIR ==="
ls -la "$DEPS_DIR/lib" | head -n 40
