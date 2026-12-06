#!/bin/sh
# Builds the bench kit (LISEZMOI.txt, lancer.sh) as protoflix-banc.tar.gz.
#
#   sh assembler.sh <ffmpeg bundle (bin/, lib/)> <banc.test> <clips folder> <output folder>
#
# banc.test: from server/, GOOS=linux GOARCH=amd64 CGO_ENABLED=0
#   go test -c -o banc.test ./internal/transcoding/ffmpeg
# The clips: four 30 s test patterns with grain, made by a full FFmpeg:
#   4K HEVC Main 10 HDR10 (PQ, BT.2020, mastering 1000 nits) with E-AC-3 5.1,
#   4K HEVC 8 bits with AC-3 5.1, 1080p H.264 with DTS 5.1, 4K HEVC Main 10
#   HLG with AAC stereo (see README,
#   « Un banc pour d'autres machines »).
set -eu
BUNDLE=$1 BANC=$2 CLIPS=$3 OUT=$4
HERE=$(cd "$(dirname "$0")" && pwd)
K=$OUT/protoflix-banc
rm -rf "$K"
mkdir -p "$K/clips"
cp -a "$BUNDLE" "$K/ffmpeg"
cp "$BANC" "$K/banc.test"
cp "$CLIPS"/*.mkv "$K/clips/"
cp "$HERE/lancer.sh" "$HERE/LISEZMOI.txt" "$HERE/WINDOWS.txt" "$K/"
chmod +x "$K/lancer.sh" "$K/banc.test" "$K/ffmpeg/bin/ffmpeg" "$K/ffmpeg/bin/ffprobe"
tar -C "$OUT" -czf "$OUT/protoflix-banc.tar.gz" protoflix-banc
ls -l "$OUT/protoflix-banc.tar.gz"
