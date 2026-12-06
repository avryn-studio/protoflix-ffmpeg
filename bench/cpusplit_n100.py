"""The N100: where the processor goes in the server's Heart command (QSV video + 5.1 AAC + HLS),
the FFmpeg before the new AAC (ff-new) against the one with it (ff-aac2): whole, video alone, sound
alone. Best of 3 by wall time, its user + sys.   python3 cpusplit.py"""
import os, resource, shlex, shutil, subprocess, time

C = os.path.expanduser('~/cmp')
OUT = '/tmp/cpusplit'
cmd = None
for line in open(f'{C}/cmdcap.txt'):
    a = shlex.split(line)
    if a and a[0].endswith('/ffmpeg') and '-ss' not in a and '-vf' in a and 'h=800' in a[a.index('-vf') + 1]:
        cmd = a
        break
i = cmd.index('-fd')
cmd[i - 2:i + 4] = ['-i', f'{C}/banc-films/heart-4k-sdr.mkv', '-t', '30']
cmd = [x for x in cmd if x not in ('-progress', 'pipe:1')]
j = cmd.index('-stats_period'); del cmd[j:j + 2]


def variant(a, kind):
    a = list(a)
    if kind == 'video':
        k = a.index('-map', a.index('-map') + 1)   # the second -map: the sound
        del a[k:k + 8]                             # -map 0:1 -c:a aac -ac 6 -b:a 640000
    if kind == 'sound':
        k = a.index('-map')
        e = a.index('-map', k + 1)
        del a[k:e]
        for o in ('-vf',):
            pass
    return a


def run(bundle, a):
    env = dict(os.environ, LIBVA_DRIVERS_PATH=f'{C}/{bundle}/lib/dri', ONEVPL_SEARCH_PATH=f'{C}/{bundle}/lib')
    a = [f'{C}/{bundle}/bin/ffmpeg' if x.endswith('/ffmpeg') else x for x in a]
    best = None
    for _ in range(3):
        shutil.rmtree(OUT, ignore_errors=True); os.makedirs(OUT)
        r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
        t = time.time()
        p = subprocess.run(a, cwd=OUT, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        w = time.time() - t
        r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
        if p.returncode:
            return f'ÉCHEC {p.stderr[-200:]}'
        cpu = (r1.ru_utime - r0.ru_utime) + (r1.ru_stime - r0.ru_stime)
        if best is None or w < best[0]:
            best = (w, cpu, r1.ru_stime - r0.ru_stime)
    return f'{best[0]:5.2f} s   processeur {best[1]:5.2f} s (dont système {best[2]:4.2f})'


for kind in ('tout', 'video', 'sound'):
    a = variant(cmd, kind)
    for b in ('ff-new', 'ff-aac2'):
        print(f'{kind:6s} {b:8s} {run(b, a)}', flush=True)
