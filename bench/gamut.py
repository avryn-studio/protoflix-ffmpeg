#!/usr/bin/env python3
"""How far our SDR picture is from the colour it should show (PLAN-V2.md, Q-3).

    python3 gamut.py <ideal.gbrpf32> <ours.gbrpf32> <width> <height> <frames>

ideal: the same tone curve with no gamut limit, linear BT.709 RGB that may go
below 0 (bench/gamut.sh makes it with zimg and FFmpeg's tonemap=hable, which
clip nothing). ours: our filter's output brought to R'G'B' floats, its
x^(1/2.4) undone here. Both as FFmpeg's gbrpf32le (planes G, B, R), 1.0 at
100 nits.

The distance is BT.2124's dE ITP (ICtCp, 1 is about the smallest step one
sees), on the pixels the ideal has out of BT.709's gamut (a channel below
-0.002) and on the whole picture.
"""
import sys
import numpy as np

M709_2020 = np.array([[0.6274, 0.3293, 0.0433],
                      [0.0691, 0.9195, 0.0114],
                      [0.0164, 0.0880, 0.8956]])
RGB2LMS = np.array([[1688, 2146, 262], [683, 2951, 462], [99, 309, 3688]]) / 4096
LMS2ICTCP = np.array([[2048, 2048, 0], [6610, -13613, 7003], [17933, -17390, -543]]) / 4096


def pq(x):
    m1, m2 = 2610 / 16384, 2523 / 4096 * 128
    c1, c2, c3 = 3424 / 4096, 2413 / 4096 * 32, 2392 / 4096 * 32
    y = np.clip(x / 10000, 0, 1) ** m1
    return ((c1 + c2 * y) / (1 + c3 * y)) ** m2


def ictcp(rgb709):
    """rgb709: (..., 3) linear, 1.0 = 100 nits; negative channels kept."""
    rgb2020 = rgb709 @ M709_2020.T
    lms = np.clip(rgb2020 * 100, 0, None) @ RGB2LMS.T
    return pq(lms) @ LMS2ICTCP.T


def read(path, w, h, n):
    a = np.fromfile(path, np.float32, count=w * h * 3 * n).reshape(n, 3, h, w)
    g, b, r = a[:, 0], a[:, 1], a[:, 2]
    return np.stack([r, g, b], axis=-1)


def main():
    ideal_p, ours_p, w, h, n = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
    ideal = read(ideal_p, w, h, n).astype(np.float64)
    ours = np.clip(read(ours_p, w, h, n).astype(np.float64), 0, 1) ** 2.4
    a, b = ictcp(ideal), ictcp(ours)
    d = 720 * np.sqrt((a[..., 0] - b[..., 0]) ** 2 + (0.5 * (a[..., 1] - b[..., 1])) ** 2 + (a[..., 2] - b[..., 2]) ** 2)
    oog = ideal.min(axis=-1) < -0.002
    share = oog.mean() * 100
    if oog.any():
        o = d[oog]
        print("hors gamme %.2f %% des pixels : dE ITP moyen %.2f, 95e centile %.2f ; image entière : moyen %.3f"
              % (share, o.mean(), np.percentile(o, 95), d.mean()))
    else:
        print("hors gamme 0 %% : image entière dE ITP moyen %.3f" % d.mean())


main()
