#!/bin/bash
# tonemap_protoflix against hostile pictures, under AddressSanitizer and
# UndefinedBehaviorSanitizer: odd and tiny sizes, random and extreme samples,
# P010 and planar, every mode and every vector path, one and four threads.
# Raw frames only: the reduced FFmpeg has no picture generators
# (components.sh).
#
#   bash tone.sh <sanitized ffmpeg> [work folder]
#
# The FFmpeg: build.sh's configure with --toolchain=gcc-asan
# --extra-cflags=-fsanitize=undefined --extra-ldflags=-fsanitize=undefined
# (UBSan since the audit V1, 12.3).
#
# Prints the cases that fail and a count; a run that fails without a
# sanitizer's error is printed too, so that a broken setup cannot pass for a
# clean one. The input of a failing case is kept (keep-<case>.raw). Undefined
# behaviour outside our filter (FFmpeg's own code) is counted apart, in ub.log.
set -u
X=${1:?usage: tone.sh <sanitized ffmpeg> [work]}
W=${2:-/tmp/fuzz-tone}
export ASAN_OPTIONS=detect_leaks=0:halt_on_error=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0
mkdir -p "$W" && cd "$W" || exit 1
n=0; ok=0; bad=0
for S in 1x1 2x2 3x1 1x3 5x7 15x9 17x17 31x2 33x5 63x63 64x1 127x3 130x66 641x359 1023x1 1921x803; do
	w=${S%x*}; h=${S#*x}; cw=$(((w + 1) / 2)); ch=$(((h + 1) / 2))
	bytes=$(((w * h + 2 * cw * ch) * 2 * 3))
	for K in rand zero ones; do
		case $K in
		rand) head -c $bytes /dev/urandom >in.raw ;;
		zero) head -c $bytes /dev/zero >in.raw ;;
		ones) head -c $bytes /dev/zero | tr '\000' '\377' >in.raw ;;
		esac
		for F in yuv420p10le p010le; do
			for O in trc=pq trc=hlg dynamic=1 dynamic=1:min_peak=100 simd=0 avx512=0 gather=1 avx512=0:gather=1 gather=0 peak=10000 peak=1 chroma=0 curve=bt2390 dynamic=1:curve=bt2390:dither=1; do
				for T in 1 4; do
					n=$((n + 1))
					out=$("$X" -nostdin -v error -f rawvideo -pix_fmt $F -s $S -i in.raw -filter_threads $T \
						-vf "setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc,tonemap_protoflix=$O" -f null - 2>&1)
					rc=$?
					if echo "$out" | grep -q "AddressSanitizer" ||
						echo "$out" | grep "runtime error" | grep -q "tonemap_protoflix"; then
						bad=$((bad + 1)); echo "== $S $K $F $O t$T"; echo "$out" | grep -A25 -m1 "AddressSanitizer\|runtime error"
						k=keep-$S-$K-$F-$(echo "$O" | tr ':=' '__')-t$T.raw
						cp in.raw "$k"; echo "   entrée gardée : $W/$k"
					elif echo "$out" | grep -q "runtime error"; then
						echo "$out" | grep "runtime error" >>ub.log
						[ $rc = 0 ] && ok=$((ok + 1))
					elif [ $rc = 0 ]; then
						ok=$((ok + 1))
					else
						echo "échec sans erreur mémoire : $S $K $F $O t$T : $(echo "$out" | tail -1)"
					fi
				done
			done
		done
	done
done
echo "$n essais, $ok réussis, $bad erreurs (mémoire, ou comportement indéfini dans le filtre)"
[ -s ub.log ] && echo "comportement indéfini hors du filtre : $(sort -u ub.log | wc -l) lignes distinctes, dans $W/ub.log"
