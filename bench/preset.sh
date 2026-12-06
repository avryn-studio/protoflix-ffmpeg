#!/bin/bash
# A faster x264 preset for a processor the forecast says cannot keep up: what
# each one loses, at the server's setting otherwise (CRF 15 under the cap),
# scored against the picture before encoding (VMAF mean, worst 5 %, SSIM).
#
#   sudo [HEIGHT=720] [CAP=2000000] bash preset.sh <work folder under the chroot>
#
# Same bench as ratecontrol.sh (OVH, nothing else heavy running). Speed is
# measured elsewhere: OVH is not reliable for it.
set -u
R=${CHROOT:-/home/protoflix-essai/trixie}
W=${1:?usage: preset.sh <work folder under the chroot>}
FILMS=/srv/banc-media/films
PF=/home/protoflix-essai/ffmpeg-integre/bin/ffmpeg
PROBE=/home/protoflix-essai/ffmpeg-integre/bin/ffprobe
BANC=/essai/banc/bin/ffmpeg
CW=${W#"$R"}
CORES=8-11
HEIGHT=${HEIGHT:-1080}
PRESETS=${PRESETS:-"veryfast:subme=4 veryfast superfast superfast:subme=4 ultrafast"}
mkdir -p "$W" "$R/films"
mountpoint -q "$R/films" || mount --bind "$FILMS" "$R/films"
mountpoint -q "$R/proc" || mount --bind /proc "$R/proc"
trap 'umount "$R/films" "$R/proc" 2>/dev/null' EXIT

SCENES=${SCENES:-"forrest-clair forrest-4k-hdr10-aac 40 1
forrest-peau forrest-4k-hdr10-aac 150 1
inter-sombre interstellar-4k-hdr10-dts 30 1
inter-aplats interstellar-4k-hdr10-dts 190 1
heart-eau-sombre heart-4k-sdr-eac3 120 0
heart-feu heart-4k-sdr-eac3 30 0
heart-detail heart-4k-sdr-eac3 70 0"}

score() {
	local d=$1 r=$2 out mean ssim low
	out=$(chroot "$R" "$BANC" -nostdin -hide_banner -i "$d" -i "$r" -lavfi \
		"[0:v]setpts=PTS-STARTPTS,split[d1][d2];[1:v]setpts=PTS-STARTPTS,split[r1][r2];[d1][r1]libvmaf=model=version=vmaf_v0.6.1:n_threads=4:log_fmt=csv:log_path=$CW/vmaf.csv;[d2][r2]ssim" \
		-f null - 2>&1)
	mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	ssim=$(echo "$out" | grep -o "All:[0-9.]*" | tail -1 | cut -d: -f2)
	low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
		awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
	printf "%6.2f %6s %s" "$mean" "$low" "$ssim"
}

echo "scène | réglage | débit kb/s | VMAF moyen, 5 % pires, SSIM"
echo "$SCENES" | while read -r label film start hdr; do
	src=$FILMS/$film.mkv
	read -r sw sh < <($PROBE -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	ow=$(( (HEIGHT * 16 / 9 + 1) / 2 * 2 )); oh=$(( (ow * sh / sw + 1) / 2 * 2 ))
	srate=$($PROBE -v error -select_streams v:0 -show_entries stream=bit_rate:stream_tags=BPS -of csv=p=0 "$src" | tr ',' '\n' | grep -E '^[0-9]+$' | head -1)
	cap=${CAP:-$(( srate < 8000000 ? (srate > 1000000 ? srate : 1000000) : 8000000 ))}
	vf="zscale=w=$ow:h=$oh:f=bicubic,format=yuv420p"
	[ "$hdr" = 1 ] && vf="zscale=w=$ow:h=$oh:f=bicubic,tonemap_protoflix,format=yuv420p"
	taskset -c $CORES nice -n 10 $PF -nostdin -v error -ss "$start" -t 10 -i "$src" -map 0:v -vf "$vf" -c:v ffv1 -level 3 -threads 4 -y "$W/pre.mkv" 2>&1 | grep -v set_mempolicy | head -2
	for p in $PRESETS; do
		preset=${p%%:*}; extra=""; [ "$p" != "$preset" ] && extra=":${p#*:}"
		taskset -c $CORES nice -n 10 $PF -nostdin -v error -i "$W/pre.mkv" -c:v libx264 -preset "$preset" -profile:v high -level:v 4.1 \
			-crf 15 -maxrate "$cap" -bufsize $((cap * 2)) -threads 4 -force_key_frames "expr:gte(t,n_forced*2)" \
			-x264-params "log-level=error$extra" -y "$W/enc.mkv" 2>&1 | grep -v set_mempolicy | head -2
		kb=$(( $(stat -c %s "$W/enc.mkv") * 8 / 10 / 1000 ))
		echo "$label | $p | $kb | $(score "$CW/enc.mkv" "$CW/pre.mkv")"
	done
	rm -f "$W/pre.mkv" "$W/enc.mkv"
done
