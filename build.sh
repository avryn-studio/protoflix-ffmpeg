#!/bin/sh
# Builds ProtoFlix's FFmpeg: the pinned FFmpeg release, our filters and our
# patches. Run on the distribution it is for, with its build dependencies:
#   build-essential nasm pkg-config cmake meson ninja-build clang libx265-dev
#   libzimg-dev libva-dev libdrm-dev libmp3lame-dev libvorbis-dev libssl-dev
#   zlib1g-dev libass-dev
#   glslang-tools
# Chromaprint is built here, statically, with its own FFT: the distributions'
# is linked to their FFmpeg, which brought some 80 libraries along (X11,
# OpenCL, Cairo...) into the FFmpeg ProtoFlix ships (bundle.sh, 2026-11-09).
# dav1d (AV1) and x264 are built here too, statically, at versions newer than
# Debian 12's: dav1d 1.5 against 1.0, x264 of 2025 against 2022 (step G of
# PLAN.md, 2026-11-12). x265 stays Debian's: it makes only the iGPU's test.
# Each one is used by the server: x265 makes the HDR10 sample of the iGPU's
# startup test, chromaprint the audio fingerprints of intros and credits,
# zimg the HDR scaling, LAME and Vorbis music (tests). Only the parts of FFmpeg
# the server uses are built (components.sh). WebP and Opus are not linked
# (2026-11-13): FFmpeg decodes them itself. libass came back on 2026-12-10
# (the owner's choice, V2): styled ASS/SSA subtitles are burned in with their
# own fonts, the MKV's attachments; it brings FreeType, FriBidi, HarfBuzz and
# Fontconfig, the system's fonts being the fallback (fontconfig-config).
# OpenSSL gives the https of live TV (2026-11-14). It stays the system's
# (bundle.sh), updated by the distribution. FFmpeg takes OpenSSL 3 only with
# --enable-version3, so the FFmpeg we ship is under the GPL version 3 (the
# user's choice): ProtoFlix runs it as a separate program, its own licence
# does not change.
# Nvidia (2026-11-14): nv-codec-headers, headers only; FFmpeg opens the
# driver's libraries itself when a card is there (nvenc, NVDEC), so nothing
# is linked and nothing is bundled. scale_cuda is compiled to PTX by clang
# (--enable-cuda-llvm), without Nvidia's SDK. The 13.0 headers need a 570
# driver for NVENC (UHQ, temporal filter, lookahead level, AV1). Patch 0100
# builds NVENC a second time on the 11.1 API, h264_nvenc11 and hevc_nvenc11,
# which run from 470.57 on: the server takes them where the newer ones refuse
# the driver. CUDA and NVDEC load the same functions with both (2026-12-10).
# Vulkan (2026-11-24): Khronos' headers only, newer than Debian 12's; FFmpeg
# opens libvulkan.so.1 itself when it runs, so nothing is linked and nothing
# is bundled. The shaders of the Vulkan filters (scale_vulkan, ours) are
# compiled to SPIR-V here, by glslangValidator: no shader compiler in FFmpeg.
# The AMD iGPU's chain decodes, scales, maps tones and encodes through it.
#
#   sh build.sh <work folder> <install prefix>
#
# With DESTDIR set, it installs under DESTDIR (for bundle.sh), and the
# prefix stays the one the programs will run from.
#
# With CROSS set to a target triplet (aarch64-linux-gnu), it builds for that
# machine from this one: the triplet's gcc, g++ and pkg-config, and the
# libraries' -dev packages of that architecture (Debian multiarch). Some ten
# minutes on four cores where emulation took over an hour (as Pixel Server
# builds its own).
#
# The source archive is checked against its SHA-256 and against FFmpeg's
# release signature (ffmpeg-devel.asc, key FCF986EA15E6E293A5644F10B4322F04D67658D8)
# before anything is built: gpg and gpgv are needed too.
set -eu
# FFmpeg 9.1, its signed release archive (2026-11-28, the user's choice: its
# AAC encoder's nmr method, README). FFMPEG_COMMIT pins a branch head instead,
# when a point release's fixes cannot wait for its archive (FFmpeg's forge
# archive, its sum pinned, no signature; VERSION is then
# <next release>-dev-<commit>, as 9.0.3-dev-76c070a was on 2026-11-27).
FFMPEG_COMMIT=
VERSION=9.1
SHA256=1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433
# The key of FFmpeg's release signatures (also read by apps/ffmpeg-audio).
KEY=FCF986EA15E6E293A5644F10B4322F04D67658D8
HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${1:?usage: build.sh <work folder> <install prefix>}
PREFIX=${2:?usage: build.sh <work folder> <install prefix>}
JOBS=${JOBS:-4}
CROSS=${CROSS:-}
CMAKE_CROSS=""
FF_CROSS=""
if [ -n "$CROSS" ]; then
	CMAKE_CROSS="-DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=${CROSS%%-*} -DCMAKE_C_COMPILER=$CROSS-gcc -DCMAKE_CXX_COMPILER=$CROSS-g++"
	FF_CROSS="--enable-cross-compile --target-os=linux --arch=${CROSS%%-*} --cross-prefix=$CROSS- --pkg-config=$CROSS-pkg-config"
fi
# dav1d: the sum published with the release. x264 has no releases: a commit of
# its stable branch, as code.videolan.org archives it (sum taken 2026-11-12).
DAV1D=1.5.5
DAV1D_SHA256=ca96b1d0ba3f01f55de7231d775892b64994ba061aaeeaaa4f662a390b3abf9e
X264=b35605ace3ddf7c1a5d67a2eb553f034aef41d55
X264_SHA256=6eeb82934e69fd51e043bd8c5b0d152839638d1ce7aa4eea65a3fedcf83ff224
# Taken from the release page on 2026-11-09 (no other published sum for 1.6.2).
CHROMAPRINT=1.6.2
CHROMAPRINT_SHA256=d54ada62c16b2db396d3251ec54fc7a58909c163131a1cfcf7fa6407dbc14360
# Taken from the release on 2026-11-14 (no published sum or signature).
NVHEADERS=13.0.19.1
NVHEADERS_SHA256=eab9d02d461035a4baded23d4f2e2834e5b17934820b79cea45baaf0c85383eb
# Only its nvEncodeAPI.h, for the 11.1 copy of NVENC (patch 0100).
NVLEGACY=11.1.5.4
NVLEGACY_SHA256=3651b887e2ada1d71b579b3dea22a7fda74e44919cf70dcff79b5b17fadc2078
# GitHub's archive of the tag (sum taken 2026-11-24).
VKHEADERS=1.4.335
VKHEADERS_SHA256=8ee39bee575bdccc1ecacd0bdb26f181841de35d7409a3eca468c6b622daa2f1
# Intel's VA driver and what it goes with, x86-64 only (ADR 0054): the
# versions its release notes name, GitHub's archives of the tags (sums taken
# 2026-11-28).
LIBVA=2.24.1
LIBVA_SHA256=0b4a3649ee8d683b9cce2ef094df4fb039d276c0cef7e49337c43d3b297b9f42
GMMLIB=22.10.2
GMMLIB_SHA256=94d0038ef92bb65b86d08f004197c56f8d81f82f9ac7a25c202a88afd653a30b
IHD=26.3.5
IHD_SHA256=76f41c06cefc91d57e0b7d366b7a91b8420ec77939326491795f9fb26afca7e7
# QSV (oneVPL): the dispatcher and Intel's GPU runtime of the same quarter as
# the driver (2026-11-28, the user's choice): on an N100, h264_qsv in
# 'veryfast' encodes 5 to 7 % faster than h264_vaapi on the same block.
VPL=2.17.0
VPL_SHA256=4de3e2faf1e8307fb282e4a43f443191810f6a6b0a484fffa7995ba1c814c6ec
VPLRT=26.3.5
VPLRT_SHA256=92867a0f8c09d81419102a61713e9f98dfd2af3fc9c91c6f4fb6d0c784c8e442

# Hardening (security audit V1, zone 12.3, 2026-11-30), for FFmpeg and for
# every library built here: stack protector on functions with arrays,
# fortified libc calls (needs -O2 or more: all are built -O2 or -O3), stack
# clash probes, control-flow marks (CET on x86-64, BTI and PAC on arm64), and
# a read-only GOT resolved at start (RELRO, BIND_NOW). Not FFmpeg's
# --toolchain=hardened: it puts the protector on every function
# (-fstack-protector-all) and adds -fno-strict-overflow, without stack clash
# or CET. The CET and BTI marks are hints: the programs are not marked for
# their enforcement, as the assembly of FFmpeg, dav1d and x264 lacks them.
case ${CROSS:-$(uname -m)} in
x86_64*) CFI=-fcf-protection ;;
aarch64*) CFI=-mbranch-protection=standard ;;
*) CFI="" ;;
esac
HARDEN_CFLAGS="-fstack-protector-strong -fstack-clash-protection -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2 $CFI"
HARDEN_LDFLAGS="-Wl,-z,relro,-z,now"
# The dependencies read them from the environment (cmake, meson, x264's
# configure). FFmpeg's configure reads it too, and gets them again, said where
# it is called, by --extra-cflags and --extra-ldflags: twice changes nothing.
CFLAGS="$HARDEN_CFLAGS${CFLAGS:+ $CFLAGS}"
CXXFLAGS="$HARDEN_CFLAGS${CXXFLAGS:+ $CXXFLAGS}"
LDFLAGS="$HARDEN_LDFLAGS${LDFLAGS:+ $LDFLAGS}"
export CFLAGS CXXFLAGS LDFLAGS

mkdir -p "$WORK"
cd "$WORK"
CP=chromaprint-$CHROMAPRINT.tar.gz
[ -f "$CP" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$CP" "https://github.com/acoustid/chromaprint/releases/download/v$CHROMAPRINT/$CP"
echo "$CHROMAPRINT_SHA256  $CP" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $CP" >&2; exit 1; }
DEPS=$WORK/deps
rm -rf "chromaprint-$CHROMAPRINT" chromaprint-build "$DEPS"
tar -xzf "$CP"
cmake -S "chromaprint-$CHROMAPRINT" -B chromaprint-build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
	-DFFT_LIB=kissfft -DBUILD_TOOLS=OFF -DBUILD_TESTS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
	-DCMAKE_INSTALL_PREFIX="$DEPS" $CMAKE_CROSS >chromaprint.log
cmake --build chromaprint-build -j "$JOBS" >>chromaprint.log 2>&1 || { tail -20 chromaprint.log >&2; exit 1; }
DESTDIR= cmake --install chromaprint-build >>chromaprint.log

# dav1d, static, its assembly included (nasm on x86, NEON on ARM).
DV=dav1d-$DAV1D.tar.xz
[ -f "$DV" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$DV" "https://downloads.videolan.org/pub/videolan/dav1d/$DAV1D/$DV"
echo "$DAV1D_SHA256  $DV" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $DV" >&2; exit 1; }
rm -rf "dav1d-$DAV1D" dav1d-build
tar -xJf "$DV"
MESON_CROSS=""
if [ -n "$CROSS" ]; then
	cat >meson-cross.txt <<EOF
[binaries]
c = '$CROSS-gcc'
ar = '$CROSS-ar'
strip = '$CROSS-strip'
pkg-config = '$CROSS-pkg-config'
[host_machine]
system = 'linux'
cpu_family = '${CROSS%%-*}'
cpu = '${CROSS%%-*}'
endian = 'little'
EOF
	MESON_CROSS="--cross-file meson-cross.txt"
fi
# shellcheck disable=SC2086
meson setup dav1d-build "dav1d-$DAV1D" --buildtype=release --default-library=static --prefix="$DEPS" --libdir=lib \
	-Denable_tools=false -Denable_tests=false $MESON_CROSS >dav1d.log 2>&1 || { tail -20 dav1d.log >&2; exit 1; }
DESTDIR= ninja -C dav1d-build -j "$JOBS" install >>dav1d.log 2>&1 || { tail -20 dav1d.log >&2; exit 1; }

# x264, static, 8 and 10 bits, without its command line program.
XT=x264-$X264.tar.bz2
[ -f "$XT" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$XT" "https://code.videolan.org/videolan/x264/-/archive/$X264/$XT"
echo "$X264_SHA256  $XT" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $XT" >&2; exit 1; }
rm -rf "x264-$X264"
tar -xjf "$XT"
X264_CROSS=""
[ -n "$CROSS" ] && X264_CROSS="--host=$CROSS --cross-prefix=$CROSS-"
# shellcheck disable=SC2086
(cd "x264-$X264" && ./configure --prefix="$DEPS" --enable-static --enable-pic --disable-cli --disable-opencl $X264_CROSS &&
	make -j"$JOBS" && DESTDIR= make install) >x264.log 2>&1 || { tail -20 x264.log >&2; exit 1; }
# nv-codec-headers: a pkg-config file and headers, into $DEPS.
NV=nv-codec-headers-$NVHEADERS.tar.gz
[ -f "$NV" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$NV" "https://github.com/FFmpeg/nv-codec-headers/releases/download/n$NVHEADERS/$NV"
echo "$NVHEADERS_SHA256  $NV" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $NV" >&2; exit 1; }
rm -rf "nv-codec-headers-$NVHEADERS"
tar -xzf "$NV"
(cd "nv-codec-headers-$NVHEADERS" && DESTDIR= make PREFIX="$DEPS" install) >nvheaders.log 2>&1 || { tail -5 nvheaders.log >&2; exit 1; }
NVL=nv-codec-headers-$NVLEGACY.tar.gz
[ -f "$NVL" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$NVL" "https://github.com/FFmpeg/nv-codec-headers/releases/download/n$NVLEGACY/$NVL"
echo "$NVLEGACY_SHA256  $NVL" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $NVL" >&2; exit 1; }
rm -rf "nv-codec-headers-$NVLEGACY"
tar -xzf "$NVL"
mkdir -p "$DEPS/include/ffnvcodec11"
cp "nv-codec-headers-$NVLEGACY/include/ffnvcodec/nvEncodeAPI.h" "$DEPS/include/ffnvcodec11/"
# Vulkan-Headers: headers only, into $DEPS/include.
VH=Vulkan-Headers-$VKHEADERS.tar.gz
[ -f "$VH" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$VH" "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v$VKHEADERS.tar.gz"
echo "$VKHEADERS_SHA256  $VH" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $VH" >&2; exit 1; }
rm -rf "Vulkan-Headers-$VKHEADERS"
tar -xzf "$VH"
mkdir -p "$DEPS/include"
cp -r "Vulkan-Headers-$VKHEADERS/include/vulkan" "Vulkan-Headers-$VKHEADERS/include/vk_video" "$DEPS/include/"
for l in dav1d x264; do
	[ -f "$DEPS/lib/lib$l.a" ] || { echo "lib$l.a absente de $DEPS/lib" >&2; exit 1; }
done
# Intel's VA driver (iHD), with the libva and gmmlib it goes with (ADR 0054),
# on x86-64 only: Ubuntu 26.04's 26.1.2 mapped tones black and offered no AV1
# on an N100 where 26.3.5 does both (2026-11-28). Shared, into $DEPS: FFmpeg
# links this libva, bundle.sh carries it, gmmlib and lib/dri/iHD_drv_video.so.
# libva's own folder of drivers stays the system's: the server points it at
# ours first (LIBVA_DRIVERS_PATH), then at the system's (AMD's Mesa).
# The non-free kernels give the encoder its bitrate control.
INTELVA=""
if [ -z "$CROSS" ] && [ "$(uname -m)" = x86_64 ]; then
	INTELVA="libva-$LIBVA.tar.gz gmmlib-$GMMLIB.tar.gz media-driver-$IHD.tar.gz libvpl-$VPL.tar.gz vpl-gpu-rt-$VPLRT.tar.gz"
	for a in "libva-$LIBVA.tar.gz https://github.com/intel/libva/archive/refs/tags/$LIBVA.tar.gz $LIBVA_SHA256" \
		"gmmlib-$GMMLIB.tar.gz https://github.com/intel/gmmlib/archive/refs/tags/intel-gmmlib-$GMMLIB.tar.gz $GMMLIB_SHA256" \
		"media-driver-$IHD.tar.gz https://github.com/intel/media-driver/archive/refs/tags/intel-media-$IHD.tar.gz $IHD_SHA256" \
		"libvpl-$VPL.tar.gz https://github.com/intel/libvpl/archive/refs/tags/v$VPL.tar.gz $VPL_SHA256" \
		"vpl-gpu-rt-$VPLRT.tar.gz https://github.com/intel/vpl-gpu-rt/archive/refs/tags/intel-onevpl-$VPLRT.tar.gz $VPLRT_SHA256"; do
		set -- $a
		[ -f "$1" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$1" "$2"
		echo "$3  $1" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $1" >&2; exit 1; }
	done
	rm -rf "libva-$LIBVA" "gmmlib-intel-gmmlib-$GMMLIB" "media-driver-intel-media-$IHD" libva-build gmmlib-build ihd-build
	tar -xzf "libva-$LIBVA.tar.gz" && tar -xzf "gmmlib-$GMMLIB.tar.gz" && tar -xzf "media-driver-$IHD.tar.gz"
	meson setup libva-build "libva-$LIBVA" --buildtype=release --prefix="$DEPS" --libdir=lib \
		-Ddriverdir=/usr/lib/x86_64-linux-gnu/dri:/usr/lib64/dri:/usr/lib/dri -Dwith_x11=no -Dwith_glx=no -Dwith_wayland=no \
		>libva.log 2>&1 || { tail -20 libva.log >&2; exit 1; }
	DESTDIR= ninja -C libva-build -j "$JOBS" install >>libva.log 2>&1 || { tail -20 libva.log >&2; exit 1; }
	cmake -S "gmmlib-intel-gmmlib-$GMMLIB" -B gmmlib-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
		-DCMAKE_INSTALL_LIBDIR=lib >gmmlib.log 2>&1 || { tail -20 gmmlib.log >&2; exit 1; }
	cmake --build gmmlib-build -j "$JOBS" >>gmmlib.log 2>&1 || { tail -20 gmmlib.log >&2; exit 1; }
	DESTDIR= cmake --install gmmlib-build >>gmmlib.log
	PKG_CONFIG_PATH=$DEPS/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH} \
		cmake -S "media-driver-intel-media-$IHD" -B ihd-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
		-DCMAKE_INSTALL_LIBDIR=lib -DLIBVA_DRIVERS_PATH="$DEPS/lib/dri" -DENABLE_NONFREE_KERNELS=ON \
		-DBUILD_CMRTLIB=OFF -DINSTALL_DRIVER_SYSCONF=OFF -DMEDIA_BUILD_FATAL_WARNINGS=OFF >ihd.log 2>&1 ||
		{ tail -20 ihd.log >&2; exit 1; }
	cmake --build ihd-build -j "$JOBS" >>ihd.log 2>&1 || { tail -30 ihd.log >&2; exit 1; }
	DESTDIR= cmake --install ihd-build >>ihd.log
	[ -f "$DEPS/lib/dri/iHD_drv_video.so" ] || { echo "iHD_drv_video.so absent de $DEPS/lib/dri" >&2; exit 1; }
	# QSV: the oneVPL dispatcher, which FFmpeg links, and the runtime it loads
	# (libmfx-gen), found through ONEVPL_SEARCH_PATH, set by the server.
	rm -rf "libvpl-$VPL" "vpl-gpu-rt-intel-onevpl-$VPLRT" vpl-build vplrt-build
	tar -xzf "libvpl-$VPL.tar.gz" && tar -xzf "vpl-gpu-rt-$VPLRT.tar.gz"
	cmake -S "libvpl-$VPL" -B vpl-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" -DCMAKE_INSTALL_LIBDIR=lib \
		-DBUILD_TESTS=OFF -DBUILD_EXAMPLES=OFF -DINSTALL_EXAMPLES=OFF -DBUILD_TOOLS=OFF -DBUILD_EXPERIMENTAL=OFF >vpl.log 2>&1 ||
		{ tail -20 vpl.log >&2; exit 1; }
	cmake --build vpl-build -j "$JOBS" >>vpl.log 2>&1 || { tail -20 vpl.log >&2; exit 1; }
	DESTDIR= cmake --install vpl-build >>vpl.log
	PKG_CONFIG_PATH=$DEPS/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH} \
		cmake -S "vpl-gpu-rt-intel-onevpl-$VPLRT" -B vplrt-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$DEPS" \
		-DCMAKE_INSTALL_LIBDIR=lib -DBUILD_TOOLS=OFF -DBUILD_TESTS=OFF -DMFX_ENABLE_ITT=OFF >vplrt.log 2>&1 ||
		{ tail -20 vplrt.log >&2; exit 1; }
	cmake --build vplrt-build -j "$JOBS" >>vplrt.log 2>&1 || { tail -30 vplrt.log >&2; exit 1; }
	DESTDIR= cmake --install vplrt-build >>vplrt.log
	[ -f "$DEPS/lib/libmfx-gen.so.1.2" ] || { echo "libmfx-gen.so.1.2 absent de $DEPS/lib" >&2; exit 1; }
fi
# FFmpeg finds them first, before the system's.
PKG_CONFIG_PATH=$DEPS/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}
export PKG_CONFIG_PATH
rm -rf "ffmpeg-$VERSION"
if [ -n "$FFMPEG_COMMIT" ]; then
	TAR=ffmpeg-$VERSION.tar.gz
	[ -f "$TAR" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$TAR" "https://code.ffmpeg.org/FFmpeg/FFmpeg/archive/$FFMPEG_COMMIT.tar.gz"
	echo "$SHA256  $TAR" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $TAR" >&2; exit 1; }
	FFSOURCES=$TAR
	tar -xzf "$TAR"
	mv ffmpeg "ffmpeg-$VERSION"
	# A git tree has no VERSION file: FFmpeg would call itself 9.0.3 (RELEASE).
	echo "$VERSION" >"ffmpeg-$VERSION/VERSION"
else
	TAR=ffmpeg-$VERSION.tar.xz
	[ -f "$TAR" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$TAR" "https://ffmpeg.org/releases/$TAR"
	[ -f "$TAR.asc" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$TAR.asc" "https://ffmpeg.org/releases/$TAR.asc"
	echo "$SHA256  $TAR" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $TAR" >&2; exit 1; }
	# gpgv checks without an agent or a home folder.
	KEYRING=$(mktemp)
	gpg --dearmor <"$HERE/ffmpeg-devel.asc" >"$KEYRING"
	gpgv --keyring "$KEYRING" --status-fd 1 "$TAR.asc" "$TAR" 2>/dev/null | grep -q "VALIDSIG $KEY " ||
		{ rm -f "$KEYRING"; echo "signature de $TAR invalide" >&2; exit 1; }
	rm -f "$KEYRING"
	FFSOURCES="$TAR $TAR.asc"
	tar -xJf "$TAR"
fi
# The archives this build used, one per line, for the packages' sources
# (the download cache may hold older ones).
printf '%s\n' $FFSOURCES "$CP" "$DV" "$XT" "$NV" "$VH" $INTELVA >SOURCES
cd "ffmpeg-$VERSION"
cp "$HERE"/filters/*.c "$HERE"/filters/*.h "$HERE"/filters/*.cu libavfilter/
cp "$HERE"/filters/vulkan/*.glsl libavfilter/vulkan/
cp "$HERE"/codecs/*.c libavcodec/
# No fuzz: a hunk whose context has moved fails here rather than landing
# elsewhere in silence (PLAN-V2.md, D2: 0010 had been applied with fuzz since
# FFmpeg 9.1, luckily in the right place).
for p in "$HERE"/patches/*.patch; do
	patch -p1 --fuzz=0 --no-backup-if-mismatch -s < "$p"
done
# Chromaprint from $DEPS, static: C++ inside, hence libstdc++. Only the
# components of components.sh.
. "$HERE/components.sh"
# shellcheck disable=SC2086,SC2046
./configure --prefix="$PREFIX" --extra-version=protoflix $FF_CROSS \
	--extra-cflags="-I$DEPS/include $HARDEN_CFLAGS" --extra-ldflags="-L$DEPS/lib $HARDEN_LDFLAGS" --extra-libs="-lstdc++ -lm" \
	--enable-gpl --enable-libx264 --enable-libx265 --enable-libzimg --enable-libdav1d \
	--enable-chromaprint --enable-libmp3lame --enable-libvorbis --enable-libass \
	--enable-vaapi --enable-libdrm --enable-openssl --enable-zlib --enable-version3 ${INTELVA:+--enable-libvpl} \
	--enable-ffnvcodec --enable-nvenc --enable-nvdec --enable-cuda-llvm \
	--enable-vulkan --glslc=glslangValidator \
	--disable-doc --disable-ffplay $(ff_components) >configure.log 2>&1 ||
	{ tail -5 configure.log >&2; tail -25 ffbuild/config.log >&2; exit 1; }
# A component name that matches nothing is a mistake in components.sh.
if grep -iE "did not match anything|unknown option" configure.log >&2; then exit 1; fi
ff_check_filters ffbuild/config.mak || exit 1
grep -q "^CONFIG_TONEMAP_PROTOFLIX_FILTER=yes" ffbuild/config.mak || { echo "tonemap_protoflix non activé" >&2; exit 1; }
# The Pixel 6's blocks (patches 0003-0014, from Pixel Server): built on every
# Linux, used only where the hardware is.
grep -q "^CONFIG_SCALE_G2D_FILTER=yes" ffbuild/config.mak || { echo "scale_g2d non activé" >&2; exit 1; }
grep -q "^CONFIG_HTTPS_PROTOCOL=yes" ffbuild/config.mak || { echo "https non activé" >&2; exit 1; }
# zlib (system libz.so.1): PNG and APNG (covers, picture subtitles), the
# capture codecs (Flash Screen Video, ZMBV, TechSmith), zlib-compressed
# Matroska tracks and compressed QuickTime headers. Missing until 2026-11-30:
# Debian 12's libssl-dev does not pull zlib1g-dev in, and configure then
# drops all of these without a word.
grep -q "^CONFIG_PNG_DECODER=yes" ffbuild/config.mak || { echo "zlib absent : pas de PNG" >&2; exit 1; }
# QSV, where Intel's parts are built (ADR 0054): lost, it would only show as
# a failed startup test.
if [ -n "$INTELVA" ]; then
	grep -q "^CONFIG_H264_QSV_ENCODER=yes" ffbuild/config.mak || { echo "h264_qsv non activé" >&2; exit 1; }
fi
for c in H264_NVENC_ENCODER HEVC_NVENC_ENCODER H264_NVENC11_ENCODER HEVC_NVENC11_ENCODER SCALE_CUDA_FILTER TONEMAP_PROTOFLIX_CUDA_FILTER OVERLAY_CUDA_FILTER OVERLAY_VAAPI_FILTER SUBTITLES_FILTER HEVC_NVDEC_HWACCEL \
	HEVC_VULKAN_HWACCEL H264_VULKAN_ENCODER HEVC_VULKAN_ENCODER SCALE_VULKAN_FILTER TONEMAP_PROTOFLIX_VULKAN_FILTER; do
	grep -q "^CONFIG_$c=yes" ffbuild/config.mak || { echo "$c non activé" >&2; exit 1; }
done
make -j"$JOBS" >make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
make install DESTDIR="${DESTDIR:-}" >/dev/null
# The hardening reached the programs: a lost flag would not show otherwise.
for f in ffmpeg ffprobe; do
	b=${DESTDIR:-}$PREFIX/bin/$f
	"${CROSS:+$CROSS-}readelf" -lW "$b" | grep -q GNU_RELRO &&
		"${CROSS:+$CROSS-}readelf" -dW "$b" | grep -Eq "BIND_NOW|FLAGS_1.*NOW" &&
		"${CROSS:+$CROSS-}readelf" --dyn-syms -W "$b" | grep -q __stack_chk_fail &&
		"${CROSS:+$CROSS-}readelf" --dyn-syms -W "$b" | grep -Eq "__[a-z0-9]+_chk@" ||
		{ echo "$f sans durcissement (RELRO, BIND_NOW, protection de pile, FORTIFY)" >&2; exit 1; }
done
[ -n "$CROSS" ] && { echo "built for $CROSS"; exit 0; } # it runs on the target only
# Our libva and libvpl are in $DEPS until bundle.sh puts them beside it.
LD_LIBRARY_PATH="$DEPS/lib" "${DESTDIR:-}$PREFIX/bin/ffmpeg" -hide_banner -version | head -1
LD_LIBRARY_PATH="$DEPS/lib" "${DESTDIR:-}$PREFIX/bin/ffmpeg" -hide_banner -filters 2>/dev/null | grep -E " tonemap_(protoflix|vaapi) "
