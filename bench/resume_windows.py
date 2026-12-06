"""resume.py of the laptop's long bench, for the tower: one line per run, from C:/pfbench/banc/<name>-*.json.
python resume_windows.py <name> [<name> ...]"""
import collections, json, os, sys

B = os.environ.get('PF_BANC', 'C:/pfbench/banc')
for n in sys.argv[1:]:
    m = json.load(open(f'{B}/{n}-mesures.json', encoding='utf-8'))
    ls = json.load(open(f'{B}/{n}-lectures.json', encoding='utf-8'))
    served = [x for x in ls if 'erreur' not in x]
    print(f"== {n}: servis {len(served)}/{len(ls)}, attente max {max((x.get('attente_s', 0) for x in served), default=0)} s, "
          f"attentes {sum(x.get('attentes', 0) for x in served)}, premier segment {min((x.get('premier_segment', 99) for x in served), default=None)}"
          f"–{max((x.get('premier_segment', 0) for x in served), default=None)} s, parties {sorted(x.get('parties_max', 0) for x in served)}")
    for x in ls:
        if 'erreur' in x or x.get('sauts') or x.get('attente_s') or 'arrêt_à_s' in x:
            print('  ', x)
    print('  ', json.dumps(m, ensure_ascii=False))
    j = f'{B}/{n}-journal.json'
    if os.path.exists(j):
        c = collections.Counter()
        for (msg, why, lent, level), k in json.load(open(j, encoding='utf-8')):
            c[(msg, why, lent, level)] += k
        for k, v in c.most_common():
            print('   ', v, k)
