"""The laptop (Ryzen 5 5600H, RTX 3050, Radeon Vega): each server's own full command, on each path
(processor, RTX, Radeon), 30 s of each 4K film. First alone (median of 3: duration, processor,
peak memory of the command), then n together from 2 up until the slowest falls under real time
(its speed, the processor of all, the memory the system lost, the card's use and memory). Every
temperature (hwmon, and the Nvidia card's), at the start and at its peak, each time.
Ours: pf-<path>-<film>.cmd (banc-main.test's ARGS), Jellyfin's: jf-<path>-<film>.cmd (its log).
    python3 fair_laptop.py [path...]   -> fair-laptop.jsonl"""
import glob, json, os, shlex, statistics, subprocess, sys, threading, time

D = '/opt/pf'
FF = f'{D}/ff-aac2/bin/ffmpeg'
JF = '/usr/lib/jellyfin-ffmpeg/ffmpeg'
ENV = dict(os.environ, HOME='/root')   # CUDA's JIT cache
FILMS = ('heart', 'interstellar', 'forrest')
OUT = '/tmp/fairlap'
NV = ['/dev/nvidia0', '/dev/nvidiactl', '/dev/nvidia-uvm', '/dev/nvidia-uvm-tools', '/dev/nvidia-caps']


def read(p, d=''):
    try:
        return open(p).read()
    except OSError:
        return d


def temps():
    out = {}
    for h in glob.glob('/sys/class/hwmon/hwmon*'):
        chip = read(f'{h}/name').strip()
        for f in glob.glob(f'{h}/temp*_input'):
            v = read(f).strip()
            if not v.lstrip('-').isdigit():
                continue
            c = int(v) / 1000
            if -200 < c < 200:
                out[f'{chip} {read(f[:-6] + "_label").strip() or os.path.basename(f)[:-6]}'] = c
    return out


def avail():
    for l in open('/proc/meminfo'):
        if l.startswith('MemAvailable'):
            return int(l.split()[1]) // 1024


def ours(path, film, out):
    a = shlex.split(open(f'{D}/pf-{path}-{film}.cmd').read())
    i = a.index('-i')
    a[i + 2:i + 2] = ['-t', '30']
    return [FF] + a


def jellyfin(path, film, out):
    a = shlex.split(open(f'{D}/jf-{path}-{film}.cmd').read())
    a = [JF, '-nostdin', '-v', 'error'] + a[1:]
    i = a.index('-i')
    a[i + 2:i + 2] = ['-t', '30']
    a = a[:a.index('-copyts')] + ['-f', 'null', '-']
    return [x[5:] if x.startswith('file:') else x for x in a]


class Watch:
    """Temperatures, the system's memory, and the Nvidia card, every 0.2 s."""

    def __init__(self):
        self.stop_, self.t, self.mem, self.nv = threading.Event(), [], [], []

    def __enter__(self):
        self.t0, self.mem0 = temps(), avail()
        self.smi = subprocess.Popen(['nvidia-smi', '--query-gpu=temperature.gpu,utilization.gpu,utilization.encoder,utilization.decoder,memory.used',
                                     '--format=csv,noheader,nounits', '-lms', '200'], stdout=subprocess.PIPE, text=True)
        threading.Thread(target=self._smi, daemon=True).start()
        self.th = threading.Thread(target=self._loop, daemon=True)
        self.th.start()
        return self

    def _smi(self):
        for line in self.smi.stdout:
            try:
                self.nv.append([int(x) for x in line.replace(' ', '').split(',')])
            except ValueError:
                pass

    def _loop(self):
        while not self.stop_.is_set():
            self.t.append(temps())
            self.mem.append(avail())
            self.stop_.wait(0.2)

    def __exit__(self, *a):
        self.stop_.set(); self.th.join(); self.smi.terminate(); self.smi.wait()

    def report(self):
        r = {'temperatures_c': {k: [v, max((t.get(k, v) for t in self.t), default=v)] for k, v in sorted(self.t0.items())},
             'memoire_systeme_mo': self.mem0 - min(self.mem, default=self.mem0)}
        if self.nv:
            n = len(self.nv)
            r['nvidia'] = {'temperature_c': [self.nv[0][0], max(x[0] for x in self.nv)], 'calcul_pct': round(sum(x[1] for x in self.nv) / n),
                           'encodeur_pct': round(sum(x[2] for x in self.nv) / n), 'decodeur_pct': round(sum(x[3] for x in self.nv) / n),
                           'memoire_pic_mo': max(x[4] for x in self.nv) - self.nv[0][4]}
        return r


def cool(limit=60, most=120):
    """Back near rest between runs: the processor under `limit` °C (Tctl), at most `most` s."""
    time.sleep(5)
    t0 = time.time()
    while time.time() - t0 < most:
        if temps().get('k10temp Tctl', 0) < limit:
            return
        time.sleep(3)


def run_unit(cmd):
    """A command in a transient unit (the Radeon path): systemd's own count of its processor and memory."""
    import re
    t = time.time()
    r = subprocess.run(cmd, cwd=OUT, env=ENV, stdin=subprocess.DEVNULL, capture_output=True, text=True)
    w = time.time() - t
    cpu = re.search(r'CPU time consumed: ([0-9.]+)(ms|s|min)', r.stderr)
    mem = re.search(r'Memory peak: ([0-9.]+)([KMG])', r.stderr)
    c = float(cpu.group(1)) * {'ms': 0.001, 's': 1, 'min': 60}[cpu.group(2)] if cpu else None
    m = round(float(mem.group(1)) * {'K': 1 / 1024, 'M': 1, 'G': 1024}[mem.group(2)]) if mem else None
    return r.returncode, w, c, m


def run_one(cmd):
    code = ('import json,resource,subprocess,sys,time;t=time.time();'
            'r=subprocess.run(sys.argv[2:],env=json.loads(sys.argv[1]),stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);'
            'w=time.time()-t;u=resource.getrusage(resource.RUSAGE_CHILDREN);print(r.returncode,w,u.ru_utime+u.ru_stime,u.ru_maxrss)')
    o = subprocess.run(['python3', '-c', code, json.dumps(ENV)] + cmd, cwd=OUT, capture_output=True, text=True).stdout.split()
    return int(o[0]), float(o[1]), float(o[2]), int(o[3]) // 1024


def together(cmds):
    t0 = os.times(); s = time.time()
    ps = [subprocess.Popen(c, cwd=OUT, env=ENV, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for c in cmds]
    ends, errs = [], 0
    for p in ps:
        p.wait(); ends.append(time.time() - s); errs += p.returncode != 0
    t1 = os.times()
    return max(ends), (t1.children_user - t0.children_user) + (t1.children_system - t0.children_system), errs


def hide_nvidia(cmd):
    """The Radeon path: the Nvidia card hidden from this command, as the bench does for the server."""
    return ['systemd-run', '--pipe', '--wait', '--collect', '-p', 'InaccessiblePaths=' + ' '.join('-' + d for d in NV),
            '-p', f'WorkingDirectory={OUT}', '--setenv=HOME=/root'] + cmd


os.makedirs(OUT, exist_ok=True)
paths = sys.argv[1:] or ['cpu', 'rtx', 'amd']
res = open(f'{D}/fair-laptop.jsonl', 'a')
# resumed: a series already measured to its end (under real time, or an error) is not redone
done = set()
for l in open(f'{D}/fair-laptop.jsonl'):
    r = json.loads(l)
    if r.get('error') or r.get('erreurs') or (r.get('n', 1) > 1 and r.get('vitesse', 9) < 1.0) or r.get('n') == 8:
        done.add((r['path'], r['film'], r['server']))
subprocess.run([FF, '-nostdin', '-v', 'error', '-hwaccel', 'cuda', '-t', '2', '-i', f'{D}/banc-films/forrest-4k-hdr10.mkv', '-map', '0:v', '-f', 'null', '-'], env=ENV)
for path in paths:
    for film in FILMS:
        for srv, make in (('ProtoFlix', ours), ('Jellyfin', jellyfin)):
            if not os.path.exists(f'{D}/{"pf" if srv == "ProtoFlix" else "jf"}-{path}-{film}.cmd'):
                continue
            if (path, film, srv) in done:
                continue
            wrap = hide_nvidia if path == 'amd' else (lambda c: c)
            runs = []
            for _ in range(3):
                cool()
                with Watch() as w:
                    code, wall, cpu, rss = (run_unit if path == 'amd' else run_one)(wrap(make(path, film, OUT)))
                runs.append((code, wall, cpu, rss, w.report()))
            ok = [r for r in runs if r[0] == 0]
            if not ok:
                rec = dict(path=path, film=film, server=srv, n=1, error=True)
            else:
                m = sorted(ok, key=lambda r: r[1])[len(ok) // 2]
                rec = dict(path=path, film=film, server=srv, n=1, duree_s=round(m[1], 2),
                           processeur_s=round(m[2], 2) if m[2] is not None else None, memoire_commande_mo=m[3], **m[4])
            print(json.dumps(rec), flush=True); res.write(json.dumps(rec) + '\n'); res.flush()
            if rec.get('error'):
                continue
            for n in range(2, 9):
                cool()
                with Watch() as w:
                    slowest, cpu, errs = together([wrap(make(path, film, OUT)) for _ in range(n)])
                rec = dict(path=path, film=film, server=srv, n=n, plus_lent_s=round(slowest, 2), vitesse=round(30 / slowest, 2),
                           processeur_s=round(cpu, 1) if path != 'amd' else None, erreurs=errs, **w.report())
                print(json.dumps(rec), flush=True); res.write(json.dumps(rec) + '\n'); res.flush()
                if errs or 30 / slowest < 1.0:
                    break
