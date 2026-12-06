"""The N100, L'Odyssée (IMAX, HDR10 and Dolby Vision 8.1): each server's own full command (video, sound,
HLS), 30 s, alone, median of 5 in alternation; then n together from 2 up until the slowest falls under
real time. Ours from cmdcap-ody.txt (cmdcap.sh with ff-aac2), told apart by their sound (the HDR10
version's AAC is copied, the DV version's E-AC-3 converted); Jellyfin's from its transcode logs.
Duration, processor, peak memory of the command, the package temperature at the start and its peak.
    python3 fair_ody_n100.py   -> fair-ody.jsonl"""
import glob, json, os, shlex, shutil, statistics, subprocess, threading, time

C = os.path.expanduser('~/cmp')
J = f'{C}/jfff/root/usr/lib/jellyfin-ffmpeg'
JENV = dict(os.environ, LD_LIBRARY_PATH=f'{C}/libva24/usr/lib/x86_64-linux-gnu:{J}/lib:{C}/libs/usr/lib/x86_64-linux-gnu:'
            f'{C}/libs/usr/lib/x86_64-linux-gnu/intel-opencl', LIBVA_DRIVERS_PATH=f'{J}/lib/dri',
            OCL_ICD_VENDORS=f'{C}/libs/etc/OpenCL/vendors')
PENV = dict(os.environ, LIBVA_DRIVERS_PATH=f'{C}/ff-aac2/lib/dri', ONEVPL_SEARCH_PATH=f'{C}/ff-aac2/lib')
FILMS = {'hdr10': 'odyssee-4k-hdr10-imax', 'dv': 'odyssee-4k-dv8-imax'}
OUT = '/tmp/fairody'


def our_cmd(film, out):
    want = 'copy' if film == 'hdr10' else 'aac'
    for line in open(f'{C}/cmdcap-ody.txt'):
        a = shlex.split(line)
        if not a or not a[0].endswith('/ffmpeg') or '-ss' in a or '-vf' not in a or 'peak=97' not in a[a.index('-vf') + 1]:
            continue
        if a[a.index('-c:a') + 1] != want:
            continue
        i = a.index('-fd')
        a[i - 2:i + 4] = ['-i', f'{C}/banc-films/{FILMS[film]}.mkv', '-t', '30']
        a = [x for x in a if x not in ('-progress', 'pipe:1')]
        j = a.index('-stats_period'); del a[j:j + 2]
        j = a.index('-readrate'); del a[j:j + 4]   # the bench runs flat out, as Jellyfin's command does
        return [f'{C}/ff-aac2/bin/ffmpeg' if x.endswith('/ffmpeg') else x for x in a]
    raise SystemExit(f'no command for {film}')


def jf_cmd(film, out):
    for f in sorted(glob.glob(f'{C}/jf-data/log/FFmpeg.Transcode-*.log'), reverse=True):
        for line in open(f, errors='replace'):
            if line.startswith('/') and f'{FILMS[film]}.mkv' in line and ' -ss ' not in line:
                a = shlex.split(line[:line.index(' -hls_segment_filename')])
                a[0] = f'{J}/ffmpeg'
                i = a.index('-noautoscale')
                a[i:i] = ['-t', '30']
                return a + ['-hls_segment_filename', f'{out}/j%d.ts', '-hls_playlist_type', 'vod', '-hls_list_size', '0', '-y', f'{out}/j.m3u8']
    raise SystemExit(f'no Jellyfin command for {film}')


def temp():
    try:
        return int(open('/sys/class/thermal/thermal_zone7/temp').read()) / 1000
    except OSError:
        return None


def avail():
    for l in open('/proc/meminfo'):
        if l.startswith('MemAvailable'):
            return int(l.split()[1]) // 1024


def rest():
    time.sleep(8)
    for _ in range(45):
        if (temp() or 0) < 60:
            return
        time.sleep(2)


def one(cmd, env):
    shutil.rmtree(OUT, ignore_errors=True); os.makedirs(OUT)
    code = ('import json,resource,subprocess,sys,time;t=time.time();'
            'r=subprocess.run(sys.argv[2:],env=json.loads(sys.argv[1]),stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);'
            'w=time.time()-t;u=resource.getrusage(resource.RUSAGE_CHILDREN);print(r.returncode,w,u.ru_utime+u.ru_stime,u.ru_maxrss)')
    t0, peak = temp(), [temp()]
    stop = threading.Event()

    def sample():
        while not stop.is_set():
            peak.append(temp()); stop.wait(0.2)
    th = threading.Thread(target=sample, daemon=True); th.start()
    o = subprocess.run(['python3', '-c', code, json.dumps(env)] + cmd, cwd=OUT, capture_output=True, text=True).stdout.split()
    stop.set(); th.join()
    return int(o[0]), float(o[1]), float(o[2]), int(o[3]) // 1024, t0, max(x for x in peak if x)


def together(n, make, env):
    shutil.rmtree(OUT, ignore_errors=True)
    dirs = [f'{OUT}/{i}' for i in range(n)]
    for d in dirs:
        os.makedirs(d)
    base, low, t0, temps = avail(), [], temp(), []
    stop = threading.Event()

    def sample():
        while not stop.is_set():
            low.append(avail()); temps.append(temp()); stop.wait(0.2)
    th = threading.Thread(target=sample, daemon=True); th.start()
    c0, s = os.times(), time.time()
    ps = [subprocess.Popen(make(d), cwd=d, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) for d in dirs]
    ends, errs = [], 0
    for p in ps:
        p.wait(); ends.append(time.time() - s); errs += p.returncode != 0
    stop.set(); th.join()
    c1 = os.times()
    cpu = (c1.children_user - c0.children_user) + (c1.children_system - c0.children_system)
    return max(ends), cpu, base - min(low, default=base), errs, t0, max((x for x in temps if x), default=None)


res = open(f'{C}/fair-ody.jsonl', 'a')


def put(rec):
    print(json.dumps(rec), flush=True); res.write(json.dumps(rec) + '\n'); res.flush()


SERVERS = (('ProtoFlix', our_cmd, PENV), ('Jellyfin', jf_cmd, JENV))
for film in FILMS:
    runs = {s: [] for s, _, _ in SERVERS}
    for _ in range(5):
        for srv, make, env in SERVERS:
            rest()
            runs[srv].append(one(make(film, OUT), env))
    for srv, _, _ in SERVERS:
        ok = sorted((r for r in runs[srv] if r[0] == 0), key=lambda r: r[1])
        if not ok:
            put(dict(film=film, server=srv, n=1, error=True)); continue
        m = ok[len(ok) // 2]
        put(dict(film=film, server=srv, n=1, runs=len(ok), duree_s=round(m[1], 2), processeur_s=round(m[2], 2), memoire_mo=m[3],
                 temp=[m[4], m[5]], durees=[round(r[1], 2) for r in ok]))
    for srv, make, env in SERVERS:
        for n in range(2, 10):
            rest()
            slowest, cpu, mem, errs, t0, tmax = together(n, lambda d, f=film, mk=make: mk(f, d), env)
            put(dict(film=film, server=srv, n=n, vitesse=round(30 / slowest, 2), processeur_s=round(cpu, 1), memoire_systeme_mo=mem,
                     erreurs=errs, temp=[t0, tmax]))
            if errs or 30 / slowest < 1.0:
                break
