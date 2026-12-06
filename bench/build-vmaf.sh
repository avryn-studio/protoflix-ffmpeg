#!/bin/sh
# The bench's own FFmpeg, to measure and never to ship (engine/ffmpeg/PLAN.md,
# step A): FFmpeg's decoders and filters, zimg for the exact reference
# tones, and Netflix's libvmaf for the VMAF score.
#
#   sh build-vmaf.sh <work folder> <install prefix>
#
# Needs: build-essential nasm pkg-config meson ninja-build xxd curl
# libzimg-dev, plus what FFmpeg's build.sh lists for its decoders.
# The libvmaf archive is checked against the sum Arch Linux publishes for it.
set -eu
VMAF=3.2.1
VMAF_SHA256=5df7386911bc15fd1ca783132528748d219768ae4fc5f8e0b61184f041648092
FFMPEG=8.1.3
FFMPEG_SHA256=7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3
WORK=${1:?usage: build-vmaf.sh <work> <prefix>}
PREFIX=${2:?usage: build-vmaf.sh <work> <prefix>}
JOBS=${JOBS:-4}
mkdir -p "$WORK"
cd "$WORK"

T=vmaf-$VMAF.tar.gz
[ -f "$T" ] || curl -fsSL --retry 5 -o "$T" "https://github.com/Netflix/vmaf/archive/v$VMAF/vmaf-$VMAF.tar.gz"
echo "$VMAF_SHA256  $T" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $T" >&2; exit 1; }
rm -rf "vmaf-$VMAF" && tar -xzf "$T"
meson setup "vmaf-$VMAF/libvmaf" vmaf-build --prefix="$PREFIX" --libdir=lib --buildtype=release \
	-Ddefault_library=static -Denable_tests=false -Denable_docs=false -Dbuilt_in_models=true >vmaf.log
ninja -C vmaf-build -j "$JOBS" >>vmaf.log
ninja -C vmaf-build install >>vmaf.log

F=ffmpeg-$FFMPEG.tar.xz
[ -f "$F" ] || curl -fsSL --retry 5 -o "$F" "https://ffmpeg.org/releases/$F"
echo "$FFMPEG_SHA256  $F" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $F" >&2; exit 1; }
rm -rf "ffmpeg-$FFMPEG" && tar -xJf "$F"
cd "ffmpeg-$FFMPEG"
PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig" ./configure --prefix="$PREFIX" --extra-version=banc \
	--pkg-config-flags=--static --extra-libs="-lstdc++ -lm" \
	--enable-gpl --enable-libvmaf --enable-libzimg --disable-doc --disable-ffplay >configure.log ||
	{ tail -20 ffbuild/config.log >&2; exit 1; }
make -j"$JOBS" >make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
make install >/dev/null
"$PREFIX/bin/ffmpeg" -hide_banner -filters 2>/dev/null | grep -E " libvmaf "
