#!/bin/bash
# Step D of engine/ffmpeg/PLAN.md, at a distance: under a client's bitrate
# limit, which picture size and which x264 settings look best. Every encode
# is brought back to 1080p (bicubic, as a player scales) and scored with VMAF
# against the same 1080p picture before encoding, so sizes compare fairly.
#
#   sudo bash distance.sh <work folder under the chroot>
#
# For each limit: every size at the full budget (90 % of the limit, as the
# server keeps), the server's current choice, and two x264 settings at 720p.
# Same bench as quality.sh (OVH, nothing else heavy running).
set -u
R=${CHROOT:-/home/protoflix-essai/trixie}
W=${1:?usage: distance.sh <work folder under the chroot>}
FILMS=/srv/banc-media/films
PF=/home/protoflix-essai/ffmpeg-integre/bin/ffmpeg
PROBE=/home/protoflix-essai/ffmpeg-integre/bin/ffprobe
BANC=/essai/banc/bin/ffmpeg
CW=${W#"$R"}
CORES=8-11
LIMITS=${LIMITS:-6000 4000 3000 2000 1500}
mkdir -p "$W"
mountpoint -q "$R/proc" || mount --bind /proc "$R/proc"
trap 'umount "$R/proc" 2>/dev/null' EXIT

SCENES=${SCENES:-"forrest-clair forrest-4k-hdr10-aac 40 1
forrest-peau forrest-4k-hdr10-aac 150 1
inter-sombre interstellar-4k-hdr10-dts 30 1
inter-aplats interstellar-4k-hdr10-dts 190 1
heart-eau-sombre heart-4k-sdr-eac3 120 0
heart-feu heart-4k-sdr-eac3 30 0
heart-detail heart-4k-sdr-eac3 70 0"}

score() { # encoded file, its height: VMAF mean, worst 5 %
	local out mean low
	out=$(chroot "$R" "$BANC" -nostdin -hide_banner -i "$1" -i "$CW/pre.mkv" -lavfi \
		"[0:v]scale=1920:$H:flags=bicubic,setpts=PTS-STARTPTS[d];[1:v]setpts=PTS-STARTPTS[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=4:log_fmt=csv:log_path=$CW/vmaf.csv" -f null - 2>&1)
	mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
		awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
	printf "%6.2f | %6s" "$mean" "$low"
}

enc() { # height, rate (b/s), x264 params: prints "kb/s | ms"
	local h=$1 rate=$2 params=$3 w s
	w=$(( (h * 1920 / H + 1) / 2 * 2 ))
	s=$(date +%s%N)
	# shellcheck disable=SC2086
	taskset -c $CORES nice -n 10 $PF -nostdin -v error -i "$W/pre.mkv" -vf "zscale=w=$w:h=$h:f=bicubic,format=yuv420p" \
		-c:v libx264 -preset veryfast -profile:v high -level:v 4.1 -crf 15 -maxrate "$rate" -bufsize $((rate * 2)) \
		-threads 6 -force_key_frames "expr:gte(t,n_forced*2)" -x264-params "log-level=error:$params" -y "$W/enc.mkv" 2>&1 | grep -v set_mempolicy | head -2
	echo "$(( $(stat -c %s "$W/enc.mkv") * 8 / 10 / 1000 )) | $(( ($(date +%s%N) - s) / 1000000 ))"
}

# The server today (playback: heightForBudget, bitrateFor).
bitrate_for() { local h=$1; if [ "$h" -ge 900 ]; then echo 8000000; elif [ "$h" -ge 650 ]; then echo 4000000; elif [ "$h" -ge 400 ]; then echo 2000000; else echo 1200000; fi; }
height_for() { local b=$1; for h in 1080 720 480; do [ $((b * 10)) -ge $(( $(bitrate_for $h) * 8 )) ] && { echo $h; return; }; done; echo 360; }

echo "scène | limite kb/s | taille | réglage | débit fait kb/s | ms | VMAF moyen | 5 % pires"
echo "$SCENES" | while read -r label film start hdr; do
	src=$FILMS/$film.mkv
	read -r sw sh < <($PROBE -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	H=$(( (1920 * sh / sw + 1) / 2 * 2 ))
	vf="zscale=w=1920:h=$H:f=bicubic,format=yuv420p"
	[ "$hdr" = 1 ] && vf="zscale=w=1920:h=$H:f=bicubic,tonemap_protoflix,format=yuv420p"
	taskset -c $CORES nice -n 10 $PF -nostdin -v error -ss "$start" -t 10 -i "$src" -map 0:v -vf "$vf" -c:v ffv1 -level 3 -threads 4 -y "$W/pre.mkv" 2>&1 | grep -v set_mempolicy | head -2
	for lim in $LIMITS; do
		budget=$((lim * 900))
		for h in 1080 720 540 480 360; do
			[ "$h" -gt "$H" ] && [ "$h" = 1080 ] || true
			hh=$(( h * H / 1080 / 2 * 2 ))
			echo "$label | $lim | ${h}p | plein budget | $(enc $hh $budget subme=4) | $(score "$CW/enc.mkv")"
		done
		sh_=$(height_for $budget); sr=$(bitrate_for "$sh_"); [ "$sr" -gt "$budget" ] && sr=$budget
		hh=$(( sh_ * H / 1080 / 2 * 2 ))
		echo "$label | $lim | ${sh_}p | serveur actuel, $((sr / 1000)) kb/s | $(enc $hh $sr subme=4) | $(score "$CW/enc.mkv")"
		hh=$(( 720 * H / 1080 / 2 * 2 ))
		echo "$label | $lim | 720p | ref=3 | $(enc $hh $budget subme=4:ref=3) | $(score "$CW/enc.mkv")"
		echo "$label | $lim | 720p | me=umh | $(enc $hh $budget subme=4:me=umh) | $(score "$CW/enc.mkv")"
	done
	rm -f "$W/pre.mkv" "$W/enc.mkv"
done
