#!/bin/bash
# What the never-pause switch costs, Forrest 4K HDR10 on Zetta (CPU, our tones, x264 superfast as the server gives it there):
# the decision at DEC s of wall time; then the wall time until the film is ready 6 s past that moment's production.
B=/root/v2/b-pf/ffmpeg_g; F=/srv/data/films/forrest-4k-hdr10-aac.mkv; SS=100; DEC=${DEC:-12}
VF() { echo "zscale=w=$1:h=$2:f=bicubic,tonemap_protoflix=peak=1000:dynamic=1,format=yuv420p"; }
ENC="-c:v libx264 -preset superfast -profile:v high -threads 4 -x264-params log-level=error"
HLS="-f hls -hls_time 2 -hls_init_time 1 -hls_playlist_type event -hls_list_size 0 -hls_segment_type fmp4 -hls_flags independent_segments+temp_file -hls_segment_options movflags=+frag_discont+negative_cts_offsets"
KF="expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))"
made() { awk -F: '/EXTINF/{s+=$2} END{printf "%.3f", s+0}' $1 2>/dev/null || echo 0; }
now() { date +%s.%N; }
run() { # $1 out dir, then extra args
  d=$1; shift; mkdir -p $d; (cd $d && exec $B -nostdin -hide_banner -v error -threads 2 -filter_threads 2 "$@") >$d/log.txt 2>&1 & echo $!; }
for mode in dedans relance; do
  W=/root/v2/swc-$mode; rm -rf $W; mkdir -p $W; cd $W; : > ctl.txt
  t0=$(now)
  pid=$(run $W/a -ss $SS -i $F -t 60 -map 0:v:0 -vf "$(VF 1280 534)" $ENC -b:v 4M -maxrate 4M -bufsize 8M -force_key_frames "$KF" \
        -protoflix_reinit_file $W/ctl.txt -map 0:a:0 -c:a aac -ac 2 -threads:a 1 $HLS -hls_fmp4_init_filename init.mp4 -hls_segment_filename seg%05d.m4s index.m3u8)
  sleep $DEC
  P=$(made a/index.m3u8); td=$(now)
  # the next boundary on the 0, 1, 2, 4, 6... grid after what is listed, plus one segment of margin
  T=$(awk -v p=$P 'BEGIN{t=(p<2)?2:2*int(p/2)+2; print t+2}')
  TARGET=$(awk -v p=$P 'BEGIN{print p+6}')
  if [ $mode = dedans ]; then
    echo "pts=$((T*1000000))|video_size=960x400:b=2000000:maxrate=2000000:bufsize=4000000:force_reinit=1" >> ctl.txt
    until [ "$(awk -v a=$(made a/index.m3u8) -v b=$TARGET 'BEGIN{print (a>=b)}')" = 1 ] || ! kill -0 $pid 2>/dev/null; do sleep 0.05; done
  else
    kill $pid; wait $pid 2>/dev/null
    E=$(made a/index.m3u8)   # what the first part lists is whole (temp_file)
    N=$(grep -c EXTINF a/index.m3u8)
    pid2=$(run $W/b -ss $(awk -v s=$SS -v e=$E 'BEGIN{print s+e}') -i $F -t 60 -map 0:v:0 -vf "$(VF 960 400)" $ENC -b:v 2M -maxrate 2M -bufsize 4M -force_key_frames "$KF" \
        -map 0:a:0 -c:a aac -ac 2 -threads:a 1 -output_ts_offset $E $HLS -start_number $N -hls_fmp4_init_filename init1.mp4 -hls_segment_filename seg%05d.m4s index.m3u8)
    until [ "$(awk -v a=$E -v b=$(made b/index.m3u8) -v t=$TARGET 'BEGIN{print (a+b>=t)}')" = 1 ] || ! kill -0 $pid2 2>/dev/null; do sleep 0.05; done
    pid=$pid2
  fi
  tr=$(now); kill $pid 2>/dev/null; wait 2>/dev/null
  echo "$mode : décision à $P s de film produit, prêt jusqu à $TARGET s : $(awk -v a=$tr -v b=$td 'BEGIN{printf "%.2f", a-b}') s après la décision"
done
