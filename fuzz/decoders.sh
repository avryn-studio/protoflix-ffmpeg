#!/bin/sh
# Fuzzes the old, rare and risky decoders and demuxers we build (README,
# « Plus de formats lus », and the audit V1, 12.3) with FFmpeg's own
# harnesses, tools/target_dec_fuzzer.c and tools/target_dem_fuzzer.c, under
# libFuzzer, AddressSanitizer and UndefinedBehaviorSanitizer. The FFmpeg is
# ours: the release's sources with our patches and codecs.
#
#   sh decoders.sh build <ffmpeg-X.Y.tar.xz> <work> [jobs]
#   sh decoders.sh seeds <work>
#   sh decoders.sh run <work> <seconds per target> <parallel runs> [targets]
#   sh decoders.sh replay <work> <target> <input>
#
# build needs clang with libFuzzer and lld (Debian 12: clang, libclang-rt-14-dev,
# lld), make, nasm, zlib1g-dev; it takes up a stopped build where it was. The
# fuzzers it leaves in <work>/bin are
# self-contained but for libc, zlib and libstdc++, and can be copied to
# another Linux to run. seeds makes a corpus per target with the build's own
# encoders where FFmpeg has one (fuzz/seed_dec.c), else a blank input with
# sane parameters, or nothing for a demuxer we cannot write. run gives each
# target its time on one core (libFuzzer's fork mode, going on after a
# crash): what stops a harness is kept as <work>/out/<target>/crash-*,
# leak-*, timeout-* or oom-*, and summary.txt counts them. A target is
# dec_<decoder> or dem_<demuxer>; with no list, all of them.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)

# The decoders the audit (V1, 12.3) proposed to remove, then those added on
# 2026-11-30, and the demuxers added with them.
DEC_RISKY="jpeg2000 indeo4 indeo5 h261 g723_1 g729 adpcm_g722 adpcm_g726 gsm gsm_ms wmv3image vc1image \
mp3on4float mp3adufloat atrac3p wmavoice tiff tak shorten jpegls targa"
DEC_NEW="rv60 indeo2 sp5x amv v210 apv cfhd aic dirac cavs rpza smc eightbps qdraw truemotion1 truemotion2 \
tscc tscc2 fraps lagarith magicyuv zmbv flashsv flashsv2 mss1 mss2 nuv bink smacker \
atrac1 atrac3al atrac3pal dst qcelp evrc dvaudio mace3 mace6 qdmc imc iac truespeech twinvq adpcm_g726le \
binkaudio_dct binkaudio_rdft smackaud adpcm_ima_amv adpcm_ima_dk3 adpcm_ima_dk4"
DEM_NEW="tak shorten iff wsd oma aea vqf qcp loas spdif wtv ty nuv pva dhav nsv ivr bink smacker aqtitle mpsub mcc"
# What the seeds are written with (not our AAC encoder: its AVX2 code is built
# with GCC pragmas that clang refuses).
SEED_ENC="jpeg2000 jpegls targa tiff h261 g723_1 adpcm_g722 adpcm_g726 adpcm_g726le magicyuv cfhd flashsv flashsv2 \
zmbv rpza smc vc2 amv adpcm_ima_amv v210 rawvideo pcm_s16le ac3 mpeg2video mp2"
SEED_MUX="nut matroska avi mov flv wav image2 spdif wtv"
SEED_DEM="nut matroska avi mov flv wav image2"

all_targets() {
	for d in $DEC_RISKY $DEC_NEW; do printf 'dec_%s\n' "$d"; done
	for d in $DEM_NEW; do printf 'dem_%s\n' "$d"; done
}
csv() { echo "$*" | tr -s ' \n' ',' | sed 's/,$//'; }

build() {
	TAR=${1:?usage: decoders.sh build <ffmpeg.tar.xz> <work> [jobs]}
	W=${2:?usage: decoders.sh build <ffmpeg.tar.xz> <work> [jobs]}
	J=${3:-2}
	mkdir -p "$W/bin" "$W/src" "$W/plain"
	# The seeds' FFmpeg, without sanitizers: in a build for fuzzing
	# (--enable-ossfuzz), the codec list is left for the harness to fill, and
	# the ffmpeg program has no codec at all.
	cd "$W/plain"
	[ -f ffbuild/config.mak ] || configure_tree "$TAR" --cc=clang
	make -j"$J" ffmpeg >make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
	cp ffmpeg "$W/bin/ffmpeg"
	libs=$(sed -n 's/^EXTRALIBS[^=]*=//p' ffbuild/config.mak | tr '\n' ' ')
	# shellcheck disable=SC2086
	clang -O1 -fuse-ld=lld -I. "$HERE/seed_dec.c" -o "$W/bin/seed_dec" \
		libavformat/libavformat.a libavcodec/libavcodec.a libswresample/libswresample.a libavutil/libavutil.a $libs
	# The fuzzers. lld: bfd's ld takes minutes for each of these 50 MB programs.
	cd "$W/src"
	[ -f ffbuild/config.mak ] || configure_tree "$TAR" --toolchain=clang-asan-ubsan-fuzz --enable-ossfuzz --extra-cflags=-g
	fz=$(all_targets | sed -e 's,^,tools/target_,' -e 's,$,_fuzzer,')
	# shellcheck disable=SC2086
	make -j"$J" $fz >make.log 2>&1 || { tail -30 make.log >&2; exit 1; }
	for t in $(all_targets); do
		case $t in dec_*) k=dec n=${t#dec_} ;; dem_*) k=dem n=${t#dem_} ;; esac
		cp "tools/target_${k}_${n}_fuzzer" "$W/bin/$t"
	done
	echo "fuzzers : $(all_targets | wc -l), dans $W/bin"
}

configure_tree() { # <ffmpeg.tar.xz> <configure options...>
	tar -xf "$1" --strip-components=1
	shift
	cp "$HERE"/../filters/*.c "$HERE"/../filters/*.h "$HERE"/../filters/*.cu libavfilter/
	cp "$HERE"/../filters/vulkan/*.glsl libavfilter/vulkan/
	cp "$HERE"/../codecs/*.c libavcodec/
	for p in "$HERE"/../patches/*.patch; do patch -p1 --fuzz=0 --no-backup-if-mismatch -s <"$p"; done
	# shellcheck disable=SC2086
	./configure "$@" --extra-ldflags=-fuse-ld=lld \
		--disable-doc --disable-ffplay --disable-ffprobe --disable-everything \
		--enable-protocol=file,pipe --enable-parsers --enable-indev=lavfi \
		--enable-decoder="$(csv $DEC_RISKY $DEC_NEW mp3on4 mp3adu rawvideo pcm_s16le)" \
		--enable-demuxer="$(csv $DEM_NEW $SEED_DEM h261)" \
		--enable-encoder="$(csv $SEED_ENC)" --enable-muxer="$(csv $SEED_MUX)" \
		--enable-filter=scale,format,aresample,aformat,null,anull,testsrc2,sine,trim,atrim,amix >configure.log 2>&1 ||
		{ tail -20 configure.log >&2; exit 1; }
	if grep -iE "did not match anything|unknown option" configure.log >&2; then exit 1; fi
}

# Seeds from a file our ffmpeg writes, in the first container that takes it.
# The pictures and sounds come from filter sources (-filter_complex), not
# from the lavfi device, whose wrapped_avframe would need a decoder.
v() { # <decoder> <encoder> [options...]
	d=$1 e=$2; shift 2
	for c in nut matroska avi mov flv; do
		o=$T/$d.$c
		if $FF -filter_complex testsrc2=s=176x144:r=10:d=0.5 "$@" -c:v "$e" -f $c "$o" 2>>"$T/log" &&
			"$B/seed_dec" "$o" "$S/dec_$d/$e.$c" v >>"$T/log" 2>&1; then return 0; fi
	done
	echo "pas de graine pour $d" >&2
}
a() { # <decoder> <encoder> <rate> [options...]
	d=$1 e=$2 r=$3; shift 3
	for c in nut matroska wav mov; do
		o=$T/$d.$c
		if $FF -filter_complex "sine=f=440:r=$r:d=1[a];sine=f=1200:r=$r:d=1[b];[a][b]amix=inputs=2" \
			-ac 1 "$@" -c:a "$e" -f $c "$o" 2>>"$T/log" &&
			"$B/seed_dec" "$o" "$S/dec_$d/$e.$c" a >>"$T/log" 2>&1; then return 0; fi
	done
	echo "pas de graine pour $d" >&2
}
img() { # <decoder> <extension> [options...]
	d=$1 x=$2; shift 2
	o=$T/$d.$x
	$FF -filter_complex testsrc2=s=96x64:d=0.1 -frames:v 1 "$@" -f image2 -update 1 "$o" 2>>"$T/log" &&
		"$B/seed_dec" "$o" "$S/dec_$d/$d.$x" v >>"$T/log" 2>&1 || echo "pas de graine pour $d" >&2
}
blank() { # <decoder> <width> <height> <rate> <channels> <block align> [extradata size]
	d=$1; shift
	"$B/seed_dec" -blank "$S/dec_$d/blank" "$@"
}
dem() { # <demuxer> <ffmpeg arguments...>
	d=$1; shift
	$FF "$@" "$T/$d.out" 2>>"$T/log" &&
		"$B/seed_dec" -dem "$T/$d.out" "$S/dem_$d/$d" || echo "pas de graine pour $d" >&2
}
text() { # <demuxer> <text>
	printf '%b' "$2" >"$T/$1.txt" && "$B/seed_dec" -dem "$T/$1.txt" "$S/dem_$1/$1"
}

seeds() {
	W=${1:?usage: decoders.sh seeds <work>}
	B=$W/bin S=$W/seeds T=$W/tmp
	FF="$B/ffmpeg -nostdin -v error -y"
	export ASAN_OPTIONS=detect_leaks=0
	rm -rf "$S" "$T" && mkdir -p "$T"
	for t in $(all_targets); do mkdir -p "$S/$t"; done
	img jpeg2000 j2k
	img jpegls jls -pix_fmt rgb24
	img targa tga -pix_fmt bgr24
	img tiff tif -pix_fmt rgb24
	v h261 h261
	v magicyuv magicyuv -pix_fmt yuv420p
	v cfhd cfhd -pix_fmt yuv422p10le
	v flashsv flashsv -pix_fmt bgr24
	v flashsv2 flashsv2 -pix_fmt bgr24
	v zmbv zmbv -pix_fmt bgr0
	v rpza rpza -pix_fmt rgb555le
	v smc smc -pix_fmt pal8
	v dirac vc2 -pix_fmt yuv420p
	v v210 v210 -pix_fmt yuv422p10le
	a g723_1 g723_1 8000 -b:a 6300
	a adpcm_g722 adpcm_g722 16000
	a adpcm_g726 adpcm_g726 8000 -b:a 32k
	blank adpcm_g726le 0 0 8000 1 0
	# Decoders no encoder feeds: a frame size or a block of a usual stream.
	blank g729 0 0 8000 1 10
	blank gsm 0 0 8000 1 33
	blank gsm_ms 0 0 8000 1 65
	blank mp3on4float 0 0 48000 2 0
	blank mp3adufloat 0 0 44100 2 0
	blank atrac3p 0 0 44100 2 1024
	blank wmavoice 0 0 8000 1 640 46
	blank tak 0 0 44100 2 0
	blank shorten 0 0 44100 2 0
	blank atrac1 0 0 44100 2 424
	blank atrac3al 0 0 44100 2 384
	blank atrac3pal 0 0 44100 2 1024
	blank dst 0 0 2822400 2 0
	blank qcelp 0 0 8000 1 35
	blank evrc 0 0 8000 1 23
	blank dvaudio 0 0 48000 2 7680
	blank mace3 0 0 22050 1 2
	blank mace6 0 0 22050 1 1
	blank qdmc 0 0 44100 2 0
	blank imc 0 0 22050 1 71
	blank iac 0 0 22050 1 71
	blank truespeech 0 0 8000 1 32
	blank twinvq 0 0 22050 1 0
	blank binkaudio_dct 0 0 44100 2 0
	blank binkaudio_rdft 0 0 44100 2 0
	blank smackaud 0 0 22050 2 0
	blank adpcm_ima_amv 0 0 22050 1 0
	blank adpcm_ima_dk3 0 0 22050 2 1024
	blank adpcm_ima_dk4 0 0 22050 2 1024
	for d in indeo4 indeo5 wmv3image vc1image rv60 indeo2 sp5x amv apv aic cavs eightbps qdraw truemotion1 \
		truemotion2 tscc tscc2 fraps lagarith mss1 mss2 nuv bink smacker; do
		blank "$d" 320 240 0 0 0
	done
	dem spdif -filter_complex sine=r=48000:d=1 -c:a ac3 -f spdif
	dem wtv -filter_complex "testsrc2=s=176x144:r=25:d=1[v];sine=r=48000:d=1[a]" -map "[v]" -map "[a]" -c:v mpeg2video -c:a mp2 -f wtv
	text aqtitle '-->> 0\nBonjour\n\n-->> 50\nAu revoir\n\n-->> 100\n\n'
	text mpsub 'FORMAT=TIME\n\n0 2\nBonjour\n\n1 2\nAu revoir\n\n'
	text mcc 'File Format=MacCaption_MCC V1.0\n\nUUID=00000000-0000-0000-0000-000000000000\nTime Code Rate=30DF\n\n00:00:00;00\t9420942094AE94AE9452945297A297A2\n00:00:01;00\t942C942C\n'
	# Demuxers no muxer writes: their magic number, a start for libFuzzer
	# (with no input at all, its fork mode may find nothing).
	text tak 'tBaK'
	text shorten 'ajkg'
	text iff 'FRM8\0\0\0\0\0\0\0\0DSD '
	text wsd '1bit'
	text oma 'ea3\3\0\0\0\0\0\0'
	text vqf 'TWIN97012000'
	text qcp 'RIFF\0\0\0\0QLCMfmt '
	text nuv 'NuppelVideo\0'
	text pva 'AV\1\0'
	text dhav 'DHAV'
	text nsv 'NSVf'
	text ivr '.R1M'
	text bink 'BIKi'
	text smacker 'SMK2'
	text ty 'TiVo'
	text aea '\0\10\0\0'
	for t in $(all_targets); do printf '%s %s\n' "$t" "$(ls "$S/$t" | wc -l)"; done >"$W/seeds.txt"
	echo "graines : $(cat "$S"/*/* 2>/dev/null | wc -c) octets, $(grep -c ' 0$' "$W/seeds.txt") cibles sans graine"
}

run() {
	W=${1:?usage: decoders.sh run <work> <seconds> <parallel> [targets]}
	SEC=${2:?usage: decoders.sh run <work> <seconds> <parallel> [targets]}
	P=${3:?usage: decoders.sh run <work> <seconds> <parallel> [targets]}
	shift 3
	[ $# -gt 0 ] || set -- $(all_targets)
	export ASAN_OPTIONS=detect_leaks=1:allocator_may_return_null=1
	export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1
	export W SEC
	printf '%s\n' "$@" | xargs -P "$P" -I{} sh -c '
		t={}; o=$W/out/$t; mkdir -p "$o" "$W/corpus/$t" "$W/seeds/$t"
		cd "$o" && "$W/bin/$t" -max_total_time="$SEC" -fork=1 -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1 \
			-timeout=25 -rss_limit_mb=2560 -artifact_prefix="$o/" "$W/corpus/$t" "$W/seeds/$t" >"$o/log.txt" 2>&1
		echo "$t fini"'
	summary "$W" "$@"
}

summary() {
	W=$1; shift
	{
		printf '%-24s %8s %6s %6s %6s %6s %6s\n' cible couv. corpus crash fuite délai mém.
		for t in "$@"; do
			o=$W/out/$t
			cov=$(grep -o 'cov: [0-9]*' "$o/log.txt" 2>/dev/null | tail -1 | cut -d' ' -f2)
			printf '%-24s %8s %6s %6s %6s %6s %6s\n' "$t" "${cov:-?}" "$(ls "$W/corpus/$t" | wc -l)" \
				"$(ls "$o" | grep -c '^crash-')" "$(ls "$o" | grep -c '^leak-')" \
				"$(ls "$o" | grep -c '^timeout-')" "$(ls "$o" | grep -c '^oom-')"
		done
	} | tee -a "$W/summary.txt"
}

replay() {
	W=${1:?usage: decoders.sh replay <work> <target> <input>}
	export ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1
	"$W/bin/${2:?}" -runs=1 "${3:?}"
}

cmd=${1:-}
[ $# -gt 0 ] && shift
case $cmd in
build) build "$@" ;;
seeds) seeds "$@" ;;
run) run "$@" ;;
replay) replay "$@" ;;
*) sed -n '2,24p' "$0" >&2; exit 2 ;;
esac
