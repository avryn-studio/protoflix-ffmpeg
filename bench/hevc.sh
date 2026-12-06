#!/bin/bash
# Step C of engine/ffmpeg/PLAN.md: HEVC against H.264 from the same card, for
# an SDR output. Each scene is made as the server makes it on the card
# (decoded, scaled, HDR tones mapped there) and kept lossless; both encoders
# then start from that very picture, and are scored against it with VMAF:
# only the encoder and its bitrate differ.
#
#   sudo bash hevc.sh <work folder inside the chroot tree>
#
# OVH bench: the server's FFmpeg on the host, the scoring FFmpeg
# (bench/build-vmaf.sh) in the Debian 13 chroot. Nothing else heavy meanwhile.
set -u
R=${CHROOT:-/home/protoflix-essai/trixie}
W=${1:?usage: hevc.sh <work folder, under the chroot>}
FILMS=/srv/banc-media/films
PF=/home/protoflix-essai/ffmpeg-integre/bin/ffmpeg
BANC=/essai/banc/bin/ffmpeg
CW=${W#"$R"}
CORES=8-11
mkdir -p "$W"
mountpoint -q "$R/proc" || mount --bind /proc "$R/proc"
trap 'umount "$R/proc" 2>/dev/null' EXIT
DEV="-init_hw_device vaapi=va:/dev/dri/renderD128 -filter_hw_device va"
HW="-hwaccel vaapi -hwaccel_device va -hwaccel_output_format vaapi"

# label film start hdr
SCENES="forrest-clair forrest-4k-hdr10-aac 40 1
forrest-peau forrest-4k-hdr10-aac 150 1
inter-sombre interstellar-4k-hdr10-dts 30 1
inter-aplats interstellar-4k-hdr10-dts 190 1
heart-eau-sombre heart-4k-sdr-eac3 120 0
heart-feu heart-4k-sdr-eac3 30 0
heart-detail heart-4k-sdr-eac3 70 0
tulsa tulsa-1080p-h264 120 0"

score() { # distorted reference: VMAF mean, mean of the worst 5 %
	local out mean low
	out=$(chroot "$R" "$BANC" -nostdin -hide_banner -i "$1" -i "$2" -lavfi \
		"[0:v]setpts=PTS-STARTPTS[d];[1:v]setpts=PTS-STARTPTS[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=4:log_fmt=csv:log_path=$CW/vmaf.csv" -f null - 2>&1)
	mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
		awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
	printf "%6.2f | %6s" "$mean" "$low"
}

echo "scène | encodeur | débit demandé | débit fait kb/s | VMAF moyen | 5 % pires"
echo "$SCENES" | while read -r label film start hdr; do
	src=$FILMS/$film.mkv
	read -r sw sh < <(${PF%ffmpeg}ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	h=$(( (1920 * sh / sw + 1) / 2 * 2 ))
	# The server's picture on this card (vaapiFilters).
	if [ "$hdr" = 1 ]; then
		h16=$(( (h + 15) / 16 * 16 ))
		vf="scale_vaapi=w=1920:h=$h16,procamp_vaapi=b=16,tonemap_vaapi=format=nv12:p=bt709:t=bt709:m=bt709,scale_vaapi=w=1920:h=$h:format=nv12"
	else
		vf="scale_vaapi=w=1920:h=$h:format=nv12"
	fi
	# shellcheck disable=SC2086
	taskset -c $CORES nice -n 10 $PF -nostdin -v error $DEV $HW -ss "$start" -t 10 -i "$src" -map 0:v -vf "$vf,hwdownload,format=nv12" \
		-c:v ffv1 -level 3 -threads 4 -y "$W/pre.mkv" 2>&1 | grep -v set_mempolicy | head -2
	# The server's rate for a hardware encode at 1080p: 8 Mb/s, half as much again.
	base=12000000
	for enc in "h264_vaapi -profile:v high:$base" "hevc_vaapi -profile:v main:$base" "hevc_vaapi -profile:v main:8000000" \
		"hevc_vaapi -profile:v main:6000000" "hevc_vaapi -profile:v main:4000000" "h264_vaapi -profile:v high:8000000"; do
		codec=${enc%:*} rate=${enc##*:}
		# shellcheck disable=SC2086
		taskset -c $CORES nice -n 10 $PF -nostdin -v error $DEV -i "$W/pre.mkv" -vf format=nv12,hwupload -c:v $codec -rc_mode VBR \
			-b:v $rate -maxrate $rate -bufsize $((rate * 2)) -force_key_frames "expr:gte(t,n_forced*2)" -y "$W/enc.mkv" 2>&1 | grep -v set_mempolicy | head -2
		kb=$(( $(stat -c %s "$W/enc.mkv") * 8 / 10 / 1000 ))
		echo "$label | ${codec%% *} | $((rate / 1000000)) Mb/s | $kb | $(score "$CW/enc.mkv" "$CW/pre.mkv")"
	done
	rm -f "$W/pre.mkv" "$W/enc.mkv"
done
