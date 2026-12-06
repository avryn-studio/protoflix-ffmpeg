#!/bin/bash
# Step E of engine/ffmpeg/PLAN.md: 5.1 brought to stereo. For each excerpt and
# each mix: the loudness of the whole (EBU R128, LUFS), how far the voice
# stands above the rest (the centre channel through the same mix alone,
# against all the other channels through it, in LU), and the true peak (dBTP;
# above -1, a player may clip). Writes each mix as FLAC beside, for listening.
#
#   bash downmix.sh <ffmpeg> <excerpts folder> <work folder>
set -u
FF=${1:?usage: downmix.sh <ffmpeg> <excerpts> <work>}
REF=${2:?}
W=${3:?}
mkdir -p "$W"
# Every excerpt is first given the same 5.1 layout by position: some files
# say back (BL BR), others side (SL SR), for the same speakers.
NORM="channelmap=channel_layout=5.1(side)"
VOICE="pan=5.1(side)|FL=0*FL|FR=0*FR|FC=FC|LFE=0*LFE|SL=0*SL|SR=0*SR"
REST="pan=5.1(side)|FL=FL|FR=FR|FC=0*FC|LFE=LFE|SL=SL|SR=SR"
LIMIT="alimiter=limit=0.891:level=false" # -1 dBTP, nothing touched below
MIXES="A-ffmpeg-actuel;aresample=ochl=stereo
B-lo-ro;pan=stereo|FL=FL+0.707*FC+0.707*SL|FR=FR+0.707*FC+0.707*SR,$LIMIT
C-voix-plus-3dB;pan=stereo|FL=FL+1.0*FC+0.707*SL|FR=FR+1.0*FC+0.707*SR,$LIMIT"

lufs() { # stdin WAV: integrated loudness
	$FF -nostdin -hide_banner -i - -af ebur128 -f null - 2>&1 | awk '/Integrated loudness:/{f=1} f&&/ I:/{print $2; exit}'
}

echo "extrait | mélange | intensité LUFS | voix au-dessus du reste LU | crête dBTP"
for f in "$REF"/*.flac; do
	n=$(basename "$f" .flac)
	while IFS=';' read -r label af; do
		$FF -nostdin -v error -i "$f" -af "$NORM,$af" -c:a flac -y "$W/$n-$label.flac"
		read -r i p < <($FF -nostdin -hide_banner -i "$W/$n-$label.flac" -af ebur128=peak=true -f null - 2>&1 |
			awk '/Integrated loudness:/{f=1} f&&/ I:/{i=$2} /True peak:/{t=1} t&&/ Peak:/{p=$2} END{print i, p}')
		voice=$($FF -nostdin -v error -i "$f" -af "$NORM,$VOICE,$af" -f wav - | lufs)
		rest=$($FF -nostdin -v error -i "$f" -af "$NORM,$REST,$af" -f wav - | lufs)
		echo "$n | $label | $i | $(awk -v v="$voice" -v r="$rest" 'BEGIN{printf "%+.1f", v-r}') | $p"
	done <<<"$MIXES"
done
