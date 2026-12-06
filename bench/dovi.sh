#!/bin/bash
# Step F of engine/ffmpeg/PLAN.md: Dolby Vision profile 5 by tonemap_protoflix
# against libplacebo (mpv's renderer, through Jellyfin's FFmpeg in Vulkan),
# same curve (Hable), same peak (the RPU's source display), from the same
# decoded 4K frames: the RPU does not survive an intermediate file.
#
#   bash dovi.sh <ffmpeg with the filter> <profile 5 file> [work folder]
set -u
N=${1:?usage: dovi.sh <ffmpeg with the filter> <profile 5 file> [work folder]}
F=${2:?}
W=${3:-/var/tmp/dovi}
J=/usr/lib/jellyfin-ffmpeg/ffmpeg
mkdir -p "$W"
PL="libplacebo=format=yuv420p:colorspace=bt709:color_primaries=bt709:color_trc=bt709:range=tv:tonemapping=hable:contrast_recovery=0:gamut_mode=clip:peak_detect=0:apply_dolbyvision=1"
echo "moment | PSNR Y / U / V ProtoFlix face à libplacebo | SSIM | luma moyenne ProtoFlix, libplacebo | sans remise en forme (libplacebo apply_dolbyvision=0)"
for at in 5 30 60 85; do
	$N -nostdin -v error -ss $at -t 4 -i "$F" -map 0:v -vf "tonemap_protoflix" -c:v ffv1 -y "$W/pf.mkv"
	$J -nostdin -v error -init_hw_device vulkan=vk:0 -filter_hw_device vk -ss $at -t 4 -i "$F" -map 0:v -vf "$PL" -c:v ffv1 -y "$W/pl.mkv" 2>/dev/null
	$J -nostdin -v error -init_hw_device vulkan=vk:0 -filter_hw_device vk -ss $at -t 4 -i "$F" -map 0:v -vf "${PL/apply_dolbyvision=1/apply_dolbyvision=0}" -c:v ffv1 -y "$W/raw.mkv" 2>/dev/null
	ps=$($N -nostdin -hide_banner -i "$W/pf.mkv" -i "$W/pl.mkv" -lavfi "[0][1]psnr" -f null - 2>&1 | grep -o "y:[0-9.]* u:[0-9.]* v:[0-9.]*" | tail -1)
	ss=$($N -nostdin -hide_banner -i "$W/pf.mkv" -i "$W/pl.mkv" -lavfi "[0][1]ssim" -f null - 2>&1 | grep -o "All:[0-9.]*" | tail -1)
	rw=$($N -nostdin -hide_banner -i "$W/raw.mkv" -i "$W/pl.mkv" -lavfi "[0][1]psnr" -f null - 2>&1 | grep -o "y:[0-9.]*" | tail -1)
	y() { $N -nostdin -hide_banner -i "$1" -vf signalstats,metadata=print:key=lavfi.signalstats.YAVG:file="$W/y.txt" -f null - >/dev/null 2>&1; awk -F= '/YAVG/ {s+=$2; n++} END {printf "%.1f", s/n}' "$W/y.txt"; }
	echo "$at s | $ps | $ss | $(y "$W/pf.mkv"), $(y "$W/pl.mkv") | PSNR Y $rw"
	$N -nostdin -v error -ss 1 -i "$W/pf.mkv" -ss 1 -i "$W/pl.mkv" -ss 1 -i "$W/raw.mkv" -filter_complex "[0]scale=640:-2[a];[1]scale=640:-2[b];[2]scale=640:-2[c];[a][b][c]vstack=3" -frames:v 1 -q:v 3 -y "$W/dovi-$at.jpg"
done
rm -f "$W"/*.mkv "$W/y.txt"
