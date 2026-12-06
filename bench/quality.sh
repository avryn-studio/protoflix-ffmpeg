#!/bin/bash
# Step A of engine/ffmpeg/PLAN.md: the picture of ProtoFlix, Jellyfin and Emby,
# each converted as it really is (their own FFmpeg and arguments, taken from
# their code and logs), scored with VMAF and SSIM.
#
#   sudo bash quality.sh <work folder inside the chroot tree>
#
# Two scores per scene and product:
# - "encodage": the output against the same product's own picture just before
#   encoding (kept lossless). It judges the encoder and its settings, whatever
#   the tone curve, so HDR scenes compare fairly.
# - "total" (SDR scenes only): the output against the source reduced with the
#   best known scaler, the same for everyone.
# The HDR tone curve itself is judged apart (step F).
#
# Runs on the OVH bench: the products' FFmpeg on the host, the scoring FFmpeg
# (bench/build-vmaf.sh) in the Debian 13 chroot. Nothing else heavy may run
# meanwhile (engine/ffmpeg/README.md).
set -u
R=${CHROOT:-/home/protoflix-essai/trixie}
W=${1:?usage: quality.sh <work folder, under the chroot>}
FILMS=/srv/banc-media/films
PF=/home/protoflix-essai/ffmpeg-integre/bin/ffmpeg
JF=/usr/lib/jellyfin-ffmpeg/ffmpeg
EM=/opt/emby-server/bin/emby-ffmpeg
BANC=/essai/banc/bin/ffmpeg
CW=${W#"$R"} # the work folder as the chroot sees it
CORES=8-11
mkdir -p "$W" "$R/films"
mountpoint -q "$R/films" || mount --bind "$FILMS" "$R/films"
mountpoint -q "$R/proc" || mount --bind /proc "$R/proc"
trap 'umount "$R/films" "$R/proc" 2>/dev/null' EXIT

# label film start hdr
SCENES="forrest-clair forrest-4k-hdr10-aac 40 1
forrest-peau forrest-4k-hdr10-aac 150 1
inter-sombre interstellar-4k-hdr10-dts 30 1
inter-aplats interstellar-4k-hdr10-dts 190 1
heart-eau-sombre heart-4k-sdr-eac3 120 0
heart-feu heart-4k-sdr-eac3 30 0
heart-detail heart-4k-sdr-eac3 70 0"

bitrate_of() { # source video bitrate, as ProtoFlix reads it
	/home/protoflix-essai/ffmpeg-integre/bin/ffprobe -v error -select_streams v:0 -show_entries stream=bit_rate:stream_tags=BPS -of csv=p=0 "$1" | tr ',' '\n' | grep -E '^[0-9]+$' | head -1
}

score() { # distorted reference label: VMAF mean, VMAF 1% low (min of 5% window), SSIM
	local d=$1 r=$2 out
	out=$(chroot "$R" "$BANC" -nostdin -hide_banner -i "$d" -i "$r" -lavfi \
		"[0:v]setpts=PTS-STARTPTS,split[d1][d2];[1:v]setpts=PTS-STARTPTS,split[r1][r2];[d1][r1]libvmaf=model=version=vmaf_v0.6.1:n_threads=4:log_fmt=csv:log_path=$CW/vmaf.csv;[d2][r2]ssim" \
		-f null - 2>&1)
	local mean ssim low
	mean=$(echo "$out" | grep -o "VMAF score: [0-9.]*" | awk '{print $3}')
	ssim=$(echo "$out" | grep -o "All:[0-9.]*" | tail -1 | cut -d: -f2)
	# The worst 5 % of frames, averaged: what a viewer notices.
	low=$(awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="vmaf") c=i; next} {print $c}' "$W/vmaf.csv" | sort -n |
		awk '{v[NR]=$1} END {n=int(NR*0.05); if (n<1) n=1; s=0; for(i=1;i<=n;i++) s+=v[i]; printf "%.2f", s/n}')
	printf "%6.2f %6s %s" "$mean" "$low" "$ssim"
}

echo "scène | logiciel | débit kb/s | encodage : VMAF moyen, 5 % pires, SSIM | total : VMAF moyen, 5 % pires, SSIM"
echo "$SCENES" | while read -r label film start hdr; do
	src=$FILMS/$film.mkv
	read -r sw sh < <(/home/protoflix-essai/ffmpeg-integre/bin/ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 "$src" | tr , " ")
	h=$(( (1920 * sh / sw + 1) / 2 * 2 ))
	srate=$(bitrate_of "$src")
	pfrate=$(( srate < 8000000 ? (srate > 1000000 ? srate : 1000000) : 8000000 ))
	in="-ss $start -t 10 -i $src -map 0:v"
	# ProtoFlix (server/internal/transcoding/ffmpeg: pictureFilters, codecArgs).
	if [ "$hdr" = 1 ]; then pfvf="zscale=w=1920:h=$h:f=bicubic,tonemap_protoflix,format=yuv420p"
	else pfvf="zscale=w=1920:h=$h:f=bicubic,format=yuv420p"; fi
	pfenc="-c:v libx264 -preset veryfast -profile:v high -level:v 4.1 -b:v $pfrate -maxrate $pfrate -bufsize $((pfrate * 2)) -threads 6 -force_key_frames expr:gte(t,n_forced*2) -x264-params log-level=error:subme=1"
	# Jellyfin 10.11 (its transcode log on this server, 2026-11-09).
	jfscale="scale=trunc(min(max(iw\,ih*a)\,min(1920\,1080*a))/2)*2:trunc(min(max(iw/a\,ih)\,min(1920/a\,1080))/2)*2"
	if [ "$hdr" = 1 ]; then jfvf="setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc,$jfscale,tonemapx=tonemap=bt2390:desat=0:peak=100:t=bt709:m=bt709:p=bt709:format=yuv420p"
	else jfvf="$jfscale,format=yuv420p"; fi
	jfenc="-c:v libx264 -preset veryfast -crf 23 -maxrate 8391993 -bufsize 16783986 -threads 6 -x264opts subme=0:me_range=16:rc_lookahead=10:me=hex:open_gop=0 -force_key_frames expr:gte(t,n_forced*3) -sc_threshold 0"
	# Emby 4.9 (its log): no tone mapping, subtitles left out here.
	emvf="scale=width=1920:height=$h,format=yuv420p"
	emenc="-c:v libx264 -g 72 -keyint_min 72 -sc_threshold 0 -maxrate 6446964 -bufsize 12893928 -preset veryfast -profile:v main -threads 6 -x264opts subme=0:me_range=4:rc_lookahead=10:partitions=none -crf 23"
	# Jellyfin first: "pfjf" is ProtoFlix's encode at the bitrate Jellyfin used.
	jfkb=0
	for p in jf em pf pfjf; do
		case $p in
		pf) F=$PF vf=$pfvf enc=$pfenc name=ProtoFlix;;
		pfjf) F=$PF vf=$pfvf name="ProtoFlix au débit de Jellyfin"
			r=$((jfkb * 1000)); enc=${pfenc//$pfrate/$r}; enc=${enc//$((pfrate * 2))/$((r * 2))};;
		jf) F=$JF vf=$jfvf enc=$jfenc name=Jellyfin;;
		em) F=$EM vf=$emvf enc=$emenc name=Emby;;
		esac
		# shellcheck disable=SC2086
		taskset -c $CORES nice -n 10 $F -nostdin -v error $in -vf "$vf" -c:v ffv1 -level 3 -threads 4 -y "$W/pre-$p.mkv" 2>&1 | grep -v set_mempolicy | head -2
		# shellcheck disable=SC2086
		taskset -c $CORES nice -n 10 $F -nostdin -v error $in -vf "$vf" $enc -y "$W/enc-$p.mkv" 2>&1 | grep -v set_mempolicy | head -2
		kb=$(( $(stat -c %s "$W/enc-$p.mkv") * 8 / 10 / 1000 ))
		[ "$p" = jf ] && jfkb=$kb
		line="$label | $name | $kb | $(score "$CW/enc-$p.mkv" "$CW/pre-$p.mkv")"
		if [ "$hdr" = 0 ]; then
			chroot "$R" "$BANC" -nostdin -v error -ss "$start" -t 10 -i "/films/$film.mkv" -map 0:v -vf "zscale=w=1920:h=$h:f=spline36,format=yuv420p" \
				-c:v ffv1 -level 3 -threads 4 -y "$CW/ideal.mkv"
			line="$line | $(score "$CW/enc-$p.mkv" "$CW/ideal.mkv")"
		else
			line="$line | (HDR : voir étape F)"
		fi
		echo "$line"
		# One frame of each, the middle one, for the eye.
		$PF -nostdin -v error -ss 5 -i "$W/enc-$p.mkv" -frames:v 1 -y "$W/$label-$p.png" 2>/dev/null
	done
	[ "$hdr" = 0 ] && $PF -nostdin -v error -ss 5 -i "$W/ideal.mkv" -frames:v 1 -y "$W/$label-ideal.png" 2>/dev/null
	rm -f "$W"/pre-*.mkv "$W"/enc-*.mkv "$W/ideal.mkv"
done
