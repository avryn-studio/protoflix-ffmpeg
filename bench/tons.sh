#!/bin/bash
# The tone filter alone, against Jellyfin's tonemapx: 120 frames of 1080p HDR10
# held raw in memory (decoding is not timed), each filter on 1 and on 4 cores,
# 5 alternated runs, the time of merely reading the frames taken off. Run in a
# Debian 12 container with both FFmpeg builds and the two excerpts mounted:
#
#   bash tons.sh <our ffmpeg> <jellyfin ffmpeg> <excerpts folder> [runs]
set -u
PF=${1:?usage: tons.sh <our ffmpeg> <jellyfin ffmpeg> <excerpts> [runs]}
JF=${2:?}
IN=${3:?}
RUNS=${4:-5}
RAW=/dev/shm/tons
mkdir -p $RAW
HDR="-color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc"
declare -A SIZE=([forrest]=1920x802 [inter]=1920x1080)
for n in forrest inter; do
	$PF -nostdin -v error -i "$IN/$n.mkv" -frames:v 120 -f rawvideo -pix_fmt yuv420p10le -y $RAW/$n.yuv
done
t() { # cpus ffmpeg filter-threads size file vf
	local s=$(date +%s%N)
	taskset -c "$1" "$2" -nostdin -v error -filter_threads "$3" -f rawvideo -pix_fmt yuv420p10le -s "$4" $HDR -i "$5" -vf "$6" -f null - 2>&1 | head -2
	echo $(( ($(date +%s%N) - s) / 1000000 ))
}
PFVF="tonemap_protoflix=peak=1000"
JFVF="setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc,tonemapx=tonemap=bt2390:desat=0:peak=100:t=bt709:m=bt709:p=bt709:format=yuv420p"
echo "extrait | cœurs | lecture seule | tonemap_protoflix | tonemapx (Jellyfin) — ms par passe, moins la lecture"
for n in forrest inter; do
	for c in 1 4; do
		cpus=0; [ $c = 4 ] && cpus=0-3
		r=() p=() j=()
		for i in $(seq $RUNS); do
			r+=($(t $cpus $PF $c "${SIZE[$n]}" $RAW/$n.yuv "null"))
			p+=($(t $cpus $PF $c "${SIZE[$n]}" $RAW/$n.yuv "$PFVF"))
			j+=($(t $cpus $JF $c "${SIZE[$n]}" $RAW/$n.yuv "$JFVF"))
		done
		med() { printf "%s\n" "$@" | sort -n | awk '{v[NR]=$1} END {print v[int((NR+1)/2)]}'; }
		R=$(med "${r[@]}") P=$(med "${p[@]}") J=$(med "${j[@]}")
		echo "$n | $c | $R | $((P - R)) | $((J - R))"
	done
done
