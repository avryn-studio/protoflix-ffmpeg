#!/bin/bash
# Q-3 of PLAN-V2.md: our tones against the same curve with no gamut limit,
# in dE ITP (bench/gamut.py), for each option string given.
#
#   bash gamut.sh <bench ffmpeg> <our ffmpeg> <film> <start s> <frames> "<options>"...
#
# The film reduced to 1080p in 10 bits as the server does; peak fixed at 1000
# nits on both sides. Needs python3 with numpy.
set -u
export LC_ALL=C
B=${1:?usage}; O=${2:?usage}; F=${3:?usage}; SS=${4:?usage}; N=${5:?usage}; shift 5
HERE=$(cd "$(dirname "$0")" && pwd)
W=${WORK:-$(mktemp -d)}
T="setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc:range=tv:chroma_location=left"
"$O" -nostdin -v error -ss "$SS" -i "$F" -map 0:v:0 -frames:v "$N" -vf "zscale=w=1920:h=-2:f=bicubic,format=yuv420p10le" -c:v rawvideo -y "$W/in.nut" || exit 1
H=$("$B" -v error -i "$W/in.nut" -show_entries stream=height -of csv=p=0 2>/dev/null || echo 0)
[ "$H" -gt 0 ] 2>/dev/null || H=$("$O" -nostdin -i "$W/in.nut" 2>&1 | grep -o "1920x[0-9]*" | head -1 | cut -dx -f2)
"$B" -nostdin -v error -i "$W/in.nut" -vf "$T,zscale=t=linear:npl=100:p=bt709,format=gbrpf32le,tonemap=hable:desat=0:peak=10" -f rawvideo -y "$W/ideal.raw" || exit 1
for o in "$@"; do
	"$O" -nostdin -v error -i "$W/in.nut" -vf "$T,tonemap_protoflix=peak=1000${o:+:$o}" -c:v rawvideo -y "$W/ours.nut" || exit 1
	"$B" -nostdin -v error -i "$W/ours.nut" -vf "setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv:chroma_location=left,zscale=m=bt709:t=bt709:p=bt709:r=tv,format=gbrpf32le" -f rawvideo -y "$W/ours.raw" || exit 1
	printf "%s %s s, %-22s " "$(basename "$F" | cut -c1-14)" "$SS" "${o:-actuel}"
	python3 "$HERE/gamut.py" "$W/ideal.raw" "$W/ours.raw" 1920 "$H" "$N"
done
