#!/bin/bash
# Step G of engine/ffmpeg/PLAN.md: the time from launch to the first HLS
# segment, as the server runs a conversion (2 s fMP4 segments, x264 veryfast
# CRF 15 under a cap, tonemap_protoflix), at the start and after a seek, with
# the input's analysis and x264's lookahead as they are and reduced.
#
#   bash startup.sh <ffmpeg> <film> [seek seconds] [work folder]
#
# OVH bench: on cores 8-11, nothing else heavy meanwhile.
set -u
N=${1:?usage: startup.sh <ffmpeg> <film> [seek] [work]}
F=${2:?usage: startup.sh <ffmpeg> <film> [seek] [work]}
SEEK=${3:-600}
W=${4:-/var/tmp/startup}
CORES=${CORES:-8-11}
mkdir -p "$W"

# Milliseconds until the first segment is whole (temp_file: renamed when done).
first() {
	local label=$1; shift
	rm -rf "$W/out"; mkdir -p "$W/out"
	local s=$(date +%s%N)
	(cd "$W/out" && exec taskset -c "$CORES" nice -n 15 "$N" -nostdin -hide_banner -loglevel error "$@" \
		-sn -dn -map_metadata -1 -map_chapters -1 -f hls -hls_time 2 -hls_playlist_type event -hls_list_size 0 \
		-hls_segment_type fmp4 -hls_fmp4_init_filename init.mp4 -hls_segment_filename seg%05d.m4s \
		-hls_flags independent_segments+temp_file -hls_segment_options use_editlist=0 index.m3u8) &
	local pid=$!
	while [ ! -f "$W/out/seg00000.m4s" ] && kill -0 $pid 2>/dev/null; do sleep 0.01; done
	local ms=$(( ($(date +%s%N) - s) / 1000000 ))
	kill $pid 2>/dev/null; wait $pid 2>/dev/null
	echo "$label: $ms ms"
}

X264="-c:v libx264 -preset veryfast -profile:v high -level:v 4.1 -crf 15 -maxrate 8000000 -bufsize 16000000 -threads 4 -force_key_frames expr:gte(t,n_forced*2)"
VF="-vf zscale=w=1920:h=-2:f=bicubic,format=yuv420p10le,tonemap_protoflix"
AUD="-map 0:a:0 -c:a aac -aac_coder twoloop -ac 2 -b:a 192000"
for at in 0 "$SEEK"; do
	SS=""; [ "$at" != 0 ] && SS="-ss $at"
	for probe in "" "-probesize 1000000 -analyzeduration 500000"; do
		for la in "subme=4" "subme=4:rc-lookahead=5" "subme=4:rc-lookahead=0:sync-lookahead=0"; do
			first "at $at, probe '${probe:-default}', $la" -readrate 1.5 -readrate_initial_burst 60 $probe $SS -i "$F" \
				-map 0:v:0 $VF $X264 -x264-params "log-level=error:$la" $AUD
		done
	done
	first "at $at, remux" -readrate 1.5 -readrate_initial_burst 60 $SS -i "$F" -map 0:v:0 -c:v copy -tag:v hvc1 $AUD
done
