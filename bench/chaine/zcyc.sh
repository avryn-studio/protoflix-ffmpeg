#!/bin/bash
# zcyc.sh <ffmpeg> [cpuflags]: cycles per 4K frame spent scaling (zimg or the half path), perf, 1 thread
F=$1; CF=${2:+-cpuflags $2}
for o in half=0 half=1; do for t in forrest-4k:802 heart-4k:800; do n=${t%%:*}; h=${t##*:};
  perf record -q -e cycles -o /tmp/chaine/pz.data -- $F -nostdin -hide_banner -loglevel error $CF -filter_threads 1 -i /tmp/chaine/t/$n.nut -vf zscale=w=1920:h=$h:f=bicubic:$o -c:v rawvideo -f null - 2>/dev/null
  tot=$(perf report -i /tmp/chaine/pz.data --stdio 2>/dev/null | grep -m1 "Event count" | awk '{print $NF}')
  pct=$(perf report -i /tmp/chaine/pz.data --no-children --sort dso,sym --stdio 2>/dev/null | grep -E "^ +[0-9]" | grep -E "zimg|half_" | awk '{s+=$1} END {print s}')
  echo "$o $n: $(awk -v t=$tot -v p=$pct 'BEGIN{printf "%.1f Mcycles/frame", t*p/100/24/1e6}')"
done; done
