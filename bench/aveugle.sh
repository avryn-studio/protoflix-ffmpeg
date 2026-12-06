#!/bin/bash
# Blind A/B for the tone curve (PLAN-V2.md, Q-4): 6 scenes x {hable, bt2390}, our chain with the scene's peak (dynamic=1),
# 10 s each, x264 CRF 12 medium so that the encoder takes no part; A and B drawn at random per scene, the key apart.
B=/root/v2/b-pf/ffmpeg_g; F=/srv/data/films; O=/root/v2/aveugle; rm -rf $O; mkdir -p $O
: > $O/cle.txt
for s in "forrest-4k-hdr10-aac 85" "forrest-4k-hdr10-aac 150" "forrest-4k-hdr10-aac 240" "interstellar-4k-hdr10-dts 50" "interstellar-4k-hdr10-dts 110" "interstellar-4k-hdr10-dts 295"; do
  set -- $s; n=$(echo $1 | cut -d- -f1)-$2
  if [ $((RANDOM % 2)) = 0 ]; then a=hable; b=bt2390; else a=bt2390; b=hable; fi
  echo "$n : A=$a B=$b" >> $O/cle.txt
  for x in A B; do c=$([ $x = A ] && echo $a || echo $b)
    nice $B -nostdin -v error -threads 4 -ss $2 -i $F/$1.mkv -t 10 -map 0:v:0 \
      -vf "zscale=w=1920:h=-2:f=bicubic,tonemap_protoflix=dynamic=1:curve=$c,format=yuv420p" \
      -c:v libx264 -preset medium -crf 12 -threads 4 -x264-params log-level=error -color_primaries bt709 -color_trc bt709 -colorspace bt709 \
      -movflags +faststart -y $O/$n-$x.mp4
  done
done
ls -la $O
