#!/bin/bash
# Dolby Vision metadata against tonemap_protoflix, under AddressSanitizer and
# UndefinedBehaviorSanitizer: a few frames of a real profile 5 film, with
# random bytes changed, through trc=dovi. What FFmpeg's RPU parser lets
# through reaches dovi_map().
#
#   bash dovi.sh <sanitized ffmpeg> <profile 5 film> [copies] [work folder]
#
# The FFmpeg: as for tone.sh (ASan and UBSan). Needs python3. Four runs at
# once, one thread each. A copy that fails is kept (keep-m<n>.mkv); undefined
# behaviour outside our filter (FFmpeg's own parsers) is counted apart, in
# ub.log, and its copy kept too (ub-m<n>.mkv).
set -u
X=${1:?usage: dovi.sh <asan ffmpeg> <film> [copies] [work]}
SRC=${2:?usage: dovi.sh <asan ffmpeg> <film> [copies] [work]}
N=${3:-400}
W=${4:-/tmp/fuzz-dovi}
export ASAN_OPTIONS=detect_leaks=0:halt_on_error=1
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0
mkdir -p "$W" && cd "$W" || exit 1
"$X" -nostdin -v error -ss 10 -i "$SRC" -map 0:v -c copy -frames:v 12 -y clip.mkv || exit 1
mutate() {
	python3 - "$1" "$2" "$3" <<'EOF'
import random, sys
src, out, seed = sys.argv[1], sys.argv[2], int(sys.argv[3])
b = bytearray(open(src, "rb").read()); r = random.Random(seed)
for _ in range(r.randint(1, 40)):
    b[r.randrange(len(b) // 50, len(b))] = r.randrange(256)  # the headers mostly whole
open(out, "wb").write(b)
EOF
}
one() {
	mutate clip.mkv m$1.mkv $1
	out=$("$X" -nostdin -v info -threads 1 -filter_threads 1 -i m$1.mkv -vf tonemap_protoflix=trc=dovi,showinfo -f null - 2>&1)
	if echo "$out" | grep -q "AddressSanitizer" || echo "$out" | grep "runtime error" | grep -q "tonemap_protoflix"; then
		echo "BAD m$1"; echo "$out" | grep -A20 "AddressSanitizer\|runtime error" | head -25; cp m$1.mkv keep-m$1.mkv
	else
		if echo "$out" | grep -q "runtime error"; then
			echo "$out" | grep "runtime error" | sed "s/^/m$1 /" >>ub.log; cp m$1.mkv ub-m$1.mkv
		fi
		echo "ok $(echo "$out" | grep -c "Parsed_showinfo.*n:")"
	fi
	rm -f m$1.mkv
}
for s in $(seq 1 "$N"); do
	one "$s" &
	[ $((s % 4)) = 0 ] && wait
done >run.log
wait
awk '/^ok/{f+=$2; if($2>0)n++; c++} /^BAD/{b++} END{printf "%d copies, %d avec au moins une image filtrée, %d images, %d erreurs (mémoire, ou comportement indéfini dans le filtre)\n", c+b, n, f, b}' run.log
[ -s ub.log ] && echo "comportement indéfini hors du filtre : $(cut -d' ' -f2- ub.log | sort -u | wc -l) lignes distinctes, dans $W/ub.log"
grep -A25 "^BAD" run.log | head -60
