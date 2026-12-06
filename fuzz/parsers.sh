#!/bin/sh
# Builds and runs the harnesses of our patches' parsers under AddressSanitizer
# and UndefinedBehaviorSanitizer (audit V1, 12.3): the SEI of 0009, the
# start codes of 0006, the AV1 OBUs of 0013. Their code is taken from the
# patches (extract.sh), so a new version of a patch is fuzzed as it is.
#
#   sh parsers.sh [inputs per harness] [seed] [work folder]
#
# Needs gcc (or CC). An input that stops a harness is kept in
# <work>/<harness>/crash.bin, and replayed with `<harness> 1 1 crash.bin`.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
N=${1:-2000000}
SEED=${2:-1}
W=${3:-/tmp/fuzz-parsers}
CC=${CC:-gcc}
P=$HERE/../patches
FLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -I$HERE"
export ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
# Kernels with 32 bits of mmap randomness (vm.mmap_rnd_bits, WSL2 6.x, Ubuntu
# 24.04) make gcc 12's sanitizers loop on "AddressSanitizer:DEADLYSIGNAL"
# before main, one run in a few: without address randomness, they start.
NORAND=""
setarch "$(uname -m)" -R true 2>/dev/null && NORAND="setarch $(uname -m) -R"
mkdir -p "$W"
bad=0
for h in sei startcode av1; do
	mkdir -p "$W/$h"
	case $h in
	sei) sh "$HERE/extract.sh" "$P"/0009-*.patch v4l2_hdr_sei_payload v4l2_hdr_scan_packet >"$W/$h/sei.inc" ;;
	startcode) sh "$HERE/extract.sh" "$P"/0006-*.patch v4l2_is_param_set v4l2_extract_param_sets >"$W/$h/startcode.inc" ;;
	av1)
		sh "$HERE/extract.sh" "$P"/0013-*.patch leb128 lire_hdr >"$W/$h/av1.inc"
		sh "$HERE/extract.sh" "$P"/0013-*.patch obu_seq >>"$W/$h/av1.inc"
		;;
	esac
	# shellcheck disable=SC2086
	$CC $FLAGS -I"$W/$h" "$HERE/${h}_fuzz.c" -o "$W/$h/${h}_fuzz"
	echo "== $h"
	if (cd "$W/$h" && $NORAND "./${h}_fuzz" "$N" "$SEED"); then :; else
		bad=1
		echo "$h : ÉCHEC, entrée gardée dans $W/$h/crash.bin"
	fi
done
exit $bad
