#!/usr/bin/env python3
"""Passeio em lote: o jogo no PC vai sozinho a muitos lugares e o detector procura defeitos de desenho.

  passeio.py andar --parte 0 --de 4 --memoria shot-N-memory.bin --saida PASTA --exe ps2rc_host --disco out/ps2rc/disc --iso ARQ.iso [opcoes do jogo]
  passeio.py olhar PASTA/pop.bin

Pede tools/linux/perfil.py (PR 4) e o jogo montado com --define SCAR_TEST_SCRIPT --define SCAR_TEST_POP (o detector em scar_draw.c).
Os lugares saem das posicoes de missao que o proprio jogo guarda na memoria (uma foto !shot feita na cidade). Partes impares vao de dia.
So comparar numeros de "olhar" ou lugares, nunca quadro a quadro entre partidas com opcoes diferentes: o tempo virtual muda e as partidas se separam."""
import argparse, collections, os, re, shutil, struct, subprocess, sys

ROW = struct.Struct("<4I8B4f4f3ffIff5fff")      # a linha que o detector grava por desenho
MESH, TEX, SHADER, SUM, KIND, BLEND, CUT, MASK, TOP, LIT, SKIN, SHADOW = range(12)
LO, HI, FADE, TINT, LIGHT, LIMIT, MIX = 12, 16, 25, 26, 27, 32, 33
STEP = 300                                      # blanks em cada lugar


def places(path):
    with open(path, "rb") as f:
        text = f.read()
    seen = {}
    for m in re.findall(rb"-?\d{1,4}\.\d{2,} -?\d{1,3}\.\d+ -?\d{1,4}\.\d{2,}", text):
        x, y, z = map(float, m.split())
        if 0.5 < y < 60 and z > -2500 and (abs(x) > 50 or abs(z) > 50):       # as ilhas (z menor) so carregam depois de viajar
            seen.setdefault((round(x / 70), round(z / 70)), (x, y + 1, z))
    return sorted(seen.values(), key=lambda p: (p[2], p[0]))


def walk(a, extra):
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "linux"))
    import perfil
    script, pad = perfil.SCENES["cidade"][:2]
    there = places(a.memoria)[a.parte::a.de]
    lines = script[:-1] + (["%d TOD_Advance();" % b for b in (6200, 6210, 6220)] if a.parte % 2 else [])
    pad = [x for x in pad if not x.startswith("112")]
    for k, p in enumerate(there):
        at = 6300 + STEP * k
        lines += ["%d MainCharacter.position = '%.3f %.3f %.3f';" % (at, *p), "%d !shot" % (at + 240)]
        pad.append("%.1f-%.1f:0@80,80,d0,80" % ((at + 150) / 60, (at + 290) / 60))      # a camera gira
    lines.sort(key=lambda x: int(x.split()[0]))
    out = os.path.abspath(a.saida)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "card"))
    with open(os.path.join(out, "script.txt"), "w", newline="\n") as f:
        f.write("".join(x + "\n" for x in lines))
    disc = os.path.abspath(a.disco)
    cmd = [os.path.abspath(a.exe), "--elf", disc + "/disc/SLUS_211.11", "--disc", disc + "/disc", "--discmap", disc + "/discmap.txt",
           "--disc-override", "DISC.ISO=" + os.path.abspath(a.iso), "--log", "run.log", "--memcard", "card", "--max-seconds", "1800",
           "--max-frames", str(6300 + STEP * len(there)), "--pad", ",".join(pad), "--gfx", "0", "--native", "1", "--fields", "2", *extra]
    env = dict(os.environ, SCAR_SCRIPT=out + "/script.txt", SCAR_POP="pop.bin", SCAR_POP_FROM="6300")
    with open(os.path.join(out, "saida.txt"), "w") as o:
        code = subprocess.run(cmd, cwd=out, env=env, stdout=o, stderr=o, stdin=subprocess.DEVNULL).returncode
    print("%d lugares, codigo %d" % (len(there), code))
    with open(os.path.join(out, "run.log"), errors="replace") as f:
        print("".join(x for x in f if re.match(r"FATAL|DRAW not known|DRAW: \d+ frames|DRAW: .*(not known|not a mesh|wrong)", x)))
    return code


def frames(path):
    with open(path, "rb") as f:
        data = f.read()
    at = 0
    while at + 16 <= len(data):
        _, blank, n, _ = struct.unpack_from("<4I", data, at)
        at += 16
        if at + n * ROW.size > len(data):
            return
        yield blank, [ROW.unpack_from(data, at + ROW.size * k) for k in range(n)]
        at += n * ROW.size


def shown(r):
    return r[SKIN] or (r[LO] < 1.33 and r[HI] > -1.33 and r[LO + 1] < 1 and r[HI + 1] > -1 and r[HI + 2] > 0.1)


def look(path):
    """O que muda de um quadro para o seguinte no mesmo objeto, ou falta por poucos quadros."""
    last, count, some = {}, collections.Counter(), collections.defaultdict(list)
    for i, (blank, rows) in enumerate(frames(path)):
        times = collections.Counter()
        for r in rows:
            if not r[MESH] or r[TOP] or r[SHADOW]:
                continue
            key = (r[MESH], r[SHADER], r[KIND], r[BLEND] == 5 or r[MASK] == 1)
            times[key] += 1
            key += (times[key],)
            old = last.get(key)
            last[key] = (i, blank, r)
            if not old or not (shown(r) and shown(old[2])):
                continue
            q, gap = old[2], i - old[0]
            found = ["sumiu e voltou"] if 1 < gap <= 8 else [] if gap > 1 else [name for name, x in (
                ("textura", q[TEX] != r[TEX]), ("pixels ou paleta", q[TEX] == r[TEX] and q[SUM] != r[SUM]),
                ("estado", (q[BLEND], q[CUT], q[MASK], q[LIMIT]) != (r[BLEND], r[CUT], r[MASK], r[LIMIT])),
                ("cor", abs(q[TINT] - r[TINT]) > 0.1), ("transparencia", abs(q[FADE] - r[FADE]) > 0.15), ("mistura", abs(q[MIX] - r[MIX]) > 0.1),
                ("luz", abs(sum(q[LIGHT:LIGHT + 5]) - sum(r[LIGHT:LIGHT + 5])) > 120)) if x]
            for name in found:
                count[name] += 1
                if len(some[name]) < 12:
                    some[name].append("blanks %d e %d, malha %08x, material %08x" % (old[1], blank, r[MESH], r[SHADER]))
    print(dict(count))
    for name in some:
        print("== " + name, *some[name], sep="\n   ")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    w = sub.add_parser("andar")
    w.add_argument("--parte", type=int, default=0)
    w.add_argument("--de", type=int, default=4)
    for name in ("memoria", "saida", "exe", "disco", "iso"):
        w.add_argument("--" + name, required=True)
    sub.add_parser("olhar").add_argument("arquivo")
    a, extra = p.parse_known_args()
    if a.what == "andar":
        return walk(a, extra)
    look(a.arquivo)
    return 0


if __name__ == "__main__":
    sys.exit(main())
