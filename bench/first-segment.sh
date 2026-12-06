#!/bin/bash
# A shorter first HLS segment: the time until the player has something to
# show, at the start and after a seek, with the server's 2 s segments and
# with a first segment of 1 s (-hls_init_time 1, a keyframe at 1 s, then
# every 2 s as now), and the segments each one cuts.
#
#   [PRE="<options before the input>"] VIDEO="<encoder and filters>" bash first-segment.sh <ffmpeg> <film> [seek seconds] [work folder]
#
# OVH: cores 8-11, nothing else heavy meanwhile. Each case is run three
# times, the first one thrown away (cold caches).
set -u
N=${1:?usage: first-segment.sh <ffmpeg> <film> [seek] [work]}
F=${2:?usage: first-segment.sh <ffmpeg> <film> [seek] [work]}
SEEK=${3:-600}
W=${4:-/var/tmp/first-segment}
CORES=${CORES:-8-11}
RUN=${RUN:-taskset -c $CORES nice -n 15}
VIDEO=${VIDEO:?the video part of the command: encoder, filters, without -force_key_frames}
PRE=${PRE:-}
mkdir -p "$W"

# Milliseconds until the first segment is whole (temp_file: renamed when done),
# then the playlist's first durations once 12 s are written.
first() {
	local label=$1 keys=$2 init=$3; shift 3
	rm -rf "$W/out"; mkdir -p "$W/out"
	local s=$(date +%s%N)
	# shellcheck disable=SC2086
	(cd "$W/out" && exec $RUN "$N" -nostdin -hide_banner -loglevel error "$@" $VIDEO -force_key_frames "$keys" \
		-sn -dn -map_metadata -1 -map_chapters -1 -f hls -hls_time 2 $init -hls_playlist_type event -hls_list_size 0 \
		-hls_segment_type fmp4 -hls_fmp4_init_filename init.mp4 -hls_segment_filename seg%05d.m4s \
		-hls_flags independent_segments+temp_file -hls_segment_options use_editlist=0 index.m3u8) &
	local pid=$!
	while [ ! -f "$W/out/seg00000.m4s" ] && kill -0 $pid 2>/dev/null; do sleep 0.01; done
	local ms=$(( ($(date +%s%N) - s) / 1000000 ))
	while [ ! -f "$W/out/seg00006.m4s" ] && kill -0 $pid 2>/dev/null; do sleep 0.05; done
	kill $pid 2>/dev/null; wait $pid 2>/dev/null
	echo "$label | $ms ms | $(grep -o 'EXTINF:[0-9.]*' "$W/out/index.m3u8" | cut -d: -f2 | head -6 | tr '\n' ' ')"
}

NOW="expr:gte(t,n_forced*2)"
SHORT="expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))"
echo "cas | premier segment | durées des premiers segments"
for at in 0 "$SEEK"; do
	SS=""; [ "$at" != 0 ] && SS="-ss $at"
	for k in 1 2 3; do
		first "à $at s, segments de 2 s ($k)" "$NOW" "" $PRE -readrate 1.5 -readrate_initial_burst 60 $SS -i "$F" -map 0:v:0
		first "à $at s, premier d'1 s ($k)" "$SHORT" "-hls_init_time 1" $PRE -readrate 1.5 -readrate_initial_burst 60 $SS -i "$F" -map 0:v:0
	done
done
