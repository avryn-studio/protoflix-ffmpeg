#!/bin/bash
# What each stage of the hybrid chain costs (decode on the processor, zscale, tones, NV12, upload, the card's
# encoder), on a machine whose card encodes H.264 but cannot decode HEVC (Zetta, Samsung 300E, HD 3000).
# The server's own command for a 4K film, cut stage by stage, each to -f null; utime, stime and real time.
#   etages_zetta.sh <ffmpeg> <films dir> <seconds> <passes> [film...]
# Before each run: load under 0.5 and the hottest zone under 58 °C (at most 3 min), page cache emptied.
set -u
X=$1; F=$2; T=$3; N=$4; shift 4
FILMS=${*:-forrest-4k-hdr10 heart-4k-sdr interstellar-4k-hdr10}
DEV=/dev/dri/renderD128
quiet() { for i in $(seq 36); do l=$(awk '{print $1}' /proc/loadavg); t=$(( $(cat /sys/class/thermal/thermal_zone*/temp | sort -n | tail -1) / 1000 ));
	awk -v l=$l 'BEGIN{exit !(l<0.5)}' && [ $t -lt 58 ] && return; sleep 5; done; echo "# not quiet: load $l, $t C"; }
for p in $(seq 1 $N); do
	for f in $FILMS; do
		case $f in
			heart*) sc="zscale=w=1920:h=800:f=bicubic"; tm="" ;;
			forrest*) sc="zscale=w=1920:h=802:f=bicubic"; tm="tonemap_protoflix=peak=1000:dynamic=1" ;;
			*) sc="zscale=w=1920:h=1080:f=bicubic"; tm="tonemap_protoflix=peak=1242:dynamic=1" ;;
		esac
		base="$sc${tm:+,$tm}"
		for st in dec scale tones nv12 upload encode; do
			case $st in
				dec) vf=""; enc="-f null -" ;;
				scale) vf="$sc"; enc="-f null -" ;;
				tones) [ -z "$tm" ] && continue; vf="$base"; enc="-f null -" ;;
				nv12) vf="$base,format=nv12"; enc="-f null -" ;;
				upload) vf="$base,format=nv12,hwupload"; enc="-f null -" ;;
				encode) vf="$base,format=nv12,hwupload"; enc="-c:v h264_vaapi -profile:v high -rc_mode VBR -b:v 12000000 -maxrate 12000000 -bufsize 24000000 -f null -" ;;
			esac
			sync; echo 3 > /proc/sys/vm/drop_caches; quiet
			r=$($X -hide_banner -nostdin -nostats -loglevel info -benchmark -init_hw_device vaapi=va:$DEV -filter_hw_device va \
				-skip_loop_filter noref -t $T -i $F/$f.mkv -map 0:v:0 ${vf:+-vf $vf} $enc 2>&1 | grep -o "utime=.*rtime=[0-9.]*s" | tr '\n' ' ')
			echo "pass=$p film=$f stage=$st $r"
		done
	done
done
