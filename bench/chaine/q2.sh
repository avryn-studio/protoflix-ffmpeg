#!/bin/bash
# q2.sh <ffmpeg> <raw4k.nut> <W> <H> <label=filter>... : PSNR and SSIM of each scaler's picture
# against zscale spline36 on the source brought to 16 bits first (its own rounding
# 64 to 256 times finer than the output's); the candidate is brought to 16 bits by zimg (a shift).
export LC_ALL=C
FF=$1; IN=$2; W=$3; H=$4; shift 4
REF="zscale=d=none,format=yuv420p16le,zscale=w=$W:h=$H:f=${RF:-spline36}:d=none,format=yuv420p16le"
for v in "$@"; do
  l=${v%%=*}; f=${v#*=}
  g="[0:v]split[a][b];[a]$f,zscale=d=none,format=yuv420p16le[c];[b]$REF[r];[c][r]"
  p=$("$FF" -nostdin -hide_banner -i "$IN" -filter_complex "${g}psnr" -f null - 2>&1 | grep -o "PSNR y:.*")
  s=$("$FF" -nostdin -hide_banner -i "$IN" -filter_complex "${g}ssim" -f null - 2>&1 | grep -o "SSIM Y:.*")
  echo "$l | $p | $s"
done
