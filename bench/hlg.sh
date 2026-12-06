#!/bin/bash
# Step F of engine/ffmpeg/PLAN.md: HLG in tonemap_protoflix against the
# server's chain for HLG (zscale and tonemap), on the same input. HLG excerpts
# are made from the HDR10 films, PQ display light to HLG in floats. Scores the
# filter's picture against the chain's, and times both on one core.
#
#   bash hlg.sh <ffmpeg with the filter> [ffmpeg for the excerpts]
#
# OVH bench (engine/ffmpeg/README.md): nothing else heavy meanwhile. Work
# files in /var/tmp: /dev/shm is emptied at the end of each SSH session.
set -u
N=${1:?usage: hlg.sh <ffmpeg with the filter> [ffmpeg for the excerpts]}
F=${2:-$N}
M=/srv/banc-media/films; W=/var/tmp/hlg; mkdir -p $W
CHAIN="zscale=t=linear:npl=100,format=gbrpf32le,zscale=p=bt709,tonemap=hable:desat=0,format=gbrp16le,zscale=t=bt709:m=bt709:r=tv,format=yuv420p"
R="taskset -c 8-11 nice -n 10"
for n in forrest:forrest-4k-hdr10-aac:40 inter:interstellar-4k-hdr10-dts:30 inters:interstellar-4k-hdr10-dts:190; do
  IFS=: read -r lab film start <<<"$n"
  # HLG from the HDR10 film: PQ display light to HLG, in floats.
  $R $F -nostdin -v error -ss $start -t 5 -i $M/$film.mkv -map 0:v -vf "zscale=w=1920:h=-2:f=bicubic,format=gbrpf32le,zscale=t=arib-std-b67:npl=1000,format=yuv420p10le" \
    -color_trc arib-std-b67 -color_primaries bt2020 -colorspace bt2020nc -c:v ffv1 -y $W/$lab.mkv
  $R $N -nostdin -v error -i $W/$lab.mkv -vf "$CHAIN" -c:v ffv1 -y $W/chain.mkv
  $R $N -nostdin -v error -i $W/$lab.mkv -vf "tonemap_protoflix" -c:v ffv1 -y $W/pf.mkv
  ps=$($N -nostdin -hide_banner -i $W/pf.mkv -i $W/chain.mkv -lavfi "[0][1]psnr" -f null - 2>&1 | grep -o "y:[0-9.]* u:[0-9.]* v:[0-9.]* average:[0-9.]*" | tail -1)
  ss=$($N -nostdin -hide_banner -i $W/pf.mkv -i $W/chain.mkv -lavfi "[0][1]ssim" -f null - 2>&1 | grep -o "All:[0-9.]*" | tail -1)
  mn=$($N -nostdin -hide_banner -i $W/pf.mkv -i $W/chain.mkv -lavfi "[0]signalstats,metadata=print:key=lavfi.signalstats.YAVG:file=$W/a.txt[a];[1]signalstats,metadata=print:key=lavfi.signalstats.YAVG:file=$W/b.txt[b];[a][b]hstack" -f null - >/dev/null 2>&1; paste <(grep -o "YAVG=[0-9.]*" $W/a.txt|cut -d= -f2) <(grep -o "YAVG=[0-9.]*" $W/b.txt|cut -d= -f2) | awk '{s+=$1-$2} END {printf "%.2f", s/NR}')
  # Speed: 1080p, 1 and 4 cores, the filter alone after decoding the lossless file.
  t() { local s=$(date +%s%N); taskset -c $1 $N -nostdin -v error -threads 1 -filter_threads $2 -i $W/$lab.mkv -vf "$3" -f null - ; echo $(( ($(date +%s%N)-s)/1000000 )); }
  t0=$(t 8 1 null); t1=$(t 8 1 tonemap_protoflix); t2=$(t 8 1 "$CHAIN")
  echo "$lab | PSNR $ps | SSIM $ss | luma moyenne ProtoFlix − chaîne $mn | 1 cœur : lecture $t0 ms, filtre +$((t1-t0)) ms, chaîne +$((t2-t0)) ms"
done
# The PQ path did not move: same picture as before on PQ.
$R $F -nostdin -v error -ss 30 -t 2 -i $M/interstellar-4k-hdr10-dts.mkv -map 0:v -vf "zscale=w=1920:h=1080:f=bicubic,format=yuv420p10le" -c:v ffv1 -y $W/pq.mkv
a=$($F -nostdin -v error -i $W/pq.mkv -vf tonemap_protoflix -f md5 - 2>&1); b=$($N -nostdin -v error -i $W/pq.mkv -vf tonemap_protoflix -f md5 - 2>&1)
echo "PQ : avant $a, maintenant $b $([ "$a" = "$b" ] && echo identiques || echo DIFFÉRENTS)"
a=$($N -nostdin -v error -i $W/forrest.mkv -vf tonemap_protoflix=avx512=0 -f md5 - 2>&1); b=$($N -nostdin -v error -i $W/forrest.mkv -vf tonemap_protoflix -f md5 - 2>&1)
echo "HLG : AVX2 $a, AVX-512 $b $([ "$a" = "$b" ] && echo identiques || echo DIFFÉRENTS)"
$N -nostdin -v error -ss 2 -i $W/forrest.mkv -vf tonemap_protoflix -frames:v 1 -y $W/forrest-pf.png; $N -nostdin -v error -ss 2 -i $W/forrest.mkv -vf "$CHAIN" -frames:v 1 -y $W/forrest-chain.png
