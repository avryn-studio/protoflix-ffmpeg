#!/bin/sh
# The bench of ProtoFlix's FFmpeg (engine/ffmpeg/PLAN.md). Two measures:
#
#   bench.sh chain   <label> <film> "<input options>" "<filters>"
#       30 s of the film from 60 s, decoded, filtered and encoded as the server
#       does (x264 veryfast, subme=1, 8 Mb/s), three runs: their times.
#
#   bench.sh quality <label> <film> "<ref input options>" "<ref filters>" "<input options>" "<filters>"
#       The variant's picture before encoding against the reference's, on 24
#       frames at three places of the film: SSIM and PSNR.
#
# FF (the FFmpeg tried), FILMS (folder of the clips) and CORES (taskset list)
# may be set; by default the chroot's build, /films and cores 8 to 11.
set -eu
FF=${FF:-/essai/pf/bin/ffmpeg}
FILMS=${FILMS:-/films}
CORES=${CORES:-8-11}
X="-c:v libx264 -preset veryfast -profile:v high -b:v 8000000 -maxrate 8000000 -bufsize 16000000 -threads 6 -x264-params log-level=error:subme=1"

chain() {
	label=$1 film=$2 inopts=$3 vf=$4
	times=""
	for i in 1 2 3; do
		s=$(date +%s%N)
		# shellcheck disable=SC2086
		taskset -c "$CORES" nice -n 10 "$FF" -nostdin -v error $inopts -ss 60 -t 30 -i "$FILMS/$film.mkv" -map 0:v -vf "$vf" $X -f null -
		e=$(date +%s%N)
		times="$times $(( (e - s) / 1000000 ))"
	done
	echo "chaîne | $label | $film |$times ms"
}

quality() {
	label=$1 film=$2 refin=$3 refvf=$4 varin=$5 varvf=$6
	for at in 30 120 200; do
		# shellcheck disable=SC2086
		out=$("$FF" -nostdin -hide_banner $refin -ss $at -i "$FILMS/$film.mkv" $varin -ss $at -i "$FILMS/$film.mkv" \
			-filter_complex "[0:v]$refvf,format=yuv420p[r];[1:v]$varvf,format=yuv420p[v];[v]split[v1][v2];[r]split[r1][r2];[v1][r1]ssim;[v2][r2]psnr" \
			-frames:v 24 -f null - 2>&1)
		ssim=$(echo "$out" | grep -o "All:[0-9.]*" | tail -1)
		psnr=$(echo "$out" | grep -o "average:[0-9.inf]*" | tail -1)
		echo "qualité | $label | $film @$at | SSIM ${ssim#All:} | PSNR ${psnr#average:} dB"
	done
}

cmd=$1
shift
case "$cmd" in
chain) chain "$@" ;;
quality) quality "$@" ;;
*) echo "chain ou quality" >&2; exit 2 ;;
esac
