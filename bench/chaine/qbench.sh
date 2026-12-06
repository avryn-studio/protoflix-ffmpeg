#!/bin/bash
# qbench.sh <rounds> <label=cmd>... : runs each command in turn, alternated, and keeps a
# round only if nothing else used the processor meanwhile (from /proc/stat: the
# machine's busy time minus the command's own, under $MAXFOREIGN s, 0.3 by default). First round dropped (cold).
# Prints kept rounds and the medians of wall and CPU (user+sys) per label.
export LC_ALL=C
R=$1; shift
declare -A W U
busy() { awk '/^cpu /{print $2+$3+$4+$7+$8}' /proc/stat; }
kept=0; tries=0
while [ $kept -le $R ] && [ $tries -lt $((R * 6 + 6)) ]; do
  tries=$((tries + 1)); ok=1; declare -A tw tu
  for v in "$@"; do
    l=${v%%=*}; c=${v#*=}
    b0=$(busy)
    t=$( { TIMEFORMAT='%R %U %S'; time bash -c "$c" >/dev/null 2>&1; } 2>&1 | tail -1)
    b1=$(busy)
    own=$(echo $t | awk '{print $2+$3}')
    foreign=$(awk -v a=$b0 -v b=$b1 -v o=$own 'BEGIN{printf "%.2f", (b-a)/100-o}')
    awk -v f=$foreign -v m=${MAXFOREIGN:-0.3} 'BEGIN{exit !(f>m)}' && ok=0
    tw[$l]=$(echo $t | cut -d' ' -f1); tu[$l]=$own
  done
  if [ $ok = 1 ]; then
    if [ $kept -gt 0 ]; then for v in "$@"; do l=${v%%=*}; W[$l]+="${tw[$l]} "; U[$l]+="${tu[$l]} "; echo "r$kept $l ${tw[$l]} s, cpu ${tu[$l]} s"; done; fi
    kept=$((kept + 1))
  else echo "round disturbed, dropped"; sleep 30; fi
done
med() { echo $1 | tr ' ' '\n' | sort -n | awk '{a[NR]=$1} END{print a[int((NR+1)/2)]}'; }
for v in "$@"; do l=${v%%=*}; echo "$l median wall $(med "${W[$l]}") s, cpu $(med "${U[$l]}") s (n=$(echo ${U[$l]} | wc -w))"; done
