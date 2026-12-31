#!/bin/bash
# FFmpeg for the Vita with Bink alone (WSL + vitasdk): bash vita/video/ffmpeg.sh <ffmpeg-x.y.tar.xz>
#   -> ~/iris_ffmpeg/{include,lib}, a static LGPL 2.1+ build. The one in vitasdk has no Bink decoder.
# pthreads stay on: pictures are taken from a pool on one thread and given back on another.
# Same target options as vitasdk's own recipe (vitasdk/packages, ffmpeg/VITABUILD); what is enabled differs.
# The PC's compiler would only build table generators, which this configuration does not use, but configure insists on
# one that finds the C headers: the console's stands in, so that WSL needs no libc6-dev.
# FFmpeg writes its options through int pointers into fields of enum type, which the console's compiler makes one byte
# wide: -fno-short-enums, here and for what includes its headers (video_vita.c).
set -e -o pipefail
A=$(realpath "$1"); export VITASDK=${VITASDK:-/usr/local/vitasdk}; P=${P:-$HOME/iris_ffmpeg}; T=$P/src
mkdir -p $T; cd $T; D=$(tar tf "$A" | head -1 | cut -d/ -f1); [ -d $D ] || tar xf "$A"; mkdir -p obj; cd obj
[ -f config.h ] || ../$D/configure --prefix=$P --enable-cross-compile --cross-prefix=$VITASDK/bin/arm-vita-eabi- \
    --host-cc=$VITASDK/bin/arm-vita-eabi-gcc --arch=armv7-a --cpu=cortex-a9 --target-os=none --disable-runtime-cpudetect --disable-armv5te --disable-armv6t2 \
    --enable-static --disable-shared --disable-programs --disable-doc --disable-debug --disable-network \
    --disable-everything --enable-demuxer=bink --enable-decoder=bink,binkaudio_dct,binkaudio_rdft \
    --disable-avdevice --disable-avfilter --enable-pthreads --disable-iconv --disable-zlib --disable-bzlib --disable-lzma \
    --extra-cflags='-std=gnu11 -O2 -fno-short-enums -ftree-vectorize -fomit-frame-pointer -D_BSD_SOURCE -ffunction-sections -fdata-sections -Wno-error=implicit-function-declaration -Wno-error=int-conversion -Wno-error=incompatible-pointer-types'
grep -E 'CONFIG_BINK(_DECODER|AUDIO_DCT_DECODER|_DEMUXER) ' config_components.h; grep -E '^#define (FFMPEG_LICENSE|HAVE_NEON) ' config.h
make -j8 > make.log 2>&1 || { tail -20 make.log; exit 1; }; make install > /dev/null; ls -la $P/lib/*.a
