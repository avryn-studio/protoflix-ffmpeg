"""Energy of a server by the processor's RAPL counters (package: cores, uncore and the integrated card; not the
memory, disk, board, fan or supply). As root on the server, the server running, as banc_portable.py:
    python3 energie_zetta.py <protoflix|jellyfin> <label> < comptes.json
Prints JSON lines: the package at rest with the server running (2 min), then per clip the first 60 s of film fetched
back to back, as fast as served: package joules and watts, the same minus rest, the duration, the service's
processor. Before each measure: the package within rest + 0.4 W over 10 s and under 55 °C (at most 3 min).
Page cache emptied before each request. Reuses banc_portable.py (same folder)."""
import glob, json, os, sys, time

src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'banc_portable.py')).read()
exec(compile(src[:src.index("print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'elements'")], 'banc_portable.py', 'exec'))

R = '/sys/class/powercap/intel-rapl:0'
DOMAINS = {'package': R, **{open(f'{d}/name').read().strip(): d for d in glob.glob(f'{R}/intel-rapl:0:*')}}
ZONE = next((z for z in glob.glob('/sys/class/thermal/thermal_zone*') if open(f'{z}/type').read().strip() == 'x86_pkg_temp'), None)


def counters():
    return {k: int(open(f'{d}/energy_uj').read()) for k, d in DOMAINS.items()}


def joules(a, b):
    return {k: ((b[k] - a[k]) % int(open(f'{DOMAINS[k]}/max_energy_range_uj').read())) / 1e6 for k in a}


def temp():
    return int(open(f'{ZONE}/temp').read()) / 1000 if ZONE else 0


def watts(seconds):
    a = counters(); time.sleep(seconds); return joules(a, counters())['package'] / seconds


def settle(rest_w):
    for _ in range(18):
        if watts(10) < rest_w + 0.4 and temp() < 55:
            return
    print(json.dumps({'note': 'not settled'}), flush=True)


time.sleep(30)
a, c0, t0 = counters(), cpu(), time.time()
time.sleep(120)
j = joules(a, counters()); dt = time.time() - t0
rest_w = j['package'] / dt
print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'repos': {k: round(v / dt, 3) for k, v in j.items()}, 'processeur_s': round(cpu() - c0, 2)}), flush=True)

for c in CLIPS:
    if c not in items:
        continue
    settle(rest_w)
    cold()
    t_start = temp()
    a, c0, t0 = counters(), cpu(), time.time()
    if SERVER == 'protoflix':
        item, version = items[c]
        body = {'item_id': item, 'capabilities': {'profile': 'web-chromium@1',
                'video': [{'codec': 'h264', 'max_width': 1920, 'max_height': 1080, 'bit_depths': [8]}]}, 'quality': '1080p'}
        if version:
            body['version_id'] = version
        s = req('POST', '/api/v1/playback/sessions', body)
        took, _ = fetch(s['delivery']['url'], 0, 60, limit=600)
        done = time.time()
        req('DELETE', f"/api/v1/playback/sessions/{s['id']}")
    else:
        body = {'UserId': uid, 'DeviceProfile': PROFILE, 'StartTimeTicks': 0, 'IsPlayback': True, 'AutoOpenLiveStream': True,
                'EnableDirectPlay': True, 'EnableDirectStream': True, 'EnableTranscoding': True, 'AllowVideoStreamCopy': True,
                'AllowAudioStreamCopy': True, 'MaxStreamingBitrate': BITRATE, 'SubtitleStreamIndex': -1}
        pi = req('POST', f'/Items/{items[c]}/PlaybackInfo?UserId={uid}', body)
        took, _ = fetch(BASE + pi['MediaSources'][0]['TranscodingUrl'] + '&SubtitleStreamIndex=-1', 0, 60, limit=600)
        done = time.time()
        mb_stop(pi.get('PlaySessionId'))
    j = joules(a, counters()); dt = done - t0; p = cpu() - c0
    print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'extrait': c, 'duree_s': round(dt, 2), 'complet': took is not None,
                      'boitier_j': round(j['package'], 1), 'boitier_w': round(j['package'] / dt, 2),
                      'boitier_sans_repos_j': round(j['package'] - rest_w * dt, 1),
                      'domaines_j': {k: round(v, 1) for k, v in j.items()}, 'processeur_s': round(p, 1),
                      'temp_depart': t_start, 'temp_fin': temp()}), flush=True)
