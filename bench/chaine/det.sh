#!/bin/sh
# det.sh <ffmpeg> <case: hdr|sdr> [extra zscale options]: the server's picture chain, 5 s,
# x264 with one thread and no VBV (deterministic), the encoded packets' framemd5.
FF=$1; CASE=$2; ZX=$3
FILMS=${FILMS:-/opt/pf/films}
case $CASE in
hdr) IN=$FILMS/forrest-4k-hdr10.mkv; VF="zscale=w=1920:h=802:f=bicubic$ZX,tonemap_protoflix=peak=1000:dynamic=1,format=yuv420p";;
sdr) IN=$FILMS/heart-4k-sdr.mkv; VF="zscale=w=1920:h=800:f=bicubic$ZX,format=yuv420p";;
esac
"$FF" -nostdin -hide_banner -loglevel error -threads 6 -filter_threads 2 -i "$IN" -t 5 -map 0:0 -vf "$VF" \
 -c:v libx264 -preset veryfast -profile:v high -crf 15 -threads 1 \
 -force_key_frames 'expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))' \
 -x264-params log-level=error:subme=3:trellis=1:me=dia:rc-lookahead=20 -f framemd5 - | grep -v '^#' | md5sum
