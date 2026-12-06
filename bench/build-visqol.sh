#!/bin/sh
# ViSQOL (Google's perceived-quality score for audio), for the bench of
# engine/ffmpeg/PLAN.md, step E. Never shipped. Run in a Debian 12 container:
#
#   docker run --rm --cpus=6 -v <out>:/out debian:12 sh /build-visqol.sh /out
#
# Bazel 5.3.2 (the version ViSQOL pins) is checked against the sum its release
# publishes and against its release signature; ViSQOL is taken at a fixed commit.
set -eu
OUT=${1:?usage: build-visqol.sh <out folder>}
BAZEL=5.3.2
BAZEL_SHA256=973e213b1e9207ccdd3ea4730c0f92cbef769ec112ac2b84980583220d8db845
VISQOL=38d0b0163e441047d4429bf07ad09e5b9031d02c # master, 2025-05-17
apt-get update -qq >/dev/null
apt-get install -y -qq --no-install-recommends build-essential git python3 python3-numpy unzip zip curl ca-certificates gnupg dirmngr >/dev/null
cd /tmp
curl -fsSL -o bazel "https://github.com/bazelbuild/bazel/releases/download/$BAZEL/bazel-$BAZEL-linux-x86_64"
curl -fsSL -o bazel.sig "https://github.com/bazelbuild/bazel/releases/download/$BAZEL/bazel-$BAZEL-linux-x86_64.sig"
echo "$BAZEL_SHA256  bazel" | sha256sum -c - >/dev/null || { echo "empreinte inattendue pour bazel" >&2; exit 1; }
# Bazel's release key, by its published id (bazel.build no longer serves the file).
gpg --quiet --keyserver hkps://keyserver.ubuntu.com --recv-keys 71A1D0EFCFEB6281FD0437C93D5919B448457EE0 2>/dev/null
gpg --verify bazel.sig bazel 2>&1 | grep -q "Good signature" || { echo "signature de bazel invalide" >&2; exit 1; }
install -m 755 bazel /usr/local/bin/bazel
git clone -q https://github.com/google/visqol.git
cd visqol
git checkout -q "$VISQOL"
bazel build -c opt --jobs=6 :visqol >/tmp/visqol-build.log 2>&1 || { tail -30 /tmp/visqol-build.log >&2; exit 1; }
mkdir -p "$OUT/model"
cp bazel-bin/visqol "$OUT/visqol"
cp model/libsvm_nu_svr_model.txt "$OUT/model/"
"$OUT/visqol" --help 2>&1 | head -3
