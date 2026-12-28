"""read_p3d.py - reads p3d.bin (ps2rc_host --p3d-dump, src/scar_p3d.h) and draws the frame again from Pure3D's own data.

    python read_p3d.py p3d.bin                          what the frame is made of
    python read_p3d.py p3d.bin OUT.png [FRAME.bmp]      picture (no skinned models or screen effects); with the game's
                                                        own picture: game | this one | the edges of the meshes over the game's

A block (ps2PrimBuffer +24, size at +28) is a VIF1 stream of batches. Each batch, addresses from TOPS:
    0  number of vertices, ...                 2  scale of the position, of the normal, -, of the texture
    1  bounding sphere x y z, radius           3  GIF tag (primitive in PRIM: 3 triangles, 4 strip)
    4+ one row per component, "cycle" rows a vertex: texture V2-16 (V2-32 float), colour V4-8 or V4-5 or normal V3-8, position V3-16
       or V3-8 = origin + value * scale; skinned models: + bone addresses V4-8 (+0x3a0 by STROW) and weights V4-16 (4096 = 1)
Bit 0 of the texture's u: this vertex ends no triangle (a new strip begins).
The origin is the block's V4-32 for the fixed address 0x11, 0 0 0 without one.
A texture (ps2Texture, vtable 007fdee0; the shader points to it): +0x0c width, height; +0x20 palette; +0x28 TEX0; +0x90 a ready DMA chain
that sends every level and the palette (BITBLTBUF, TRXPOS, TRXREG, TRXDIR, data), read here from p3d_ram.bin next to p3d.bin.
Copies of an object (scene3): its meshes follow a list of matrices, each inside a VU1 program of 144 bytes (sent by 00642cb0).
Constants (context +928): 0x40 object to camera, 0x80 projection, 0xc0 world to camera, 0x110 / 0x120 viewport scale / centre, 0x140 directions of four
lights (x, y, z rows), 0x170 their colours, 0x1b0 ambient. Matrices are rows, vectors on the left. Game data: stays on the own PC.
"""
import collections
import os
import re
import struct
import sys
import zlib

PIECES = (1104, 512, 512, 160, 64)                      # context, constants, GS registers, shader, buffer (scar_p3d.c)
F4 = struct.Struct("<4f")


def records(path):
    d, o, out = open(path, "rb").read(), 0, []
    while o < len(d):
        h = struct.unpack_from("<8I", d, o)             # kind, shader, buffer, a3, ra, block, size, blank
        o += 32
        p = []
        for n in (PIECES if h[0] < 6 else (0,) * 5) + (h[6],):
            p.append(d[o:o + n])
            o += n
        if o > len(d):
            raise SystemExit("the file ends inside a draw")
        out.append((h, p))
    return out


def vif(b):
    """[(code, num, immediate, data)]; UNPACKs carry code >= 0x60"""
    o, out = 0, []
    while o + 4 <= len(b):
        w, = struct.unpack_from("<I", b, o)
        o += 4
        c, n, i = w >> 24 & 0x7F, w >> 16 & 255, w & 0xFFFF
        if c >= 0x60:
            n = n or 256
            size = ((2 * n if c & 3 == 3 else ((c >> 2 & 3) + 1) * (32 >> (c & 3)) * n // 8) + 3) & ~3
        elif c in (0x50, 0x51):
            size = 16 * (i or 65536)
        elif c == 0x4A:
            size = 8 * (n or 256)
        else:
            size = {0x20: 4, 0x30: 16, 0x31: 16}.get(c, 0)
        out.append((c, n, i, b[o:o + size]))
        o += size
    return out


def batches(block):
    """[dict]: n, prim, origin, scale, rows {address: (code, num, data)}"""
    out, cur, origin = [], None, (0.0,) * 4
    for c, n, i, d in vif(block):
        if c < 0x60:
            continue
        a, tops = i & 0x3FF, i & 0x8000
        if not tops and a == 0x11 and c & 0xF == 0xC:
            origin = F4.unpack_from(d)
        elif tops and a == 0 and c & 0xF == 0xC and n == 4:
            tag, = struct.unpack_from("<Q", d, 48)
            cur = {"n": struct.unpack_from("<I", d)[0], "prim": tag >> 47 & 7, "origin": origin,
                   "scale": F4.unpack_from(d, 32), "rows": {}}
            out.append(cur)
        elif tops and cur:
            cur["rows"][a] = (c & 0xF, n, d)
    return out


def values(row, fmt):
    return [struct.unpack_from(fmt, row[2], j * struct.calcsize(fmt)) for j in range(row[1])]


def vertices(b, const):
    """positions (object space) and colours 0..1, or None for a skinned batch"""
    rows, col, pos, skip, uv = b["rows"], None, None, None, None
    if any(r[0] == 0xD for r in rows.values()):
        return None
    s, c = b["scale"], b["origin"]
    last = max(rows)
    for a in sorted(rows):
        r = rows[a]
        if a == last:                                   # V3-16 or V3-8
            pos = [[c[k] + v[k] * s[0] for k in range(3)] for v in values(r, "<3h" if r[0] == 9 else "<3b")]
        elif r[0] == 5:
            skip = [v[0] & 1 for v in values(r, "<2h")]
            uv = [[t * s[3] for t in v] for v in values(r, "<2h")]
        elif r[0] == 0xE:
            col = [[x / 128 for x in v] for v in values(r, "<4B")]
        elif r[0] == 0xF:
            col = [[(v[0] >> k & 31) / 16 for k in (0, 5, 10)] + [float(v[0] >> 15)] for v in values(r, "<H")]
        elif r[0] == 0xA and not col:                   # normal: four lights and the ambient
            d = [F4.unpack_from(const, 0x140 + 16 * k) for k in range(3)]
            light = [F4.unpack_from(const, 0x170 + 16 * k) for k in range(5)]
            col = []
            for v in values(r, "<3b"):
                n = [x * s[1] for x in v]
                e = [max(0, sum(n[k] * d[k][j] for k in range(3))) for j in range(4)]
                col.append([min((light[4][k] + sum(e[j] * light[j][k] for j in range(4))) / 128, 2) for k in range(3)] + [1.0])
    return pos, col or [[1.0] * 4] * b["n"], skip or [0] * b["n"], uv or [[0.0, 0.0]] * b["n"]


class Textures:
    """the textures of p3d_ram.bin, decoded as the GS would: its swizzle tables come from src/scar_gs.c"""

    def __init__(self, ram):
        self.ram, self.cache = ram, {}
        c = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "scar_gs.c"), encoding="utf-8").read()
        for name in ("bt32", "ct32", "bt16", "ct8", "ct4"):
            m = re.search(r"\b%s\[\d+\]\[(\d+)\] = \{(.*?)\};" % name, c, re.S)
            v, n = [int(t) for t in re.findall(r"\d+", m[2])], int(m[1])
            setattr(self, name, [v[i:i + n] for i in range(0, len(v), n)])

    def word(self, a):
        return struct.unpack_from("<I", self.ram, a & 0x1FFFFFF)[0]

    def of(self, shader):
        for o in range(16, 96, 4):
            t = self.word(shader + o)
            if 0x100000 < t < 0x1FFFF00 and not t & 3 and self.word(t) == 0x7FDEE0:
                if t not in self.cache:
                    self.cache[t] = self.decode(t)
                return self.cache[t]
        return None

    def at(self, psm, bw, x, y):
        """nibble address from the base of the buffer"""
        if psm == 0:
            return (((y >> 5) * bw + (x >> 6)) * 2048 + self.bt32[y >> 3 & 3][x >> 3 & 7] * 64 + self.ct32[y & 7][x & 7]) * 8
        if psm == 0x13:
            return (((y >> 6) * (bw >> 1) + (x >> 7)) * 8192 + self.bt32[y >> 4 & 3][x >> 4 & 7] * 256 +
                    self.ct8[y & 7][x & 15] + ((y & 8) << 4)) * 2
        if psm == 0x14:
            return (((y >> 7) * (bw >> 1) + (x >> 7)) * 16384 + self.bt16[y >> 4 & 7][x >> 5 & 3] * 512 +
                    self.ct4[y & 7][x & 31] + ((y & 8) << 5))
        raise SystemExit("texture format %02x is not known here" % psm)

    def decode(self, t):
        ram, w = self.ram, self.word
        tex0 = w(t + 0x28) | w(t + 0x2C) << 32
        tbp, tbw, psm, cbp = tex0 & 0x3FFF, tex0 >> 14 & 63, tex0 >> 20 & 63, tex0 >> 37 & 0x3FFF
        tw, th = 1 << (tex0 >> 26 & 15), 1 << (tex0 >> 30 & 15)
        mem = {}                                        # nibble -> value, by absolute address
        a, regs, sends = w(t + 0x90) & 0x1FFFFFF, {}, 0
        for _ in range(64):
            tag, to = w(a), w(a + 4) & 0x1FFFFFF
            n, code = (tag & 0xFFFF) * 16, tag >> 28 & 7
            if code == 1:
                for o in range(a + 16, a + 16 + n, 16):
                    v, reg = struct.unpack_from("<2Q", ram, o)
                    if 0x50 <= reg <= 0x53:
                        regs[reg] = v
                a += 16 + n
                continue
            if code != 3:
                break
            bp, bw, dpsm = regs[0x50] >> 32 & 0x3FFF, regs[0x50] >> 48 & 63, regs[0x50] >> 56 & 63
            rw, rh = regs[0x52] & 0xFFF, regs[0x52] >> 32 & 0xFFF
            if not sends:                               # the slot moves from frame to frame; the palette's distance does not
                tbp, cbp = bp, bp + cbp - tbp
            if regs[0x51] or regs[0x53]:
                raise SystemExit("texture %08x: a kind of transfer not known here" % t)
            step = {0: 8, 0x13: 2, 0x14: 1}[dpsm]
            if bp in (tbp, cbp):                        # the smaller levels are not needed
                sends += 1
                for i in range(rw * rh):
                    q = bp * 512 + self.at(dpsm, bw, i % rw, i // rw)
                    for k in range(step):
                        p = i * step + k
                        mem[q + k] = ram[to + (p >> 1)] >> (p & 1) * 4 & 15
            a += 16
        if sends < 2:
            raise SystemExit("texture %08x: %d transfers understood" % (t, sends))
        pal = []
        for i in range(16 if psm == 0x14 else 256):
            x, y = (i & 7, i >> 3) if psm == 0x14 else ((i & 7) | (i & 16) >> 1, (i >> 5) * 2 + (i >> 3 & 1))
            q = cbp * 512 + self.at(0, 1, x, y)
            b = [mem.get(q + k, 0) for k in range(8)]
            pal.append([b[2 * k] | b[2 * k + 1] << 4 for k in range(4)])
        px = []
        for y in range(th):
            for x in range(tw):
                q = tbp * 512 + self.at(psm, tbw, x, y)
                px.append(pal[mem.get(q, 0) if psm == 0x14 else mem.get(q, 0) | mem.get(q + 1, 0) << 4])
        return tw, th, px


def registers(piece, regs):
    """the GS registers a piece of the chain sets with A+D"""
    for o in range(0, len(piece) - 15, 16):
        v, reg = struct.unpack_from("<2Q", piece, o)
        if reg in (6, 8, 0x42, 0x47, 0x4E):
            regs[reg] = v


def mul(v, m):
    return [v[0] * m[0][k] + v[1] * m[1][k] + v[2] * m[2][k] + v[3] * m[3][k] for k in range(4)]


W, H, NEAR = 640, 448, 0.4


def project(p, const):
    sx, sy = F4.unpack_from(const, 0x110)[:2]
    return W / 2 + sx * p[0] / p[3], H / 2 + sy * p[1] / p[3], 1 / p[3]


def draw(recs, edges, textures):
    regs, copies = {}, []
    img, zbuf, stats = bytearray(W * H * 3), [0.0] * (W * H), collections.Counter()
    for (kind, shader, *_), p in recs:
        if kind == 6:
            registers(p[5], regs)
            if len(p[5]) >= 16 and p[5][14:16] == b"\x12\x4a":
                copies = []
        if kind == 7 and len(p[5]) == 144:
            m = struct.unpack_from("<32f", p[5])[::2]
            copies.append([m[k:k + 3] + (float(k == 12),) for k in (0, 4, 8, 12)])
        if kind > 5:
            continue
        vt, = struct.unpack_from("<I", p[3])
        if kind in (1, 2) or not p[5]:
            stats["not a plain draw"] += 1
            continue
        if vt == 0x7FD350:
            stats["position only (shadow volumes?)"] += 1
            continue
        const = p[1]
        tex = textures.of(shader) if textures else None
        look = (tex, regs.get(0x42, 0x2A), regs.get(0x47, 0), regs.get(0x4E, 0) >> 32 & 1, regs.get(0x47, 0) >> 17 & 3 == 1)
        stats["textured draws" if tex else "draws without a texture"] += 1
        world = [F4.unpack_from(const, (0xC0 if kind > 2 else 0x40) + 16 * k) for k in range(4)]
        worlds = [[mul(q, world) for q in m] for m in copies] if kind == 5 else [world]
        stats["copies drawn"] += len(worlds) if kind == 5 else 0
        proj = [F4.unpack_from(const, 0x80 + 16 * k) for k in range(4)]
        for world, b in ((m, b) for m in worlds for b in batches(p[5])):
            v = vertices(b, const)
            if not v:
                stats["skinned batches"] += 1
                continue
            clip = [mul(mul(q + [1.0], world), proj) for q in v[0]]
            n = len(clip)
            tris = [(i, i + 1, i + 2) for i in (range(0, n - 2, 3) if b["prim"] == 3 else range(n - 2))]
            for t in tris:
                if v[2][t[2]] or len({tuple(v[0][i]) for i in t}) < 3:
                    continue                            # joins two strips
                poly = [(clip[i], v[1][i] + v[3][i]) for i in t]
                if min(q[0][3] for q in poly) < NEAR:   # cut at the near plane
                    cut = []
                    for (a, ca), (c, cc) in zip(poly, poly[1:] + poly[:1]):
                        if a[3] >= NEAR:
                            cut.append((a, ca))
                        if (a[3] >= NEAR) != (c[3] >= NEAR):
                            f = (NEAR - a[3]) / (c[3] - a[3])
                            cut.append(([x + (y - x) * f for x, y in zip(a, c)], [x + (y - x) * f for x, y in zip(ca, cc)]))
                    poly = cut
                stats["triangles"] += 1
                pts = [(project(a, const), c) for a, c in poly]
                for k in range(1, len(pts) - 1):
                    fill(img, zbuf, pts[0], pts[k], pts[k + 1], look)
                if edges is not None:
                    for (a, _), (c, _) in zip(pts, pts[1:] + pts[:1]):
                        line(edges, a, c)
            stats["batches"] += 1
    return img, zbuf, stats


def fill(img, zbuf, a, b, c, look):
    (ax, ay, az), ca = a
    (bx, by, bz), cb = b
    (cx, cy, cz), cc = c
    tex, alpha, test, keep_z, on_top = look
    A, B, C, D, fix = alpha & 3, alpha >> 2 & 3, alpha >> 4 & 3, alpha >> 6 & 3, alpha >> 32 & 255
    solid = A == B and D == 0
    aref = (test >> 4 & 255) if test & 1 and test >> 1 & 7 in (5, 6) else -1
    area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax)
    if abs(area) < 1e-6:
        return
    x0, x1 = max(0, int(min(ax, bx, cx))), min(W - 1, int(max(ax, bx, cx)))
    y0, y1 = max(0, int(min(ay, by, cy))), min(H - 1, int(max(ay, by, cy)))
    ub, vb = (cy - ay) / area, -(by - ay) / area
    for y in range(y0, y1 + 1):
        dy = y + 0.5 - ay
        ku, kv = -dy * (cx - ax) / area, dy * (bx - ax) / area
        for x in range(x0, x1 + 1):
            dx = x + 0.5 - ax
            u, v = dx * ub + ku, dx * vb + kv
            if u < 0 or v < 0 or u + v > 1:
                continue
            w = 1 - u - v
            z = w * az + u * bz + v * cz
            o = y * W + x
            if z < zbuf[o] and not on_top:
                continue
            if tex:                                     # everything in proportion to 1 / w, as the GS does with S T Q
                pa, pb, pc = w * az / z, u * bz / z, v * cz / z
                tw, th, px = tex
                s = int((pa * ca[4] + pb * cb[4] + pc * cc[4]) * tw // 1) % tw
                t = int((pa * ca[5] + pb * cb[5] + pc * cc[5]) * th // 1) % th
                e = px[t * tw + s]
            else:
                e = (128, 128, 128, 128)
            q = [min(255, int(e[k] * (w * ca[k] + u * cb[k] + v * cc[k]))) for k in range(4)]
            late = keep_z
            if q[3] < aref:                             # AFAIL 1 and 3 still paint, without the depth
                if not test >> 12 & 1:
                    continue
                late = 1
            if not solid:
                m = (q[3], 128, fix, 0)[C] / 128
                d = img[o * 3:o * 3 + 3]
                q = [max(0, min(255, int(((q[k], d[k], 0, 0)[A] - (q[k], d[k], 0, 0)[B]) * m + (q[k], d[k], 0, 0)[D]))) for k in range(3)]
            if not late:
                zbuf[o] = z
            img[o * 3:o * 3 + 3] = bytes(q[:3])

def line(edges, a, b):
    n = int(max(abs(a[0] - b[0]), abs(a[1] - b[1]))) + 1
    if n > 4000:
        return
    for k in range(n + 1):
        x, y = int(a[0] + (b[0] - a[0]) * k / n), int(a[1] + (b[1] - a[1]) * k / n)
        if 0 <= x < W and 0 <= y < H:
            edges.append((y * W + x, a[2] + (b[2] - a[2]) * k / n))


def read_bmp(path):
    d = open(path, "rb").read()
    off, (w, h) = struct.unpack_from("<I", d, 10)[0], struct.unpack_from("<ii", d, 18)
    if not W - 8 <= w <= W or abs(h) != H or d[28] != 24:
        raise SystemExit("the picture is %dx%d, %d bits; expected %dx%d, 24" % (w, h, d[28], W, H))
    out, step = bytearray(), (w * 3 + 3) & ~3
    for y in range(H):
        r = d[off + (H - 1 - y if h > 0 else y) * step:][:w * 3]
        px = bytearray(r)
        px[0::3], px[2::3] = r[2::3], r[0::3]
        out += px + bytes(3 * (W - w))                  # the display is 639 wide
    return out


def write_png(path, panels):
    rows = b"".join(b"\0" + b"".join(bytes(p[y * W * 3:(y + 1) * W * 3]) for p in panels) for y in range(H))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", W * len(panels), H, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def summary(recs):
    print("%d draws, %d blocks, %d bytes of geometry" % (len(recs), len({h[5] for h, _ in recs if h[6]}),
                                                         sum({h[5]: h[6] for h, _ in recs}.values())))
    kinds = collections.defaultdict(lambda: [0, 0, 0])
    for h, p in recs:
        bs = batches(p[5])
        key = ("%08x" % struct.unpack_from("<I", p[3])[0], ("draw", "again", "matrix", "scene", "scene2", "scene3")[h[0]],
               "skinned" if any(r[0] == 0xD for b in bs for r in b["rows"].values()) else "")
        for k, x in enumerate((1, len(bs), sum(b["n"] for b in bs))):
            kinds[key][k] += x
    for key, (n, b, v) in sorted(kinds.items(), key=lambda q: -q[1][2]):
        print("  shader %s %-6s %-8s %3d calls %4d batches %6d vertices" % (*key, n, b, v))


if __name__ == "__main__":
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    R = records(sys.argv[1])
    summary([r for r in R if r[0][0] < 6])
    if len(sys.argv) > 2:
        game = read_bmp(sys.argv[3]) if len(sys.argv) > 3 else None
        E = [] if game else None
        ram = os.path.join(os.path.dirname(os.path.abspath(sys.argv[1])), "p3d_ram.bin")
        pic, zb, st = draw(R, E, Textures(open(ram, "rb").read()) if os.path.exists(ram) else None)
        print(dict(st))
        out = [pic]
        if game:
            over = bytearray(game)
            for o, z in E:
                if z >= zb[o] * 0.995:                  # only what is in front
                    over[o * 3:o * 3 + 3] = b"\x30\xff\x60"
            out = [game, pic, over]
        write_png(sys.argv[2], out)
