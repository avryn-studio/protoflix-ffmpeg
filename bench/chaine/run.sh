#!/bin/sh
# run.sh <ffmpeg> <case: hdr|sdr|ihdr> <outdir> [extra x264 opts...]
# The server's exact chain (ffmpeg.go), 30 s, HLS fMP4 into <outdir>.
FF=$1; CASE=$2; OUT=$3; shift 3
DT=${DT:-6}; ET=${ET:-12}; FT=${FT:-2}
FILMS=${FILMS:-/opt/pf/films}
case $CASE in
hdr) IN=$FILMS/forrest-4k-hdr10.mkv; VF="zscale=w=1920:h=802:f=bicubic,tonemap_protoflix=peak=1000:dynamic=1,format=yuv420p"; RATE=8000000;;
ihdr) IN=$FILMS/interstellar-4k-hdr10.mkv; VF="zscale=w=1920:h=1080:f=bicubic,tonemap_protoflix=peak=1000:dynamic=1,format=yuv420p"; RATE=8000000;;
sdr) IN=$FILMS/heart-4k-sdr.mkv; VF="zscale=w=1920:h=800:f=bicubic,format=yuv420p"; RATE=8000000;;
esac
VF=${VFX:-$VF}
rm -rf "$OUT"; mkdir -p "$OUT"; cd "$OUT"
exec $PRE "$FF" -nostdin -hide_banner -loglevel error -threads $DT -filter_threads $FT ${SEEK:+-ss $SEEK} -i "$IN" -t ${DUR:-30} \
 -map 0:0 -vf "$VF" -c:v libx264 -preset veryfast -profile:v high -level:v 4.1 -crf 15 -maxrate $RATE -bufsize $((RATE*2)) \
 -threads $ET -force_key_frames 'expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))' \
 -x264-params "log-level=error:subme=3:trellis=1:me=dia:rc-lookahead=20${X264X:+:$X264X}" "$@" \
 ${NOAUDIO:+-an} ${NOAUDIO:-"-map" "0:1" "-af" "aresample=rematrix_maxval=8:out_chlayout=stereo,alimiter=limit=0.891:level=false:latency=true" "-c:a" "aac" "-ac" "2" "-b:a" "192000" "-threads:a" "1"} \
 -sn -dn -map_metadata -1 -map_chapters -1 \
 -f hls -hls_time 2 -hls_init_time 1 -hls_playlist_type event -hls_list_size 0 -hls_segment_type fmp4 \
 -hls_fmp4_init_filename init.mp4 -hls_segment_filename 'seg%05d.m4s' -hls_flags independent_segments+temp_file \
 -hls_segment_options use_editlist=0 index.m3u8
