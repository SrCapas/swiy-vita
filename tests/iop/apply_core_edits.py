"""Applies core-edits/*.json to copies of the files they name (the core itself is only read): each "old" text must occur
exactly once.  python apply_core_edits.py CORE OUT_DIR EDITS.json [...]"""
import json
import os
import sys

core, out = sys.argv[1:3]
text = {}
n = 0
for j in sys.argv[3:]:
    for e in json.load(open(j, encoding="utf-8")):
        f = e["file"]
        if f not in text:
            text[f] = open(os.path.join(core, f), encoding="utf-8", newline="").read()
        k = text[f].count(e["old"])
        if k != 1:
            sys.exit("%s: %s: the old text occurs %d times: %r" % (j, f, k, e["old"][:70]))
        text[f] = text[f].replace(e["old"], e["new"])
        n += 1
for f, t in text.items():
    p = os.path.join(out, f)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "w", encoding="utf-8", newline="").write(t)
print("%d core edits, each applied exactly once, %d files" % (n, len(text)))
