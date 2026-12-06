#!/bin/bash
# Steps B and C on a card of this machine: HEVC against H.264 from the same
# encoder, for an SDR output, and x264 as the server runs it for reference. Each
# scene is made as the server makes it on the card (decoded and scaled there,
# HDR tones on the processor) and kept lossless; the encoders then start from
# that very picture, with the server's settings (nvidiaCodec, vaapiCodec,
# codecArgs), and are scored against it with VMAF: only the encoder and its
# bitrate differ. Same table as bench/hevc.sh (UHD 750).
#
#   CARD=nvidia|vaapi [DEV=/dev/dri/renderD128] FF=<ProtoFlix ffmpeg> BANC=<ffmpeg with libvmaf> \
#     bash hevc-card.sh <work folder> <films folder>
#
# Films: the 45 s excerpts of the Pixel's films (engine/ffmpeg/README.md, the
# hybrid laptop). Nothing else heavy meanwhile.
set -u
FF=${FF:?ProtoFlix ffmpeg}
BANC=${BANC:?ffmpeg with libvmaf}
CARD=${CARD:-nvidia}
DEV=${DEV:-/dev/dri/renderD128}
W=${1:?usage: hevc-card.sh <work folder> <films folder>}
D=${2:?usage: hevc-card.sh <work folder> <films folder>}
mkdir -p "$W"

# label film start hdr
SCENES=${SCENES:-"heart-a heart-4k-sdr 0 0
heart-b heart-4k-sdr 15 0
heart-c heart-4k-sdr 30 0
forrest-a forrest-4k-hdr10 0 1
forrest-b forrest-4k-hdr10 25 1
inter-a interstellar-4k-hdr10 0 1
inter-b interstellar-4k-hdr10 25 1
avatar avatar-4k-dv 10 1
parfaits parfaits-1080p-h264 10 0"}

score() { # distorted reference: VMAF mean, mean of the worst 5 %
	local out mean low
	# Decoded by ProtoFlix's FFmpeg first: the scoring one (8.1) ignores the
	# crop AMD's HEVC encoder writes, and reads 1920x810 for 1920x802.
	"$FF" -nostdin -v error -i "$1" -c:v ffv1 -level 3 -threads 6 -y "$W/dist.mkv"
	out=$("$BANC" -nostdin -hide_banner -i "$W/dist.mkv" -i "$2" -lavfi \
		"[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=6:log_fmt=csv:log_path=$W/vmaf.csv" -f null - 2>&1)
	mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
		awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
	printf "%6.2f | %6s" "$mean" "$low"
}

enc() { # out codec profile rate, with the server's settings
	local out=$1 codec=$2 profile=$3 rate=$4 hw=() up=() opts=()
	case $codec in
	*_nvenc) opts=(-forced-idr 1 -preset p7 -tune hq -rc vbr -spatial-aq 1 -b:v "$rate" -maxrate "$rate") ;;
	*_vaapi)
		hw=(-init_hw_device "vaapi=va:$DEV" -filter_hw_device va)
		up=(-vf format=nv12,hwupload)
		opts=(-rc_mode VBR -b:v "$rate" -maxrate "$rate") ;;
	libx264) opts=(-preset veryfast -crf 15 -maxrate "$rate" -threads 6 -x264-params log-level=error:subme=4) ;;
	esac
	"$FF" -nostdin -v error "${hw[@]}" -i "$W/pre.mkv" -fps_mode passthrough "${up[@]}" -c:v "$codec" -profile:v "$profile" \
		"${opts[@]}" -bufsize $((rate * 2)) -force_key_frames "expr:gte(t,n_forced*2)" -y "$W/$out" 2>&1 | head -2
	echo $(($(stat -c %s "$W/$out") * 8 / 10 / 1000))
}

if [ "$CARD" = vaapi ]; then
	IN=(-init_hw_device "vaapi=va:$DEV" -filter_hw_device va -hwaccel vaapi -hwaccel_device va -hwaccel_output_format vaapi)
	H264=h264_vaapi HEVC=hevc_vaapi
else
	IN=(-hwaccel cuda -hwaccel_output_format cuda)
	H264=h264_nvenc HEVC=hevc_nvenc
fi

echo "scène | encodeur | débit demandé | débit fait kb/s | VMAF moyen | 5 % pires"
echo "$SCENES" | while read -r label film start hdr; do
	src=$D/$film.mkv
	read -r sw sh < <("${FF%ffmpeg}ffprobe" -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	h=$(((1920 * sh / sw + 1) / 2 * 2))
	# AMD: the height the server gives its HEVC there (Hardware.HEVCHeight16).
	[ "$CARD" = vaapi ] && h=$((h / 16 * 16))
	# The server's picture on this card (nvidiaScaleAndDownload, vaapiScaleAndDownload).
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
	for c in "$H264 high 12000000" "$HEVC main 12000000" "$HEVC main 8000000" "$H264 high 8000000" "$HEVC main 4000000" \
		"$H264 high 4000000" "libx264 high 8000000" "libx264 high 4000000"; do
		read -r codec profile rate <<<"$c"
		kb=$(enc out.mp4 "$codec" "$profile" "$rate")
		echo "$label | $codec | $((rate / 1000000)) Mb/s | $kb | $(score "$W/out.mp4" "$W/pre.mkv")"
	done
	rm -f "$W/pre.mkv" "$W/out.mp4" "$W/dist.mkv"
done
