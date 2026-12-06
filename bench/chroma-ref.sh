#!/bin/bash
# Q-2 measured right: both sides tagged the same, so that lavfi converts nothing between them.
cd /root/v2/tr; B=/root/v2/banc/bin/ffmpeg; O=/root/v2/b-pf/ffmpeg_g
T="setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc:range=tv:chroma_location=left"
TAG="setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv"
REF="$T,zscale=t=linear:npl=100:p=bt709,format=gbrpf32le,tonemap=hable:desat=0:peak=10,"
REF="${REF}geq=r=pow(clip(r(X\,Y)\,0\,1)\,1/2.4):g=pow(clip(g(X\,Y)\,0\,1)\,1/2.4):b=pow(clip(b(X\,Y)\,0\,1)\,1/2.4),"
REF="${REF}setparams=color_trc=bt709:color_primaries=bt709,zscale=t=bt709:p=bt709:m=bt709:r=tv,format=yuv444p16le"
for f in mire.nut in-forrest-4k-hdr10-aac-150-24.nut in-interstellar-4k-hdr1-50-24.nut in-interstellar-4k-hdr1-110-24.nut; do
  $B -nostdin -v error -i $f -vf "$REF" -frames:v 12 -c:v rawvideo -y r.nut
  for o in peak=1000 peak=1000:chroma=1; do
    $O -nostdin -v error -i $f -vf "$T,tonemap_protoflix=$o" -frames:v 12 -c:v rawvideo -y q.nut
    p=$($B -nostdin -hide_banner -i q.nut -i r.nut -lavfi "[0:v]setpts=N,$TAG:chroma_location=left,zscale=d=none:m=bt709:t=bt709:p=bt709:r=tv,format=yuv444p16le[o];[1:v]setpts=N,$TAG:chroma_location=left[r];[o][r]psnr" -f null - 2>&1 | grep -o "PSNR y:[0-9.]* u:[0-9.]* v:[0-9.]*")
    printf "%-38s %-20s %s\n" ${f:0:36} $o "$p"
  done
done
