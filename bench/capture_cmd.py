"""Captures each server's own FFmpeg command and environment for the 4K clips, for multi_zetta.py.
As root on the server, the server running, as banc_portable.py:
    python3 capture_cmd.py <protoflix|jellyfin> <label> < comptes.json
Writes cmd-<server>-<label>-<clip>.json ({'argv': [...], 'env': {...}, 'cwd': ...}) in the current folder.
Per clip: the session is opened, its first segment fetched, the newest FFmpeg that writes HLS read from
/proc, the session closed. Reuses banc_portable.py's login and requests (same folder)."""
import json, os, sys, time

src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'banc_portable.py')).read()
exec(compile(src[:src.index("print(json.dumps({'serveur': SERVER, 'essai': LABEL, 'elements'")], 'banc_portable.py', 'exec'))

CLIPS4K = ['heart-4k-sdr', 'interstellar-4k-hdr10', 'forrest-4k-hdr10', 'odyssee-4k-hdr10-imax', 'odyssee-4k-dv8-imax']


def newest_ffmpeg():
    best = None
    for pid in os.listdir('/proc'):
        if not pid.isdigit():
            continue
        try:
            argv = open(f'/proc/{pid}/cmdline', 'rb').read().split(b'\0')[:-1]
            start = int(open(f'/proc/{pid}/stat').read().rsplit(')', 1)[1].split()[19])
        except OSError:
            continue
        argv = [a.decode(errors='replace') for a in argv]
        if not any(a.endswith('ffmpeg') for a in argv[:4]) or 'hls' not in argv:  # [:4]: a loader may come first
            continue
        if best is None or start > best[0]:
            env = dict(e.decode(errors='replace').split('=', 1) for e in open(f'/proc/{pid}/environ', 'rb').read().split(b'\0') if b'=' in e)
            best = (start, {'argv': argv, 'env': env, 'cwd': os.readlink(f'/proc/{pid}/cwd')})
    return best and best[1]


for c in CLIPS4K:
    if c not in items:
        print(c, 'absent'); continue
    if SERVER == 'protoflix':
        item, version = items[c]
        body = {'item_id': item, 'capabilities': {'profile': 'web-chromium@1',
                'video': [{'codec': 'h264', 'max_width': 1920, 'max_height': 1080, 'bit_depths': [8]}]}, 'quality': '1080p'}
        if version:
            body['version_id'] = version
        s = req('POST', '/api/v1/playback/sessions', body)
        fetch(s['delivery']['url'])
        cmd = newest_ffmpeg()
        req('DELETE', f"/api/v1/playback/sessions/{s['id']}")
    else:
        body = {'UserId': uid, 'DeviceProfile': PROFILE, 'StartTimeTicks': 0, 'IsPlayback': True, 'AutoOpenLiveStream': True,
                'EnableDirectPlay': True, 'EnableDirectStream': True, 'EnableTranscoding': True, 'AllowVideoStreamCopy': True,
                'AllowAudioStreamCopy': True, 'MaxStreamingBitrate': BITRATE, 'SubtitleStreamIndex': -1}
        pi = req('POST', f'/Items/{items[c]}/PlaybackInfo?UserId={uid}', body)
        url = BASE + pi['MediaSources'][0]['TranscodingUrl'] + '&SubtitleStreamIndex=-1'
        fetch(url)
        cmd = newest_ffmpeg()
        mb_stop(pi.get('PlaySessionId'))
    json.dump(cmd, open(f'cmd-{SERVER}-{LABEL}-{c}.json', 'w'), indent=1)
    print(c, 'ok' if cmd else 'none', flush=True)
    time.sleep(5)
