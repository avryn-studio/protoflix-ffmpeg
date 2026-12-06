#!/bin/bash
# BUILD-1: GCC 12 without (sans) and with (avec) the vectorizer. vt.sh <dir> <films> <decode threads> <x264 threads> <passes>
D=$1; F=$2; DT=$3; XT=$4; N=${5:-5}; cd $D; chmod +x sans/* avec/*
export LC_ALL=C
echo "== checkasm"; for v in sans avec; do printf "%s : " $v; LD_LIBRARY_PATH=$D/$v ./$v/checkasm 2>&1 | tail -1; done
echo "== au bit près"; ok=0; bad=0
T="setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc:range=tv:chroma_location=left"
for f in forrest-4k-hdr10 interstellar-4k-hdr10 heart-4k-sdr; do
  tm=""; [ $f != heart-4k-sdr ] && tm=",tonemap_protoflix=peak=1000:dynamic=1"
  for job in "dec|-map 0:v:0 -frames:v 24 -c:v rawvideo -f framemd5" "chain|-map 0:v:0 -frames:v 24 -vf zscale=w=1920:h=-2:f=bicubic$tm,format=yuv420p -c:v rawvideo -f framemd5" \
             "x264|-map 0:v:0 -frames:v 24 -vf zscale=w=1920:h=-2:f=bicubic$tm,format=yuv420p -c:v libx264 -preset veryfast -crf 15 -threads 1 -x264-params log-level=error:subme=3:trellis=1:me=dia:rc-lookahead=20 -f framemd5" \
             "aac|-map 0:a:0 -t 20 -af aresample=rematrix_maxval=8:out_chlayout=stereo,alimiter=limit=0.891:level=false:latency=true -c:a aac -b:a 192k -threads:a 1 -f framemd5"; do
    n=${job%%|*}; a=${job#*|}
    for v in sans avec; do LD_LIBRARY_PATH=$D/$v ./$v/ffmpeg -nostdin -v error -threads $DT -ss 20 -i $F/$f.mkv $a - 2>/dev/null | grep -v "^#" > $v.md5; done
    if [ -s sans.md5 ] && cmp -s sans.md5 avec.md5; then ok=$((ok+1)); else bad=$((bad+1)); echo "DIFFÉRENT $f $n"; fi
  done
done
echo "$ok identiques, $bad différents"
echo "== vitesse (commande du serveur, 30 s, HLS fMP4)"
for f in forrest-4k-hdr10 interstellar-4k-hdr10 heart-4k-sdr; do
  tm=""; [ $f != heart-4k-sdr ] && tm=",tonemap_protoflix=peak=1000:dynamic=1"
  for p in $(seq 1 $N); do for v in sans avec; do
    rm -rf o && mkdir o
    r=$( cd o && LD_LIBRARY_PATH=$D/$v ../$v/ffmpeg -benchmark -nostdin -hide_banner -nostats -threads $DT -filter_threads 2 -ss 20 -i $F/$f.mkv -t 30 \
      -map 0:v:0 -vf "zscale=w=1920:h=-2:f=bicubic$tm,format=yuv420p" -c:v libx264 -preset veryfast -crf 15 -maxrate 8M -bufsize 16M -threads $XT \
      -force_key_frames "expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))" -x264-params log-level=error:subme=3:trellis=1:me=dia:rc-lookahead=20 \
      -map 0:a:0 -af aresample=rematrix_maxval=8:out_chlayout=stereo,alimiter=limit=0.891:level=false:latency=true -c:a aac -b:a 192k -threads:a 1 \
      -f hls -hls_time 2 -hls_init_time 1 -hls_playlist_type event -hls_list_size 0 -hls_segment_type fmp4 -hls_segment_filename s%05d.m4s i.m3u8 2>&1 | grep -o "utime=.*")
    echo "$f passe $p $v $r"
  done; done
done
