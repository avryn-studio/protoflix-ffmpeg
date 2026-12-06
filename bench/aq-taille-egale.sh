#!/bin/bash
# Q-11 at equal size: each candidate's CRF raised until its stream is as small as today's; then CAMBI and VMAF.
export LC_ALL=C
cd /root/v2/tr; B=/root/v2/banc/bin/ffmpeg; O=/root/v2/b-pf/ffmpeg_g
T="setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc:range=tv:chroma_location=left"
REF="$T,zscale=t=linear:npl=100:p=bt709,format=gbrpf32le,tonemap=hable:desat=0:peak=10,"
REF="${REF}geq=r='pow(clip(r(X\,Y)\,0\,1)\,1/2.4)':g='pow(clip(g(X\,Y)\,0\,1)\,1/2.4)':b='pow(clip(b(X\,Y)\,0\,1)\,1/2.4)',"
REF="${REF}setparams=color_trc=bt709:color_primaries=bt709,zscale=t=bt709:p=bt709:m=bt709:r=tv,format=yuv420p10le"
BASE="log-level=error:subme=3:trellis=1:me=dia:rc-lookahead=20"
enc() { $O -nostdin -v error -i t$1.nut -c:v libx264 -preset veryfast -crf $2 -maxrate 8M -bufsize 16M -threads 4 -x264-params "$BASE$3" -y e.mkv; stat -c %s e.mkv; }
for f in in-interstellar-4k-hdr1-110-24.nut in-forrest-4k-hdr10-aac-150-24.nut in-interstellar-4k-hdr1-50-24.nut; do
  $B -nostdin -v error -i $f -vf "$REF" -c:v rawvideo -y ref10.nut
  for d in 0 1; do $O -nostdin -v error -i $f -vf "$T,tonemap_protoflix=peak=1000:dither=$d" -c:v rawvideo -y t$d.nut; done
  target=$(enc 0 15 "")
  for cand in "0|" "1|" "0|:aq-strength=1.4" "1|:aq-strength=1.4" "0|:aq-mode=3:aq-strength=1.3" "1|:aq-mode=3:aq-strength=1.3"; do
    d=${cand%%|*}; aq=${cand#*|}
    # bisection on CRF (x264 takes fractions) to within 2 % of the target size
    lo=15; hi=24; crf=15; size=$(enc $d 15 "$aq")
    if [ -n "$aq" ] || [ $d = 1 ]; then
      for i in 1 2 3 4 5 6 7; do
        crf=$(awk -v a=$lo -v b=$hi "BEGIN{printf \"%.2f\", (a+b)/2}"); size=$(enc $d $crf "$aq")
        if [ $size -gt $target ]; then lo=$crf; else hi=$crf; fi
        awk -v s=$size -v t=$target "BEGIN{exit !(s>t*0.98 && s<t*1.02)}" && break
      done
    fi
    v=$($B -nostdin -hide_banner -i e.mkv -i ref10.nut -lavfi "[0:v]setpts=PTS-STARTPTS,format=yuv420p10le[d];[1:v]setpts=PTS-STARTPTS[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=4" -frames:v 24 -f null - 2>&1 | grep -o "VMAF score: [0-9.]*" | awk "{print \$3}")
    c=$(bash /root/v2/cambi.sh $B e.mkv t$d.nut 24 2>/dev/null | sed "s/ (2[45] images)//")
    printf "%-28s tramage=%s %-30s crf %-5s %7d octets (cible %d)  VMAF %s  %s\n" ${f:3:26} $d "${aq:-défaut}" $crf $size $target $v "$c"
  done
done
