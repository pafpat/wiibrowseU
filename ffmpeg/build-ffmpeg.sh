#!/bin/sh
# FFmpeg reduit aux decodeurs audio AAC, MP3, Opus et Vorbis, en LGPL 2.1 (aucune option --enable-gpl ni --enable-nonfree).
# Source non modifiee : ffmpeg-8.1.4.tar.xz (https://ffmpeg.org/releases/). Lancer dans MSYS2 : sh ffmpeg/build-ffmpeg.sh
cd "$(dirname "$0")" || exit 1
here=$(pwd)
export DEVKITPRO=/opt/devkitpro
[ -d ffmpeg-8.1.4 ] || tar xf ffmpeg-8.1.4.tar.xz || exit 1
mkdir -p obj && cd obj || exit 1
../ffmpeg-8.1.4/configure --prefix="$here/out" --enable-cross-compile \
    --cross-prefix="$DEVKITPRO/devkitPPC/bin/powerpc-eabi-" --arch=ppc --cpu=750 --target-os=none \
    --disable-everything --disable-autodetect --disable-programs --disable-doc --disable-network \
    --disable-avdevice --disable-avfilter --disable-avformat --disable-swscale --enable-swresample \
    --disable-pthreads --disable-runtime-cpudetect --disable-debug --enable-decoder=aac,mp3float,opus,vorbis --enable-parser=aac,mpegaudio \
    --extra-cflags="-mcpu=750 -meabi -mhard-float -ffunction-sections -fdata-sections -D__WIIU__ -D__WUT__" \
    --extra-ldflags="-mcpu=750 -meabi -mhard-float -specs=$DEVKITPRO/wut/share/wut.specs -L$DEVKITPRO/wut/lib" \
    --extra-libs="-lwut -lm" || exit 1
make -j4 && make install
