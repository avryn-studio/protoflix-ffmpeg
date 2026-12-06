"""CPU-only HDR10 -> SDR: ProtoFlix's tonemap_protoflix vs Jellyfin's tonemapx.
  python3 cputons.py filter [runs]   the tone filter alone on raw 1080p frames in /dev/shm
  python3 cputons.py chain  [runs]   decode + scale + tones, -f null, 30 s of 4K, each server's own graph
Alternated runs, first round discarded (cold), median. Wall ms and CPU ms (user+sys of the child)."""
import os, statistics, subprocess, sys, time

PF = os.environ.get('PF', '/opt/pf/ff-head/bin/ffmpeg')
JF = os.environ.get('JF', '/usr/lib/jellyfin-ffmpeg/ffmpeg')
DEC = str(min(max(os.cpu_count() // 2, 2), 6))  # decodeThreads()
FILMS = os.environ.get('FILMS', '/opt/pf/banc-films')
SHM = '/dev/shm/cputons'
HDR = ['-color_primaries', 'bt2020', '-color_trc', 'smpte2084', '-colorspace', 'bt2020nc', '-color_range', 'tv']
# name: file, output size, the peak the server passes
SET = {'inter': ('interstellar-4k-hdr10.mkv', '1920x1080', 1242),
       'forrest': ('forrest-4k-hdr10.mkv', '1920x802', 1000),
       'ody': ('odyssee-4k-hdr10-imax.mkv', '1920x1080', 1000)}
JFTONES = ('setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc,{scale}'
           'tonemapx=tonemap=bt2390:desat=0:peak=100:t=bt709:m=bt709:p=bt709:format=yuv420p')
JFSCALE = 'scale=trunc(min(max(iw\\,ih*a)\\,min(1920\\,1080*a))/2)*2:trunc(min(max(iw/a\\,ih)\\,min(1920/a\\,1080))/2)*2,'
PFTONES = os.environ.get('PFTONES', 'tonemap_protoflix=peak={peak}:dynamic=1')
FRAMES = int(os.environ.get('FRAMES', '120'))


def run(cmd):
    t = time.perf_counter()
    p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    _, st, ru = os.wait4(p.pid, 0)
    wall = (time.perf_counter() - t) * 1000
    err = p.stderr.read().decode(errors='replace').strip()
    if st != 0 or err:
        print('!!', ' '.join(cmd), err[:300], file=sys.stderr)
    return wall, (ru.ru_utime + ru.ru_stime) * 1000


def busy():
    def snap():
        v = list(map(int, open('/proc/stat').readline().split()[1:]))
        return sum(v), v[3] + v[4]
    t0, i0 = snap(); time.sleep(1); t1, i1 = snap()
    return 1 - (i1 - i0) / max(t1 - t0, 1)


def foreign():
    # Any ffmpeg still alive once ours has exited is someone else's.
    return subprocess.run(['pgrep', '-x', 'ffmpeg'], stdout=subprocess.DEVNULL).returncode == 0


QUIET = int(os.environ.get('QUIET', '0'))  # seconds of calm before a bench, and after a disturbed round
clean_last = [True, False]


def wait_idle(quiet):
    if quiet and clean_last[1]:
        quiet = 10  # long calm only once, before the first bench
    clean_last[1] = True
    calm = time.time()
    while True:
        if busy() > 0.08 or foreign():
            calm = time.time()
            time.sleep(4)
        elif time.time() - calm >= quiet:
            return


def bench(variants, runs):
    res = {k: [] for k in variants}
    i = 0
    while i <= runs:
        wait_idle(QUIET if not i or not clean_last[0] else 0)
        got, clean = {}, True
        for k, cmd in variants.items():
            got[k] = run(cmd)
            if foreign():
                clean = False
        clean_last[0] = clean
        if not clean:
            print('-- round discarded: another ffmpeg ran', file=sys.stderr, flush=True)
            if os.environ.get('ABORT'):
                sys.exit(3)  # someone else's runs: leave them the machine
            continue
        if i:
            for k in variants:
                res[k].append(got[k])
        i += 1
    return {k: (statistics.median(x[0] for x in v), statistics.median(x[1] for x in v),
                min(x[0] for x in v), max(x[0] for x in v)) for k, v in res.items()}


def prepare():
    wait_idle(QUIET)
    os.makedirs(SHM, exist_ok=True)
    for n, (f, size, _) in SET.items():
        out = f'{SHM}/{n}.yuv'
        if not os.path.exists(out):
            w, h = size.split('x')
            subprocess.run([PF, '-nostdin', '-v', 'error', '-ss', '10', '-i', f'{FILMS}/{f}', '-map', '0:v:0', '-frames:v', str(FRAMES),
                            '-vf', f'zscale=w={w}:h={h}:f=bicubic', '-f', 'rawvideo', '-pix_fmt', 'yuv420p10le', '-y', out], check=True)


def filt(runs):
    prepare()
    cpu = os.cpu_count()
    for n, (f, size, peak) in SET.items():
        raw = f'{SHM}/{n}.yuv'
        for th in sorted({1, 2, min(6, cpu), cpu}):
            pin = ['taskset', '-c', str(min(4, cpu - 1))] if th == 1 else []
            def c(ff, vf):
                return pin + [ff, '-nostdin', '-v', 'error', '-filter_threads', str(th), '-f', 'rawvideo', '-pix_fmt', 'yuv420p10le',
                              '-s', size, '-framerate', '24'] + HDR + ['-i', raw, '-vf', vf, '-f', 'null', '-']
            v = {'pf-read': c(PF, 'null'), 'jf-read': c(JF, 'null'),
                 'pf-dyn': c(PF, PFTONES.format(peak=peak) + ',format=yuv420p'),
                 'pf-fixed': c(PF, f'tonemap_protoflix=peak={peak},format=yuv420p'),
                 'jf': c(JF, JFTONES.format(scale=''))}
            r = bench(v, runs)
            pr, jr = r['pf-read'][0], r['jf-read'][0]
            print(f"{n} threads={th}: read pf {pr:.0f} jf {jr:.0f} | pf dyn {r['pf-dyn'][0]-pr:.0f} ({r['pf-dyn'][2]-pr:.0f}-{r['pf-dyn'][3]-pr:.0f}) "
                  f"| pf fixed {r['pf-fixed'][0]-pr:.0f} | jf tonemapx {r['jf'][0]-jr:.0f} ({r['jf'][2]-jr:.0f}-{r['jf'][3]-jr:.0f}) ms net, {FRAMES} frames"
                  f" | cpu ms pf dyn {r['pf-dyn'][1]:.0f} jf {r['jf'][1]:.0f}", flush=True)


def chain(runs):
    for n, (f, size, peak) in SET.items():
        w, h = size.split('x')
        src = f'{FILMS}/{f}'
        pfvf = f'zscale=w={w}:h={h}:f=bicubic,' + PFTONES.format(peak=peak) + ',format=yuv420p'
        tail = ['-map', '0:0', '-an', '-sn', '-dn', '-f', 'null', '-']
        v = {'pf': [PF, '-nostdin', '-v', 'error', '-threads', DEC, '-filter_threads', '2', '-t', '30', '-i', src, '-vf', pfvf] + tail,
             'pf-defthreads': [PF, '-nostdin', '-v', 'error', '-t', '30', '-i', src, '-vf', pfvf] + tail,
             'jf': [JF, '-nostdin', '-v', 'error', '-analyzeduration', '200M', '-probesize', '1G', '-t', '30', '-i', src,
                    '-threads', '0', '-vf', JFTONES.format(scale=JFSCALE)] + tail,
             'pf-decode': [PF, '-nostdin', '-v', 'error', '-threads', DEC, '-t', '30', '-i', src] + tail,
             'jf-decode': [JF, '-nostdin', '-v', 'error', '-t', '30', '-i', src] + tail}
        r = bench(v, runs)
        print(n + ': ' + ' | '.join(f'{k} {x[0]:.0f} ms ({x[2]:.0f}-{x[3]:.0f}), cpu {x[1]:.0f}' for k, x in r.items()), flush=True)


if __name__ == '__main__':
    runs = int(sys.argv[2]) if len(sys.argv) > 2 else 7
    {'filter': filt, 'chain': chain}[sys.argv[1]](runs)
