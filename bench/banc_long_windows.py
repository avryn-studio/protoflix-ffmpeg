"""Long playbacks on the laptop's test server, as real players: each viewer starts a 1080p H.264 playback,
plays at 1x from its first segment, keeps 30 s fetched ahead, reports its position every 5 s, waits when
the next second is not there (a stall), and follows a script: plain, pause, seek ahead, seek back or stop.
Viewer 0 keeps every init and segment it fetches, for the joins' check (verif_raccords.py).
The laptop's banc_long.py (2026-12-06), for the Windows tower: the same players and scripts, paths from the
environment.
python banc_long_windows.py <n> <play_s> <stagger_s> <mix|plain|raccord> <out.json>
(PF_BASE, default http://127.0.0.1:8099; PF_SRV, default C:/pfbench/srv: compte.json, comptes.json;
PF_KEEP, default C:/pfbench/raccords; library "Long40")"""
import datetime, http.client, io, json, os, shutil, sys, threading, time, urllib.error, urllib.parse, urllib.request

N, PLAY, STAGGER, MIX, OUT = int(sys.argv[1]), float(sys.argv[2]), float(sys.argv[3]), sys.argv[4], sys.argv[5]
FILMS = ['interstellar', 'forrest', 'heart', 'odyssee']
BASE = os.environ.get('PF_BASE', 'http://127.0.0.1:8099')
SRV = os.environ.get('PF_SRV', 'C:/pfbench/srv')
ADMIN = json.load(open(f'{SRV}/compte.json'))['token']
TOKENS = [a['token'] for a in json.load(open(f'{SRV}/comptes.json'))]
BUFFER = 30.0
KEEP = os.environ.get('PF_KEEP', 'C:/pfbench/raccords')

# What each viewer does, by its number (mix): (play time, action, value).
SCRIPTS = {
    1: [(300, 'pause', 240)],           # 4 min in pause after 5 min
    2: [(240, 'seek', 900)],            # 15 min ahead, past what is converted
    3: [(480, 'seek', -360)],           # 6 min back, into what was played
    5: [(300, 'stop', 0)],              # leaves after 5 min
    6: [(600, 'pause', 420)],           # 7 min in pause after 10 min
    9: [(200, 'seek', 300), (700, 'seek', -200)],
}


LOCAL = threading.local()


def req(m, url, body=None, raw=False, tok=ADMIN):
    """One request on the thread's own kept-alive connection. urllib opens a new one each time: on Windows,
    12 players used up the ephemeral ports (WinError 10013) within minutes, connections in TIME_WAIT."""
    u = urllib.parse.urlsplit(url if url.startswith('http') else BASE + url)
    h = {'Content-Type': 'application/json', 'Authorization': 'Bearer ' + tok, 'Origin': BASE}
    data = None if body is None else json.dumps(body).encode()
    path = u.path + ('?' + u.query if u.query else '')
    for attempt in range(2):
        c = getattr(LOCAL, 'c', None)
        if c is None:
            c = LOCAL.c = http.client.HTTPConnection(u.netloc, timeout=180)
        try:
            c.request(m, path, body=data, headers=h)
            x = c.getresponse()
            b = x.read()
            break
        except (http.client.HTTPException, ConnectionError, OSError):
            c.close()
            LOCAL.c = None
            if attempt:
                raise
    if x.status >= 400:
        raise urllib.error.HTTPError(u.geturl(), x.status, x.reason, x.headers, io.BytesIO(b))
    return b if raw else (json.loads(b) if b else None)


lib = next(l for l in req('GET', '/api/v1/libraries') if l['name'] == 'Long40')
items = req('GET', f"/api/v1/items?library_id={lib['id']}&limit=50")['items']
by = {w: i['id'] for i in items for w in FILMS if w in (i.get('title') or '').lower()}


def play(k, res):
    tok = TOKENS[k // 2]
    r = {'n': k + 1, 'film': FILMS[k % 4], 'attente_s': 0.0, 'attentes': 0, 'parties_max': 0, 'sauts': []}
    res[k] = r
    script = list(SCRIPTS.get(k, [])) if MIX == 'mix' else ([(60, 'pause', 200)] if MIX == 'raccord' and k == 0 else [])
    keep = k == 0
    if keep:
        shutil.rmtree(KEEP, ignore_errors=True)
        os.makedirs(KEEP)
    try:
        t0 = time.time()
        caps = {'profile': 'web-chromium@1', 'video': [{'codec': 'h264', 'max_width': 1920, 'max_height': 1080, 'bit_depths': [8]}]}
        s = req('POST', '/api/v1/playback/sessions', {'item_id': by[FILMS[k % 4]], 'capabilities': caps, 'quality': '1080p'}, tok=tok)
        r['session'], r['tok'] = s['id'], tok
        url = s['delivery']['url']
        base_pos, fetched, ends, pos, playing, seq, last_report, stalled = 0.0, 0, [], 0.0, False, 0, 0.0, False
        played, paused_until, seek_at, got_inits = 0.0, 0.0, None, set()
        last = time.time()
        while True:
            now = time.time()
            dt = now - last
            last = now
            if playing and now >= paused_until:
                avail = ends[-1] if ends else 0.0
                if pos + dt <= avail:
                    pos += dt
                    played += dt
                    stalled = False
                else:
                    if not stalled and played > 2:
                        r['attentes'] += 1
                    if played > 2:
                        r['attente_s'] += dt - max(avail - pos, 0)
                    stalled = True
                    played += max(avail - pos, 0)
                    pos = avail
            if playing and played >= PLAY:
                break
            if script and playing and now >= paused_until and played >= script[0][0]:
                _, act, val = script.pop(0)
                if act == 'pause':
                    paused_until = now + val
                    req('PUT', f"/api/v1/playback/sessions/{s['id']}/progress", {'position_ms': int((base_pos + pos) * 1000), 'state': 'paused',
                        'seq': seq + 1, 'client_event_at': datetime.datetime.now(datetime.timezone.utc).isoformat()}, tok=tok)
                    seq += 1
                elif act == 'stop':
                    r['arrêt_à_s'] = round(played)
                    break
                elif act == 'seek':
                    target = max(base_pos + pos + val, 0)
                    seek_at = time.time()
                    v = req('PATCH', f"/api/v1/playback/sessions/{s['id']}", {'position_ms': int(target * 1000)}, tok=tok)
                    url = v['delivery']['url']
                    base_pos, fetched, ends, pos, stalled, playing = target, 0, [], 0.0, False, False
                    r['sauts'].append({'vers_s': round(target), 'réponse_s': round(time.time() - seek_at, 2)})
            if now < paused_until and now - last_report >= 5:
                last_report = now
                seq += 1
                req('PUT', f"/api/v1/playback/sessions/{s['id']}/progress", {'position_ms': int((base_pos + pos) * 1000), 'state': 'paused',
                    'seq': seq, 'client_event_at': datetime.datetime.now(datetime.timezone.utc).isoformat()}, tok=tok)
            pl = req('GET', url, raw=True, tok=tok).decode()
            if '#EXT-X-STREAM-INF' in pl:
                url = urllib.parse.urljoin(url, [l for l in pl.splitlines() if l and not l.startswith('#')][0])
                continue
            r['parties_max'] = max(r['parties_max'], pl.count('#EXT-X-DISCONTINUITY') + 1)
            segs, d, t, init = [], 0.0, 0.0, None
            for l in pl.splitlines():
                if l.startswith('#EXT-X-MAP:URI='):
                    init = l.split('"')[1]
                elif l.startswith('#EXTINF:'):
                    d = float(l[8:].split(',')[0])
                elif l and not l.startswith('#'):
                    t += d
                    segs.append((l, t, init))
            while fetched < len(segs) and (not ends or ends[-1] < pos + BUFFER):
                name, end, init = segs[fetched]
                b = req('GET', urllib.parse.urljoin(url, name), raw=True, tok=tok)
                if keep:
                    if init and init not in got_inits:
                        open(os.path.join(KEEP, init), 'wb').write(req('GET', urllib.parse.urljoin(url, init), raw=True, tok=tok))
                        got_inits.add(init)
                    open(os.path.join(KEEP, name), 'wb').write(b)
                    with open(os.path.join(KEEP, 'ordre.txt'), 'a') as o:
                        o.write(f'{init} {name} {end:.3f}\n')
                ends.append(end)
                fetched += 1
                if seek_at is not None:
                    r['sauts'][-1]['premier_segment_s'] = round(time.time() - seek_at, 2)
                    seek_at = None
                if not playing:
                    playing, last = True, time.time()
                    r.setdefault('premier_segment', round(last - t0, 2))
            if playing and now >= paused_until and now - last_report >= 5:
                seq += 1
                last_report = now
                req('PUT', f"/api/v1/playback/sessions/{s['id']}/progress", {'position_ms': int((base_pos + pos) * 1000), 'state': 'buffering' if stalled else 'playing',
                    'seq': seq, 'client_event_at': datetime.datetime.now(datetime.timezone.utc).isoformat()}, tok=tok)
            time.sleep(1)
        r['lu_s'] = round(played)
        r['attente_s'] = round(r['attente_s'], 1)
    except urllib.error.HTTPError as e:
        r['erreur'] = f'{e.code} {e.read()[:60]!r}'
    except Exception as e:  # noqa: BLE001
        r['erreur'] = str(e)[:80]
    if 'session' in r:
        try:
            req('DELETE', f"/api/v1/playback/sessions/{r['session']}", tok=r['tok'])
        except Exception:  # noqa: BLE001
            pass


res = [None] * N
ts = [threading.Thread(target=play, args=(k, res)) for k in range(N)]
for t in ts:
    t.start()
    time.sleep(STAGGER)
for t in ts:
    t.join()
json.dump([{x: v for x, v in r.items() if x not in ('tok', 'session')} for r in res], open(OUT, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
