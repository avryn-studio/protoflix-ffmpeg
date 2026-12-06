"""How many viewers at once, on a small machine (Zetta, the Samsung 300E). As multi_n100.py, from 1 viewer up:
each server's own FFmpeg command and environment as capture_cmd.py read them, n copies started together on the
first 30 s of the same clip, until the slowest falls under real time or one fails. Per n: the slowest's speed
(30 s / its duration), the processor of all, the memory the system lost at the peak (MemAvailable), the package
temperature (x86_pkg_temp) at the start and its peak, the cores' mean frequency, and the package energy (RAPL).
    python3 multi_zetta.py <label-protoflix> <label-jellyfin>   (as root, in the folder of the cmd-*.json files; - skips one)"""
import glob, json, os, shutil, subprocess, sys, threading, time

C = '/home/protoflix/cmp'
FILMS = ['heart-4k-sdr', 'forrest-4k-hdr10', 'interstellar-4k-hdr10']
OUT = '/tmp/multi'
RAPL = '/sys/class/powercap/intel-rapl:0/energy_uj'
ZONE = next((z for z in glob.glob('/sys/class/thermal/thermal_zone*') if open(f'{z}/type').read().strip() == 'x86_pkg_temp'), None)


def ours(argv, clip):
    a = list(argv)
    i = a.index('-protocol_whitelist'); del a[i:i + 2]
    i = a.index('-fd'); a[i:i + 4] = ['-i', f'{C}/banc-films/{clip}.mkv', '-t', '30']
    for opt in ('-progress', '-stats_period'):
        i = a.index(opt); del a[i:i + 2]
    return lambda d: a


def theirs(argv, clip):
    a = list(argv)
    i = next(k for k, x in enumerate(a) if x == '-i' and clip in a[k + 1]); a[i + 2:i + 2] = ['-t', '30']
    seg = a.index('-hls_segment_filename')
    ext = os.path.splitext(a[seg + 1])[1]
    def make(d):
        b = list(a)
        b[seg + 1] = f'{d}/j%d{ext}'
        b[-1] = f'{d}/j.m3u8'
        return b
    return make


def avail():
    for l in open('/proc/meminfo'):
        if l.startswith('MemAvailable'):
            return int(l.split()[1]) // 1024


def temp():
    return int(open(f'{ZONE}/temp').read()) / 1000 if ZONE else None


def freq():
    v = [int(open(f).read()) / 1000 for f in glob.glob('/sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq')]
    return sum(v) / len(v) if v else None


def energy():
    return int(open(RAPL).read())


def together(n, make, env):
    shutil.rmtree(OUT, ignore_errors=True)
    dirs = [f'{OUT}/{i}' for i in range(n)]
    for d in dirs:
        os.makedirs(d)
    base = avail(); low = [base]; t_start = temp(); temps, freqs = [], []
    stop = threading.Event()
    def sample():
        while not stop.is_set():
            low.append(avail()); temps.append(temp()); freqs.append(freq()); stop.wait(0.2)
    th = threading.Thread(target=sample, daemon=True); th.start()
    t0, e0, start = os.times(), energy(), time.time()
    procs = [subprocess.Popen(make(d), cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) for d in dirs]
    ends, errs, msg = [], 0, ''
    for p in procs:
        _, err = p.communicate()
        ends.append(time.time() - start)
        if p.returncode != 0:
            errs += 1; msg = err.decode(errors='replace')[-300:]
    stop.set(); th.join()
    t1, e1 = os.times(), energy()
    joules = ((e1 - e0) % int(open(RAPL.replace('energy_uj', 'max_energy_range_uj')).read())) / 1e6
    cpu = (t1.children_user - t0.children_user) + (t1.children_system - t0.children_system)
    f = [x for x in freqs if x]
    return dict(slowest_s=round(max(ends), 2), speed=round(30 / max(ends), 2), cpu_s=round(cpu, 1), mem_mb=base - min(low),
                errors=errs, error=msg or None, temp_start=t_start, temp_max=max((x for x in temps if x), default=None),
                mhz_mean=round(sum(f) / len(f)) if f else None, package_j=round(joules, 1), package_w=round(joules / max(ends), 2))


def rest():
    """Between runs: the package under 55 °C and the load under 0.5 (at most 3 min)."""
    time.sleep(8)
    for _ in range(90):
        if (temp() or 0) < 55 and os.getloadavg()[0] < 0.5:
            return
        time.sleep(2)


for clip in FILMS:
    for srv, label, build in (('protoflix', sys.argv[1], ours), ('jellyfin', sys.argv[2], theirs)):
        if label == '-':
            continue
        f = f'cmd-{srv}-{label}-{clip}.json'
        if not os.path.exists(f):
            print(json.dumps({'film': clip, 'server': srv, 'error': 'no command'}), flush=True); continue
        cmd = json.load(open(f))
        make = build(cmd['argv'], clip)
        for n in range(1, 7):
            rest()
            r = together(n, make, cmd['env'])
            print(json.dumps({'film': clip, 'server': srv, 'label': label, 'n': n, **r}), flush=True)
            if r['errors'] or r['speed'] < 1.0:
                break
