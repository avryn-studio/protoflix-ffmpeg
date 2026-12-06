#!/bin/bash
# Step C on the Pixel 6: HEVC against H.264 from its MFC, for an SDR output at
# 1080p. The scenes are the ones of hevc.sh, made on OVH's card as the server
# makes them (decoded, scaled, HDR tones mapped), then kept nearly lossless
# (x264 at CRF 4) so that they travel: that file is both what the MFC encodes
# and what it is scored against, so only the encoder and its bitrate differ.
#
#   sudo bash hevc-pixel.sh prep  <folder>   # on OVH: the reference scenes
#   bash hevc-pixel.sh encode <folder>       # on the Pixel, nobody watching
#   sudo bash hevc-pixel.sh score <folder>   # on OVH: VMAF of what came back
#
# The reference files go to the Pixel and the encodes come back by scp. On OVH,
# the server's FFmpeg on the host and the scoring FFmpeg (build-vmaf.sh) in the
# Debian 13 chroot, as for hevc.sh. Nothing else heavy meanwhile.
set -u
STEP=${1:?usage: hevc-pixel.sh prep|encode|score <folder>}
W=${2:?usage: hevc-pixel.sh prep|encode|score <folder>}
R=${CHROOT:-/home/protoflix-essai/trixie}
FILMS=/srv/banc-media/films
PF=/home/protoflix-essai/ffmpeg-integre/bin/ffmpeg
BANC=/essai/banc/bin/ffmpeg
CORES=8-11
# The server's rates at 1080p (gs101Codec: -b:v, -maxrate, twice as much buffer).
RATES="12000000 8000000 6000000 4000000"

# label film start hdr
SCENES="forrest-clair forrest-4k-hdr10-aac 40 1
forrest-peau forrest-4k-hdr10-aac 150 1
inter-sombre interstellar-4k-hdr10-dts 30 1
inter-aplats interstellar-4k-hdr10-dts 190 1
heart-eau-sombre heart-4k-sdr-eac3 120 0
heart-feu heart-4k-sdr-eac3 30 0
heart-detail heart-4k-sdr-eac3 70 0
tulsa tulsa-1080p-h264 120 0"

case $STEP in
prep)
	mkdir -p "$W"
	DEV="-init_hw_device vaapi=va:/dev/dri/renderD128 -filter_hw_device va"
	HW="-hwaccel vaapi -hwaccel_device va -hwaccel_output_format vaapi"
	echo "$SCENES" | while read -r label film start hdr; do
		src=$FILMS/$film.mkv
		read -r sw sh < <(${PF%ffmpeg}ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
		h=$(( (1920 * sh / sw + 1) / 2 * 2 ))
		if [ "$hdr" = 1 ]; then
			h16=$(( (h + 15) / 16 * 16 ))
			vf="scale_vaapi=w=1920:h=$h16,procamp_vaapi=b=16,tonemap_vaapi=format=nv12:p=bt709:t=bt709:m=bt709,scale_vaapi=w=1920:h=$h:format=nv12"
		else
			vf="scale_vaapi=w=1920:h=$h:format=nv12"
		fi
		# shellcheck disable=SC2086
		taskset -c $CORES nice -n 10 $PF -nostdin -v error $DEV $HW -ss "$start" -t 10 -i "$src" -map 0:v -vf "$vf,hwdownload,format=nv12,format=yuv420p" \
			-c:v libx264 -preset medium -crf 4 -threads 4 -y "$W/$label.mkv" 2>&1 | grep -v set_mempolicy | head -2
		echo "$label: $(( $(stat -c %s "$W/$label.mkv") / 1000000 )) Mo"
	done
	chown -R 969:968 "$W"
	;;
encode)
	F=${FFMPEG:-/opt/protoflix-test/ffmpeg/bin/ffmpeg}
	for ref in "$W"/*.mkv; do
		case $ref in *@*) continue ;; esac
		label=$(basename "$ref" .mkv)
		for codec in h264_v4l2m2m hevc_v4l2m2m; do
			for rate in $RATES; do
				# What the server gives the MFC (gs101Codec), the scaling already done.
				$F -nostdin -v error -i "$ref" -vf format=nv12 -c:v $codec -num_capture_buffers 16 -b:v $rate -maxrate $rate \
					-bufsize $((rate * 2)) -force_key_frames "expr:gte(t,n_forced*2)" -y "$W/$label@${codec%%_*}@$((rate / 1000000)).mkv" || echo "$label $codec $rate: échec"
			done
		done
		echo "$label fait"
	done
	;;
score)
	CW=${W#"$R"}
	mountpoint -q "$R/proc" || mount --bind /proc "$R/proc"
	trap 'umount "$R/proc" 2>/dev/null' EXIT
	echo "scène | encodeur | débit demandé | débit fait kb/s | VMAF moyen | 5 % pires"
	for enc in "$W"/*@*.mkv; do
		b=$(basename "$enc" .mkv) label=${b%%@*} rest=${b#*@}
		codec=${rest%@*} rate=${rest#*@}
		out=$(chroot "$R" taskset -c $CORES nice -n 10 "$BANC" -nostdin -hide_banner -i "$CW/$b.mkv" -i "$CW/$label.mkv" -lavfi \
			"[0:v]setpts=PTS-STARTPTS[d];[1:v]setpts=PTS-STARTPTS[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=4:log_fmt=csv:log_path=$CW/vmaf.csv" -f null - 2>&1)
		mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
		low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
			awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
		echo "$label | $codec | $rate Mb/s | $(( $(stat -c %s "$enc") * 8 / 10 / 1000 )) | $mean | $low"
	done | sort
	;;
esac
