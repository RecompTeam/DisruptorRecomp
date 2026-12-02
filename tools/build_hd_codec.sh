#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
platform=${1:?Usage: sh tools/build_hd_codec.sh windows-x64 or linux-x64}
case "$platform" in windows-x64|linux-x64) ;; *) exit 2 ;; esac
cache="$root/build/hd-codec/sources"
out="$root/build/hd-codec/$platform/hd-codec"
mkdir -p "$cache"

archive() {
    file=$1
    digest=$2
    url=$3
    if [ ! -f "$cache/$file" ]; then
        curl --fail --location --proto '=https' --retry 2 "$url" -o "$cache/$file.part"
        mv "$cache/$file.part" "$cache/$file"
    fi
    printf '%s  %s\n' "$digest" "$cache/$file" | sha256sum -c -
}

archive ffmpeg-9.1.tar.xz 1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433 \
    https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz
archive dav1d-1.5.5.tar.xz ca96b1d0ba3f01f55de7231d775892b64994ba061aaeeaaa4f662a390b3abf9e \
    https://download.videolan.org/pub/videolan/dav1d/1.5.5/dav1d-1.5.5.tar.xz

work=$(mktemp -d /tmp/disruptor-hd-codec.XXXXXXXX)
trap 'case "$work" in /tmp/disruptor-hd-codec.*) rm -rf -- "$work" ;; esac' EXIT
tar -xf "$cache/ffmpeg-9.1.tar.xz" -C "$work"
tar -xf "$cache/dav1d-1.5.5.tar.xz" -C "$work"
prefix="$work/prefix"
jobs=${DISRUPTOR_CODEC_JOBS:-8}
compiler=cc
cross=
ffcross=
if [ "$platform" = windows-x64 ]; then
    compiler=x86_64-w64-mingw32-gcc-win32
    cat > "$work/mingw.ini" <<'EOF'
[binaries]
c = 'x86_64-w64-mingw32-gcc-win32'
ar = 'x86_64-w64-mingw32-ar'
strip = 'x86_64-w64-mingw32-strip'
windres = 'x86_64-w64-mingw32-windres'
pkgconfig = 'pkg-config'
[host_machine]
system = 'windows'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
    cross="--cross-file=$work/mingw.ini"
    ffcross="--target-os=mingw32 --arch=x86_64 --cross-prefix=x86_64-w64-mingw32- --cc=$compiler --enable-cross-compile --disable-pthreads --enable-w32threads"
fi

meson setup "$work/dav-build" "$work/dav1d-1.5.5" $cross --prefix="$prefix" --libdir=lib \
    --buildtype=release -Ddefault_library=static -Denable_tests=false -Denable_tools=false
meson compile -C "$work/dav-build" -j "$jobs"
meson install -C "$work/dav-build"

cd "$work/ffmpeg-9.1"
export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
./configure $ffcross --prefix="$prefix" --libdir="$prefix/lib" \
    --disable-autodetect --disable-everything --disable-programs --disable-doc --disable-debug \
    --disable-network --disable-static --enable-shared --enable-pic \
    --disable-avdevice --disable-avfilter --disable-swresample \
    --enable-avcodec --enable-avformat --enable-avutil --enable-swscale \
    --enable-libdav1d --enable-decoder=libdav1d,h264 --enable-demuxer=mov \
    --enable-parser=av1,h264 --enable-bsf=av1_frame_merge,extract_extradata,h264_mp4toannexb \
    --pkg-config=pkg-config --extra-ldflags=-static-libgcc
make -j "$jobs"
make install

mkdir -p "$out"
if [ "$platform" = windows-x64 ]; then
    for lib in avcodec avformat avutil swscale; do
        cp "$prefix/bin/$lib-"*.dll "$out/"
    done
    "$compiler" -std=c11 -O2 -shared -static-libgcc -I"$prefix/include" -L"$prefix/lib" \
        "$root/src/game/movies/decoder_ffmpeg.c" -lavformat -lavcodec -lswscale -lavutil \
        -o "$out/DisruptorMovieDecoder.dll"
else
    for lib in avcodec avformat avutil swscale; do
        for file in "$prefix/lib/lib$lib.so."*; do
            [ -L "$file" ] && continue
            soname=$(readelf -d "$file" | sed -n 's/.*(SONAME).*\[\(.*\)\].*/\1/p')
            test -n "$soname"
            cp "$file" "$out/$soname"
            patchelf --set-rpath '$ORIGIN' "$out/$soname"
        done
    done
    "$compiler" -std=gnu11 -O2 -shared -fPIC -fvisibility=hidden -I"$prefix/include" -L"$prefix/lib" \
        "$root/src/game/movies/decoder_ffmpeg.c" -lavformat -lavcodec -lswscale -lavutil \
        -Wl,-rpath,'$ORIGIN' -o "$out/libDisruptorMovieDecoder.so"
fi
cp "$work/ffmpeg-9.1/COPYING.LGPLv2.1" "$out/FFmpeg-LGPL-2.1.txt"
cp "$work/dav1d-1.5.5/COPYING" "$out/dav1d-LICENSE.txt"
cat > "$out/SOURCES.txt" <<'EOF'
FFmpeg 9.1 (LGPL 2.1 or later): https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz
dav1d 1.5.5 (BSD-2-Clause): https://download.videolan.org/pub/videolan/dav1d/1.5.5/dav1d-1.5.5.tar.xz
The exact build recipe and the adapter source are in tools/build_hd_codec.sh and src/game/movies/decoder_ffmpeg.c.
Distributors must provide the corresponding source and notices alongside the binaries.
EOF
du -h "$out"/*
tar -cf "$out/../hd-codec-sources.tar" -C "$cache" ffmpeg-9.1.tar.xz dav1d-1.5.5.tar.xz -C "$root" \
    tools/build_hd_codec.sh src/game/movies/decoder_api.h src/game/movies/decoder_ffmpeg.c
