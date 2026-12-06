"""The N100: how many viewers at once. Each server's own full command (video, sound, HLS; as in
fair_n100.py), n copies started together on 30 s of the same 4K film, n from 3 up, until the slowest
falls under real time. Per n: the slowest's speed (30 s / its duration), the processor of all, and the
memory the system lost at the peak (MemAvailable),
the package temperature at the start and its peak, and the cores' mean frequency.   python3 multi_n100.py"""
import json, os, shlex, shutil, subprocess, sys, threading, time

C = os.path.expanduser('~/cmp')
sys.path.insert(0, C)
J = f'{C}/jfff/root/usr/lib/jellyfin-ffmpeg'
JENV = dict(os.environ, LD_LIBRARY_PATH=f'{C}/libva24/usr/lib/x86_64-linux-gnu:{J}/lib:{C}/libs/usr/lib/x86_64-linux-gnu:'
            f'{C}/libs/usr/lib/x86_64-linux-gnu/intel-opencl', LIBVA_DRIVERS_PATH=f'{J}/lib/dri',
            OCL_ICD_VENDORS=f'{C}/libs/etc/OpenCL/vendors')
PENV = dict(os.environ, LIBVA_DRIVERS_PATH=f'{C}/ff-aac2/lib/dri', ONEVPL_SEARCH_PATH=f'{C}/ff-aac2/lib')
FILMS = {'heart': ('heart-4k-sdr', 'h=800'), 'interstellar': ('interstellar-4k-hdr10', 'h=1080'), 'forrest': ('forrest-4k-hdr10', 'h=802')}
OUT = '/tmp/multi'


def our_cmd(film):
    name, h = FILMS[film]
    for line in open(f'{C}/cmdcap.txt'):
        a = shlex.split(line)
        if not a or not a[0].endswith('/ffmpeg') or '-ss' in a or '-vf' not in a or h not in a[a.index('-vf') + 1]:
            continue
        i = a.index('-fd')
        a[i - 2:i + 4] = ['-i', f'{C}/banc-films/{name}.mkv', '-t', '30']
        a = [x for x in a if x not in ('-progress', 'pipe:1')]
        j = a.index('-stats_period'); del a[j:j + 2]
        return [f'{C}/ff-aac2/bin/ffmpeg' if x.endswith('/ffmpeg') else x for x in a]
    raise SystemExit(f'no command for {film}')


def jf_cmd(film, out):
    a = shlex.split(open(f'{C}/jf-{film}.cmd').read())
    a[0] = f'{J}/ffmpeg'
    i = a.index('-noautoscale')
    a[i:i] = ['-t', '30']
    return a + ['-hls_segment_filename', f'{out}/j%d.ts', '-hls_playlist_type', 'vod', '-hls_list_size', '0', '-y', f'{out}/j.m3u8']


def avail():
    for l in open('/proc/meminfo'):
        if l.startswith('MemAvailable'):
            return int(l.split()[1]) // 1024


def temp():
    """The processor package's temperature (x86_pkg_temp), in °C."""
    try:
        return int(open('/sys/class/thermal/thermal_zone7/temp').read()) / 1000
    except OSError:
        return None


def freq():
    """The mean frequency of the cores, in MHz (throttling shows here)."""
    v = []
    for c in range(os.cpu_count()):
        try:
            v.append(int(open(f'/sys/devices/system/cpu/cpu{c}/cpufreq/scaling_cur_freq').read()) / 1000)
        except OSError:
            pass
    return sum(v) / len(v) if v else None


def together(n, make, env):
    shutil.rmtree(OUT, ignore_errors=True)
    dirs = [f'{OUT}/{i}' for i in range(n)]
    for d in dirs:
        os.makedirs(d)
    base = avail()
    low = [base]
    t_start = temp()
    temps, freqs = [], []
    stop = threading.Event()

    def sample():
        while not stop.is_set():
            low.append(avail())
            temps.append(temp())
            freqs.append(freq())
            stop.wait(0.2)
    th = threading.Thread(target=sample, daemon=True); th.start()
    t0 = os.times()
    start = time.time()
    procs = [subprocess.Popen(make(d), cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for d in dirs]
    ends, errs = [], 0
    for p in procs:
        p.wait()
        ends.append(time.time() - start)
        errs += p.returncode != 0
    stop.set(); th.join()
    t1 = os.times()
    cpu = (t1.children_user - t0.children_user) + (t1.children_system - t0.children_system)
    f = [x for x in freqs if x]
    return max(ends), cpu, base - min(low), errs, t_start, max((x for x in temps if x), default=None),         round(sum(f) / len(f)) if f else None


for film in FILMS:
    for srv, make, env in (('ProtoFlix', lambda d, f=film: our_cmd(f), PENV), ('Jellyfin', lambda d, f=film: jf_cmd(f, d), JENV)):
        for n in range(3, 10):
            # at rest between runs: the card, the disk, and the processor back under 60 °C (at most 90 s)
            time.sleep(8)
            for _ in range(45):
                if (temp() or 0) < 60:
                    break
                time.sleep(2)
            slowest, cpu, mem, errs, t0, tmax, mhz = together(n, make, env)
            speed = 30 / slowest
            rec = dict(film=film, server=srv, n=n, slowest_s=round(slowest, 2), speed=round(speed, 2),
                       cpu_s=round(cpu, 1), mem_mb=mem, errors=errs,
                       temp_start=t0, temp_max=tmax, mhz_mean=mhz)
            print(json.dumps(rec), flush=True)
            if errs or speed < 1.0:
                break
