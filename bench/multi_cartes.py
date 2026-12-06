"""N ProtoFlix playbacks at once for the several-cards mode (ADR 0061): 4K clips in turn, each fetching 30 s
of video as fast as served. Says for each the chain it got (admin sessions), its first segment and its 30 s;
samples the RTX's memory meanwhile.
python3 multi_cartes.py <n> [clips,comma,separated]   (base 127.0.0.1:8099, accounts /opt/pf/multi-cartes/comptes.json)"""
import json, subprocess, sys, threading, time, urllib.request, urllib.parse

N = int(sys.argv[1])
import os
TV = os.environ.get('TV') == '1'
WANT = (sys.argv[2] if len(sys.argv) > 2 else 'forrest,interstellar,heart').split(',')
BASE = 'http://127.0.0.1:8099'
ADMIN = json.load(open('/opt/pf/compte.json'))['protoflix']['token'] if 'protoflix' in json.load(open('/opt/pf/compte.json')) else json.load(open('/opt/pf/compte.json'))['token']
TOKENS = [a['token'] for a in json.load(open('/opt/pf/multi-cartes/comptes.json'))]


def req(m, url, body=None, raw=False, tok=ADMIN):
    url = url if url.startswith('http') else BASE + url
    h = {'Content-Type': 'application/json', 'Authorization': 'Bearer ' + tok, 'Origin': BASE}
    r = urllib.request.Request(url, method=m, headers=h, data=None if body is None else json.dumps(body).encode())
    with urllib.request.urlopen(r, timeout=180) as x:
        b = x.read()
    return b if raw else (json.loads(b) if b else None)


libs = req('GET', '/api/v1/libraries')
lib = next(l for l in libs if l['name'] == 'Banc')
items = req('GET', f"/api/v1/items?library_id={lib['id']}&limit=50")['items']
clips = {(i.get('title') or '').lower(): i['id'] for i in items}
order = [clips[w] for w in WANT]

mem, stop = [], False


def sample():
    while not stop:
        out = subprocess.run(['nvidia-smi', '--query-gpu=memory.used', '--format=csv,noheader,nounits'], capture_output=True, text=True).stdout
        try:
            mem.append(int(out.split()[0]))
        except (ValueError, IndexError):
            pass
        time.sleep(0.2)


chains = {}


def play(k, res):
    tok = TOKENS[k // 2]
    s, last = {}, ''
    try:
        t0 = time.time()
        caps = {'profile': 'web-chromium@1', 'video': [{'codec': 'h264', 'max_width': 1920, 'max_height': 1080, 'bit_depths': [8]}]}
        q = '1080p'
        if TV and k % 3 == 2:  # an HDR TV over a 20 Mb/s link: HEVC, the HDR kept
            caps = {'profile': 'androidtv@1', 'max_bitrate_bps': 4000000, 'video': [{'codec': 'h264', 'max_width': 3840, 'max_height': 2160, 'bit_depths': [8]},
                    {'codec': 'hevc', 'max_width': 3840, 'max_height': 2160, 'bit_depths': [8, 10], 'hdr': ['hdr10']}]}
            q = 'auto'
        s = req('POST', '/api/v1/playback/sessions', {'item_id': order[k % len(order)], 'capabilities': caps, 'quality': q}, tok=tok)
        url, got, seen, first = s['delivery']['url'], 0.0, 0, None
        while got < 30 and time.time() - t0 < 150:
            last = url
            pl = req('GET', url, raw=True, tok=tok).decode()
            if '#EXT-X-STREAM-INF' in pl:
                url = urllib.parse.urljoin(url, [l for l in pl.splitlines() if l and not l.startswith('#')][0])
                continue
            segs, d = [], 0.0
            for l in pl.splitlines():
                if l.startswith('#EXTINF:'):
                    d = float(l[8:].split(',')[0])
                elif l and not l.startswith('#'):
                    segs.append((urllib.parse.urljoin(url, l), d))
            for u, d in segs[seen:]:
                last = u
                req('GET', u, raw=True, tok=tok)
                if first is None:
                    first = time.time() - t0
                got += d
                seen += 1
            if k not in chains:
                for a in req('GET', '/api/v1/admin/sessions'):
                    if a.get('id') == s['id']:
                        c = a.get('chain') or {}
                        chains[k] = (c.get('label') or c.get('chain') or 'une chaîne') + (' hybride' if c.get('hybrid') else '') + ' · ' + (c.get('reason') or '')
            time.sleep(0.05)
        res[k] = {'film': WANT[k % len(WANT)] + ('/TV' if TV and k % 3 == 2 else ''), 'session': s['id'], 'tok': tok, 'premier_segment': round(first or -1, 2),
                  'secondes': round(got, 1), 'durée_30s': round(time.time() - t0, 2)}
    except Exception as e:  # noqa: BLE001
        res[k] = {'film': WANT[k % len(WANT)], 'erreur': str(e)[:40] + ' ' + last.rsplit('/', 1)[-1] + ' ' + str(s.get('id', ''))[:20]}


base = int(subprocess.run(['nvidia-smi', '--query-gpu=memory.used', '--format=csv,noheader,nounits'], capture_output=True, text=True).stdout.split()[0])
th = threading.Thread(target=sample)
th.start()
res = [None] * N
ts = [threading.Thread(target=play, args=(k, res)) for k in range(N)]
for t in ts:
    t.start()
    time.sleep(0.5)
for t in ts:
    t.join()
stop = True
th.join()
for k, r in enumerate(res):
    r['chaîne'] = chains.get(k, '?')
print(json.dumps({'n': N, 'carte_au_repos_mo': base, 'pic_mo': max(mem) if mem else None,
                  'lectures': [{x: v for x, v in r.items() if x not in ('tok', 'session')} for r in res]}, ensure_ascii=False, indent=1))
for r in res:
    if r and 'session' in r:
        try:
            req('DELETE', f"/api/v1/playback/sessions/{r['session']}", tok=r['tok'])
        except Exception:  # noqa: BLE001
            pass
