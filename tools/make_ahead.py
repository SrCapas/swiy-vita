"""A lista de codigo que src/scar_ahead.c busca antes da hora.

    python3 tools/make_ahead.py lines --binutils arm-linux-gnueabihf- --exe JOGO_ARM --out ahead_lines.txt CENA.bin:QUADROS [...]
    python3 tools/make_ahead.py fit --binutils arm-vita-eabi- --exe ps2rc.elf --lines ahead_lines.txt

lines: do jogo rodando no modelo sai quais linhas do codigo C rodam em cada quadro, e em que ordem. CENA.bin vem de tools/profile-cpu/touch.c (plugin do
qemu): para cada nucleo e cada 8 bytes de codigo, em quantos quadros rodou e em que ponto do quadro. Uma linha entra se roda em metade dos quadros (--part)
de alguma das cenas. Os pontos do quadro sao os PLACE de src/scar_ahead.c. O arquivo sai do jogo: fica em out/ps2rc/ordem (ou --order-dir), nunca no
repositorio.

fit: o tools/linux/build.py chama depois de ligar com --beside. Procura onde essas linhas do C foram parar no programa (outro compilador, outras opcoes: outros
enderecos) e escreve os enderecos no lugar reservado, scar_ahead_table. Os programas precisam de -g1 no codigo convertido, que nao muda o codigo.
"""
import argparse
import array
import bisect
import os
import re
import struct
import subprocess

STEP = 8
SLOTS = 0x1000000 // STEP
SIDES = (0, 2)                                                   # no modelo: o jogo, a primeira mao do desenho
HERE = os.path.dirname(os.path.abspath(__file__))
MAGIC, MOST_PLACES, MOST_PIECES = 0x41484431, 40, 8192           # iguais em src/scar_ahead.c


def tool(a, name, *args):
    return subprocess.run([a.binutils + name, *args, a.exe], capture_output=True, text=True, check=True).stdout


def symbols(a, kinds=""):
    return {q[2]: int(q[0], 16) for q in (r.split() for r in tool(a, "nm").splitlines()) if len(q) == 3 and (not kinds or q[1] in kinds)}


def source(a):
    """[(endereco, fim, (arquivo, linha))], em ordem; as linhas dos .h ficam de fora: servem a muitas funcoes"""
    rows = []
    for r in tool(a, "objdump", "--dwarf=decodedline").splitlines():
        q = r.split()
        if len(q) >= 3 and q[2].startswith("0x"):
            rows.append((int(q[2], 16), None if q[1] == "-" else (os.path.basename(q[0]), int(q[1]))))
    out = []
    for (at, key), (end, _) in zip(rows, rows[1:]):
        if key and end > at and end - at < 4096:
            out.append((at, end, None if key[0].endswith(".h") else key))
    out.sort(key=lambda x: x[:2])
    return out


def functions(a, rows):
    """{nome: (arquivo, linha onde comeca)}"""
    first, out = {at: key for at, _, key in reversed(rows) if key}, {}
    for name, at in symbols(a, "tT").items():
        if (at & ~1) in first:
            out[name] = first[at & ~1]
    return out


def lines(a):
    text = open(os.path.join(HERE, "..", "src", "scar_ahead.c")).read()
    places = [[m[1] for m in re.findall(r"^PLACE\((\d), \d+, scar_at_(\w+)\)", text, re.M) if int(m[0]) == who] for who in (0, 1)]
    names, rows = symbols(a), source(a)
    found = [{}, {}]
    for path, frames in (s.rsplit(":", 1) for s in a.scenes):
        raw = open(path, "rb").read()
        for who, side in enumerate(SIDES):
            n, w = array.array("I"), array.array("f")
            n.frombytes(raw[side * 8 * SLOTS:side * 8 * SLOTS + 4 * SLOTS])
            w.frombytes(raw[side * 8 * SLOTS + 4 * SLOTS:side * 8 * SLOTS + 8 * SLOTS])
            at = []                                              # onde cada PLACE cai nesta cena
            for name in places[who]:
                k = (names["fn_" + name] & ~1) // STEP
                at.append(max(w[k] / n[k] if n[k] else 0, at[-1] if at else 0))
            here = {}
            for lo, hi, key in rows:
                if not key:
                    continue
                for k in range(lo // STEP, (hi + STEP - 1) // STEP):
                    if n[k]:
                        x, y = here.get(key, (0, 1))
                        here[key] = (max(x, n[k]), min(y, w[k] / n[k]))
            for key, (c, where) in here.items():
                f = found[who].setdefault(key, [0, 0, 0])
                part = c / int(frames)
                f[0] = max(f[0], part)
                f[1] += part * (bisect.bisect_right(at, where + 1e-6) + min(where, .9999))       # o trecho, e a ordem dentro dele
                f[2] += part
    with open(a.out, "w", newline="\n") as f:
        f.write("# feito por tools/make_ahead.py com o jogo rodando: nao vai para o repositorio\n%d\n" % max(map(len, places)))
        f.writelines("%s %s %d\n" % (name, *key) for name, key in sorted(functions(a, rows).items()))
        for who in (0, 1):
            out = sorted((x[1] / x[2], *key) for key, x in found[who].items() if x[0] >= a.part)
            f.writelines("%d %s %d %.5f\n" % (who, name, line, where) for where, name, line in out)
            print("%s: %d linhas do C" % (("jogo", "desenho")[who], len(out)))


def fit(a):
    want, most, begin = [{}, {}], 0, {}
    for r in open(a.lines):
        q = r.split()
        if r[0] == "#":
            continue
        if len(q) == 1:
            most = int(q[0])
        elif len(q) == 3:
            begin[q[0]] = q[1], int(q[2])
        else:
            want[int(q[0])][q[1], int(q[2])] = float(q[3])
    names, rows = symbols(a), source(a)
    base = (names["scar_ahead"] & ~1) // 32
    # de que funcao do C veio cada linha, e em que funcao do programa ela esta: uma funcao pequena esta copiada dentro de muitas, e so conta a copia que esta
    # num ponto que roda
    starts_of = {}
    for name, (file, line) in begin.items():
        starts_of.setdefault(file, []).append(line)
    for v in starts_of.values():
        v.sort()
    here = sorted((at & ~1, name.split(".")[0]) for name, at in symbols(a, "tT").items() if name[0] != "$")
    where_is = [x[0] for x in here]
    memo = {}

    def function(key):
        if key not in memo:
            v = starts_of.get(key[0], [])
            memo[key] = key[0], bisect.bisect_right(v, key[1])
        return memo[key]

    owner = []
    for lo, _, key in rows:
        k = bisect.bisect_right(where_is, lo) - 1
        home = begin.get(here[k][1])
        owner.append((k, not key or not home or function(key) == function(home)))
    blob = struct.pack("<II", MAGIC, most)
    starts, pieces = [], []
    for who in (0, 1):
        near = {}                                                # linha de 32 bytes: quantos bytes sao de linhas do C que rodam, e a primeira vez
        last, site = (0, None), (-1, None)
        for (lo, hi, key), (k, own) in zip(rows, owner):
            where = want[who].get(key) if key else last[1] if lo == last[0] else None    # o que veio de um .h: vai com a linha do C que esta antes dele
            if k != site[0]:
                site = k, None
            if key and own:
                site = k, where
            elif key:
                where = site[1] if where is not None else None
            last = hi, where
            if where is not None:
                for k in range(lo // 32, (hi + 31) // 32):
                    x, y = near.get(k, (0, 1e9))
                    near[k] = (x + min(hi, 32 * k + 32) - max(lo, 32 * k), min(y, where))
        run, out = [], []
        for k in [*sorted(k for k, x in near.items() if x[0] >= a.bytes), None]:       # vizinhas da mesma hora: um pedaco so
            if run and (k is None or k - run[-1] > 3 or k - run[0] > 250 or abs(near[k][1] - near[run[-1]][1]) > .05):
                out.append((min(near[r][1] for r in run), run[0], run[-1] + 1 - run[0]))
                run = []
            run.append(k)
        out.sort()
        if len(out) > MOST_PIECES:
            raise SystemExit("make_ahead: %d pedacos, cabem %d" % (len(out), MOST_PIECES))
        cut = [0]
        for k in range(1, MOST_PLACES):
            cut.append(max(cut[-1], sum(1 for x in out if int(x[0]) < k)))
        starts.append(cut)
        pieces.append([((at - base) << 8 | n) & 0xFFFFFFFF for _, at, n in out])
        print("%s: %d linhas de 32 bytes em %d pedacos; por trecho %s" % (("jogo", "desenho")[who], sum(x[2] for x in out), len(out),
              " ".join(str(sum(x[2] for x in out[i:j])) for i, j in zip(cut, cut[1:most + 2]))))
    for s in starts:
        blob += struct.pack("<%dH" % MOST_PLACES, *s)
    for p in pieces:
        blob += struct.pack("<%dI" % MOST_PIECES, *p, *[0] * (MOST_PIECES - len(p)))
    at = names["scar_ahead_table"]
    with open(a.exe, "r+b") as f:
        head = f.read(52)
        off, size, count = struct.unpack_from("<I", head, 28)[0], *struct.unpack_from("<HH", head, 42)
        for k in range(count):
            f.seek(off + k * size)
            kind, pos, addr, _, inside = struct.unpack("<5I", f.read(20))
            if kind == 1 and addr <= at and at + len(blob) <= addr + inside:
                f.seek(pos + at - addr)
                if struct.unpack("<I", f.read(4))[0] != MAGIC:
                    raise SystemExit("make_ahead: scar_ahead_table nao esta onde devia")
                f.seek(pos + at - addr)
                f.write(blob)
                return
    raise SystemExit("make_ahead: scar_ahead_table fora dos segmentos")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=("lines", "fit"))
    ap.add_argument("--binutils", default="arm-linux-gnueabihf-")
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out")
    ap.add_argument("--lines")
    ap.add_argument("--part", type=float, default=.5)
    ap.add_argument("--bytes", type=int, default=8)
    ap.add_argument("scenes", nargs="*")
    a = ap.parse_args()
    (lines if a.what == "lines" else fit)(a)


if __name__ == "__main__":
    main()
