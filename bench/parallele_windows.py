"""How many of the server's card conversions the tower holds at once, on the long bench's real films: n
conversions together, the films in turn (Interstellar, Forrest, Heart, L'Odyssée), each <dur> s of film from
<start> s, as fast as they go (no -readrate), written as HLS into a temporary folder like the server does.
Prints each one's speed (film time / wall time) and the card's use meanwhile (nvidia-smi dmon).
python parallele_windows.py <n> [dur=60] [start=300] [variant] [extra args for the video, as one string]
variant: base (the server's chain, 2026-12-06), or one of VARIANTS below."""
import json, os, shlex, shutil, subprocess, sys, tempfile, threading, time

FF = os.environ.get('PF_FFMPEG', 'C:/pfbench/bin/ffmpeg.exe')
FILMS = os.environ.get('PF_FILMS', 'C:/pfbench/films-40')
N = int(sys.argv[1])
DUR = float(sys.argv[2]) if len(sys.argv) > 2 else 60
START = float(sys.argv[3]) if len(sys.argv) > 3 else 300
VAR = sys.argv[4] if len(sys.argv) > 4 else 'base'
EXTRA = shlex.split(sys.argv[5]) if len(sys.argv) > 5 else []

# What the server asked for each film on 2026-12-06 (1080p H.264 for Chrome): scale, tones, rate, preset, audio.
FILM = {
    'interstellar': ('interstellar-4k-hdr10-40.mkv', 'scale_cuda=1920:1080:format=p010le:interp_algo=lanczos,tonemap_protoflix_cuda=peak=1242:dynamic=1',
                     5428722, 'p4', ['-c:a', 'aac', '-ac', '6', '-b:a', '640000', '-threads:a', '1']),
    'forrest': ('forrest-4k-hdr10-40.mkv', 'scale_cuda=1920:802:format=p010le:interp_algo=lanczos,tonemap_protoflix_cuda=peak=1000:dynamic=1',
                3496883, 'p4', ['-c:a', 'copy']),
    'heart': ('heart-4k-sdr-40.mkv', 'scale_cuda=1920:800:format=nv12:interp_algo=lanczos', 12000000, 'p3',
              ['-c:a', 'aac', '-ac', '6', '-b:a', '640000', '-threads:a', '1']),
    'odyssee': ('odyssee-4k-hdr10-imax-40.mkv', 'scale_cuda=1920:1080:format=p010le:interp_algo=lanczos,tonemap_protoflix_cuda=peak=97:dynamic=1',
                12000000, 'p3', ['-c:a', 'copy']),
}
ORDER = ['interstellar', 'forrest', 'heart', 'odyssee']


HYB = int(os.environ.get('PF_HYBRID', '0'))  # the last HYB conversions decoded by the processor
HYB_THREADS = os.environ.get('PF_HYBRID_THREADS', '6')


def cmd(film, out, hybrid=False):
    f, vf, rate, preset, audio = FILM[film]
    dec = ['-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda']
    if hybrid:  # the processor decodes, the picture goes up to the card, the card's chain as it is
        fmt = 'p010le' if 'p010le' in vf else 'nv12'
        dec = ['-init_hw_device', 'cuda=cu', '-filter_hw_device', 'cu', '-threads', HYB_THREADS]
        vf = f'format={fmt},hwupload,' + vf
    if VAR == 'resize':  # NVDEC scales: cuvid with -resize, then the same filters at the size it gives
        w, h = vf.split('=')[1].split(':')[:2]
        dec = ['-hwaccel', 'cuda', '-hwaccel_output_format', 'cuda', '-c:v', 'hevc_cuvid', '-resize', f'{w}x{h}']
    enc = ['-c:v', 'h264_nvenc', '-profile:v', 'high', '-forced-idr', '1', '-preset', preset, '-tune', 'hq', '-rc', 'vbr',
           '-b:v', str(rate), '-maxrate', str(rate), '-bufsize', str(2 * rate), '-delay', '0',
           '-force_key_frames', 'expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))']
    return [FF, '-nostdin', '-hide_banner', '-loglevel', 'error', '-frame_queue_size', '1', '-threads', '1', *dec,
            '-ss', str(START), '-t', str(DUR), '-i', f'{FILMS}/{f}', '-map', '0:0', '-vf', vf, *enc, *EXTRA, '-map', '0:1', *audio,
            '-sn', '-dn', '-map_metadata', '-1', '-map_chapters', '-1', '-f', 'hls', '-hls_time', '2', '-hls_init_time', '1',
            '-hls_playlist_type', 'event', '-hls_list_size', '0', '-hls_segment_type', 'fmp4', '-hls_fmp4_init_filename', 'init.mp4',
            '-hls_segment_filename', f'{out}/seg%05d.m4s', '-hls_flags', 'independent_segments+temp_file',
            '-hls_segment_options', 'use_editlist=0', f'{out}/index.m3u8']


samples, done = [], threading.Event()


def dmon():
    p = subprocess.Popen(['nvidia-smi', 'dmon', '-s', 'pucmt', '-d', '1'], stdout=subprocess.PIPE, text=True)
    cols = None
    for l in p.stdout:
        f = l.split()
        if f and f[0] == '#' and f[1] == 'gpu':
            cols = f[1:]
        elif cols and f and f[0] == '0':
            samples.append({c: v for c, v in zip(cols, f)})
        if done.is_set():
            p.kill()
            return


tmp = tempfile.mkdtemp(prefix='pfpar-', dir=os.environ.get('PF_TMP', 'C:/pfbench'))
th = threading.Thread(target=dmon, daemon=True)
th.start()
time.sleep(1.5)
ps, t0 = [], time.time()
for k in range(N):
    out = f'{tmp}/{k}'
    os.makedirs(out)
    ps.append((ORDER[k % 4] + ('/cpu' if k >= N - HYB else ''), subprocess.Popen(cmd(ORDER[k % 4], out, k >= N - HYB), stderr=subprocess.PIPE, text=True)))
res, n_s, ends = [], len(samples), {}


def wait(k, p):
    err = p.communicate()[1]
    ends[k] = (time.time() - t0, err)


ws = [threading.Thread(target=wait, args=(k, p)) for k, (_, p) in enumerate(ps)]
for w in ws:
    w.start()
for w in ws:
    w.join()
for k, (film, _) in enumerate(ps):
    s, err = ends[k]
    res.append({'film': film, 's': round(s, 2), 'speed': round(DUR / s, 2), 'err': err.strip()[:200]})
s_all = samples[n_s:]
done.set()
shutil.rmtree(tmp, ignore_errors=True)


def avg(c):
    v = [float(x[c]) for x in s_all if x.get(c, '-') not in ('-', 'N/A')]
    return round(sum(v) / len(v), 1) if v else None


print(json.dumps({'n': N, 'variante': VAR, 'hybrides': HYB, 'fils_hybride': HYB_THREADS, 'extra': EXTRA, 'la_plus_lente': min(r['speed'] for r in res), 'somme': round(sum(r['speed'] for r in res), 2),
                  'conversions': res, 'sm': avg('sm'), 'enc': avg('enc'), 'dec': avg('dec'), 'mem_bw': avg('mem'), 'pwr': avg('pwr'),
                  'pclk': avg('pclk'), 'fb_max': max((float(x['fb']) for x in s_all), default=None), 'rxpci': avg('rxpci'), 'txpci': avg('txpci')},
                 ensure_ascii=False))
