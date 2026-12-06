#!/bin/bash
# The Windows tower's bench (README, « Windows : notre FFmpeg sur la tour »):
# the same few measures for any FFmpeg, ours or another, on the kit's clips
# (bench/kit). Run from Git Bash or MSYS2; each measure is the best of RUNS
# runs (default 3), the first thrown away when COLD=1 (default).
#
#   FF=<ffmpeg.exe> CLIPS=<kit clips folder> bash windows.sh [what...]
#
# what: dec tone x264 chain aac nvidia (default: all). Nothing else heavy
# should run meanwhile.
set -u
FF=${FF:?FF: the ffmpeg.exe tried}
CLIPS=${CLIPS:?CLIPS: the kit clips folder}
RUNS=${RUNS:-3}
TMP=${TMP_DIR:-${TMPDIR:-/tmp}/pf-bench-$$}
mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT
now() { date +%s%N; }
# best <command...>: the best wall time of RUNS runs, in seconds, after one
# run not counted (caches, the card waking up).
best() {
	local b=999999999999 s e i
	[ "${COLD:-1}" = 1 ] && "$@" >/dev/null 2>&1
	for i in $(seq "$RUNS"); do
		s=$(now); "$@" >/dev/null 2>"$TMP/err" || { echo "ÉCHEC: $(head -c 300 "$TMP/err")"; return; }
		e=$(now)
		[ $((e - s)) -lt "$b" ] && b=$((e - s))
	done
	awk -v n="$b" 'BEGIN { printf "%.2f\n", n / 1e9 }'
}
what=${*:-dec tone x264 chain aac nvidia}
echo "FFmpeg: $("$FF" -hide_banner -version | head -1)"
for w in $what; do
	case $w in
	dec)
		for c in "$CLIPS"/*.mkv; do
			echo "décodage | $(basename "$c") | $(best "$FF" -nostdin -v error -i "$c" -map 0:v -f null -) s"
		done
		;;
	tone)
		RAW=$TMP/hdr1080.yuv
		"$FF" -nostdin -v error -i "$CLIPS/hdr10-4k-hevc-eac3.mkv" -frames:v 48 -vf scale=1920:1080,format=yuv420p10le -f rawvideo -y "$RAW"
		for t in 1 16; do
			echo "tons 1080p, 480 images | $t fils | $(best "$FF" -nostdin -v error -filter_threads $t -stream_loop 9 -f rawvideo -pix_fmt yuv420p10le -s 1920x1080 \
				-color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc -i "$RAW" -vf tonemap_protoflix=peak=1000 -f null -) s"
		done
		;;
	x264)
		# The server's software encode at 1080p (x264 veryfast, its settings).
		echo "x264 1080p veryfast | h264-1080p | $(best "$FF" -nostdin -v error -i "$CLIPS/h264-1080p-dts.mkv" -map 0:v -c:v libx264 -preset veryfast \
			-profile:v high -b:v 8000000 -maxrate 8000000 -bufsize 16000000 -x264-params log-level=error:subme=1 -f null -) s"
		;;
	chain)
		# 4K HDR10 to 1080p H.264 on the processor, the server's filters.
		echo "chaîne processeur HDR10 4K→1080p | $(best "$FF" -nostdin -v error -i "$CLIPS/hdr10-4k-hevc-eac3.mkv" -map 0:v \
			-vf zscale=w=1920:h=1080:f=bicubic,tonemap_protoflix=peak=1000,format=yuv420p -c:v libx264 -preset veryfast \
			-profile:v high -b:v 8000000 -maxrate 8000000 -bufsize 16000000 -x264-params log-level=error:subme=1 -f null -) s"
		;;
	aac)
		echo "AAC 5.1→stéréo 192k nmr | $(best "$FF" -nostdin -v error -i "$CLIPS/hdr10-4k-hevc-eac3.mkv" -map 0:a -ac 2 -c:a aac -aac_coder nmr -b:a 192k -f null -) s"
		;;
	nvidia)
		# The server's card chain: NVDEC, scale_cuda in 10 bits, our CUDA tones, NVENC.
		echo "chaîne Nvidia HDR10 4K→1080p | $(best "$FF" -nostdin -v error -hwaccel cuda -hwaccel_output_format cuda -i "$CLIPS/hdr10-4k-hevc-eac3.mkv" -map 0:v \
			-vf scale_cuda=1920:1080:format=p010le:interp_algo=lanczos,tonemap_protoflix_cuda=peak=1000 -c:v h264_nvenc -profile:v high -preset p4 \
			-b:v 8000000 -maxrate 8000000 -bufsize 16000000 -f null -) s"
		;;
	esac
done
