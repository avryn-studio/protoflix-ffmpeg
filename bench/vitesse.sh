#!/bin/bash
# Speed of the server's software chain on this machine: 30 s of each film.
F=${FFMPEG:-/opt/protoflix-essai/out-9-amd64/bin/ffmpeg}
D=/srv/data/films
X264="-c:v libx264 -preset veryfast -profile:v high -level:v 4.1 -crf 15 -threads 2 -force_key_frames expr:gte(t,n_forced*2) -x264-params log-level=error:subme=4"
t() { # label, args...
	local l=$1; shift
	local s e
	s=$(date +%s.%N)
	$F -nostdin -hide_banner -v error "$@" -f null - || echo "$l: échec"
	e=$(date +%s.%N)
	awk -v l="$l" -v s="$s" -v e="$e" 'BEGIN { printf "%-36s %6.1f s  (%.2fx temps reel)\n", l, e - s, 30 / (e - s) }'
}
for f in ${FILMS:-tulsa-1080p-h264:120:0 heart-4k-sdr-eac3:30:0 forrest-4k-hdr10-aac:40:1 interstellar-4k-hdr10-dts:30:1}; do
	IFS=: read -r n ss hdr <<<"$f"
	# shellcheck disable=SC2086
	t "$n decodage seul" $DEC -ss "$ss" -t 30 -i "$D/$n.mkv" -map 0:v
	for h in ${HEIGHTS:-720 1080}; do
		r=$([ "$h" = 720 ] && echo 4000000 || echo 8000000)
		if [ "$hdr" = 1 ]; then vf="scale=w=-2:h=$h,format=yuv420p10le,tonemap_protoflix=dynamic=1,format=yuv420p"; else vf="scale=w=-2:h=$h,format=yuv420p"; fi
		# shellcheck disable=SC2086
		t "$n -> ${h}p" $DEC -ss "$ss" -t 30 -i "$D/$n.mkv" -map 0:v -vf "$vf" $X264 -maxrate $r -bufsize $((r * 2))
	done
done
