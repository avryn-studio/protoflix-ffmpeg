#!/bin/bash
# A/B of filter variants in one FFmpeg, on the hybrid chain of a machine whose card
# encodes but cannot decode HEVC (Zetta, Samsung 300E): decode on the processor,
# zscale, tones, NV12, upload, to null. utime, stime and real time from -benchmark.
#   ab_zetta.sh <ffmpeg> <films dir> <seconds> <passes> <film> <variant...>
# A variant is the filter chain after zscale, before hwupload ("{T}" is the tone filter's options).
# No -threads: the server passes none on this chain (cmd-protoflix-auto-*.json).
# Before each run: load under 0.5 and the hottest zone under 58 °C (at most 3 min), page cache emptied.
set -u
X=$1; F=$2; T=$3; N=$4; FILM=$5; shift 5
DEV=/dev/dri/renderD128
quiet() { for i in $(seq 36); do l=$(awk '{print $1}' /proc/loadavg); t=$(( $(cat /sys/class/thermal/thermal_zone*/temp | sort -n | tail -1) / 1000 ));
	awk -v l=$l 'BEGIN{exit !(l<0.5)}' && [ $t -lt 58 ] && return; sleep 5; done; echo "# not quiet: load $l, $t C"; }
case $FILM in
	heart*) sc="zscale=w=1920:h=800:f=bicubic"; tm="" ;;
	forrest*) sc="zscale=w=1920:h=802:f=bicubic"; tm="peak=1000:dynamic=1" ;;
	*) sc="zscale=w=1920:h=1080:f=bicubic"; tm="peak=1242:dynamic=1" ;;
esac
for p in $(seq 1 $N); do
	for v in "$@"; do
		vf="$sc,${v//\{T\}/$tm},hwupload"
		sync; echo 3 > /proc/sys/vm/drop_caches; quiet
		r=$($X -hide_banner -nostdin -nostats -loglevel info -benchmark -init_hw_device vaapi=va:$DEV -filter_hw_device va \
			-skip_loop_filter noref -t $T -i $F/$FILM.mkv -map 0:v:0 -vf "$vf" -f null - 2>&1 | grep -o "utime=.*rtime=[0-9.]*s" | tr '\n' ' ')
		echo "pass=$p film=$FILM variant=$v $r"
	done
done
