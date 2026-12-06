"""The laptop's RTX: each server's own full command (video, sound), 30 s of each 4K film, alone,
interleaved, median of 5, to -f null for both. Ours from banc.test (pf-rtx-<film>.cmd), Jellyfin's
from its log (jf-rtx-<film>.cmd), its sound left as it is (libfdk_aac).   python3 fair_rtx.py"""
import os, resource, shlex, statistics, subprocess, time

D = '/opt/pf'
ENV = dict(os.environ, HOME='/root')   # CUDA's JIT cache
JF = '/usr/lib/jellyfin-ffmpeg/ffmpeg'


def ours(film):
    a = shlex.split(open(f'{D}/pf-rtx-{film}.cmd').read())
    i = a.index('-i')
    a[i + 2:i + 2] = ['-t', '30']
    return [f'{D}/ff-aac2/bin/ffmpeg'] + a


def jellyfin(film):
    a = shlex.split(open(f'{D}/jf-rtx-{film}.cmd').read())
    a[0] = JF
    a = ['-nostdin', '-v', 'error'] + a[1:]
    a.insert(0, JF)
    a[a.index('-noautoscale'):a.index('-noautoscale')] = ['-t', '30']
    a = a[:a.index('-copyts')] + ['-f', 'null', '-']
    return [x.replace('file:', '') if x.startswith('file:') else x for x in a]


def once(cmd):
    r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    t = time.time()
    p = subprocess.run(cmd, env=ENV, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    w = time.time() - t
    r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
    if p.returncode:
        raise SystemExit(f'{cmd[0]}: {p.stderr[-300:]}')
    return w, (r1.ru_utime - r0.ru_utime) + (r1.ru_stime - r0.ru_stime)


subprocess.run([f'{D}/ff-aac2/bin/ffmpeg', '-nostdin', '-v', 'error', '-hwaccel', 'cuda', '-t', '2', '-i',
                f'{D}/banc-films/forrest-4k-hdr10.mkv', '-map', '0:v', '-f', 'null', '-'], env=ENV)  # the card awake
for film in ('heart', 'interstellar', 'forrest'):
    res = {'ProtoFlix': [], 'Jellyfin': []}
    for _ in range(5):
        res['ProtoFlix'].append(once(ours(film)))
        res['Jellyfin'].append(once(jellyfin(film)))
    line = f'{film:13s}'
    for k, v in res.items():
        line += f'  {k} {statistics.median(x[0] for x in v):5.2f} s (processeur {statistics.median(x[1] for x in v):5.2f} s)'
    print(line, flush=True)
