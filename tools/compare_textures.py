"""Compara as texturas dos discos de PS2 e de Wii (copias proprias): resolucao, bits por cor e niveis. Nao extrai nada.

uso: python compare_textures.py <raiz do projeto>      grava out/wii/textures.csv
"""
import collections
import csv
import os
import struct
import sys

R = sys.argv[1]
sys.path.insert(0, os.path.join(R, "out", "wii"))
from rcf_compare import rcf                                    # noqa: E402
from rcf_head import ps2files, wiifiles                        # noqa: E402


def textures(fs):
    """nome do arquivo + nome da textura -> (largura, altura, bits, quantas cores distintas podem existir)"""
    p, o, _z = fs["cement.rcf"]
    _e, files = rcf(p, o, _z)
    f, out = open(p, "rb"), {}

    def walk(d, a, b, e, tex):
        while a + 12 <= b:
            i, h, t = struct.unpack_from(e + "3I", d, a)
            if t < 12 or h < 12 or h > t or a + t > b:
                return
            cur = tex
            if i == 0x19000:                                   # textura: nome, versao, largura, altura, bits ...
                n = d[a + 12]
                cur = d[a + 13:a + 13 + n].split(b"\0")[0].decode("latin-1").lower()
            elif i == 0x19001 and tex:                         # imagem: nome, versao, largura, altura, bits, paleta, alfa
                n = d[a + 12]
                _v, w, hh, bpp, pal, alpha = struct.unpack_from(e + "6I", d, a + 13 + n)
                key = (name, tex)
                if key not in out or w * hh > out[key][0] * out[key][1]:
                    out[key] = (w, hh, bpp, pal, alpha)
            walk(d, a + h, a + t, e, cur)
            a += t
    for name, (off, sz, _h) in files.items():
        if name.endswith(".p3d"):
            f.seek(o + off)
            d = f.read(sz)
            walk(d, 12, sz, "<" if d[:3] == b"P3D" else ">", None)
    return out


ps, wi = textures(ps2files()), textures(wiifiles())
both = sorted(ps.keys() & wi.keys())
res, col = collections.Counter(), collections.Counter()
ratio = collections.Counter()
group = collections.defaultdict(collections.Counter)
with open(os.path.join(R, "out", "wii", "textures.csv"), "w", newline="", encoding="utf-8") as f:
    w = csv.writer(f)
    w.writerow("arquivo textura ps2_l ps2_a ps2_bits wii_l wii_a wii_bits wii_paleta".split())
    for k in both:
        a, b = ps[k], wi[k]
        w.writerow([*k, *a[:3], *b[:4]])
        pa, pb = a[0] * a[1], b[0] * b[1]
        r = "wii maior" if pb > pa else "ps2 maior" if pa > pb else "igual"
        res[r] += 1
        ratio[round(pb / pa, 2)] += 1
        c = "wii mais cores" if b[2] > a[2] else "ps2 mais cores" if a[2] > b[2] else "igual"
        col[c] += 1
        parts = k[0].replace("/", "\\").split("\\")
        group["\\".join(parts[:2]) if len(parts) > 2 else parts[0]][r + " / " + c] += 1
print("texturas ps2 %d, wii %d, em comum %d" % (len(ps), len(wi), len(both)))
print("resolucao", dict(res))
print("cores", dict(col))
print("area wii / area ps2", ratio.most_common(10))
for g, c in sorted(group.items(), key=lambda x: -sum(x[1].values()))[:14]:
    print("  %-34s %5d  %s" % (g, sum(c.values()), dict(c.most_common(4))))
big = sorted((k for k in both if wi[k][0] * wi[k][1] > ps[k][0] * ps[k][1]), key=lambda k: -(wi[k][0] * wi[k][1]))[:12]
for k in big:
    print("  ", k, ps[k][:3], "->", wi[k][:3])
