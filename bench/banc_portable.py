"""ProtoFlix, Jellyfin and Emby on the same clips, the same client (laptop version of banc_ovh.py).

Run as root on the server: python3 banc_portable.py <protoflix|jellyfin|emby> <label> < comptes.json
(BANC_DIR: the clips' folder, /opt/pf/banc-films by default. Without root, the servers as user services:
BANC_USER=1, and BANC_UNIT the service's unit if not the default one.)
The client is a browser that reads H.264 and AAC only, up to 1080p: every 4K clip
is converted and scaled. Prints one JSON line per clip.

Per clip, page cache emptied before each request:
  premier  request to the end of the first media segment
  t30      first 30 s of video fetched back to back, as fast as served
  cpu30    processor seconds of the service's unit (FFmpeg included) during t30
  sauts    a jump to 30, 50 and 70 % of the clip: request to the end of its segment
  ressources  from the request to the end of t30, sampled every 100 ms (Sampler): the service's processor (in cores), its
           memory (FFmpeg included, its cgroup; the programs' own memory and the file cache apart), what it read from the disks (io.stat; without it, read_bytes of
           each of its processes, /proc/<pid>/io), what the
           client received (bytes; Mb/s while it fetched as fast as served, and the stream's own bitrate per second
           of film), and the cards: Nvidia's engine, encoder and decoder use
           and memory (nvidia-smi), AMD's use and memory, VRAM and GTT (sysfs); every temperature the machine
           shows (hwmon, and the Nvidia card's), at the request and at its peak. Memory figures are
           peaks above what was in use before the request (the service's own peak too).
"""
import glob, json, os, re, subprocess, sys, threading, time, urllib.error, urllib.parse, urllib.request

SERVER, LABEL = sys.argv[1], sys.argv[2]
ACC = json.load(sys.stdin)
DIR = os.environ.get('BANC_DIR', '/opt/pf/banc-films')
CLIPS = ['parfaits-1080p-h264', 'heart-4k-sdr', 'interstellar-4k-hdr10', 'forrest-4k-hdr10', 'odyssee-4k-hdr10-imax', 'odyssee-4k-dv8-imax']
SHARES = (0.3, 0.5, 0.7)
USER_UNITS = os.environ.get('BANC_USER') == '1'
UNIT = os.environ.get('BANC_UNIT') or ({'protoflix': 'pf-banc', 'jellyfin': 'jf-banc', 'emby': 'emby-banc'} if USER_UNITS else
                                       {'protoflix': 'protoflix-banc', 'jellyfin': 'jellyfin', 'emby': 'emby-server'})[SERVER]
SYSTEMCTL = ['systemctl', '--user'] if USER_UNITS else ['systemctl']
BASE = {'protoflix': 'http://127.0.0.1:8097', 'jellyfin': 'http://127.0.0.1:8096', 'emby': 'http://127.0.0.1:8098'}[SERVER]
BITRATE = 12_000_000
hdr = {'Content-Type': 'application/json'}


def req(method, url, body=None, headers=None, raw=False, timeout=180):
    url = url if url.startswith('http') else BASE + url
    r = urllib.request.Request(url, method=method, headers={**hdr, **(headers or {})},
                               data=None if body is None else json.dumps(body).encode())
    with urllib.request.urlopen(r, timeout=timeout) as x:
        b = x.read()
    if raw:
        RECEIVED[0] += len(b)
    return b if raw else (json.loads(b) if b else None)


RECEIVED = [0]  # bytes of media the client received (raw requests)


def cold():
    for f in os.listdir(DIR):
        fd = os.open(f'{DIR}/{f}', os.O_RDONLY)
        os.posix_fadvise(fd, 0, 0, os.POSIX_FADV_DONTNEED)
        os.close(fd)


def cpu():
    v = subprocess.run(SYSTEMCTL + ['show', '-p', 'CPUUsageNSec', '--value', UNIT], capture_output=True, text=True).stdout.strip()
    return int(v) / 1e9 if v.isdigit() else 0.0


def _cgroup():
    """The unit's cgroup folder, as systemd says (system or user service)."""
    g = subprocess.run(SYSTEMCTL + ['show', '-p', 'ControlGroup', '--value', UNIT], capture_output=True, text=True).stdout.strip()
    return '/sys/fs/cgroup' + g if g else f'/sys/fs/cgroup/system.slice/{UNIT}.service'


CGROUP = _cgroup()


def _read(path, default=None):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return default


def _io_read():
    """Bytes the service read from block devices, loop devices left out."""
    total = 0
    for line in (_read(f'{CGROUP}/io.stat', '') or '').splitlines():
        dev, *kv = line.split()
        if dev.split(':')[0] == '7':
            continue
        for x in kv:
            if x.startswith('rbytes='):
                total += int(x[7:])
    return total


IO_STAT = os.path.exists(f'{CGROUP}/io.stat')


def _proc_reads():
    """Without io.stat (a user service: no io controller without root), read_bytes of
    /proc/<pid>/io for each process of the cgroup: what it had the disks read."""
    out = {}
    for pid in (_read(f'{CGROUP}/cgroup.procs', '') or '').split():
        for line in (_read(f'/proc/{pid}/io', '') or '').splitlines():
            if line.startswith('read_bytes:'):
                out[pid] = int(line.split()[1])
    return out


def _cpu_usec():
    for line in (_read(f'{CGROUP}/cpu.stat', '') or '').splitlines():
        if line.startswith('usage_usec'):
            return int(line.split()[1])
    return 0


def _mem_stat():
    """The cgroup's anonymous memory (the programs' own) and its file cache, in bytes."""
    anon = cache = 0
    for line in (_read(f'{CGROUP}/memory.stat', '') or '').splitlines():
        k, _, v = line.partition(' ')
        if k == 'anon':
            anon = int(v)
        elif k == 'file':
            cache = int(v)
    return anon, cache


def _temps():
    """Every temperature the machine shows without root, in °C: each hwmon sensor
    (processor, integrated or AMD card, disks), named after its chip and label."""
    out = {}
    for h in glob.glob('/sys/class/hwmon/hwmon*'):
        chip = (_read(f'{h}/name', '') or '').strip()
        for f in glob.glob(f'{h}/temp*_input'):
            v = _read(f, '')
            if not v or not v.strip().lstrip('-').isdigit():
                continue
            c = int(v) / 1000
            if c <= -200 or c >= 200:  # absent (-273) or unread
                continue
            label = (_read(f[:-len('_input')] + '_label', '') or '').strip() or os.path.basename(f)[:-len('_input')]
            out[f'{chip} {label}'] = c
    return out


def _amd_cards():
    return [d for d in glob.glob('/sys/class/drm/card[0-9]*/device')
            if (_read(f'{d}/vendor', '') or '').strip() == '0x1002' and os.path.exists(f'{d}/gpu_busy_percent')]


class Sampler:
    """The resources a service uses while a window runs (the module's doc)."""

    def __init__(self):
        self.stop_ = threading.Event()
        self.mem, self.amd, self.nv, self.split, self.temps = [], [], [], [], []
        self.amd_cards = _amd_cards()
        self.nvsmi = None

    def start(self):
        self.t0, self.cpu0, self.io0, self.rx0 = time.time(), _cpu_usec(), _io_read(), RECEIVED[0]
        self.mem0 = int(_read(f'{CGROUP}/memory.current', '0') or 0)
        self.split0 = _mem_stat()
        self.procs0 = {} if IO_STAT else _proc_reads()
        self.procs = dict(self.procs0)
        self.amd0 = [self._amd_now(d) for d in self.amd_cards]
        self.temps0 = _temps()
        if subprocess.run(['sh', '-c', 'command -v nvidia-smi'], capture_output=True).returncode == 0:
            out = subprocess.run(['nvidia-smi', '--query-gpu=memory.used', '--format=csv,noheader,nounits'],
                                 capture_output=True, text=True).stdout
            self.nv0 = int(out.split()[0]) if out.strip() else 0
            self.nvsmi = subprocess.Popen(['nvidia-smi', '--query-gpu=utilization.gpu,utilization.encoder,utilization.decoder,memory.used,temperature.gpu',
                                           '--format=csv,noheader,nounits', '-lms', '100'], stdout=subprocess.PIPE, text=True)
            threading.Thread(target=self._nv_read, daemon=True).start()
        self.th = threading.Thread(target=self._loop, daemon=True)
        self.th.start()
        return self

    def _nv_read(self):
        for line in self.nvsmi.stdout:
            try:
                self.nv.append([int(x) for x in line.replace(' ', '').split(',')])
            except ValueError:
                pass

    @staticmethod
    def _amd_now(d):
        return (int(_read(f'{d}/gpu_busy_percent', '0') or 0), int(_read(f'{d}/mem_info_vram_used', '0') or 0),
                int(_read(f'{d}/mem_info_gtt_used', '0') or 0))

    def _loop(self):
        while not self.stop_.is_set():
            self.mem.append(int(_read(f'{CGROUP}/memory.current', '0') or 0))
            self.split.append(_mem_stat())
            if not IO_STAT:
                # a process that ends between two samples loses at most its last 100 ms
                for pid, v in _proc_reads().items():
                    self.procs[pid] = max(v, self.procs.get(pid, 0))
            for i, d in enumerate(self.amd_cards):
                self.amd.append((i, self._amd_now(d)))
            self.temps.append(_temps())
            self.stop_.wait(0.1)

    def stop(self, media_s=0):
        """media_s: the seconds of the title the window fetched, for the stream's own bitrate."""
        el = time.time() - self.t0
        self.stop_.set()
        self.th.join()
        cpu_s = (_cpu_usec() - self.cpu0) / 1e6
        if IO_STAT:
            read = _io_read() - self.io0
        else:
            for pid, v in _proc_reads().items():
                self.procs[pid] = max(v, self.procs.get(pid, 0))
            read = sum(v - self.procs0.get(pid, 0) for pid, v in self.procs.items())
        rx = RECEIVED[0] - self.rx0
        mb = 1024 * 1024
        top = max(self.mem, default=self.mem0)
        r = {'duree_s': round(el, 2), 'processeur_s': round(cpu_s, 1), 'processeur_coeurs': round(cpu_s / el, 2) if el else None,
             'memoire_pic_mo': round((top - self.mem0) / mb), 'memoire_service_pic_mo': round(top / mb),
             'memoire_moy_mo': round((sum(self.mem) / len(self.mem) - self.mem0) / mb) if self.mem else None,
             'memoire_programmes_pic_mo': round((max((a for a, _ in self.split), default=self.split0[0]) - self.split0[0]) / mb),
             'cache_fichiers_pic_mo': round((max((c for _, c in self.split), default=self.split0[1]) - self.split0[1]) / mb),
             'disque_lu_mo': round(read / mb, 1), 'disque_mo_s': round(read / mb / el, 1) if el else None,
             'recu_mo': round(rx / mb, 1), 'reseau_mbps': round(rx * 8 / 1e6 / el, 1) if el else None,
             'flux_mbps': round(rx * 8 / 1e6 / media_s, 1) if media_s else None}
        if self.nvsmi:
            self.nvsmi.terminate()
            self.nvsmi.wait()
            if self.nv:
                n = len(self.nv)
                r['nvidia'] = {'calcul_pct': round(sum(x[0] for x in self.nv) / n), 'encodeur_pct': round(sum(x[1] for x in self.nv) / n),
                               'decodeur_pct': round(sum(x[2] for x in self.nv) / n), 'memoire_pic_mo': max(x[3] for x in self.nv) - self.nv0}
                if len(self.nv[0]) > 4:
                    r['nvidia']['temperature_debut_c'] = self.nv[0][4]
                    r['nvidia']['temperature_pic_c'] = max(x[4] for x in self.nv)
        for i, d in enumerate(self.amd_cards):
            v = [x for j, x in self.amd if j == i]
            if v:
                b0 = self.amd0[i]
                r[f'amd{i}'] = {'occupation_pct': round(sum(x[0] for x in v) / len(v)), 'vram_pic_mo': round((max(x[1] for x in v) - b0[1]) / mb),
                                'gtt_pic_mo': round((max(x[2] for x in v) - b0[2]) / mb)}
        # each sensor: [at the request, peak during the window], °C
        r['temperatures_c'] = {k: [v, max((t.get(k, v) for t in self.temps), default=v)] for k, v in sorted(self.temps0.items())}
        return r


def idle(limit=0.1, quiet=10, most=600):
    """Waits until the unit uses under `limit` of a core for `quiet` seconds."""
    t0 = time.time()
    while time.time() - t0 < most:
        a = cpu()
        time.sleep(quiet)
        if (cpu() - a) / quiet < limit:
            return round(time.time() - t0)
    return -1


def playlist(url):
    """Media playlist: follows a master to its first variant. Returns (url, text)."""
    for _ in range(3000):
        try:
            text = req('GET', url, raw=True).decode()
            break
        except urllib.error.HTTPError as e:
            if e.code not in (404, 425, 503):
                raise
            time.sleep(0.02)
    if '#EXT-X-STREAM-INF' in text:
        var = [l for l in text.splitlines() if l and not l.startswith('#')][0]
        return playlist(urllib.parse.urljoin(url, var))
    return url, text


def segments(url, text):
    out, d = [], 0.0
    for l in text.splitlines():
        if l.startswith('#EXTINF:'):
            d = float(l[8:].split(',')[0])
        elif l and not l.startswith('#'):
            out.append((urllib.parse.urljoin(url, l), d))
    m = re.search(r'#EXT-X-MAP:URI="([^"]+)"', text)
    return (urllib.parse.urljoin(url, m.group(1)) if m else None), out


def fetch(url, start=0, seconds=0.0, limit=60):
    """Fetches the segments of a playlist from index `start`, in order, until
    `seconds` of video (0: one segment). A growing playlist is read again."""
    t0, got, i, init_done = time.time(), 0.0, start, False
    while time.time() - t0 < limit:
        u, text = playlist(url)
        init, segs = segments(u, text)
        if init and not init_done:
            req('GET', init, raw=True)
            init_done = True
        while i < len(segs):
            req('GET', segs[i][0], raw=True)
            got += segs[i][1]
            i += 1
            if got >= seconds:
                return round(time.time() - t0, 2), i
        if '#EXT-X-ENDLIST' in text:
            break
        time.sleep(0.05)
    return None, i


# ---------- ProtoFlix ----------

def pf_login():
    hdr.update({'Authorization': 'Bearer ' + ACC['protoflix']['token'], 'Origin': BASE})


def pf_items():
    libs = req('GET', '/api/v1/libraries')
    lib = next((l for l in libs if l['name'] == 'Banc'), None)
    if not lib:
        lib = req('POST', '/api/v1/libraries', {'name': 'Banc', 'kind': 'movies', 'paths': [DIR]})
    def versions(d):
        return [v for e in d.get('editions', []) for v in e.get('versions', [])]

    for _ in range(300):
        items = req('GET', f"/api/v1/items?library_id={lib['id']}&limit=50")['items']
        details = [req('GET', f"/api/v1/items/{i['id']}") for i in items]
        # one clip a file: two clips of the same film are two versions of one title
        if sum(max(1, len(versions(d))) for d in details) >= len(CLIPS) and all(i.get('duration_ms') for i in items):
            break
        time.sleep(2)
    files = {}
    for i, d in zip(items, details):
        path = json.dumps(d)
        # Unidentified files show a cleaned name since 2026-11-29 ("Forrest"): the clips whose name starts so.
        title = (i.get('title') or '').lower()
        named = [c for c in CLIPS if c in path] or [c for c in CLIPS if title and c.split('-')[0] == title]
        vs = versions(d)
        if len(named) <= 1 or len(vs) <= 1:
            if named:
                files[named[0]] = (i['id'], None)
            continue
        # several clips of one title: each version by its badges (Dolby Vision or not)
        for v in vs:
            dv = 'dolby_vision' in [b.get('code') if isinstance(b, dict) else b for b in v.get('badges', [])]
            c = next((c for c in named if ('-dv' in c) == dv), None)
            if c:
                files[c] = (i['id'], v['id'])
    return files


def pf_run(item):
    item, version = item
    cold()
    smp = Sampler().start()
    t0 = time.time()
    body = {'item_id': item, 'capabilities': {'profile': 'web-chromium@1',
            'video': [{'codec': 'h264', 'max_width': 1920, 'max_height': 1080, 'bit_depths': [8]}]}, 'quality': '1080p'}
    if version:
        body['version_id'] = version
    s = req('POST', '/api/v1/playback/sessions', body)
    sid, url = s['id'], s['delivery']['url']
    res = {'mode': s['mode'], 'raisons': [r['code'] for r in s.get('reasons', [])]}
    if s['mode'] == 'direct_play':
        req('GET', url, raw=True, headers={'Range': 'bytes=0-2097151'})
        res['premier'] = round(time.time() - t0, 2)
    else:
        fetch(url)
        res['premier'] = round(time.time() - t0, 2)
        c0, t1 = cpu(), time.time()
        res['t30'], _ = fetch(url, 0, 30)
        res['ressources'] = smp.stop(30)
        res['cpu30'] = round(cpu() - c0, 1)
        dur = s.get('duration_ms') or 300000
        sauts = []
        for share in SHARES:
            cold()
            t = time.time()
            v = req('PATCH', f'/api/v1/playback/sessions/{sid}', {'position_ms': int(dur * share)})
            fetch(v['delivery']['url'])
            sauts.append(round(time.time() - t, 2))
        res['sauts'] = sauts
    req('DELETE', f'/api/v1/playback/sessions/{sid}')
    return res


# ---------- Jellyfin and Emby ----------

AUTH = 'MediaBrowser Client="banc", Device="banc", DeviceId="banc-portable-{}", Version="1.0"'


def mb_login():
    a = ACC[SERVER]
    dev = AUTH.format(SERVER)
    hdr.update({'X-Emby-Authorization': dev, 'Authorization': dev})
    s = req('POST', '/Users/AuthenticateByName', {'Username': a['user'], 'Pw': a['password']})
    tok = s['AccessToken']
    hdr.update({'X-Emby-Token': tok, 'X-Emby-Authorization': dev + f', Token="{tok}"', 'Authorization': dev + f', Token="{tok}"'})
    return s['User']['Id']


def mb_items(uid):
    folders = req('GET', '/Library/VirtualFolders')
    if not any(f['Name'] == 'Banc' for f in folders):
        q = urllib.parse.urlencode({'name': 'Banc', 'collectionType': 'movies', 'refreshLibrary': 'true', 'paths': DIR})
        opts = {'PathInfos': [{'Path': DIR}], 'EnableInternetProviders': False, 'EnableTrickplayImageExtraction': False,
                'ExtractTrickplayImagesDuringLibraryScan': False, 'EnableChapterImageExtraction': False,
                'ExtractChapterImagesDuringLibraryScan': False, 'EnableRealtimeMonitor': False,
                'MetadataSavers': [], 'TypeOptions': []}
        req('POST', '/Library/VirtualFolders?' + q, {'LibraryOptions': opts}, raw=True)
    else:
        # the library is there, without its live monitor: a clip added since needs a scan
        items = req('GET', f'/Users/{uid}/Items?Recursive=true&IncludeItemTypes=Movie&Fields=Path')['Items']
        if len([i for i in items if (i.get('Path') or '').startswith(DIR)]) < len(CLIPS):
            req('POST', '/Library/Refresh', raw=True)
    for _ in range(300):
        items = req('GET', f'/Users/{uid}/Items?Recursive=true&IncludeItemTypes=Movie&Fields=Path,MediaSources')['Items']
        if len([i for i in items if (i.get('Path') or '').startswith(DIR)]) >= len(CLIPS):
            break
        time.sleep(2)
    return {next(c for c in CLIPS if c in i['Path']): i['Id'] for i in items if any(c in (i.get('Path') or '') for c in CLIPS)}


PROFILE = {
    'Name': 'banc', 'MaxStreamingBitrate': BITRATE, 'MaxStaticBitrate': BITRATE, 'MusicStreamingTranscodingBitrate': 192000,
    'DirectPlayProfiles': [{'Container': 'mp4,m4v', 'Type': 'Video', 'VideoCodec': 'h264', 'AudioCodec': 'aac'}],
    'TranscodingProfiles': [{'Container': 'ts', 'Type': 'Video', 'AudioCodec': 'aac', 'VideoCodec': 'h264', 'Context': 'Streaming',
                             'Protocol': 'hls', 'MaxAudioChannels': '6', 'MinSegments': '1', 'BreakOnNonKeyFrames': True}],
    'ContainerProfiles': [], 'SubtitleProfiles': [{'Format': 'vtt', 'Method': 'External'}, {'Format': 'srt', 'Method': 'External'}],
    'CodecProfiles': [{'Type': 'Video', 'Codec': 'h264', 'Conditions': [
        {'Condition': 'LessThanEqual', 'Property': 'Width', 'Value': '1920', 'IsRequired': True},
        {'Condition': 'LessThanEqual', 'Property': 'Height', 'Value': '1080', 'IsRequired': True},
        {'Condition': 'LessThanEqual', 'Property': 'VideoBitDepth', 'Value': '8', 'IsRequired': True}]}],
}


def mb_stop(sid):
    try:
        req('POST', '/Sessions/Playing/Stopped', {'PlaySessionId': sid}, raw=True)
        req('DELETE', f'/Videos/ActiveEncodings?deviceId=banc-portable-{SERVER}&playSessionId={sid}', raw=True)
    except urllib.error.HTTPError:
        pass


def mb_run(uid, item):
    cold()
    smp = Sampler().start()
    t0 = time.time()
    body = {'UserId': uid, 'DeviceProfile': PROFILE, 'StartTimeTicks': 0, 'IsPlayback': True, 'AutoOpenLiveStream': True,
            'EnableDirectPlay': True, 'EnableDirectStream': True, 'EnableTranscoding': True, 'AllowVideoStreamCopy': True,
            'AllowAudioStreamCopy': True, 'MaxStreamingBitrate': BITRATE, 'SubtitleStreamIndex': -1}
    pi = req('POST', f'/Items/{item}/PlaybackInfo?UserId={uid}', body)
    ms, sid = pi['MediaSources'][0], pi.get('PlaySessionId')
    if not ms.get('TranscodingUrl'):
        return {'mode': 'direct_play', 'premier': round(time.time() - t0, 2)}
    url = BASE + ms['TranscodingUrl']
    if 'SubtitleStreamIndex=' not in url:
        url += '&SubtitleStreamIndex=-1'
    res = {'mode': 'transcode', 'raisons': ms.get('TranscodeReasons') or []}
    fetch(url)
    res['premier'] = round(time.time() - t0, 2)
    c0 = cpu()
    res['t30'], _ = fetch(url, 0, 30)
    res['ressources'] = smp.stop(30)
    res['cpu30'] = round(cpu() - c0, 1)
    u, text = playlist(url)
    _, segs = segments(u, text)
    sauts = []
    for share in SHARES:
        cold()
        t = time.time()
        req('GET', segs[int(len(segs) * share)][0], raw=True)
        sauts.append(round(time.time() - t, 2))
    res['sauts'] = sauts
    mb_stop(sid)
    return res


QUALITE = len(sys.argv) > 3 and sys.argv[3] == 'qualite'


def save30(url, out):
    """Saves the first 30 s of a playlist: init then segments, one file."""
    got, i, done = 0.0, 0, False
    with open(out, 'wb') as f:
        t0 = time.time()
        while time.time() - t0 < 300 and not done:
            u, text = playlist(url)
            init, segs = segments(u, text)
            if init and i == 0 and f.tell() == 0:
                f.write(req('GET', init, raw=True))
            while i < len(segs):
                f.write(req('GET', segs[i][0], raw=True))
                got += segs[i][1]
                i += 1
                if got >= 30:
                    done = True
                    break
            time.sleep(0.05)


def quality(url, clip):
    out = f'/root/banc/q-{SERVER}-{LABEL}.bin'
    save30(url, out)
    src = f'{DIR}/{clip}.mkv'
    probe = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-select_streams', 'v', '-show_entries', 'stream=width,height,codec_name', '-of', 'json', out],
                                      capture_output=True, text=True).stdout)['streams'][0]
    w, h = probe['width'], probe['height']
    lav = f'[1:v]scale={w}:{h}:flags=bicubic,format=yuv420p[r];[0:v]format=yuv420p[o];[o][r]ssim;'
    r = subprocess.run(['ffmpeg', '-nostdin', '-i', out, '-t', '30', '-i', src, '-lavfi', f'[1:v]scale={w}:{h}:flags=lanczos,format=yuv420p[r];[0:v]format=yuv420p[o];[o][r]ssim', '-f', 'null', '-'],
                       capture_output=True, text=True).stderr
    m = re.findall(r'All:([0-9.]+)', r)
    size = os.path.getsize(out)
    return {'ssim': float(m[-1]) if m else None, 'taille': f'{w}x{h}', 'debit_kbps': round(size * 8 / 30 / 1000), 'codec': probe['codec_name']}


if SERVER == 'protoflix':
    pf_login()
    items, run = pf_items(), pf_run
else:
    uid = mb_login()
    items = mb_items(uid)
    run = lambda i: mb_run(uid, i)
print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'elements': sorted(items), 'attente_repos_s': idle()}), flush=True)
if QUALITE:
    c = 'heart-4k-sdr-eac3'
    if SERVER == 'protoflix':
        cold()
        sess = req('POST', '/api/v1/playback/sessions', {'item_id': items[c][0], 'capabilities': {'profile': 'web-chromium@1',
                   'video': [{'codec': 'h264', 'max_width': 1920, 'max_height': 1080, 'bit_depths': [8]}]}, 'quality': '1080p'})
        print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'extrait': c, **quality(sess['delivery']['url'], c)}), flush=True)
        req('DELETE', f"/api/v1/playback/sessions/{sess['id']}")
    else:
        body = {'UserId': uid, 'DeviceProfile': PROFILE, 'StartTimeTicks': 0, 'IsPlayback': True, 'AutoOpenLiveStream': True,
                'EnableDirectPlay': True, 'EnableDirectStream': True, 'EnableTranscoding': True, 'AllowVideoStreamCopy': True,
                'AllowAudioStreamCopy': True, 'MaxStreamingBitrate': BITRATE, 'SubtitleStreamIndex': -1}
        pi = req('POST', f'/Items/{items[c]}/PlaybackInfo?UserId={uid}', body)
        url = BASE + pi['MediaSources'][0]['TranscodingUrl'] + '&SubtitleStreamIndex=-1'
        print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'extrait': c, **quality(url, c)}), flush=True)
        mb_stop(pi.get('PlaySessionId'))
    sys.exit(0)
for c in CLIPS:
    if c not in items:
        print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'extrait': c, 'erreur': 'absent'}), flush=True)
        continue
    try:
        r = run(items[c])
    except Exception as e:
        r = {'erreur': f'{type(e).__name__}: {e}'[:300]}
    print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'extrait': c, **r}, ensure_ascii=False), flush=True)
    idle(quiet=5, most=120)
