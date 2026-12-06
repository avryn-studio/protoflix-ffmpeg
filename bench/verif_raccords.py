"""Checks what viewer 0 fetched (ordre.txt: init, segment, end in the playlist): each part (init + its segments,
in order) decodes without an error, and at each join the next part's first picture comes where the previous
one's last ended, by the pictures' times and by the playlist.
python3 verif_raccords.py <folder>   (PF_FFMPEG, PF_FFPROBE: the programs, e.g. on Windows)"""
import json, os, subprocess, sys

D = sys.argv[1]
FF = os.environ.get('PF_FFMPEG', os.path.expanduser('~/pfdev/ffmpeg-93/ffmpeg_g'))
FP = os.environ.get('PF_FFPROBE', os.path.expanduser('~/pfdev/ffmpeg-93/ffprobe_g'))
rows = [l.split() for l in open(os.path.join(D, 'ordre.txt'))]
parts = []
for init, seg, end in rows:
    if not parts or parts[-1]['init'] != init:
        parts.append({'init': init, 'segs': [], 'ends': []})
    parts[-1]['segs'].append(seg)
    parts[-1]['ends'].append(float(end))

out = []
for i, p in enumerate(parts):
    f = os.path.join(D, f'partie{i}.mp4')
    with open(f, 'wb') as o:
        o.write(open(os.path.join(D, p['init']), 'rb').read())
        for s in p['segs']:
            o.write(open(os.path.join(D, s), 'rb').read())
    err = subprocess.run([FF, '-v', 'error', '-i', f, '-f', 'null', '-'], capture_output=True, text=True).stderr.strip()
    pts = subprocess.run([FP, '-v', 'error', '-select_streams', 'v:0', '-show_entries', 'frame=pts_time', '-of', 'csv=p=0', f],
                         capture_output=True, text=True).stdout.split()
    pts = sorted(float(x) for x in pts if x and x != 'N/A')
    gaps = [round(b - a, 3) for a, b in zip(pts, pts[1:]) if b - a > 0.1]
    out.append({'partie': i, 'init': p['init'], 'segments': len(p['segs']), 'premier': p['segs'][0], 'dernier': p['segs'][-1],
                'images': len(pts), 'première_image_s': pts[0] if pts else None, 'dernière_image_s': pts[-1] if pts else None,
                'trous_plus_de_100ms': gaps[:5], 'fin_liste_s': p['ends'][-1], 'erreurs': err[:300]})
    os.remove(f)
for a, b in zip(out, out[1:]):
    b['écart_avec_la_précédente_s'] = round(b['première_image_s'] - a['dernière_image_s'], 3) if a['dernière_image_s'] is not None and b['première_image_s'] is not None else None
print(json.dumps(out, ensure_ascii=False, indent=1))
