#!/bin/bash
# Le banc de ProtoFlix, à lancer sur une autre machine (LISEZMOI.txt).
# N'installe rien, n'écrit que dans ce dossier, n'envoie rien : les mesures
# vont dans resultats-*.txt, à renvoyer.
#
#   ./lancer.sh            tout (30 à 60 minutes)
#   ./lancer.sh rapide     sans les conversions entières (5 minutes)
set -u
cd "$(dirname "$0")" || exit 1
KIT=$PWD
FF=$KIT/ffmpeg/bin/ffmpeg
FP=$KIT/ffmpeg/bin/ffprobe
OUT=$KIT/resultats-$(hostname 2>/dev/null || echo machine)-$(date +%Y%m%d-%H%M).txt
TMP=$KIT/tmp
mkdir -p "$TMP"
trap 'rm -rf "$TMP"' EXIT
exec > >(tee "$OUT") 2>&1

say() { printf '\n== %s\n' "$*"; }
now() { date +%s.%N; }
secs() { awk -v s="$1" -v e="$2" 'BEGIN { printf "%.2f", e - s }'; }
mhz() { # average and highest clock of the cores now, as Linux sees them
	awk -F: '/^cpu MHz/ { n++; t += $2; if ($2 > m) m = $2 } END { if (n) printf "fréquence: moyenne %.0f MHz, plus haute %.0f MHz (%s)%s", t / n, m, w, ORS }' w="$1" /proc/cpuinfo
}
best2() { # the better of two times
	awk -v a="$1" -v b="$2" 'BEGIN { print (a < b ? a : b) }'
}

say "Machine"
date -Is
uname -srm
grep -m1 "model name" /proc/cpuinfo
echo "coeurs logiques: $(nproc)"
for f in avx2 avx512f avx512bw avx512vl avx512_vnni; do grep -qw $f /proc/cpuinfo && printf '%s ' $f; done; echo
for v in gather_data_sampling; do f=/sys/devices/system/cpu/vulnerabilities/$v; [ -r $f ] && echo "$v: $(cat $f)"; done
grep -E "MemTotal" /proc/meminfo
f=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor; [ -r $f ] && echo "governor: $(cat $f)"
for p in /sys/class/power_supply/A*/online; do [ -r "$p" ] && echo "secteur: $(cat "$p")"; done
grep -qi microsoft /proc/version && echo "WSL: oui (pas de carte graphique dans ce banc)"
for d in /dev/dri/renderD*; do
	[ -e "$d" ] || continue
	v=$(cat "/sys/class/drm/$(basename "$d")/device/vendor" 2>/dev/null)
	echo "carte: $d vendor=$v $( [ -r "$d" ] && [ -w "$d" ] && echo accessible || echo "NON accessible (groupe render ?)")"
done
command -v vulkaninfo >/dev/null && vulkaninfo --summary 2>/dev/null | grep -E "deviceName|driverInfo" | head -4
$FF -hide_banner -version | head -1
if ! $FF -hide_banner -version >/dev/null 2>&1; then
	echo "FFmpeg ne démarre pas :"; $FF -version 2>&1 | head -3
	echo "Il manque sans doute libva (paquet libva2 ou libva). Voir LISEZMOI.txt."; exit 1
fi

mhz "au repos"

say "Lecture des extraits (mise en cache, non comptée)"
for c in clips/*.mkv; do cat "$c" >/dev/null; done
echo fait

say "Décodage seul, tous les coeurs"
for c in clips/*.mkv; do
	s=$(now); $FF -nostdin -v error -i "$c" -map 0:v -f null - ; e=$(now)
	echo "$(basename "$c"): $(secs "$s" "$e") s pour 30 s"
done

say "Filtre de tons du processeur (tonemap_protoflix), 1080p HDR10 en mémoire, 480 images, meilleur de 3"
RAW=$TMP/hdr1080.yuv
$FF -nostdin -v error -i clips/hdr10-4k-hevc-eac3.mkv -frames:v 48 -vf scale=1920:1080,format=yuv420p10le -f rawvideo -y "$RAW"
HDRIN=(-f rawvideo -pix_fmt yuv420p10le -s 1920x1080 -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc -i "$RAW")
tone() { # threads options
	local s e best=999
	for i in 1 2 3; do
		s=$(now); $FF -nostdin -v error -filter_threads "$1" -stream_loop 9 "${HDRIN[@]}" -vf "tonemap_protoflix=peak=1000$2" -f null - ; e=$(now)
		best=$(awk -v b="$best" -v d="$(secs "$s" "$e")" 'BEGIN { print (d < b ? d : b) }')
	done
	echo "$best"
}
base=$(tone 1 ":simd=0")
echo "1 fil, sans SIMD (repère)          : $base s"
for t in 1 $(nproc); do
	for o in ":avx512=0:gather=0" ":avx512=0:gather=1" ":avx512=1:gather=0" ":avx512=1:gather=1"; do
		printf '%2s fils, %-22s: %s s\n' "$t" "$o" "$(tone "$t" "$o")"
	done
done
echo "(avx512=1 retombe en AVX2 sur un processeur sans AVX-512)"
mhz "juste après"

say "Son : AAC, 30 s de 5.1 vers stéréo 192 kb/s, 1 coeur"
for m in nmr twoloop; do
	s=$(now); taskset -c 0 $FF -nostdin -v error -i clips/hdr10-4k-hevc-eac3.mkv -map 0:a -ac 2 -c:a aac -aac_coder $m -b:a 192k -f null - ; e=$(now)
	echo "$m: $(secs "$s" "$e") s"
done

if grep -qw avx512f /proc/cpuinfo; then
	say "AVX-512 ailleurs que dans notre filtre : x264, et FFmpeg lui-même (meilleur de 2, en alternance)"
	T=$(( $(nproc) / 2 )); [ $T -lt 2 ] && T=2; [ $T -gt 8 ] && T=8
	NO512="MMX2,SSE,SSE2,SSE3,SSSE3,SSE4.1,SSE4.2,LZCNT,AVX,AVX2,FMA3,BMI1,BMI2"
	x264() { local s e; s=$(now); $FF -nostdin -v error -i clips/h264-1080p-dts.mkv -map 0:v -c:v libx264 -preset veryfast -threads $T -x264-params "log-level=error$1" -f null - ; e=$(now); secs "$s" "$e"; }
	a1=$(x264 ""); b1=$(x264 ":asm=$NO512"); a2=$(x264 ""); b2=$(x264 ":asm=$NO512")
	echo "x264 1080p veryfast, $T fils (comme le serveur) : avec AVX-512 $(best2 "$a1" "$a2") s, AVX2 seul $(best2 "$b1" "$b2") s"
	dec() { local s e; s=$(now); $FF -nostdin -v error $1 -i clips/hdr10-4k-hevc-eac3.mkv -map 0:v -vf scale=1920:1080 -f null - ; e=$(now); secs "$s" "$e"; }
	a1=$(dec ""); b1=$(dec "-cpuflags -avx512-avx512icl"); a2=$(dec ""); b2=$(dec "-cpuflags -avx512-avx512icl")
	echo "décodage HEVC 4K 10 bits et réduction 1080p : avec AVX-512 $(best2 "$a1" "$a2") s, sans $(best2 "$b1" "$b2") s"
fi

if ls /dev/dri/renderD* >/dev/null 2>&1; then
	say "Tons sur la carte en Vulkan (tonemap_protoflix_vulkan) face au processeur"
	CPU=$TMP/cpu.yuv GPU=$TMP/gpu.yuv
	$FF -nostdin -v error "${HDRIN[@]}" -vf "tonemap_protoflix=peak=1000,format=nv12" -f rawvideo -y "$CPU"
	s=$(now)
	if $FF -nostdin -v error -init_hw_device vulkan=vk -filter_hw_device vk "${HDRIN[@]}" \
		-vf "format=p010le,hwupload,tonemap_protoflix_vulkan=peak=1000,hwdownload,format=nv12" -f rawvideo -y "$GPU"; then
		e=$(now)
		echo "48 images: $(secs "$s" "$e") s (envoi et retour compris)"
		$FF -nostdin -v info -f rawvideo -pix_fmt nv12 -s 1920x1080 -i "$CPU" -f rawvideo -pix_fmt nv12 -s 1920x1080 -i "$GPU" \
			-lavfi psnr -f null - 2>&1 | grep -o "PSNR.*"
	else
		echo "Vulkan : échec (ci-dessus)"
	fi
fi

if [ "${1:-}" != rapide ]; then
	say "Conversions du serveur, telles qu'il les choisit sur cette machine"
	echo "(30 s par extrait, deux passages ; « x » = multiple du temps réel ; 5 s au calme avant chaque mesure)"
	run() { BANC_CLIPS=$KIT/clips BANC_FFMPEG=$FF BANC_FFPROBE=$FP "$@" ./banc.test -test.run TestBanc -test.timeout 4h 2>&1 | grep -E "^(DETECTION|RESULT|PARALLEL|ARGS)|FAIL|panic"; }
	if ls /dev/dri/renderD* >/dev/null 2>&1; then
		echo "-- avec la carte"
		run env BANC_RUNS=2
	fi
	echo "-- processeur seul"
	run env BANC_CPU=1 BANC_RUNS=2
	mhz "juste après"

	say "Plusieurs spectateurs à la fois : HDR10 4K vers 1080p, la même conversion lancée n fois ensemble"
	echo "(s'arrête quand la plus lente passe sous le temps réel, 1,00x)"
	P="1 2 3 4 5 6 8 10 12 16 20 24"
	if ls /dev/dri/renderD* >/dev/null 2>&1; then
		echo "-- avec la carte"
		run env BANC_ONLY=hdr10 BANC_HEIGHTS=1080 BANC_PARALLEL="$P"
	fi
	echo "-- processeur seul"
	run env BANC_CPU=1 BANC_ONLY=hdr10 BANC_HEIGHTS=1080 BANC_PARALLEL="$P"
	mhz "juste après"
fi

say "Fin $(date -Is)"
echo "Résultats : $OUT"
