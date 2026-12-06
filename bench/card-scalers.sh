#!/bin/bash
# The cards' scalers against a careful one: each scene decoded once, reduced
# by the processor with zscale's Lanczos (the reference), and by each card's
# scaler with each of its algorithms; VMAF and PSNR of each against the
# reference, at the reduced size. SDR only: the tones are not in it.
#
#   FF=... BANC=... [VA=/dev/dri/renderD129] bash card-scalers.sh <work folder> <films folder>
set -u
FF=${FF:?ProtoFlix ffmpeg}
BANC=${BANC:?ffmpeg with libvmaf}
VA=${VA:-/dev/dri/renderD128}
W=${1:?usage: card-scalers.sh <work folder> <films folder>}
D=${2:?usage: card-scalers.sh <work folder> <films folder>}
mkdir -p "$W"

SCENES=${SCENES:-"heart-a heart-4k-sdr 0
heart-c heart-4k-sdr 30
parfaits parfaits-1080p-h264 10"}

score() { # file: VMAF | PSNR Y
	local v p
	v=$("$BANC" -nostdin -hide_banner -i "$1" -i "$W/ref.mkv" -lavfi \
		"[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=6" -f null - 2>&1 | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	p=$("$FF" -nostdin -hide_banner -i "$1" -i "$W/ref.mkv" -lavfi "[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]psnr" -f null - 2>&1 | grep -o "y:[0-9.]*" | tail -1)
	printf "%6.2f | %s" "${v:-0}" "${p#y:}"
}

echo "scène | taille | échelle | VMAF | PSNR Y"
echo "$SCENES" | while read -r label film start; do
	src=$D/$film.mkv
	read -r sw sh < <("${FF%ffmpeg}ffprobe" -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	for w in 1920 1280 854; do
		[ "$w" -ge "$sw" ] && continue
		h=$(((w * sh / sw + 1) / 2 * 2))
		"$FF" -nostdin -v error -ss "$start" -t 5 -i "$src" -map 0:v -vf "format=yuv420p,zscale=w=$w:h=$h:f=lanczos" -c:v ffv1 -y "$W/ref.mkv"
		run() { # name args...
			local n=$1; shift
			"$FF" -nostdin -v error -ss "$start" -t 5 "$@" -c:v ffv1 -y "$W/out.mkv" 2>&1 | head -2
			echo "$label | ${w}x$h | $n | $(score "$W/out.mkv")"
		}
		run "zscale bicubique (serveur, processeur)" -i "$src" -map 0:v -vf "format=yuv420p,zscale=w=$w:h=$h:f=bicubic"
		for m in hq fast; do
			run "scale_vaapi mode=$m" -init_hw_device vaapi=va:$VA -hwaccel vaapi -hwaccel_device va -hwaccel_output_format vaapi -i "$src" -map 0:v \
				-vf "scale_vaapi=w=$w:h=$h:format=nv12:mode=$m,hwdownload,format=nv12"
		done
		for a in default bilinear bicubic lanczos; do
			run "scale_cuda $a" -hwaccel cuda -hwaccel_output_format cuda -i "$src" -map 0:v \
				-vf "scale_cuda=$w:$h:format=nv12:interp_algo=$a,hwdownload,format=nv12"
		done
		run "scale_vulkan bilinéaire" -init_hw_device drm=dr:$VA -init_hw_device vulkan=vk@dr -filter_hw_device vk -hwaccel vulkan -hwaccel_device vk \
			-hwaccel_output_format vulkan -i "$src" -map 0:v -vf "scale_vulkan=w=$w:h=$h,hwdownload,format=nv12"
	done
done
rm -f "$W/ref.mkv" "$W/out.mkv"
