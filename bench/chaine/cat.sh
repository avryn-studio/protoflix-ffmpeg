#!/bin/sh
# cat.sh <perf.data>: share of samples by stage of the chain.
perf report -i "$1" --no-children --sort comm,dso,sym --stdio 2>/dev/null | grep -E "^ +[0-9.]+%" |
awk '{
  p=$1; sub("%","",p); comm=$2; dso=$3; sym=$5;
  c="other";
  if (comm ~ /^av:hevc/ || comm ~ /^dec0:0/) c="hevc decode";
  else if (comm ~ /aac|eac3|ac3|^af#/ ) c="audio (dec+filter+aac)";
  else if (comm ~ /^mux/) c="mux (hls/fmp4)";
  else if (comm ~ /^dmx/) c="demux (matroska)";
  else if (comm ~ /^enc0:0/) c="x264 wrapper thread";
  else if (comm ~ /^vf#/) {
    if (sym ~ /tonemap|measure_slice/) c="tone filter";
    else if (dso ~ /zimg/) c="zscale (zimg)";
    else if (sym ~ /zscale|filter_slice/) c="zscale (wrapper)";
    else if (dso ~ /kernel/) c="kernel (filter/x264 threads)";
    else if (sym ~ /memmove|memcpy/) c="memcpy in vf/x264 threads";
    else if (sym ~ /memset/) c="memset in vf/x264 threads";
    else if (sym ~ /^ff_|^av_|^avfilter|^sch_|^tq_|^pthread|^__pthread|futex|^fg_|^ofp_/) c="ffmpeg framework in vf thread";
    else c="x264";
  } else if (dso ~ /kernel/) c="kernel (other)";
  s[c]+=p
} END { for (k in s) printf "%6.2f%%  %s\n", s[k], k }' | sort -rn
