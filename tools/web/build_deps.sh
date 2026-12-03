#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors
# 5.0 web version: the native libraries OnAir links, built for Emscripten (WebAssembly) into one prefix, with pkg-config files.
#   tools/web/build_deps.sh <prefix>
# Needs emsdk on the PATH (emcc, em++, emar, emranlib, emnm, emconfigure, emcmake), make, cmake, pkg-config, curl, git.
# Cache friendly: a library whose .pc file is already in <prefix> is skipped (CI caches the prefix).
# libusb (WebUSB back end), libhackrf (host/libhackrf), librtlsdr (osmocom rtl-sdr, patched for WebUSB, see below) and FFmpeg 8.0 (LGPL only, static, file protocol only, the same
# decoders and demuxers as tools/package/build_ffmpeg.sh). Radio libraries for SoapySDR, Hamlib, RFNM and Whisper are not built.
set -euo pipefail
PREFIX=${1:?usage: build_deps.sh <prefix>}
mkdir -p "$PREFIX"
PREFIX=$(cd "$PREFIX" && pwd)
LIBUSB_VER=1.0.29
HACKRF_TAG=v2024.02.1
RTLSDR_TAG=v2.0.2
FFMPEG_VER=8.0
JOBS=${DEPS_JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
export PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig:$PREFIX/share/pkgconfig"
export PKG_CONFIG_PATH=
export PKG_CONFIG_SYSROOT_DIR=

have() { [ -f "$PREFIX/lib/pkgconfig/$1.pc" ]; }

if have libusb-1.0; then
  echo "libusb: cached"
else
  echo "libusb $LIBUSB_VER: building"
  curl -fsSL --retry 5 --retry-all-errors -o "$WORK/libusb.tar.bz2" \
    "https://github.com/libusb/libusb/releases/download/v$LIBUSB_VER/libusb-$LIBUSB_VER.tar.bz2"
  mkdir "$WORK/libusb" && tar -xjf "$WORK/libusb.tar.bz2" -C "$WORK/libusb" --strip-components=1
  # libusb's WebUSB file includes <stdatomic.h> (libusbi.h) before the libc++ thread headers (proxying.h): clang 24 stdatomic.h
  # defines atomic_exchange as a macro, which breaks <atomic>. Including <thread> first parses libc++ before the macro.
  perl -0pi -e 's|#include "libusbi.h"|#include <thread>\n#include "libusbi.h"|' "$WORK/libusb/libusb/os/emscripten_webusb.cpp"
  grep -q "#include <thread>" "$WORK/libusb/libusb/os/emscripten_webusb.cpp" || { echo "libusb WebUSB include patch did not apply"; exit 1; }
  cd "$WORK/libusb"
  # configure's clock_gettime() probe links a plain executable, which emcc does not produce under that name ("checking for
  # clock_gettime... no"); musl always has it, so the cached answer is set (libusb 1.0.27 configure.ac, posix platform)
  ac_cv_func_clock_gettime=yes emconfigure ./configure --host=wasm32-unknown-emscripten --prefix="$PREFIX" --disable-shared --enable-static --with-pic \
    --disable-udev --disable-examples-build --disable-tests-build > "$WORK/libusb-configure.log" 2>&1 \
    || { tail -40 "$WORK/libusb-configure.log"; exit 1; }
  emmake make -j"$JOBS" > "$WORK/libusb-make.log" 2>&1 || { tail -40 "$WORK/libusb-make.log"; exit 1; }
  emmake make install > "$WORK/libusb-install.log" 2>&1
  cd "$PREFIX"
fi

if have libhackrf; then
  echo "libhackrf: cached"
else
  echo "libhackrf $HACKRF_TAG: building"
  git clone -q --depth 1 --branch "$HACKRF_TAG" https://github.com/greatscottgadgets/hackrf.git "$WORK/hackrf"
  # FindUSB1 looks libusb up through pkg-config paths, which the Emscripten toolchain file (find root path ONLY) rejects: give them
  test -f "$PREFIX/include/libusb-1.0/libusb.h" && test -f "$PREFIX/lib/libusb-1.0.a" || { echo "libusb is not installed in $PREFIX"; exit 1; }
  emcmake cmake -S "$WORK/hackrf/host/libhackrf" -B "$WORK/hackrf-build" -G "Unix Makefiles" \
    -DLIBUSB_INCLUDE_DIR="$PREFIX/include/libusb-1.0" -DLIBUSB_LIBRARIES="$PREFIX/lib/libusb-1.0.a" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" -DBUILD_SHARED_LIBS=OFF \
    -DINSTALL_UDEV_RULES=OFF > "$WORK/hackrf-configure.log" 2>&1 || { tail -40 "$WORK/hackrf-configure.log"; exit 1; }
  cmake --build "$WORK/hackrf-build" -j"$JOBS" > "$WORK/hackrf-build.log" 2>&1 || { tail -40 "$WORK/hackrf-build.log"; exit 1; }
  cmake --install "$WORK/hackrf-build" > "$WORK/hackrf-install.log" 2>&1
fi
# libhackrf's CMake always adds a SHARED target next to the static one, whatever BUILD_SHARED_LIBS says. Under Emscripten that is a
# wasm side module, and -lhackrf picks it before libhackrf.a: the app then wants libhackrf.so at run time ("404 libhackrf.so") and never
# starts. Keep only the static library.
rm -f "$PREFIX"/lib/libhackrf.so*

# librtlsdr, static: its six C files compiled directly (its CMake builds the command-line tools too). WebUSB cannot cancel a transfer
# that waits for data, which rtlsdr_read_async's stop relies on: the patch below makes the callback stop resubmitting once the stream is
# stopping (that transfer is then done), and the stop loop wait for the transfers still in flight, which come back with the next data
# (the stick streams until it is closed), instead of freeing them under the browser. The app takes the functions from this library
# (core/src/codec/wasm_libs.cpp: dlopen of librtlsdr in the browser).
if have librtlsdr; then
  echo "librtlsdr: cached"
else
  echo "librtlsdr $RTLSDR_TAG: building"
  git clone -q --depth 1 --branch "$RTLSDR_TAG" https://github.com/osmocom/rtl-sdr.git "$WORK/rtlsdr"
  R="$WORK/rtlsdr/src/librtlsdr.c"
  perl -0pi -e 's/static void LIBUSB_CALL _libusb_callback\(struct libusb_transfer \*xfer\)\n\{/static void LIBUSB_CALL _libusb_callback_orig(struct libusb_transfer *xfer)\n{/' "$R"
  perl -0pi -e 's/(\nint rtlsdr_wait_async\()/\n\/* OnAir web build: a transfer not resubmitted is marked done (CANCELLED), and nothing is resubmitted once stopping *\/\nstatic void LIBUSB_CALL _libusb_callback(struct libusb_transfer *xfer)\n{\n\trtlsdr_dev_t *dev = (rtlsdr_dev_t *)xfer->user_data;\n\tif (RTLSDR_RUNNING != dev->async_status) { xfer->status = LIBUSB_TRANSFER_CANCELLED; return; }\n\t_libusb_callback_orig(xfer);\n\tif (LIBUSB_TRANSFER_COMPLETED != xfer->status) xfer->status = LIBUSB_TRANSFER_CANCELLED;\n}\n$1/' "$R"
  perl -0pi -e 's/\t\t\t\t\tif \(r < 0\)\n\t\t\t\t\t\tcontinue;\n\n\t\t\t\t\tnext_status = RTLSDR_CANCELING;/\t\t\t\t\t(void)r; \/* OnAir web build: not cancelled, still in flight: wait for it *\/\n\t\t\t\t\tnext_status = RTLSDR_CANCELING;/' "$R"
  grep -q "_libusb_callback_orig(xfer);" "$R" && grep -q "still in flight: wait for it" "$R" || { echo "librtlsdr WebUSB patch did not apply"; exit 1; }
  mkdir -p "$WORK/rtlsdr-obj" "$PREFIX/include" "$PREFIX/lib/pkgconfig"
  for f in librtlsdr tuner_e4k tuner_fc0012 tuner_fc0013 tuner_fc2580 tuner_r82xx; do
    emcc -O2 -pthread -Drtlsdr_STATIC -I"$WORK/rtlsdr/include" -I"$PREFIX/include/libusb-1.0" -c "$WORK/rtlsdr/src/$f.c" -o "$WORK/rtlsdr-obj/$f.o" -w
  done
  emar rcs "$PREFIX/lib/librtlsdr.a" "$WORK"/rtlsdr-obj/*.o
  cp "$WORK/rtlsdr/include/rtl-sdr.h" "$WORK/rtlsdr/include/rtl-sdr_export.h" "$PREFIX/include/"
  printf 'prefix=%s\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\n\nName: librtlsdr\nDescription: rtl-sdr (WebUSB patched)\nVersion: 2.0.2\nRequires: libusb-1.0\nLibs: -L${libdir} -lrtlsdr\nCflags: -I${includedir} -Drtlsdr_STATIC\n' "$PREFIX" > "$PREFIX/lib/pkgconfig/librtlsdr.pc"
fi

# libairspy (Airspy R2 / Mini) and libairspyhf (Airspy HF+), BSD-3-Clause, static, compiled directly. The same WebUSB stop problem as
# librtlsdr: their stop switched the radio off first and then cancelled the transfers still waiting for data, which WebUSB cannot do,
# and closing freed them under the browser. Patched: the stop waits (up to 3 s) for every transfer to come back while the radio still
# streams; a transfer that is not resubmitted counts as come back.
build_airspy() {   # name repo src-subdir pkgname files...
  local name=$1 repo=$2 sub=$3; shift 3
  git clone -q "https://github.com/airspy/$repo.git" "$WORK/$name"
  local src="$WORK/$name/$sub"
  perl -pi -e 's/\r\n/\n/' "$src"/*.c "$src"/*.h
  if [ "$name" = libairspy ]; then
    perl -0pi -e '
      s/(\tuint32_t transfer_count;\n)/$1\tvolatile int web_done;\n/;
      s/(\tif \(!device->streaming \|\| device->stop_requested\)\n\t\{\n)(\t\treturn;)/$1\t\tdevice->web_done++;\n$2/;
      s/(\t\tif \(libusb_submit_transfer\(usb_transfer\) != 0\)\n\t\t\{\n)(\t\t\tdevice->streaming = false;)/$1\t\t\tdevice->web_done++;\n$2/;
      s/(\telse\n\t\{\n)(\t\tdevice->streaming = false;\n\t\}\n\}\n)/$1\t\tdevice->web_done++;\n$2/;
      s/(device->streaming = true;)/$1 device->web_done = 0;/;
      s/(device->stop_requested = true;\n)(\s*)(result1 = airspy_set_receiver_mode)/$1$2\{ struct timeval wt = { 0, 10000 }; int wi; for (wi = 0; wi < 300 && device->web_done < (int)device->transfer_count; wi++) libusb_handle_events_timeout_completed(device->usb_context, &wt, NULL); }\n$2$3/;
    ' "$src/airspy.c"
    [ "$(grep -c web_done "$src/airspy.c")" -ge 6 ] || { echo "libairspy WebUSB patch did not apply"; exit 1; }
  else
    perl -0pi -e 's/(device->stop_requested = true;\n)(\s*)(result1 = airspyhf_set_receiver_mode)/$1$2\{ struct timeval wt = { 0, 10000 }; int wi; for (wi = 0; wi < 300 && device->transfer_live > 0; wi++) libusb_handle_events_timeout_completed(device->usb_context, &wt, NULL); }\n$2$3/' "$src/airspyhf.c"
    grep -q "transfer_live > 0; wi++" "$src/airspyhf.c" || { echo "libairspyhf WebUSB patch did not apply"; exit 1; }
  fi
  mkdir -p "$WORK/$name-obj" "$PREFIX/include/$name"
  for f in "$@"; do emcc -O2 -pthread -I"$src" -I"$PREFIX/include/libusb-1.0" -c "$src/$f.c" -o "$WORK/$name-obj/$f.o" -w; done
  emar rcs "$PREFIX/lib/$name.a" "$WORK/$name-obj"/*.o
  cp "$src"/*.h "$PREFIX/include/$name/"
  printf 'prefix=%s\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\n\nName: %s\nDescription: %s (WebUSB patched)\nVersion: 1\nRequires: libusb-1.0\nLibs: -L${libdir} -l%s\nCflags: -I${includedir}/%s\n' "$PREFIX" "$name" "$name" "${name#lib}" "$name" > "$PREFIX/lib/pkgconfig/$name.pc"
}
if have libairspy; then echo "libairspy: cached"; else echo "libairspy: building"; build_airspy libairspy airspyone_host libairspy/src airspy iqconverter_float iqconverter_int16; fi
if have libairspyhf; then echo "libairspyhf: cached"; else echo "libairspyhf: building"; build_airspy libairspyhf airspyhf libairspyhf/src airspyhf iqbalancer; fi

if have libavcodec; then
  echo "FFmpeg $FFMPEG_VER: cached"
else
  echo "FFmpeg $FFMPEG_VER: building (static, file protocol only)"
  curl -fsSL --retry 5 --retry-all-errors -o "$WORK/ffmpeg.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VER.tar.xz"
  tar -xf "$WORK/ffmpeg.tar.xz" -C "$WORK"
  mkdir "$WORK/ffmpeg-build" && cd "$WORK/ffmpeg-build"
  # the same configuration as tools/package/build_ffmpeg.sh, for WebAssembly: static libraries, no assembler, file protocol only
  emconfigure "$WORK/ffmpeg-$FFMPEG_VER/configure" --prefix="$PREFIX" \
    --enable-cross-compile --target-os=none --arch=x86_32 --disable-asm \
    --cc=emcc --cxx=em++ --ar=emar --ranlib=emranlib --nm=emnm \
    --disable-shared --enable-static --enable-pic \
    --disable-programs --disable-doc --disable-debug --disable-stripping --disable-autodetect \
    --disable-avdevice --disable-avfilter --disable-network \
    --disable-everything \
    --enable-protocol=file \
    --enable-demuxer=mpegts,mpegps,mov,flv,matroska,avi,ogg,wav,mp3,flac,aac,ac3,image2,image2pipe,mjpeg,png_pipe,jpeg_pipe,bmp_pipe,webp_pipe,ppm_pipe,pgm_pipe \
    --enable-muxer=mpegts,hls,mp4 \
    --enable-parser=h264,hevc,mpegvideo,mpegaudio,aac,aac_latm,ac3,dvbsub,cavsvideo,vp8,vp9,mpeg4video,mjpeg,vorbis,opus,flac \
    --enable-decoder=h264,hevc,mpeg2video,mp2,mp2float,mp3,mp3float,ac3,eac3,aac,aac_latm,dvbsub,cavs,vp8,vp9,mpeg1video,mpeg4,h263,msmpeg4v3,mjpeg,png,bmp,ppm,pgm,webp,gif,vorbis,opus,flac,alac,wmav2,pcm_s16le,pcm_s24le,pcm_s32le,pcm_f32le,pcm_u8 \
    --enable-encoder=mpeg2video,mp2,aac,ac3 \
    --enable-bsf=h264_mp4toannexb,hevc_mp4toannexb,aac_adtstoasc,extract_extradata,null,setts,dts2pts \
    > "$WORK/ffmpeg-configure.log" 2>&1 || { tail -40 "$WORK/ffmpeg-configure.log"; exit 1; }
  # licence guard, as build_ffmpeg.sh: LGPL only
  if grep -E '^#define (CONFIG_GPL|CONFIG_VERSION3|CONFIG_NONFREE) 1' config.h; then
    echo "FFmpeg was configured with GPL/version3/nonfree options: not allowed"; exit 1
  fi
  emmake make -j"$JOBS" > "$WORK/ffmpeg-make.log" 2>&1 || { tail -40 "$WORK/ffmpeg-make.log"; exit 1; }
  emmake make install > "$WORK/ffmpeg-install.log" 2>&1
  cd "$PREFIX"
fi

for m in libusb-1.0 libhackrf libavformat libavcodec libavutil libswscale libswresample; do
  have "$m" || { echo "missing $PREFIX/lib/pkgconfig/$m.pc"; exit 1; }
done
echo "web deps in $PREFIX:"
ls "$PREFIX/lib/pkgconfig"/*.pc
