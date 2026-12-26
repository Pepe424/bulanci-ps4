"""Put the maps into a game folder, named so that the game lists them by title.
usage: link_maps.py original/maps OUTDIR [SKIPLIST]"""
import json, os, shutil, sys
src, out = sys.argv[1:3]
skip = {l.split()[0] for l in open(sys.argv[3]) if l.strip() and l[0] != "#"} if len(sys.argv) > 3 else set()
key = lambda m: m["url"].rstrip("/").split("/")[-1][9:] or "~"  # the title without accents
n = 0
for m in sorted(json.load(open(f"{src}/maps.json")), key=lambda m: (key(m), m["id"])):
    if m["id"] in skip or not m["ok"]: continue
    p = f"{out}/{n:03}_{m['id']}.eap"; n += 1
    try: os.link(f"{src}/{m['id']}.eap", p)
    except OSError: shutil.copyfile(f"{src}/{m['id']}.eap", p)
print(n, "maps")
