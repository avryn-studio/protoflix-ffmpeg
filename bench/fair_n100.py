"""The N100: each server's own full command (video, sound, HLS), 30 s of each 4K film, alone, best of 3.
Ours from cmdcap.txt (the server's, ff-aac2), Jellyfin's from its log (jf-<film>.cmd).   python3 fair_n100.py"""
import json, os, resource, shlex, shutil, subprocess, time

C = os.path.expanduser('~/cmp')
J = f'{C}/jfff/root/usr/lib/jellyfin-ffmpeg'
JENV = dict(os.environ, LD_LIBRARY_PATH=f'{C}/libva24/usr/lib/x86_64-linux-gnu:{J}/lib:{C}/libs/usr/lib/x86_64-linux-gnu:'
            f'{C}/libs/usr/lib/x86_64-linux-gnu/intel-opencl', LIBVA_DRIVERS_PATH=f'{J}/lib/dri',
            OCL_ICD_VENDORS=f'{C}/libs/etc/OpenCL/vendors')
PENV = dict(os.environ, LIBVA_DRIVERS_PATH=f'{C}/ff-aac2/lib/dri', ONEVPL_SEARCH_PATH=f'{C}/ff-aac2/lib')
FILMS = {'heart': 'heart-4k-sdr', 'interstellar': 'interstellar-4k-hdr10', 'forrest': 'forrest-4k-hdr10'}
OUT = '/tmp/fair'

ours = {}
for line in open(f'{C}/cmdcap.txt'):
    a = shlex.split(line)
    if not a or not a[0].endswith('/ffmpeg') or '-ss' in a or '-c:v' not in a or a[a.index('-c:v') + 1] == 'copy':
        continue
    ours.setdefault(len(ours), a)


def our_cmd(film):
    for a in ours.values():
        # the filter's height tells the film apart (800, 1080, 802)
        vf = a[a.index('-vf') + 1]
        h = {'heart': 'h=800', 'interstellar': 'h=1080', 'forrest': 'h=802'}[film]
        if h in vf:
            a = list(a)
            i = a.index('-fd')
            a[i - 2:i + 4] = ['-i', f'{C}/banc-films/{FILMS[film]}.mkv', '-t', '30']
            a = [x for x in a if x not in ('-progress', 'pipe:1')]
            j = a.index('-stats_period'); del a[j:j + 2]
            return [f'{C}/ff-aac2/bin/ffmpeg' if x.endswith('/ffmpeg') else x for x in a]
    raise SystemExit(f'no command for {film}')


def jf_cmd(film):
    a = shlex.split(open(f'{C}/jf-{film}.cmd').read())
    a[0] = f'{J}/ffmpeg'
    i = a.index('-noautoscale')
    a[i:i] = ['-t', '30']
    return a + ['-hls_segment_filename', f'{OUT}/j%d.ts', '-hls_playlist_type', 'vod', '-hls_list_size', '0', '-y', f'{OUT}/j.m3u8']


def best(cmd, env):
    b = 99.0
    for _ in range(3):
        shutil.rmtree(OUT, ignore_errors=True); os.makedirs(OUT)
        # each run in a child of its own, so that ru_maxrss is this run's peak
        # (the engine's environment for the engine only: Jellyfin's libraries must not reach python)
        code = ('import json,resource,subprocess,sys,time;t=time.time();'
                'r=subprocess.run(sys.argv[2:],env=json.loads(sys.argv[1]),stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL);'
                'w=time.time()-t;u=resource.getrusage(resource.RUSAGE_CHILDREN);'
                'print(r.returncode,w,u.ru_utime+u.ru_stime,u.ru_maxrss)')
        o = subprocess.run(['python3', '-c', code, json.dumps(env)] + cmd, cwd=OUT, capture_output=True, text=True).stdout.split()
        if o[0] != '0':
            return 'ÉCHEC'
        d, cpu, rss = float(o[1]), float(o[2]), int(o[3]) // 1024
        if d < b:
            b, bc, br = d, cpu, rss
    return f'{b:.2f} s, processeur {bc:.2f} s, mémoire {br} Mo'


for film in FILMS:
    print(f'{film:13s} ProtoFlix {best(our_cmd(film), PENV):44s} Jellyfin {best(jf_cmd(film), JENV)}', flush=True)
