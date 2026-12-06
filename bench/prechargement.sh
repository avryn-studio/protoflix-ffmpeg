#!/bin/bash
# HEVC decode time by prefetch mode (PF_PREFETCH 0 none, 1 as 0041, 2 aligned, 3 aligned >= 16x16). pf.sh <bin> <films dir> <threads> <passes>
X=$1; F=$2; T=$3; N=${4:-4}; chmod +x $X
for f in forrest-4k-hdr10 heart-4k-sdr; do for p in $(seq 1 $N); do for m in 0 1 2 3; do
  echo "$f passe $p mode $m $(PF_PREFETCH=$m $X -benchmark -nostdin -hide_banner -nostats -threads $T -ss 20 -i $F/$f.mkv -map 0:v:0 -frames:v 240 -c:v rawvideo -f null - 2>&1 | grep -o "utime=.*")"
done; done; done
