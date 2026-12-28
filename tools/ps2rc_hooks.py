"""Gera hooks.def: liga as funcoes da Sony reconhecidas no jogo as que o nucleo do PS2RC atende.

uso: python ps2rc_hooks.py <sce_matches.json> <core_names.txt> <functions.pkl> <PS2RC> <hooks_extra.def> <hooks.def>
Diferencia maiusculas de minusculas (exit e Exit sao funcoes diferentes). Fica de fora, com aviso, todo nome ambiguo,
repetido em dois enderecos ou cujo endereco nao e inicio de funcao. hooks_extra.def (escrito a mao) entra no fim e vence.
"""
import collections
import json
import os
import pickle
import re
import sys

matches, names, fns, core, extra, out = sys.argv[1:7]
sys.path.insert(0, core)
functions = pickle.load(open(fns, "rb"))
known = set(open(names).read().split())
manual = open(extra, encoding="ascii").read() if os.path.exists(extra) else ""
manual_names = set(re.findall(r"^\s*HOOK\(\s*[0-9a-f]{8}\s*,\s*(\w+)", manual, re.M))
manual_addrs = set(re.findall(r"^\s*HOOK\(\s*([0-9a-f]{8})", manual, re.M))

by_name = collections.defaultdict(set)
ambiguous = {}
for m in json.load(open(matches)):
    options = {x.split(":", 1)[1] for x in m.get("ambiguous", [])} or {m["name"]}
    if len(options) > 1:
        if options & known:
            ambiguous[m["addr"]] = sorted(options)
        continue
    by_name[m["name"]].add(m["addr"])

hooks, refused = [], []
for name in sorted(known - manual_names):
    addrs = by_name.get(name, set())
    if len(addrs) == 1:
        a = next(iter(addrs))
        if a in manual_addrs:
            continue
        if int(a, 16) in functions:
            hooks.append((a, name))
        else:
            refused.append("%s em %s: nao e inicio de funcao" % (name, a))
    elif addrs:
        refused.append("%s em varios enderecos: %s" % (name, sorted(addrs)))
hooks.sort()
with open(out, "w", encoding="ascii", newline="\n") as f:
    f.write("/* hooks.def - GERADO por tools/ps2rc_hooks.py; ajustes manuais em hooks_extra.def */\n")
    f.writelines("HOOK(%s, %s)\n" % h for h in hooks)
    f.write(manual)
found = set(by_name) & known
print("ganchos automaticos %d, manuais %d, nomes do nucleo sem par no jogo %d" % (
    len(hooks), len(manual_names), len(known - found - manual_names)))
print("recusados:", *refused, sep="\n  ")
print("ambiguos:", *("%s %s" % x for x in sorted(ambiguous.items())), sep="\n  ")
print("sem par:", " ".join(sorted(known - found - manual_names)))
