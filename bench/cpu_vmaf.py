#!/usr/bin/env python3
"""Banc processeur seul : qualité (VMAF) et coût de variantes x264 / décodage.

  banc.py prep                       # images avant encodage, sans perte (FFV1)
  banc.py q NOM CRF "params x264"    # encode les scènes, note au VMAF -> q.jsonl
  banc.py t NOM FILM "args avant -i" "vf" "args x264" REPS  # chrono 30 s -> t.jsonl
"""
import json, os, subprocess, sys, time

FF = "/opt/pf/ff-aac/bin/ffmpeg"
VM = "/opt/pf/banc-vmaf"
FILMS = "/opt/pf/banc-films"
W = "/tmp/cpu"
KF = "expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))"

# film: fichier, hdr, plafond, largeur, hauteur
FILM = {
    "heart": ("heart-4k-sdr.mkv", 0, 8000000, 1920, 800),
    "forrest": ("forrest-4k-hdr10.mkv", 1, 3500000, 1920, 802),
    "inter": ("interstellar-4k-hdr10.mkv", 1, 3500000, 1920, 1080),
    "parfaits": ("parfaits-1080p-h264.mkv", 0, 6500000, 1916, 800),
}
STARTS = [10, 50, 90]
SCENES = [(f"{f}-{s}", f, s) for f in FILM for s in STARTS]


def vf_of(film, scaler="zscale"):
    _, hdr, _, w, h = FILM[film]
    if film == "parfaits":
        return "format=yuv420p"
    if scaler == "zscale":
        sc = f"zscale=w={w}:h={h}:f=bicubic"
    else:
        sc = scaler.format(w=w, h=h)
    if hdr:
        return f"{sc},tonemap_protoflix=peak=1000:dynamic=1,format=yuv420p"
    return f"{sc},format=yuv420p"


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + r.stderr[-2000:])
        raise SystemExit(1)
    return r


def prep(scaler="zscale", tag=""):
    for label, film, s in SCENES:
        out = f"{W}/ref/{label}{tag}.mkv"
        if os.path.exists(out):
            continue
        run([FF, "-nostdin", "-v", "error", "-threads", "6", "-ss", str(s), "-t", "10",
             "-i", f"{FILMS}/{FILM[film][0]}", "-map", "0:v:0", "-vf", vf_of(film, scaler),
             "-c:v", "ffv1", "-level", "3", "-slices", "16", "-threads", "12", "-y", out])
        print(label, os.path.getsize(out) // 2**20, "Mo", flush=True)


def score(dist, ref, csv):
    r = run([VM, "-nostdin", "-hide_banner", "-i", dist, "-i", ref, "-lavfi",
             "[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]libvmaf=model=version=vmaf_v0.6.1"
             f":n_threads=12:log_fmt=csv:log_path={csv}", "-f", "null", "-"])
    vals = []
    with open(csv) as f:
        head = f.readline().strip().split(",")
        c = head.index("vmaf")
        for line in f:
            p = line.strip().split(",")
            if len(p) > c:
                vals.append(float(p[c]))
    vals.sort()
    n = max(1, int(len(vals) * 0.05))
    return sum(vals) / len(vals), sum(vals[:n]) / n, len(vals)


def x264_args(film, crf, params, threads="12", preset="veryfast"):
    cap = FILM[film][2]
    return ["-c:v", "libx264", "-preset", preset, "-profile:v", "high", "-level:v", "4.1",
            "-crf", str(crf), "-maxrate", str(cap), "-bufsize", str(2 * cap), "-threads", threads,
            "-force_key_frames", KF, "-x264-params", "log-level=error" + (":" + params if params else "")]


def quality(name, crf, params, reftag="", only=None):
    for label, film, s in SCENES:
        if only and not label.startswith(only):
            continue
        ref = f"{W}/ref/{label}.mkv"
        src = f"{W}/ref/{label}{reftag}.mkv" if reftag else ref
        out = f"{W}/enc/{label}.mkv"
        run([FF, "-nostdin", "-v", "error", "-i", src] + x264_args(film, crf, params) + ["-y", out])
        kb = os.path.getsize(out) * 8 / 10 / 1000
        m, low, n = score(out, ref, f"{W}/enc/vmaf.csv")
        rec = dict(name=name, crf=crf, params=params, scene=label, kbps=round(kb), vmaf=round(m, 3),
                   low5=round(low, 3), frames=n, reftag=reftag)
        print(json.dumps(rec), flush=True)
        with open(f"{W}/q.jsonl", "a") as f:
            f.write(json.dumps(rec) + "\n")


def timing(name, film, pre, vf, x264, reps):
    """Chaîne du serveur sur les 30 premières s ; durée, processeur (user+sys)."""
    cmd = [FF, "-nostdin", "-v", "error"] + pre.split() + ["-t", "30", "-i", f"{FILMS}/{FILM[film][0]}",
           "-map", "0:v:0"]
    if vf:
        cmd += ["-vf", vf]
    cmd += x264.split() + ["-f", "null", "-"] if x264 else ["-f", "null", "-"]
    for _ in range(int(reps)):
        t0 = time.time()
        r0 = os.times()
        run(cmd)
        r1 = os.times()
        wall = time.time() - t0
        cpu = (r1.children_user - r0.children_user) + (r1.children_system - r0.children_system)
        rec = dict(name=name, film=film, wall=round(wall, 3), cpu=round(cpu, 2), cmd=" ".join(cmd[3:]))
        print(json.dumps(rec), flush=True)
        with open(f"{W}/t.jsonl", "a") as f:
            f.write(json.dumps(rec) + "\n")


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[0] == "prep":
        prep(*a[1:])
    elif a[0] == "q":
        quality(a[1], a[2], a[3], *(a[4:]))
    elif a[0] == "t":
        timing(*a[1:])


def server_cmd(film, params, pre="-threads 6 -filter_threads 2", scaler="zscale", xthreads="12", crf="15",
               preset="veryfast"):
    return (pre, vf_of(film, scaler), " ".join(x264_args(film, crf, params, xthreads, preset)))


def interleaved(spec_file, films, reps):
    """Chaque ligne : nom|params x264|args avant -i|réducteur|fils x264|crf. Passes entrelacées."""
    specs = []
    for line in open(spec_file):
        line = line.rstrip("\n")
        if not line or line.startswith("#"):
            continue
        p = line.split("|") + [""] * 6
        specs.append(p[:6])
    for rep in range(int(reps)):
        for film in films.split(","):
            for name, params, pre, scaler, xt, crf in specs:
                pre = pre or "-threads 6 -filter_threads 2"
                a = server_cmd(film, params, pre, scaler or "zscale", xt or "12", crf or "15")
                if params == "NOENC":
                    timing(name, film, a[0], a[1], "", 1)
                elif params == "DECODE":
                    timing(name, film, a[0], "", "", 1)
                else:
                    timing(name, film, *a, 1)


if __name__ == "__main__" and sys.argv[1] == "T":
    interleaved(*sys.argv[2:])
