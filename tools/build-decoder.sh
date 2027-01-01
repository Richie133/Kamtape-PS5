#!/usr/bin/env bash
# Build only local demux and decoding support. KamTape's own curl client does all I/O.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
rev=3a0867c2bfda4a4d4309ca1a8cbdc6175e67f587 # FFmpeg n7.1.5
dir="$root/.deps/ffmpeg"
prefix="$dir/install"
key="$rev $(sha256sum < "$0" | cut -d ' ' -f1)"
if [[ -f "$prefix/.built" && $(cat "$prefix/.built") == "$key" ]]; then exit 0; fi
export PS5_PAYLOAD_SDK="$root/.deps/native/ps5-payload-sdk"
mkdir -p "$dir"
cd "$dir"
if [[ ! -d source/.git ]]; then
    git init -q source
fi
git -C source fetch -q --depth=1 https://github.com/FFmpeg/FFmpeg.git "$rev"
git -C source checkout -q --detach "$rev"
rm -rf obj install
mkdir obj
cd obj
../source/configure --prefix="$prefix" --enable-cross-compile --target-os=freebsd --arch=x86_64 \
    --cc="$PS5_PAYLOAD_SDK/bin/prospero-clang" --ar=llvm-ar --ranlib=llvm-ranlib --nm=llvm-nm-18 \
    --enable-static --disable-shared --enable-pic --disable-autodetect --disable-asm --disable-iconv \
    --disable-doc --disable-programs --disable-debug --disable-network --disable-everything \
    --disable-avdevice --disable-avfilter --disable-postproc --disable-pthreads \
    --enable-demuxer=mov,matroska,flv --enable-parser=h264,vp8,vp9,aac,mpegaudio,opus,vorbis \
    --enable-decoder=h264,vp8,vp9,flv,aac,mp3,mp3float,opus,vorbis \
    --extra-cflags="-ffunction-sections -fdata-sections" || { tail -100 ffbuild/config.log; exit 1; }
make -j"${BUILD_JOBS:-2}" install-libs install-headers
echo "$key" > "$prefix/.built"
