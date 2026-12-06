"""The N100: the AAC encoder's threads (-threads:a) in the server's Heart command, whole and sound alone,
ff-aac2 (new AAC); best of 3 by wall time with its user + sys.   python3 athreads.py"""
import os, resource, shlex, shutil, subprocess, time

C = os.path.expanduser('~/cmp')
OUT = '/tmp/athreads'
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
cmd[0] = f'{C}/ff-aac2/bin/ffmpeg'
ENV = dict(os.environ, LIBVA_DRIVERS_PATH=f'{C}/ff-aac2/lib/dri', ONEVPL_SEARCH_PATH=f'{C}/ff-aac2/lib')


def sound_only(a):
    a = list(a)
    k = a.index('-map'); e = a.index('-map', k + 1)
    del a[k:e]
    return a


def run(a):
    best = None
    for _ in range(3):
        shutil.rmtree(OUT, ignore_errors=True); os.makedirs(OUT)
        r0 = resource.getrusage(resource.RUSAGE_CHILDREN); t = time.time()
        p = subprocess.run(a, cwd=OUT, env=ENV, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        w = time.time() - t; r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
        if p.returncode:
            return 'ÉCHEC ' + p.stderr[-200:]
        cpu = (r1.ru_utime - r0.ru_utime) + (r1.ru_stime - r0.ru_stime)
        if best is None or w < best[0]:
            best = (w, cpu)
    return f'{best[0]:5.2f} s  processeur {best[1]:5.2f} s'


for n in (None, 4, 3, 2, 1):
    a = list(cmd)
    if n:
        k = a.index('-c:a')
        a[k:k] = [f'-threads:a', str(n)]
    lab = 'par défaut' if n is None else f'{n} fil(s)'
    print(f'AAC {lab:10s}  tout {run(a)}   son seul {run(sound_only(a))}', flush=True)
