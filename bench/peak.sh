#!/bin/bash
# Step F of engine/ffmpeg/PLAN.md: tonemap_protoflix with the film's stated
# peak (as the server runs it) against dynamic=1, the peak measured per scene.
# Per scene: the peak used, frame to frame (stability), the mean luma, the
# share of pixels clipped to white, the time; and frames side by side.
#
#   bash peak.sh <ffmpeg with the filter> [work folder]
#
# OVH bench: nothing else heavy meanwhile; /dev/shm is emptied after each SSH session.
set -u
N=${1:?usage: peak.sh <ffmpeg with the filter> [work folder]}
W=${2:-/var/tmp/peak}
M=/srv/banc-media/films
mkdir -p "$W"
R="taskset -c 8-11 nice -n 10"
# label film start stated-peak (what the server passes: MaxCLL, else the mastering display)
SCENES="forrest-clair forrest-4k-hdr10-aac 40 1000
forrest-peau forrest-4k-hdr10-aac 150 1000
forrest-fin forrest-4k-hdr10-aac 250 1000
inter-sombre interstellar-4k-hdr10-dts 30 1242
inter-aplats interstellar-4k-hdr10-dts 190 1242
inter-fin interstellar-4k-hdr10-dts 270 1242"
echo "scène | pic utilisé : min / médiane / max nits, plus grand saut d'une image à l'autre | luma moyenne fixe → dynamique | pixels au blanc fixe → dynamique | temps fixe → dynamique"
echo "$SCENES" | while read -r label film start stated; do
	rm -f "$W/src.mkv"
	$R $N -nostdin -v error -ss "$start" -t 20 -i "$M/$film.mkv" -map 0:v -vf "zscale=w=1920:h=-2:f=bicubic,format=yuv420p10le" -c:v ffv1 -level 3 -threads 4 -y "$W/src.mkv"
	stats() { # filter: mean luma, share of luma >= 234
		$N -nostdin -hide_banner -i "$W/src.mkv" -vf "$1,signalstats,metadata=print:file=$W/m.txt" -f null - >/dev/null 2>&1
		python3 - "$W/m.txt" <<'PY'
import sys, re
y = []; hi = []; pk = []
for l in open(sys.argv[1]):
    m = re.search(r'lavfi\.signalstats\.YAVG=([0-9.]+)', l)
    if m: y.append(float(m.group(1)))
    m = re.search(r'lavfi\.tonemap_protoflix\.peak=([0-9.]+)', l)
    if m: pk.append(float(m.group(1)))
print(f"{sum(y)/len(y):.1f}", end=" ")
if pk:
    s = sorted(pk); jump = max((abs(b / a - 1) for a, b in zip(pk, pk[1:])), default=0)
    print(f"{s[0]:.0f}/{s[len(s)//2]:.0f}/{s[-1]:.0f} {100*jump:.1f}%", end="")
print()
PY
	}
	clip() { $N -nostdin -hide_banner -i "$W/src.mkv" -vf "$1,extractplanes=y,lut=y='gte(val,234)*255',signalstats,metadata=print:key=lavfi.signalstats.YAVG:file=$W/c.txt" -f null - >/dev/null 2>&1
		python3 -c "import re,sys; v=[float(m.group(1)) for m in re.finditer(r'YAVG=([0-9.]+)', open('$W/c.txt').read())]; print(f'{100*sum(v)/len(v)/255:.2f} %')"; }
	tm() { local s=$(date +%s%N); taskset -c 8 $N -nostdin -v error -filter_threads 1 -i "$W/src.mkv" -vf "$1" -f null -; echo $(( ($(date +%s%N) - s) / 1000000 )); }
	fixed="tonemap_protoflix=peak=$stated" dyn="tonemap_protoflix=peak=$stated:dynamic=1"
	read -r yf _ < <(stats "$fixed"); read -r yd pk jump < <(stats "$dyn")
	t0=$(tm null); tf=$(tm "$fixed"); td=$(tm "$dyn")
	echo "$label | $pk, $jump | $yf → $yd | $(clip "$fixed") → $(clip "$dyn") | $((tf - t0)) → $((td - t0)) ms"
	# Three moments, fixed above, dynamic below.
	for at in 3 10 17; do
		$N -nostdin -v error -ss $at -i "$W/src.mkv" -filter_complex "[0]split[a][b];[a]$fixed,scale=960:-2[x];[b]$dyn,scale=960:-2[y];[x][y]vstack" -frames:v 1 -q:v 3 -y "$W/$label-$at.jpg"
	done
done
rm -f "$W/src.mkv" "$W/m.txt" "$W/c.txt"
