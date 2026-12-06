#!/bin/bash
# Step E of engine/ffmpeg/PLAN.md: the sound codecs, scored with ViSQOL
# (bench/build-visqol.sh). Each excerpt (5.1, 48 kHz, lossless) is brought to
# stereo the way the server does today; that stereo is the reference, and each
# codec encodes it. ViSQOL folds its inputs to mono, so left and right are
# scored apart and averaged: MOS-LQO, 1 to 5 (about 4.7 at best in audio mode).
#
#   bash audio.sh <ffmpeg> <visqol folder> <excerpts folder> <work folder>
set -u
FF=${1:?usage: audio.sh <ffmpeg> <visqol> <excerpts> <work>}
VQ=${2:?}
REF=${3:?}
W=${4:?}
mkdir -p "$W"
CODECS="aac-fast-192|-c:a aac -aac_coder fast -b:a 192k|m4a
aac-twoloop-192|-c:a aac -aac_coder twoloop -b:a 192k|m4a
aac-twoloop-160|-c:a aac -aac_coder twoloop -b:a 160k|m4a
aac-twoloop-128|-c:a aac -aac_coder twoloop -b:a 128k|m4a
opus-128|-c:a libopus -b:a 128k|ogg
opus-96|-c:a libopus -b:a 96k|ogg"

mos() { # reference.wav degraded.wav: mean of the two channels' MOS-LQO
	local r=$1 d=$2 s=0 c
	for c in 0 1; do
		$FF -v error -i "$r" -af "pan=mono|c0=c$c" -c:a pcm_s16le -y "$W/r$c.wav"
		$FF -v error -i "$d" -af "pan=mono|c0=c$c" -c:a pcm_s16le -y "$W/d$c.wav"
		s=$(awk -v a="$s" -v b="$("$VQ/visqol" --reference_file "$W/r$c.wav" --degraded_file "$W/d$c.wav" \
			--similarity_to_quality_model "$VQ/model/libsvm_nu_svr_model.txt" 2>/dev/null | awk '/MOS-LQO/{print $2}')" 'BEGIN{print a+b}')
	done
	awk -v s="$s" 'BEGIN{printf "%.3f", s/2}'
}

echo "extrait | codec | MOS-LQO (ViSQOL) | temps d'encodage ms"
for f in "$REF"/*.flac; do
	n=$(basename "$f" .flac)
	$FF -v error -i "$f" -ac 2 -c:a pcm_s16le -ar 48000 -y "$W/$n-ref.wav"
	echo "$CODECS" | while IFS='|' read -r label args ext; do
		s=$(date +%s%N)
		# shellcheck disable=SC2086
		$FF -v error -i "$W/$n-ref.wav" $args -y "$W/$n-$label.$ext"
		ms=$(( ($(date +%s%N) - s) / 1000000 ))
		$FF -v error -i "$W/$n-$label.$ext" -c:a pcm_s16le -ar 48000 -ac 2 -y "$W/$n-$label.wav"
		echo "$n | $label | $(mos "$W/$n-ref.wav" "$W/$n-$label.wav") | $ms"
	done
done
