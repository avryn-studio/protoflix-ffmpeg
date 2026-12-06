#!/bin/bash
# A card's encoder, several settings at the same bitrate cap: VMAF (mean, worst
# 5 %), the bitrate actually made, and the speed. Each scene is made as the
# server makes it on the card and kept lossless; every setting starts from that
# very picture (as bench/hevc-card.sh). One setting per line of $SETTINGS:
#   <label>|<encoder and its options, without -b:v/-maxrate/-bufsize>
# RATE is the cap (the server's: 12 Mb/s for a card in 1080p).
#
#   CARD=nvidia|vaapi [DEV=...] [RATE=12000000] SETTINGS="..." FF=... BANC=... \
#     bash encoder-settings.sh <work folder> <films folder>
set -u
FF=${FF:?ProtoFlix ffmpeg}
BANC=${BANC:?ffmpeg with libvmaf}
CARD=${CARD:-nvidia}
DEV=${DEV:-/dev/dri/renderD128}
RATE=${RATE:-12000000}
SETTINGS=${SETTINGS:?settings, one per line: label|encoder options}
W=${1:?usage: encoder-settings.sh <work folder> <films folder>}
D=${2:?usage: encoder-settings.sh <work folder> <films folder>}
mkdir -p "$W"

SCENES=${SCENES:-"heart-a heart-4k-sdr 0 0
heart-b heart-4k-sdr 15 0
heart-c heart-4k-sdr 30 0
forrest-a forrest-4k-hdr10 0 1
forrest-b forrest-4k-hdr10 25 1
inter-a interstellar-4k-hdr10 0 1
inter-b interstellar-4k-hdr10 25 1
avatar avatar-4k-dv 10 1
parfaits parfaits-1080p-h264 10 0"}

score() { # distorted reference: VMAF mean | mean of the worst 5 %
	local out mean low
	"$FF" -nostdin -v error -i "$1" -c:v ffv1 -level 3 -threads 6 -y "$W/dist.mkv"
	out=$("$BANC" -nostdin -hide_banner -i "$W/dist.mkv" -i "$2" -lavfi \
		"[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=6:log_fmt=csv:log_path=$W/vmaf.csv" -f null - 2>&1)
	mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
		awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
	printf "%6.2f | %6s" "${mean:-0}" "$low"
}

if [ "$CARD" = vaapi ]; then
	IN=(-init_hw_device "vaapi=va:$DEV" -filter_hw_device va -hwaccel vaapi -hwaccel_device va -hwaccel_output_format vaapi)
	UP=(-init_hw_device "vaapi=va:$DEV" -filter_hw_device va)
	UPF=(-vf format=nv12,hwupload)
else
	IN=(-hwaccel cuda -hwaccel_output_format cuda)
	UP=()
	UPF=()
fi

echo "scène | réglage | débit fait kb/s | images/s | VMAF moyen | 5 % pires"
echo "$SCENES" | while read -r label film start hdr; do
	src=$D/$film.mkv
	read -r sw sh < <("${FF%ffmpeg}ffprobe" -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	h=$(((1920 * sh / sw + 1) / 2 * 2))
	[ "$CARD" = vaapi ] && h=$((h / 16 * 16))
	if [ "$CARD" = vaapi ]; then
		scale="scale_vaapi=w=1920:h=$h:format=p010,hwdownload,format=p010le"
		[ "$hdr" = 1 ] || scale="scale_vaapi=w=1920:h=$h:format=nv12,hwdownload,format=nv12"
	else
		scale="scale_cuda=1920:$h:format=p010le,hwdownload,format=p010le"
		[ "$hdr" = 1 ] || scale="scale_cuda=1920:$h:format=nv12,hwdownload,format=nv12"
	fi
	vf="$scale,format=yuv420p"
	[ "$hdr" = 1 ] && vf="$scale,tonemap_protoflix=dynamic=1,format=yuv420p"
	"$FF" -nostdin -v error "${IN[@]}" -ss "$start" -t 10 -i "$src" -map 0:v -vf "$vf" \
		-c:v ffv1 -level 3 -threads 6 -y "$W/pre.mkv" 2>&1 | head -2
	echo "$SETTINGS" | while IFS='|' read -r name opts; do
		[ -z "$name" ] && continue
		s=$(date +%s.%N)
		# shellcheck disable=SC2086
		"$FF" -nostdin -v error "${UP[@]}" -i "$W/pre.mkv" -fps_mode passthrough "${UPF[@]}" $opts \
			-maxrate "$RATE" -bufsize $((RATE * 2)) -force_key_frames "expr:gte(t,n_forced*2)" -y "$W/out.mp4" 2>&1 | head -2
		e=$(date +%s.%N)
		kb=$(($(stat -c %s "$W/out.mp4") * 8 / 10 / 1000))
		fps=$(awk -v s="$s" -v e="$e" 'BEGIN { printf "%.0f", 240 / (e - s) }')
		echo "$label | $name | $kb | $fps | $(score "$W/out.mp4" "$W/pre.mkv")"
	done
	rm -f "$W/pre.mkv" "$W/out.mp4" "$W/dist.mkv"
done
