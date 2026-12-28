"""Converte para C os programas da VU0 vistos em execucao (copia propria). O resultado fica em out\\ e nao vai para o repositorio.

uso: python convert_vu0.py <raiz do projeto> [pasta dos despejos, padrao out/ps2rc/vu0/dump]
Os despejos sao feitos por: Play-Ps2rc.ps1 -Extra '--vu0-dump PASTA'. Cada um tem a memoria de programa (.bin) e as entradas (.txt).
Gera out/ps2rc/vu0/scar_vu0_sets.c e um arquivo por conjunto. Sem despejos, gera a tabela vazia (tudo no interpretador).
"""
import glob
import os
import re
import sys

R = os.path.abspath(sys.argv[1])
OUT = os.path.join(R, "out", "ps2rc", "vu0")
DUMP = sys.argv[2] if len(sys.argv) > 2 else os.path.join(OUT, "dump")
sys.path.insert(0, os.path.join(R, "third_party", "ffxii-vita-ref", "PS2RC-Vita-custom"))
from ps2rc.vu.micro_gen import Unsupported, translate          # noqa: E402


def fnv(b):
    h = 0xCBF29CE484222325
    for x in b:
        h = ((h ^ x) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


os.makedirs(OUT, exist_ok=True)
for f in glob.glob(os.path.join(OUT, "*.c")):
    os.remove(f)
sets, bad = [], 0
# todas as entradas que o codigo do jogo chama, mesmo as que a partida de coleta nao alcancou
used = set()
for f in glob.glob(os.path.join(R, 'out', 'ps2rc', 'trans', '*.c')):
    used |= {int(x, 16) for x in re.findall(r'rt_vu0_callms\(c, 0x[0-9a-f]+u, 0x([0-9a-f]+)u\)', open(f, encoding='utf-8').read())}
for i, p in enumerate(sorted(glob.glob(os.path.join(DUMP, "vu0_*.bin")))):
    code = open(p, "rb").read()
    ents = sorted({int(x, 16) for x in open(p[:-4] + ".txt").read().split()} | used)
    ok = []
    for e in ents:                                             # uma entrada recusada nao derruba as outras
        try:
            translate(code, [e // 8], "t", "locals")
            ok.append(e // 8)
        except Unsupported as x:
            bad += 1
            print("  entrada 0x%x fica no interpretador: %s" % (e, x))
    if not ok:
        continue
    sym = "scar_vu0p%d" % i
    src, stats = translate(code, ok, sym, "locals")
    open(os.path.join(OUT, sym + ".c"), "w", newline="\n").write(src)
    sets.append((fnv(code), len(code), sym))
    print("%s: %d entradas, %d instrucoes no total" % (os.path.basename(p), len(ok), sum(n for _e, n in stats)))
with open(os.path.join(OUT, "scar_vu0_sets.c"), "w", newline="\n") as f:
    f.write('/* gerado por tools/convert_vu0.py a partir da copia propria */\n#include "scar_vu0.h"\n')
    f.write("".join("int %s(R5900Ctx *c, uint32_t addr);\n" % s for _h, _n, s in sets))
    f.write("const ScarVu0Set scar_vu0_sets[] = {\n")
    f.write("".join("    { 0x%016Xull, %d, %s },\n" % x for x in sets) + "    { 0, 0, 0 }\n};\n")
print("%d conjuntos, %d entradas recusadas" % (len(sets), bad))
