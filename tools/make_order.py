"""Ordem das funcoes na memoria do Vita: juntas as que rodam a cada quadro (o cache de instrucoes tem 32 KB).

uso: python make_order.py [--primeiro VEZES] SAIDA TAMANHOS calls.txt [calls.txt ...]
--primeiro: as chamadas pelo menos VEZES em alguma das partidas (ex.: 1 por quadro) vem antes de todas, na mesma ordem entre si.
TAMANHOS: saida de "arm-vita-eabi-nm -S --defined-only ps2rc.elf". calls.txt: "quem chama, quem e chamado, vezes", de uma montagem de
contagem (Build-Ps2rc.ps1 -Tags -GenEe '-DSCAR_ORDER' -Defines SCAR_ORDER) no PC.
Metodo (call-chain clustering): das mais chamadas para as menos, cada funcao vai para depois do grupo de quem mais a chama, ate 64 KB por
grupo; os grupos saem do mais ao menos chamado por byte. Saida: um arquivo para o --section-ordering-file do ld. So enderecos de funcoes,
nada do jogo; mesmo assim fica em out\\.
"""
import collections
import sys

LIMIT = 65536
first = 0
if sys.argv[1] == "--primeiro":
    first = int(sys.argv[2])
    del sys.argv[1:3]
out, sizes, files = sys.argv[1], sys.argv[2], sys.argv[3:]
size = {}
for l in open(sizes):
    w = l.split()
    if len(w) == 4 and w[3].startswith("fn_"):
        size[w[3][3:11]] = max(size.get(w[3][3:11], 0), int(w[1], 16))
callers, calls = collections.defaultdict(collections.Counter), collections.Counter()
most = collections.Counter()                                     # o maximo de uma partida
for p in files:
    here = collections.Counter()
    for l in open(p):
        a, b, n = l.split()
        calls[b] += int(n)
        here[b] += int(n)
        if a != b and a != "00000000":
            callers[b][a] += int(n)
    most |= here
group, where = {f: [f] for f in calls}, {f: f for f in calls}
weigh = lambda g: sum(size.get(f, 64) for f in g)
for f, _n in calls.most_common():
    if not callers[f]:
        continue
    a = callers[f].most_common(1)[0][0]
    if a not in where or where[a] == where[f]:
        continue
    x, y = where[a], where[f]
    if weigh(group[x]) + weigh(group[y]) > LIMIT:
        continue
    group[x] += group[y]
    for g in group.pop(y):
        where[g] = x
order = [f for g in sorted(group.values(), key=lambda g: -sum(calls[f] for f in g) / max(1, weigh(g))) for f in g]
if first:
    order.sort(key=lambda f: most[f] < first)                    # a ordem de dentro de cada parte fica
with open(out, "w", newline="\n") as o:
    o.write(".text : {\n")
    for x in order:
        o.write("  *(.text.fn_%s)\n  *(.text.fn_%s__guest)\n" % (x, x))
    o.write("}\n")
# ao lado, inline.txt: as pequenas e muito chamadas, que Build-Ps2rc.ps1 -Lto poe dentro de quem as chama
often = sum(calls.values()) / 40000                              # umas 2 vezes por quadro
small = sorted(f for f, n in calls.items() if n >= often and 0 < size.get(f, 0) <= (400 if n >= 50 * often else 160))
with open(out.replace("order.ld", "inline.txt"), "w", newline="\n") as o:
    o.write("\n".join(small) + "\n")
total, s, seen = sum(calls.values()), 0, 0
for f in order:
    s += calls[f]
    seen += size.get(f, 64)
    if s > .99 * total:
        break
print("%d funcoes em %d grupos; 99 %% das chamadas nos primeiros %d KB" % (len(order), len(group), seen // 1024))