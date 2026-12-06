#!/bin/bash
# Banding, as CAMBI scores it (Netflix, in libvmaf): 0 is none, 5 starts to
# show, 24 is the worst. VMAF does not see banding, nor what the AQ or a
# dither do to it (engine/ffmpeg/PLAN-V2.md, rule 1): each step that changes
# the picture is judged by both.
#
#   bash cambi.sh <bench ffmpeg> <distorted> <reference> [frames]
#
# The bench FFmpeg is bench/build-vmaf.sh's (libvmaf). Both inputs are read
# from their first frame; the reference only sets the size and the frame
# count, CAMBI itself looks at the distorted picture alone. Prints the mean
# and the worst 5 % of frames (averaged), as quality.sh does for VMAF.
set -u
export LC_ALL=C
FF=${1:?usage: cambi.sh <ffmpeg> <distorted> <reference> [frames]}
D=${2:?distorted}
R=${3:?reference}
N=${4:-}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
"$FF" -nostdin -hide_banner -v error -i "$D" -i "$R" ${N:+-frames:v "$N"} -lavfi \
	"[0:v]setpts=PTS-STARTPTS[d];[1:v]setpts=PTS-STARTPTS[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:feature=name=cambi:n_threads=4:log_fmt=csv:log_path=$T/c.csv" \
	-f null - || exit 1
awk -F, 'NR==1{for(i=1;i<=NF;i++) if($i=="cambi") c=i; next} {print $c}' "$T/c.csv" | sort -n |
	awk '{v[NR]=$1; s+=$1} END {if (!NR) exit 1; n=int(NR*0.05); if (n<1) n=1; w=0; for(i=NR-n+1;i<=NR;i++) w+=v[i];
		printf "CAMBI moyen %.3f, pires 5 %% %.3f (%d images)\n", s/NR, w/n, NR}'
