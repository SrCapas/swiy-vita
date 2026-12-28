"""Confere hooks.def: sem endereco ou nome repetido, todo endereco e inicio de funcao, e todo gancho scar_* tem codigo em src.

uso: python ps2rc_hooks_check.py <hooks.def> <functions.pkl> <PS2RC> <pasta src>      (sai com 1 se algo nao bater)
"""
import collections
import glob
import pickle
import re
import sys

hooks, fns, core, src = sys.argv[1:5]
sys.path.insert(0, core)
functions = pickle.load(open(fns, "rb"))
h = re.findall(r"^HOOK\((\w+), (\w+)\)", open(hooks).read(), re.M)
defined = set()
for p in glob.glob(src + "/*.c"):
    defined |= set(re.findall(r"^HLE_FN\((scar_\w+)\)", open(p, encoding="utf-8").read(), re.M))
used = {n for _a, n in h if n.startswith("scar_")}
problems = {
    "enderecos repetidos": [k for k, v in collections.Counter(a for a, _n in h).items() if v > 1],
    "nomes repetidos": [k for k, v in collections.Counter(n for _a, n in h).items() if v > 1],
    "fora do inicio de funcao": [x for x in h if int(x[0], 16) not in functions],
    "ganchos sem codigo": sorted(used - defined),
    "codigo sem gancho": sorted(defined - used),
}
print(len(h), "ganchos")
for k, v in problems.items():
    print("  %s: %s" % (k, v or "nenhum"))
sys.exit(any(problems.values()))
