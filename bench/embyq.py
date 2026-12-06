"""Emby's picture next to ProtoFlix's and Jellyfin's, on the N100 (~/cmp).

  python3 embyq.py tons            # Emby's picture on the 16 tone scenes of ~/cmp/tons-agent (em.nut), then ev.sh
  python3 embyq.py prep            # each server's picture just before encoding (FFV1), and its encode
  python3 embyq.py score FFMPEG DIR  # VMAF of each encode against its own picture, where libvmaf is (not the N100)

Each server converts with its own FFmpeg and the arguments of its own log (Emby 4.10.2:
emby-data/logs/ffmpeg-transcode-*, after a real playback by banc_portable.py; Jellyfin 12.4 in its
processor mode: jf-data/log/FFmpeg.Transcode-*; ProtoFlix: the server's processor chain, its x264
setting, its bitrate rule). Measure of step A: each encode against the same server's picture just
before encoding, so the tone curve does not count. The N100 has no libvmaf: prep keeps only the
luma of that picture (chroma set to 128; vmaf_v0.6.1 reads luma only), and score runs elsewhere.
"""
import json, os, subprocess, sys

C = os.path.expanduser('~/cmp')
FILMS = f'{C}/banc-films'
W = os.environ.get('EMBYQ_DIR', '/tmp/embyq')
PF = f'{C}/ff-main/bin/ffmpeg'
JFD = f'{C}/jfff/root/usr/lib/jellyfin-ffmpeg'
JF_ENV = {'LD_LIBRARY_PATH': f'{JFD}/lib:{C}/libs/usr/lib/x86_64-linux-gnu'}
EMD = f'{C}/emby/opt/emby-server'  # its ffmpeg finds its loader from this folder (lib/ld-linux...)
KF = 'expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))'

# film: file, hdr, output height, ProtoFlix's cap (min(8 Mb/s, source), as its -maxrate on this machine),
# its peak (MaxCLL, else the mastering display: ffprobe/firstframe.go), Jellyfin's and Emby's caps (their logs)
FILM = {
    'heart': ('heart-4k-sdr', 0, 800, 8000000, 0, 11360000, 11360000),
    'forrest': ('forrest-4k-hdr10', 1, 802, 3497023, 1000, 8391993, 5245534),
    'inter': ('interstellar-4k-hdr10', 1, 1080, 5428870, 1242, 8776457, 8143305),
    'ody10': ('odyssee-4k-hdr10-imax', 1, 1080, 8000000, 97, 11680000, 11680000),
    'odydv': ('odyssee-4k-dv8-imax', 1, 1080, 6385388, 97, 8907560, 9578082),
}
STARTS = (10, 50, 90)
JF_SCALE = ('scale=trunc(min(max(iw\\,ih*a)\\,min(1920\\,1080*a))/2)*2:'
            'trunc(min(max(iw/a\\,ih)\\,min(1920/a\\,1080))/2)*2')


def run(cmd, env=None, cwd=None):
    r = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd, env={**os.environ, **(env or {})})
    if r.returncode:
        raise SystemExit(' '.join(cmd) + '\n' + r.stderr[-1500:])
    return r


def server(name, film):
    """(ffmpeg, env, cwd, picture filter, encoder arguments)"""
    _, hdr, h, pfcap, peak, jfcap, emcap = FILM[film]
    if name == 'pf':
        vf = f'zscale=w=1920:h={h}:f=bicubic' + (f',tonemap_protoflix=peak={peak}:dynamic=1' if hdr else '') + ',format=yuv420p'
        enc = ['-c:v', 'libx264', '-preset', 'veryfast', '-profile:v', 'high', '-level:v', '4.1', '-crf', '15',
               '-maxrate', str(pfcap), '-bufsize', str(2 * pfcap), '-threads', '4', '-force_key_frames', KF,
               '-x264-params', 'log-level=error:subme=3:trellis=1:me=dia']
        return PF, None, None, vf, enc
    if name == 'jf':
        vf = ('setparams=color_primaries=bt2020:color_trc=smpte2084:colorspace=bt2020nc,' + JF_SCALE +
              ',tonemapx=tonemap=bt2390:desat=0:peak=100:t=bt709:m=bt709:p=bt709:format=yuv420p') if hdr else \
             ('setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709,' + JF_SCALE + ',format=yuv420p')
        enc = ['-threads', '0', '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '23', '-maxrate', str(jfcap),
               '-bufsize', str(2 * jfcap), '-x264opts', 'subme=0:me_range=16:rc_lookahead=10:me=hex:open_gop=0',
               '-force_key_frames', 'expr:gte(t,n_forced*3)', '-sc_threshold', '0']
        return f'{JFD}/ffmpeg', JF_ENV, None, vf, enc
    # Emby: no tone mapping ("software tone mapping is disabled", its default), 10 bits cut to 8.
    vf = f'scale=width=1920:height={h}' + (',format=pix_fmts=yuv420p' if hdr else '')
    enc = ['-c:v', 'libx264', '-g', '72', '-maxrate', str(emcap), '-bufsize', str(2 * emcap), '-sc_threshold', '0',
           '-keyint_min', '72', '-r', '23.976024627685547', '-pix_fmt', 'yuv420p', '-preset', 'veryfast',
           '-profile:v', 'main', '-x264opts', 'subme=0:me_range=4:rc_lookahead=10:partitions=none', '-crf', '23']
    return './bin/ffmpeg', None, EMD, vf, enc


def prep():
    os.makedirs(W, exist_ok=True)
    out = open(f'{W}/prep.jsonl', 'a')
    for film in FILM:
        for s in STARTS:
            for name in ('em', 'jf', 'pf'):
                label = f'{name}-{film}-{s}'
                if os.path.exists(f'{W}/{label}.mkv'):
                    continue
                ff, env, cwd, vf, enc = server(name, film)
                ref = f'{W}/{label}-full.mkv'
                run([ff, '-nostdin', '-v', 'error', '-ss', str(s), '-t', '10', '-i', f'{FILMS}/{FILM[film][0]}.mkv',
                     '-map', '0:v:0', '-vf', vf, '-c:v', 'ffv1', '-level', '3', '-slices', '16', '-y', ref], env, cwd)
                run([ff, '-nostdin', '-v', 'error', '-i', ref] + enc + ['-an', '-y', f'{W}/{label}.mkv'], env, cwd)
                # (Jellyfin's FFmpeg: ours carries only what the server uses.)
                run([f'{JFD}/ffmpeg', '-nostdin', '-v', 'error', '-i', ref, '-vf', 'lutyuv=u=128:v=128', '-c:v', 'ffv1',
                     '-level', '3', '-slices', '16', '-y', f'{W}/{label}-y.mkv'], JF_ENV)
                os.remove(ref)
                rec = dict(label=label, kbps=round(os.path.getsize(f'{W}/{label}.mkv') * 8 / 10 / 1000))
                print(json.dumps(rec), flush=True)
                out.write(json.dumps(rec) + '\n')
                out.flush()


def score(ff, d):
    """VMAF of each encode against its own picture (luma). Works where the folder has no colon (libvmaf's log path)."""
    rates = {}
    for l in open(f'{d}/prep.jsonl'):
        r = json.loads(l)
        rates[r['label']] = r['kbps']
    same = 'setparams=range=tv:color_primaries=bt709:color_trc=bt709:colorspace=bt709,setpts=N/TB'
    res = open(f'{d}/vmaf.jsonl', 'a')
    for label in sorted(rates):
        r = subprocess.run([ff, '-nostdin', '-hide_banner', '-i', f'{label}.mkv', '-i', f'{label}-y.mkv', '-lavfi',
                            f'[0:v]{same}[d];[1:v]{same}[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:n_threads=4'
                            ':log_fmt=csv:log_path=vmaf.csv', '-threads', '4', '-f', 'null', '-'],
                           capture_output=True, text=True, cwd=d)
        if r.returncode:
            raise SystemExit(r.stderr[-1500:])
        with open(f'{d}/vmaf.csv') as f:
            c = f.readline().strip().split(',').index('vmaf')
            v = sorted(float(x.split(',')[c]) for x in f if x.strip())
        n = max(1, len(v) // 20)
        rec = dict(label=label, kbps=rates[label], vmaf=round(sum(v) / len(v), 2), low5=round(sum(v[:n]) / n, 2), frames=len(v))
        print(json.dumps(rec), flush=True)
        res.write(json.dumps(rec) + '\n')


def tons():
    """Emby's picture on the tone scenes, as it sends it (its codes, its tags removed like the
    other .nut files), then ev.sh against libplacebo."""
    t = f'{C}/tons-agent'
    film = {'forrest': 'forrest-4k-hdr10', 'interstellar': 'interstellar-4k-hdr10', 'odyssee': 'odyssee-4k-hdr10-imax'}
    for d in sorted(os.listdir(f'{t}/data')):
        o = f'{t}/data/{d}'
        n, at = d.rsplit('-', 1)
        if not os.path.exists(f'{o}/em.nut'):
            e = subprocess.Popen(['./bin/ffmpeg', '-nostdin', '-v', 'error', '-ss', at, '-i', f'{FILMS}/{film[n]}.mkv', '-map', '0:v',
                                  '-t', '8', '-vf', 'scale=width=1920:height=802,format=pix_fmts=yuv420p', '-c:v', 'rawvideo',
                                  '-f', 'nut', '-'], cwd=EMD, stdout=subprocess.PIPE)
            p = subprocess.run([PF, '-nostdin', '-v', 'error', '-i', '-', '-vf',
                                'setparams=range=unknown:color_primaries=unknown:color_trc=unknown:colorspace=unknown',
                                '-c:v', 'rawvideo', '-f', 'nut', '-y', f'{o}/em.nut'], stdin=e.stdout, capture_output=True, text=True)
            e.stdout.close()
            if e.wait() or p.returncode:
                raise SystemExit(f'{d}: {p.stderr[-800:]}')
        r = subprocess.run(['./ev.sh', './ff-base', f'data/{d}', 'emby', 'null'], cwd=t, env={**os.environ, 'SRC': 'em.nut'},
                           capture_output=True, text=True)
        print(r.stdout.strip() or r.stderr[-500:], flush=True)


if __name__ == '__main__':
    a = sys.argv[1:]
    {'prep': prep, 'tons': tons}[a[0]]() if a[0] != 'score' else score(a[1], a[2])
