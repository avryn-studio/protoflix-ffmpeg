"""orchestre.sh of the laptop's long bench, for the Windows tower: starts the server natively (throwaway data
folder C:/pfbench/srv/data, port 8099, our ffmpeg.exe), sets it up the first time (administrator, library
"Long40" of C:/pfbench/films-40, ten accounts), then runs each named run with mesures_windows.py beside it.
Results in C:/pfbench/banc/<name>-{mesures,lectures,journal}.json.

python orchestre_windows.py <server.exe> <lead min> <name> <n> <play_s> <stagger_s> <mix|plain|raccord> [ENV=VALUE ...]
python orchestre_windows.py <server.exe> repos <seconds>       (idle: the server up, nothing playing)
Between two runs the server is stopped, its leftover ffmpegs killed and the conversion folder emptied."""
import collections, json, os, shutil, subprocess, sys, time, urllib.error, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get('PF_ROOT', 'C:/pfbench')
SRV, B, BIN = f'{ROOT}/srv', f'{ROOT}/banc', f'{ROOT}/bin'
DATA = f'{SRV}/data'
T = f'{DATA}/cache/transcode'
BASE = 'http://127.0.0.1:8099'
os.makedirs(B, exist_ok=True)


def log(*a):
    with open(f'{B}/journal.txt', 'a', encoding='utf-8') as f:
        f.write(time.strftime('%H:%M:%S ') + ' '.join(map(str, a)) + '\n')
    print(time.strftime('%H:%M:%S'), *a, flush=True)


def req(m, path, body=None, tok=None):
    h = {'Content-Type': 'application/json', 'Origin': BASE}
    if tok:
        h['Authorization'] = 'Bearer ' + tok
    r = urllib.request.Request(BASE + path, method=m, headers=h, data=None if body is None else json.dumps(body).encode())
    with urllib.request.urlopen(r, timeout=120) as x:
        b = x.read()
    return json.loads(b) if b else None


def kill_ffmpegs():
    subprocess.run(['powershell', '-NoProfile', '-Command',
                    f"Get-Process ffmpeg,protoflix* -ErrorAction SilentlyContinue | Where-Object {{ $_.Path -like '{ROOT.replace('/', chr(92))}\\*' }} | Stop-Process -Force"],
                   capture_output=True)


def start(exe, env):
    kill_ffmpegs()
    time.sleep(2)
    shutil.rmtree(T, ignore_errors=True)
    e = dict(os.environ, PROTOFLIX_DATA_DIR=DATA, PROTOFLIX_HTTP_ADDR='127.0.0.1:8099', PROTOFLIX_FFMPEG_PATH=f'{BIN}/ffmpeg.exe',
             PROTOFLIX_FFPROBE_PATH=f'{BIN}/ffprobe.exe', PROTOFLIX_SETUP_TOKEN=open(f'{SRV}/setup.tok').read().strip(), **env)
    logf = open(f'{SRV}/server.log', 'ab')
    p = subprocess.Popen([exe, 'serve'], env=e, stdout=logf, stderr=logf, cwd=SRV, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
    # Ready, and the chips found: the laptop's runs began 5 s after /readyz, and their first viewer waited
    # for the detection (~20 s). Here the run starts once the server has logged its chain.
    size0 = os.path.getsize(f'{SRV}/server.log')
    for _ in range(120):
        time.sleep(1)
        with open(f'{SRV}/server.log', 'rb') as f:
            f.seek(size0)  # this start's lines only
            if b'"transcoding: hardware chain"' in f.read() and ready():
                break
    time.sleep(5)
    return p


def ready():
    try:
        urllib.request.urlopen(BASE + '/readyz', timeout=2)
        return True
    except Exception:  # noqa: BLE001
        return False


def setup():
    if os.path.exists(f'{SRV}/compte.json'):
        return json.load(open(f'{SRV}/compte.json'))['token']

    def account(n):
        import secrets
        return {'email': f'banc{n}@exemple.invalid', 'password': secrets.token_urlsafe(18), 'display_name': f'Banc {n}',
                'locale': 'fr', 'device': {'name': f'banc-{n}', 'client': 'banc'}, 'session_mode': 'token'}
    admin = req('POST', '/api/v1/setup', {**account(0), 'setup_token': open(f'{SRV}/setup.tok').read().strip(), 'server_name': 'Banc'})
    tok = admin['token']
    json.dump({'token': tok}, open(f'{SRV}/compte.json', 'w'))
    lib = req('POST', '/api/v1/libraries', {'name': 'Long40', 'kind': 'movies', 'paths': [f'{ROOT}/films-40'.replace('/', '\\')]}, tok)
    req('POST', f"/api/v1/libraries/{lib['id']}/scan", {}, tok)
    toks = []
    for n in range(1, 11):
        inv = req('POST', '/api/v1/invitations', {'role': 'adult', 'note': f'banc {n}'}, tok)
        toks.append({'token': req('POST', f"/api/v1/invitations/by-code/{inv['code']}/accept", account(n))['token']})
    json.dump(toks, open(f'{SRV}/comptes.json', 'w'))
    for _ in range(120):
        items = req('GET', f"/api/v1/items?library_id={lib['id']}&limit=50", tok=tok)['items']
        if len(items) >= 4 and all(i.get('duration_ms') for i in items):
            break
        time.sleep(2)
    log('setup', [(i.get('title'), i.get('duration_ms')) for i in items])
    return tok


def lead(tok, minutes):
    r = req('PUT', '/api/v1/admin/server/transcoding', {'release_ahead_minutes': minutes}, tok)
    json.dump(r, open(f'{B}/reglage-{minutes}.json', 'w'))


def stop(p):
    try:
        p.send_signal(subprocess.signal.CTRL_BREAK_EVENT)
        p.wait(30)
    except Exception:  # noqa: BLE001
        p.kill()
    kill_ffmpegs()


def journal(name, since):
    """The run's 'transcoding:' lines from the server's log, counted by message, why, lent and level."""
    c = collections.Counter()
    with open(f'{SRV}/server.log', encoding='utf-8', errors='replace') as f:
        for l in f:
            if '"transcoding:' not in l:
                continue
            try:
                d = json.loads(l)
            except ValueError:
                continue
            if d.get('time', '') < since:
                continue
            c[json.dumps([d['msg'][13:70], d.get('why'), d.get('lent'), d.get('level')], ensure_ascii=False)] += 1
    json.dump(sorted(([json.loads(k), v] for k, v in c.items()), key=lambda x: -x[1]), open(f'{B}/{name}-journal.json', 'w', encoding='utf-8'),
              ensure_ascii=False, indent=0)


def measure(name):
    stopf = f'{B}/stop'
    if os.path.exists(stopf):
        os.remove(stopf)
    return subprocess.Popen([sys.executable, f'{HERE}/mesures_windows.py', f'{B}/{name}-mesures.json', stopf, T]), stopf


def main():
    exe = sys.argv[1]
    if sys.argv[2] == 'repos':
        p = start(exe, {})
        setup()
        m, stopf = measure('repos')
        time.sleep(float(sys.argv[3]))
        open(stopf, 'w').close()
        m.wait()
        stop(p)
        return
    minutes, name, n, play, stagger, mix = int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], sys.argv[7]
    env = dict(a.split('=', 1) for a in sys.argv[8:])
    p = start(exe, env)
    tok = setup()
    lead(tok, minutes)
    log('start', name, n, play, stagger, mix, env)
    since = time.strftime('%Y-%m-%dT%H:%M:%S')
    m, stopf = measure(name)
    with open(f'{B}/{name}-erreurs.txt', 'w') as err:
        subprocess.run([sys.executable, f'{HERE}/banc_long_windows.py', n, play, stagger, mix, f'{B}/{name}-lectures.json'], stderr=err)
    open(stopf, 'w').close()
    m.wait()
    journal(name, since)
    if mix == 'raccord':
        subprocess.run([sys.executable, f'{HERE}/verif_raccords.py', f'{ROOT}/raccords'], stdout=open(f'{B}/{name}-verif.json', 'w', encoding='utf-8'),
                       stderr=subprocess.STDOUT, env=dict(os.environ, PYTHONIOENCODING='utf-8', PF_FFMPEG=f'{BIN}/ffmpeg.exe', PF_FFPROBE=f'{BIN}/ffprobe.exe'))
    stop(p)
    log('end', name)


main()
