#!/bin/bash
# Our tones against a reference made the long way, in floats and in 4:4:4
# (engine/ffmpeg/PLAN-V2.md, rule 2). The older reference ("tons exacts")
# ran our own filter's structure with exact maths, so it could not see what
# that structure loses: the chroma taken to the nearest sample and averaged
# back in 2x2 boxes, the rounding to 8 bits without dither, the gamut clipped
# channel by channel. This one does none of that:
#   zimg: PQ to linear light (100 nits = 1), BT.2020 to BT.709 primaries in
#   floats (nothing clipped), chroma brought up with zimg's own siting;
#   FFmpeg's tonemap=hable: the same curve as ours, on the strongest channel,
#   the ratios kept, no desaturation;
#   geq: the BT.1886 inverse, x^(1/2.4), as ours;
#   zimg: to BT.709 limited range Y'CbCr, 4:4:4, 16 bits.
# Our output (4:2:0, 8 bits) is brought to 4:4:4 16 bits by zimg, which reads
# its chroma siting from the frame, and both are compared plane by plane.
#
#   bash tons-ref.sh <bench ffmpeg> <our ffmpeg> <film> <start s> <frames> <peak nits> [our filter's options]
#
# Both see the same input: the film reduced to 1080p in 10 bits by zscale,
# as the server does, kept lossless (raw pictures in NUT, which any build
# reads) in the work folder. The peak is
# fixed (no dynamic=1): the reference has no scene measure; the structure,
# not the curve's choice, is what is judged here.
set -u
export LC_ALL=C
BENCH=${1:?usage: tons-ref.sh <bench ffmpeg> <our ffmpeg> <film> <start> <frames> <peak> [options]}
OURS=${2:?our ffmpeg}
FILM=${3:?film}
SS=${4:?start}
N=${5:?frames}
PEAK=${6:?peak in nits}
OPT=${7:-}
W=${WORK:-$(mktemp -d)}
mkdir -p "$W"
IN=$W/in-$(basename "$FILM" | cut -c1-20)-$SS-$N.nut
if [ ! -s "$IN" ]; then
	"$OURS" -nostdin -hide_banner -v error -ss "$SS" -i "$FILM" -frames:v "$N" -map 0:v:0 \
		-vf "zscale=w=1920:h=-2:f=bicubic,format=yuv420p10le" -c:v rawvideo -y "$IN" || exit 1
fi
P100=$(awk -v p="$PEAK" 'BEGIN{printf "%.6f", p/100}')
# NUT keeps no colour tags: they are set again on both sides, as HEVC states
# them for these films (chroma sited left, the default).
TAGS="setparams=color_trc=smpte2084:color_primaries=bt2020:colorspace=bt2020nc:range=tv:chroma_location=left"
REF="$TAGS,zscale=t=linear:npl=100:p=bt709,format=gbrpf32le,tonemap=hable:desat=0:peak=$P100,"
REF="${REF}geq=r='pow(clip(r(X\,Y)\,0\,1)\,1/2.4)':g='pow(clip(g(X\,Y)\,0\,1)\,1/2.4)':b='pow(clip(b(X\,Y)\,0\,1)\,1/2.4)',"
REF="${REF}setparams=color_trc=bt709:color_primaries=bt709,zscale=t=bt709:p=bt709:m=bt709:r=tv,format=yuv444p16le"
"$BENCH" -nostdin -hide_banner -v error -i "$IN" -vf "$REF" -c:v rawvideo -y "$W/ref.nut" || exit 1
"$OURS" -nostdin -hide_banner -v error -i "$IN" -vf "$TAGS,tonemap_protoflix=peak=$PEAK${OPT:+:$OPT}" -c:v rawvideo -y "$W/ours.nut" || exit 1
G="[0:v]zscale=d=none,format=yuv444p16le[o];[1:v]setpts=PTS-STARTPTS[r];[o][r]"
p=$("$BENCH" -nostdin -hide_banner -i "$W/ours.nut" -i "$W/ref.nut" -filter_complex "${G}psnr" -f null - 2>&1 | grep -o "PSNR y:.*")
s=$("$BENCH" -nostdin -hide_banner -i "$W/ours.nut" -i "$W/ref.nut" -filter_complex "${G}ssim" -f null - 2>&1 | grep -o "SSIM Y:.*")
echo "$(basename "$FILM") $SS s, $N images, pic $PEAK${OPT:+, $OPT}"
echo "  $p"
echo "  $s"
