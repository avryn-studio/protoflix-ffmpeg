#!/bin/sh
# Builds ProtoFlix's FFmpeg for Windows x86-64, on Windows (2026-12-06): the
# same FFmpeg, patches, filters and components as build.sh, the same pinned
# dav1d, x264, chromaprint, nv-codec-headers and Vulkan headers (read from
# build.sh, one place for the versions), into one static ffmpeg.exe and
# ffprobe.exe that need nothing but Windows' own DLLs.
#
# Run in MSYS2's UCRT64 shell (gcc), with:
#   pacman -S make diffutils patch tar xz curl gnupg \
#     mingw-w64-ucrt-x86_64-{gcc,nasm,pkgconf,cmake,meson,ninja,clang,glslang} \
#     mingw-w64-ucrt-x86_64-{zimg,x265,libvorbis,libass,amf-headers}
# x265, zimg, Vorbis, libass (with FreeType, FriBidi, HarfBuzz) and AMF's
# headers are MSYS2's, linked statically,
# as Debian's are on Linux (BUNDLED.txt names their versions). clang compiles
# the CUDA filters to PTX only (--enable-cuda-llvm), as on Linux.
#
# What differs from Linux, and why:
#   - TLS is Windows' own (Schannel), not OpenSSL: always there, updated by
#     Windows Update, nothing to ship.
#   - The hardware: Nvidia (NVDEC, NVENC, our CUDA tone filter) works as on
#     Linux; VA-API, V4L2 and the Pixel's blocks do not exist on Windows, so
#     D3D11VA, D3D12VA, DXVA2 (decoding on any card) and AMF (AMD's encoders)
#     take their place. Vulkan loads vulkan-1.dll when it runs, as on Linux.
#   - --disable-autodetect: only what is named here is linked, so no library
#     of the build machine slips into the program.
#   - Hardening: ASLR with high entropy, DEP, stack protector and FORTIFY;
#     Windows has no RELRO or BIND_NOW (imports are bound at load).
#
#   sh build-windows.sh <work folder> <install prefix>
#
# OPT_CFLAGS: optimisation flags for FFmpeg and the libraries built here.
# None by default, chosen by measurement (README, « Windows »): -march=znver3,
# x86-64-v3, LTO, pthreads and clang all land within 2 % of plain gcc -O3 on
# the real chains (the hot paths are assembly and our own intrinsics, picked
# at run time), and -march would tie the program to newer processors.
# FF_EXTRA_CONFIGURE: more options for FFmpeg's configure, for such trials.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
# The pins of build.sh, the only place they are kept.
eval "$(sed -n -E '/^(FFMPEG_COMMIT|VERSION|SHA256|KEY|DAV1D|DAV1D_SHA256|X264|X264_SHA256|CHROMAPRINT|CHROMAPRINT_SHA256|NVHEADERS|NVHEADERS_SHA256|NVLEGACY|NVLEGACY_SHA256|VKHEADERS|VKHEADERS_SHA256)=/p' "$HERE/build.sh")"
WORK=${1:?usage: build-windows.sh <work folder> <install prefix>}
PREFIX=${2:?usage: build-windows.sh <work folder> <install prefix>}
JOBS=${JOBS:-$(nproc)}
case ${MSYSTEM:-} in
UCRT64 | CLANG64) ;;
*) echo "à lancer dans le shell UCRT64 ou CLANG64 de MSYS2" >&2; exit 1 ;;
esac
CC=${CC:-gcc}
CXX=${CXX:-g++}
STDCXX=-lstdc++
[ "$MSYSTEM" = CLANG64 ] && { CC=clang; CXX=clang++; STDCXX=-lc++; }
export CC CXX
OPT_CFLAGS=${OPT_CFLAGS:-}
HARDEN_CFLAGS="-fstack-protector-strong -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=2"
HARDEN_LDFLAGS="-Wl,--dynamicbase,--high-entropy-va,--nxcompat"
CFLAGS="-O3 $HARDEN_CFLAGS${OPT_CFLAGS:+ $OPT_CFLAGS}"
CXXFLAGS=$CFLAGS
LDFLAGS="-static $HARDEN_LDFLAGS${OPT_CFLAGS:+ $OPT_CFLAGS}"
export CFLAGS CXXFLAGS LDFLAGS

fetch() { # file url sum
	[ -f "$1" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$1" "$2"
	echo "$3  $1" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour $1" >&2; exit 1; }
}

mkdir -p "$WORK"
cd "$WORK"
CP=chromaprint-$CHROMAPRINT.tar.gz
DV=dav1d-$DAV1D.tar.xz
XT=x264-$X264.tar.bz2
NV=nv-codec-headers-$NVHEADERS.tar.gz
VH=Vulkan-Headers-$VKHEADERS.tar.gz
LAME=3.100
LAME_SHA256=ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e
LM=lame-$LAME.tar.gz
# DEPS (a folder) with REUSE_DEPS=1: the libraries of an earlier build, for
# trying FFmpeg's own flags without building them again.
DEPS=${DEPS:-$WORK/deps}
if [ "${REUSE_DEPS:-0}" != 1 ]; then
rm -rf "$DEPS"
fetch "$CP" "https://github.com/acoustid/chromaprint/releases/download/v$CHROMAPRINT/$CP" "$CHROMAPRINT_SHA256"
rm -rf "chromaprint-$CHROMAPRINT" chromaprint-build
tar -xzf "$CP"
cmake -G Ninja -S "chromaprint-$CHROMAPRINT" -B chromaprint-build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
	-DFFT_LIB=kissfft -DBUILD_TOOLS=OFF -DBUILD_TESTS=OFF -DCMAKE_INSTALL_PREFIX="$DEPS" >chromaprint.log 2>&1 ||
	{ tail -20 chromaprint.log >&2; exit 1; }
cmake --build chromaprint-build -j "$JOBS" >>chromaprint.log 2>&1 || { tail -20 chromaprint.log >&2; exit 1; }
cmake --install chromaprint-build >>chromaprint.log

fetch "$DV" "https://downloads.videolan.org/pub/videolan/dav1d/$DAV1D/$DV" "$DAV1D_SHA256"
rm -rf "dav1d-$DAV1D" dav1d-build
tar -xJf "$DV"
meson setup dav1d-build "dav1d-$DAV1D" --buildtype=release --default-library=static --prefix="$DEPS" --libdir=lib \
	-Denable_tools=false -Denable_tests=false >dav1d.log 2>&1 || { tail -20 dav1d.log >&2; exit 1; }
ninja -C dav1d-build -j "$JOBS" install >>dav1d.log 2>&1 || { tail -20 dav1d.log >&2; exit 1; }

fetch "$XT" "https://code.videolan.org/videolan/x264/-/archive/$X264/$XT" "$X264_SHA256"
rm -rf "x264-$X264"
tar -xjf "$XT"
(cd "x264-$X264" && ./configure --prefix="$DEPS" --enable-static --disable-cli --disable-opencl &&
	make -j"$JOBS" && make install) >x264.log 2>&1 || { tail -20 x264.log >&2; exit 1; }

# LAME 3.100, the version Debian 12 gives build.sh, built here without its
# decoder: MSYS2's static LAME 4.0 pulls mpg123 in for it, which FFmpeg never
# calls. The sum of SourceForge's archive is Debian's orig tarball's.
fetch "$LM" "https://downloads.sourceforge.net/project/lame/lame/$LAME/$LM" "$LAME_SHA256"
rm -rf "lame-$LAME"
tar -xzf "$LM"
(cd "lame-$LAME" && ./configure --prefix="$DEPS" --enable-static --disable-shared --disable-decoder --disable-frontend \
	--disable-gtktest --enable-nasm && make -j"$JOBS" && make install) >lame.log 2>&1 || { tail -20 lame.log >&2; exit 1; }

fetch "$NV" "https://github.com/FFmpeg/nv-codec-headers/releases/download/n$NVHEADERS/$NV" "$NVHEADERS_SHA256"
rm -rf "nv-codec-headers-$NVHEADERS"
tar -xzf "$NV"
(cd "nv-codec-headers-$NVHEADERS" && make PREFIX="$DEPS" install) >nvheaders.log 2>&1 || { tail -5 nvheaders.log >&2; exit 1; }
# The 11.1 API beside it, for h264_nvenc11 and hevc_nvenc11 (patch 0100).
NVL=nv-codec-headers-$NVLEGACY.tar.gz
fetch "$NVL" "https://github.com/FFmpeg/nv-codec-headers/releases/download/n$NVLEGACY/$NVL" "$NVLEGACY_SHA256"
rm -rf "nv-codec-headers-$NVLEGACY"
tar -xzf "$NVL"
mkdir -p "$DEPS/include/ffnvcodec11"
cp "nv-codec-headers-$NVLEGACY/include/ffnvcodec/nvEncodeAPI.h" "$DEPS/include/ffnvcodec11/"

fetch "$VH" "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v$VKHEADERS.tar.gz" "$VKHEADERS_SHA256"
rm -rf "Vulkan-Headers-$VKHEADERS"
tar -xzf "$VH"
mkdir -p "$DEPS/include"
cp -r "Vulkan-Headers-$VKHEADERS/include/vulkan" "Vulkan-Headers-$VKHEADERS/include/vk_video" "$DEPS/include/"
fi
for l in dav1d x264 chromaprint mp3lame; do
	[ -f "$DEPS/lib/lib$l.a" ] || { echo "lib$l.a absente de $DEPS/lib" >&2; exit 1; }
done

PKG_CONFIG_PATH=$DEPS/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}
export PKG_CONFIG_PATH
# MSYS2's x265.pc asks for libgcc_s, the DLL's import library: in a static
# link it defines _Unwind_Resume a second time. Our copy, without it, first.
mkdir -p "$DEPS/lib/pkgconfig"
sed 's/ -lgcc_s//g' "$MINGW_PREFIX/lib/pkgconfig/x265.pc" >"$DEPS/lib/pkgconfig/x265.pc"
TAR=ffmpeg-$VERSION.tar.xz
[ -z "$FFMPEG_COMMIT" ] || { echo "build-windows.sh ne prend que les archives publiées" >&2; exit 1; }
fetch "$TAR" "https://ffmpeg.org/releases/$TAR" "$SHA256"
[ -f "$TAR.asc" ] || curl -fsSL --retry 5 --retry-all-errors --connect-timeout 60 -o "$TAR.asc" "https://ffmpeg.org/releases/$TAR.asc"
KEYRING=$(mktemp)
gpg --dearmor <"$HERE/ffmpeg-devel.asc" >"$KEYRING"
gpgv --keyring "$KEYRING" --status-fd 1 "$TAR.asc" "$TAR" 2>/dev/null | grep -q "VALIDSIG $KEY " ||
	{ rm -f "$KEYRING"; echo "signature de $TAR invalide" >&2; exit 1; }
rm -f "$KEYRING"
printf '%s\n' "$TAR" "$TAR.asc" "$CP" "$DV" "$XT" "$LM" "$NV" "$VH" >SOURCES
rm -rf "ffmpeg-$VERSION"
tar -xJf "$TAR"
cd "ffmpeg-$VERSION"
cp "$HERE"/filters/*.c "$HERE"/filters/*.h "$HERE"/filters/*.cu libavfilter/
cp "$HERE"/filters/vulkan/*.glsl libavfilter/vulkan/
cp "$HERE"/codecs/*.c libavcodec/
for p in "$HERE"/patches/*.patch; do
	patch -p1 --fuzz=0 --no-backup-if-mismatch -s <"$p"
done
. "$HERE/components.sh"
# Windows' own parts, beside components.sh's: AMD's HEVC encoder and the
# scalers of D3D11 and AMF (vpp_amf), README « Windows ».
FF_FILTERS="$FF_FILTERS scale_d3d11 vpp_amf"
FF_ENCODERS="$FF_ENCODERS hevc_amf"
# shellcheck disable=SC2086,SC2046
./configure --prefix="$PREFIX" --extra-version=protoflix --arch=x86_64 --target-os=mingw32 \
	--cc="$CC" --cxx="$CXX" --pkg-config-flags=--static \
	--extra-cflags="-I$DEPS/include -DCHROMAPRINT_NODLL $HARDEN_CFLAGS ${OPT_CFLAGS}" \
	--extra-ldflags="-static -L$DEPS/lib $HARDEN_LDFLAGS ${OPT_CFLAGS}" --extra-libs="$STDCXX -lm" \
	--disable-autodetect --enable-w32threads \
	--enable-gpl --enable-version3 --enable-libx264 --enable-libx265 --enable-libzimg --enable-libdav1d \
	--enable-chromaprint --enable-libmp3lame --enable-libvorbis --enable-libass --enable-zlib --enable-schannel \
	--enable-d3d11va --enable-d3d12va --enable-dxva2 --enable-amf \
	--enable-ffnvcodec --enable-nvenc --enable-nvdec --enable-cuda-llvm \
	--enable-vulkan --glslc=glslangValidator \
	--disable-doc --disable-ffplay $(ff_components) ${FF_EXTRA_CONFIGURE:-} >configure.log 2>&1 ||
	{ tail -5 configure.log >&2; tail -25 ffbuild/config.log >&2; exit 1; }
# Names of components.sh that do not exist on Windows (V4L2, the Pixel's
# G2D, VA-API) are dropped by configure for want of their system, not
# because they are unknown: only an unknown name stops the build.
if grep -iE "unknown option" configure.log >&2; then exit 1; fi
if grep -iE "did not match anything" configure.log | grep -vE "v4l2m2m|vaapi|qsv|g2d|bigocean" >&2; then exit 1; fi
ff_check_filters ffbuild/config.mak "scale_g2d overlay_vaapi scale_vaapi procamp_vaapi tonemap_vaapi deinterlace_vaapi" || exit 1
for c in TONEMAP_PROTOFLIX_FILTER HTTPS_PROTOCOL PNG_DECODER H264_NVENC_ENCODER HEVC_NVENC_ENCODER H264_NVENC11_ENCODER HEVC_NVENC11_ENCODER SCALE_CUDA_FILTER \
	TONEMAP_PROTOFLIX_CUDA_FILTER OVERLAY_CUDA_FILTER SUBTITLES_FILTER HEVC_NVDEC_HWACCEL HEVC_D3D11VA_HWACCEL HEVC_D3D12VA_HWACCEL H264_AMF_ENCODER HEVC_AMF_ENCODER \
	HEVC_VULKAN_HWACCEL SCALE_VULKAN_FILTER TONEMAP_PROTOFLIX_VULKAN_FILTER LIBX264_ENCODER LIBDAV1D_DECODER; do
	grep -q "^CONFIG_$c=yes" ffbuild/config.mak || { echo "$c non activé" >&2; exit 1; }
done
make -j"$JOBS" >make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
make install >/dev/null
for f in ffmpeg ffprobe; do
	b=$PREFIX/bin/$f.exe
	# Only Windows' own DLLs: the program runs from any folder, alone.
	dlls=$(objdump -p "$b" | sed -n 's/.*DLL Name: //p' | tr 'A-Z' 'a-z' | sort -u)
	for d in $dlls; do
		case $d in
		kernel32.dll | user32.dll | advapi32.dll | ole32.dll | oleaut32.dll | shell32.dll | bcrypt.dll | crypt32.dll | secur32.dll | \
			ws2_32.dll | gdi32.dll | psapi.dll | shlwapi.dll | ncrypt.dll | mfplat.dll | strmiids.dll | d3d11.dll | dxgi.dll | \
			dwrite.dll | usp10.dll | rpcrt4.dll | \
			api-ms-win-*.dll) ;;
		# dwrite (DirectWrite: the system's fonts), usp10 (Uniscribe) and rpcrt4:
		# MSYS2's libass and HarfBuzz, part of Windows since Vista (2026-12-10).
		*) echo "$f.exe dépend de $d, hors de Windows" >&2; exit 1 ;;
		esac
	done
	# ASLR (high entropy) and DEP.
	objdump -p "$b" | grep -A12 "^DllCharacteristics" | tr -s ' \t' ' ' >"$WORK/dllchar.txt"
	for m in HIGH_ENTROPY_VA DYNAMIC_BASE NX_COMPAT; do
		grep -q "$m" "$WORK/dllchar.txt" || { echo "$f.exe sans $m" >&2; exit 1; }
	done
done
"$PREFIX/bin/ffmpeg.exe" -hide_banner -version | head -1
"$PREFIX/bin/ffmpeg.exe" -hide_banner -filters 2>/dev/null | grep -E " tonemap_protoflix(_cuda)? "
