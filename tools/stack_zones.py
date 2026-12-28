"""stack_zones.py - shares of the frame per layer, from the stacks win_sampler.c writes (SCAR_SAMPLE_STACKS).

    python stack_zones.py STACKS [STACKS ...]

pddi = Pure3D's machine layer (the code of the classes pure3d::ps2* and pddi*): a sample belongs to it when any function of the
stack does, so what it calls and the runtime's work below it count too. PC times: the shares differ on the Vita.
"""
import collections
import re
import sys

PDDI = ((0x62D000, 0x654000), (0x6A4000, 0x6A8200), (0x6C7800, 0x6CB000), (0x6CE000, 0x6DEA00))
MODEL = re.compile(r"^(scar_(vif|gs|gif)|chain_walk|dma_|clut_|vertex$|maybe_draw|walk$|on_mscal|hle_pack_gfx|image|plain$)")
PICTURE = {"scar_gs_write_bmp", "scar_gs_display", "picture"}    # a test run writing its pictures: not the game's work
FN = re.compile(r"^fn_([0-9a-f]{8})$")


def addr(name):
    m = FN.match(name)
    return int(m.group(1), 16) if m else None


def pddi(name):
    a = addr(name)
    return a is not None and any(lo <= a < hi for lo, hi in PDDI)


def main(paths):
    rows = []
    for p in paths:
        with open(p, encoding="utf-8", errors="replace") as f:
            rows.append([s for s in (line.split() for line in f) if s and not PICTURE & set(s)])
    per = []
    enter, caller, incl, outside = (collections.Counter() for _ in range(4))
    for stacks in rows:
        c = collections.Counter()
        for s in stacks:
            model = any(MODEL.match(n) for n in s)
            first = next((i for i in range(len(s) - 1, -1, -1) if pddi(s[i])), None)   # the outermost pddi function
            if first is not None:
                c["pddi"] += 1
                c["pddi: modelo do chip"] += model
                enter[s[first]] += 1
                up = next((n for n in s[first + 1:] if addr(n)), "-")
                caller[up] += 1
            elif model:
                c["modelo do chip fora da pddi"] += 1
            elif any(addr(n) for n in s):
                c["jogo e motor"] += 1
            else:
                c["resto do runtime"] += 1
            if first is None:
                g = next((n for n in s if addr(n)), None)
                if g:
                    outside[g[:-4] + "xxxx"] += 1
            for n in set(s):
                if addr(n):
                    incl[n] += 1
        per.append((len(stacks), c))
    total = sum(n for n, _ in per)
    print("amostras", [n for n, _ in per])
    for k in sorted({k for _, c in per for k in c}):
        print("%-30s %5.1f %%   por rodada %s" % (k, 100 * sum(c[k] for _, c in per) / total, ["%.1f" % (100 * c[k] / n) for n, c in per]))
    for title, t, n in (("entrada na pddi", enter, 25), ("quem chama a pddi", caller, 20), ("fora da pddi, por 64 KB", outside, 20), ("inclusivo", incl, 60)):
        print("\n== " + title)
        for k, v in t.most_common(n):
            print("%6.2f %% %s" % (100 * v / total, k))


main(sys.argv[1:])