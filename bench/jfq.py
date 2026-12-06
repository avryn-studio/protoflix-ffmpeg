"""Jellyfin's own encode on the CPU bench's 4K scenes (as in step A): its picture just before encoding
(its FFmpeg, scale + tonemapx, kept lossless), its x264 settings and bitrate cap from its log, VMAF
against that picture. Then side by side with ours (q.jsonl of the CPU bench).   python3 jfq.py"""
import json, os, subprocess

JF = '/usr/lib/jellyfin-ffmpeg/ffmpeg'
VM = '/opt/pf/banc-vmaf'
FILMS = '/opt/pf/banc-films'
W = '/tmp/jfq'
# film: file, hdr, Jellyfin's cap (its log), height
FILM = {'heart': ('heart-4k-sdr.mkv', 0, 11360000, 800),
        'forrest': ('forrest-4k-hdr10.mkv', 1, 8391993, 802),
        'inter': ('interstellar-4k-hdr10.mkv', 1, 8776457, 1080)}
os.makedirs(W, exist_ok=True)


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(' '.join(cmd) + '\n' + r.stderr[-1500:])


def vf(film):
    _, hdr, _, h = FILM[film]
    if hdr:
        return (f'setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc,scale=1920:{h},'
                'tonemapx=tonemap=bt2390:desat=0:peak=100:t=bt709:m=bt709:p=bt709:format=yuv420p')
    return f'setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709,scale=1920:{h},format=yuv420p'


def score(dist, ref):
    csv = f'{W}/vmaf.csv'
    run([VM, '-nostdin', '-hide_banner', '-i', dist, '-i', ref, '-lavfi',
         '[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]libvmaf=model=version=vmaf_v0.6.1'
         f':n_threads=12:log_fmt=csv:log_path={csv}', '-f', 'null', '-'])
    with open(csv) as f:
        c = f.readline().strip().split(',').index('vmaf')
        v = sorted(float(l.split(',')[c]) for l in f if l.strip())
    n = max(1, len(v) // 20)
    return sum(v) / len(v), sum(v[:n]) / n


out = open(f'{W}/jf.jsonl', 'w')
for film in FILM:
    for s in (10, 50, 90):
        label = f'{film}-{s}'
        ref, enc = f'{W}/{label}-ref.mkv', f'{W}/{label}.mp4'
        run([JF, '-nostdin', '-v', 'error', '-ss', str(s), '-t', '10', '-i', f'{FILMS}/{FILM[film][0]}', '-map', '0:v:0',
             '-vf', vf(film), '-c:v', 'ffv1', '-level', '3', '-slices', '16', '-y', ref])
        cap = FILM[film][2]
        run([JF, '-nostdin', '-v', 'error', '-i', ref, '-threads', '0', '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '23',
             '-maxrate', str(cap), '-bufsize', str(2 * cap), '-x264opts', 'subme=0:me_range=16:rc_lookahead=10:me=hex:open_gop=0',
             '-force_key_frames', 'expr:gte(t,n_forced*3)', '-sc_threshold', '0', '-y', enc])
        m, low = score(enc, ref)
        rec = dict(scene=label, kbps=round(os.path.getsize(enc) * 8 / 10 / 1000), vmaf=round(m, 2), low5=round(low, 2))
        print(json.dumps(rec), flush=True)
        out.write(json.dumps(rec) + '\n')
        os.remove(ref)
        os.remove(enc)
out.close()

ours = {}
for l in open('/tmp/cpu/q.jsonl'):
    r = json.loads(l)
    ours.setdefault(r['name'], {})[r['scene']] = r
print(f"\n{'scène':12s} {'Jellyfin':>22s} {'nous, actuel':>22s} {'nous, s3-tr1-dia':>22s} {'nous, s3-tr1':>22s}")
for l in open(f'{W}/jf.jsonl'):
    j = json.loads(l)
    row = f"{j['scene']:12s} {j['kbps']:6d} kb/s {j['vmaf']:5.2f}/{j['low5']:5.2f}"
    for n in ('actuel', 's3-tr1-dia', 's3-tr1'):
        o = ours[n][j['scene']]
        row += f"  {o['kbps']:6d} {o['vmaf']:5.2f}/{o['low5']:5.2f}"
    print(row)
