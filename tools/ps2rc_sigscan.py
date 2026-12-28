"""Nomeia as funcoes da biblioteca da Sony em todos os segmentos do ELF (o sce_sigscan do PS2RC so le o primeiro).

uso: python ps2rc_sigscan.py <PS2RC> <ELF> <sce_symbol_database_data.h> <saida.json>
"""
import collections
import json
import os
import sys

sys.path[:0] = [sys.argv[1], os.path.join(sys.argv[1], "tools", "ps2elf")]
import sce_sigscan  # noqa: E402
from ps2rc.image import load_elf  # noqa: E402

img = load_elf(sys.argv[2])
syms = sce_sigscan.load_db(sys.argv[3])
found = []
for s in img.segments:
    hits = sce_sigscan.run(s.data[:s.filesz], s.vaddr, syms, "%08x" % s.vaddr)
    print("segmento %08x: %d" % (s.vaddr, len(hits)))
    found += hits
json.dump(found, open(sys.argv[4], "w"), indent=1)
print("total", len(found), "ambiguas", sum("ambiguous" in f for f in found))
print(collections.Counter(f["lib"] for f in found).most_common(40))
