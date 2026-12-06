#!/bin/bash
# run.sh <name> <n> <clips> : one pass, kept in res-<name>.json, a line per playback
cd /opt/pf/multi-cartes
sleep 12   # the RTX asleep before each pass, as a viewer would find it
python3 multi_cartes.py $2 $3 > res-$1.json 2>&1
python3 - "$1" <<'PY'
import json, sys
d = json.load(open(f"res-{sys.argv[1]}.json"))
print(sys.argv[1], "n=", d["n"], "pic RTX", d["pic_mo"], "Mo (repos", d["carte_au_repos_mo"], ")")
for r in d["lectures"]:
    if "erreur" in r:
        print("  ", r["film"][:5], "REFUS", r["erreur"][:40])
    else:
        print("  ", r["film"][:5], "1er", r["premier_segment"], "30s en", r["durée_30s"], "|", r["chaîne"])
PY
