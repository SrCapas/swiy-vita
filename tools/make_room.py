"""make_room.py - turns a recorded frame (p3d.bin + p3d_ram.bin, see read_p3d.py) into room.bin, what vita/room/room.c draws.

    python make_room.py p3d.bin room.bin [CHECK.png]      CHECK: the picture drawn on the PC from room.bin alone, 960 x 544

room.bin (little-endian; game data: stays on the own PC and Vita):
    0   "ROOM", version, textures, draws, vertices, indices, offsets of textures, draws, vertices, indices, pixels, size of pixels
    48  world to camera (16 floats, rows, vectors on the left), then the projection of a 4:3 picture: x, y, z, z added (4 floats)
    texture  w, h (u16), offset of the pixels, offset of the palette (256 x RGBA, alpha 128 = 1), in the pixels' area
    draw     first vertex, vertices, first index, indices, texture, state, then floats: alpha limit, fixed factor, position scale,
             texture scale, origin x y z, 0, object to world (16)
             state: 0 opaque, 1 blended, 2 added, 3 subtracted x alpha, 4 subtracted; + 16 cut by alpha; + 32 depth not written; + 64 no depth test;
             + 128 inside a scissor of a 640 x 448 picture: first and last column from bits 8 and 20, lines (u16 x 2) in the 0 after the origin
    vertex   position s16 x 3, 0, texture s16 x 2, colour u8 x 4 (128 = 1)
    index    u16, triangles, from the draw's first vertex
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import read_p3d as p3d  # noqa: E402

F4 = p3d.F4
HEAD = struct.Struct("<4s11I")
DRAW = struct.Struct("<6I8f16f")
VERTEX = struct.Struct("<4h2h4B")


def rows(data, at):
    return [F4.unpack_from(data, at + 16 * k) for k in range(4)]


def times(a, b):
    return [p3d.mul(q, b) for q in a]


def rigid_inverse(m):
    r = [[m[j][i] for j in range(3)] + [0.0] for i in range(3)]
    return r + [[-sum(m[3][k] * r[k][j] for k in range(3)) for j in range(3)] + [1.0]]


def look(regs):
    """the draw's state from ALPHA, TEST and ZBUF"""
    alpha, test = regs.get(0x42, 0x2A), regs.get(0x47, 0)
    code, fix = alpha & 255, (alpha >> 32 & 255) / 128
    if code & 3 == code >> 2 & 3 and code >> 6 == 0 or (code == 0x64 and fix > 0.98):
        state = 0
    elif code in (0x44, 0x68, 0x42, 0xA1):
        state = {0x44: 1, 0x68: 2, 0x42: 3, 0xA1: 4}[code]
    else:
        raise SystemExit("blending %02x is not known here" % code)
    limit = 0
    if test & 1:
        if test >> 1 & 7 not in (5, 6):
            raise SystemExit("alpha test %x is not known here" % test)
        limit = (test >> 4 & 255) + (test >> 1 & 7 == 6)
        if test >> 12 & 1:                              # the GS paints these without depth; one cut at half stands for both
            limit = min(limit, 64)
        state |= 16
    if regs.get(0x4E, 0) >> 32 & 1:
        state |= 32
    if test >> 17 & 3 == 1:
        state |= 64
    return state, float(limit), fix


def convert(recs, textures):
    pixels, tex_rows, tex_of = bytearray(), [], {}
    draws, vtx, idx, view, proj = [], bytearray(), bytearray(), None, None
    nv = ni = 0

    def add_texture(t):
        if id(t) in tex_of:
            return tex_of[id(t)]
        w, h, px = t
        if w < 8:
            raise SystemExit("a texture narrower than 8")
        pal = sorted(set(map(tuple, px)))
        if len(pal) > 256:
            raise SystemExit("more than 256 colours in a texture")
        where = {c: i for i, c in enumerate(pal)}
        while len(pixels) % 64:
            pixels.append(0)
        po = len(pixels)
        pixels.extend(b"".join(bytes(c) for c in pal).ljust(1024, b"\0"))
        do = len(pixels)
        pixels.extend(bytes(where[tuple(c)] for c in px))
        tex_rows.append(struct.pack("<2H2I", w, h, do, po))
        tex_of[id(t)] = len(tex_rows) - 1
        return tex_of[id(t)]

    white = (8, 8, [(128, 128, 128, 128)] * 64)
    regs, copies, blocks = {}, [], {}
    for (kind, shader, *_), p in recs:
        if kind == 6:
            p3d.registers(p[5], regs)
            if len(p[5]) >= 16 and p[5][14:16] == b"\x12\x4a":
                copies = []
        if kind == 7 and len(p[5]) == 144:
            m = struct.unpack_from("<32f", p[5])[::2]
            copies.append([list(m[k:k + 3]) + [float(k == 12)] for k in (0, 4, 8, 12)])
        if kind > 5 or kind in (1, 2) or not p[5] or struct.unpack_from("<I", p[3])[0] == 0x7FD350:
            continue
        const, bs = p[1], p3d.batches(p[5])
        if any(r[0] == 0xD for b in bs for r in b["rows"].values()):
            continue                                    # skinned
        if len({(b["scale"], b["origin"], b["prim"]) for b in bs}) != 1:
            raise SystemExit("a block with more than one scale")
        cam = rows(const, 0xC0)
        if view is None:
            view, proj = cam, rows(const, 0x80)
            vx, vy = F4.unpack_from(const, 0x110)[:2]
        state, limit, fix = look(regs)
        tex = add_texture(textures.of(shader) or white)
        first_v, first_i = nv, ni
        for b in bs:
            pos, col, skip, _ = p3d.vertices(b, const)
            last = b["rows"][max(b["rows"])]
            raw = p3d.values(last, "<3h" if last[0] == 9 else "<3b")
            uv = next((p3d.values(r, "<2h") for r in b["rows"].values() if r[0] == 5), [(0, 0)] * b["n"])
            base = nv - first_v
            for k in range(b["n"]):
                vtx.extend(VERTEX.pack(*raw[k], 0, *uv[k], *(min(255, int(c * 128 + 0.5)) for c in col[k])))
            nv += b["n"]
            for i in (range(0, b["n"] - 2, 3) if b["prim"] == 3 else range(b["n"] - 2)):
                if not skip[i + 2] and len({raw[i], raw[i + 1], raw[i + 2]}) == 3:
                    idx.extend(struct.pack("<3H", base + i, base + i + 1, base + i + 2))
                    ni += 3
        if nv - first_v > 64000:
            raise SystemExit("a draw with more than 64000 vertices")
        worlds = copies if kind == 5 else [rows(p3d_identity, 0)] if kind in (3, 4) else [times(rows(const, 0x40), rigid_inverse(cam))]
        s = bs[0]["scale"]
        for w in worlds:
            draws.append(DRAW.pack(first_v, nv - first_v, first_i, ni - first_i, tex, state, limit, fix, s[0], s[3],
                                   *bs[0]["origin"][:3], 0, *(x for r in w for x in r)))
    # clip x, y for a 640 x 448 picture, y up; clip z = 1.0001 z - 0.4 with w = z: depth 0 near, 1 far
    lens = (proj[0][0] * vx / (p3d.W / 2), -proj[1][1] * vy / (p3d.H / 2), -proj[2][2], -proj[3][2])
    at = HEAD.size + 80
    parts = []
    offs = []
    for part in (b"".join(tex_rows), b"".join(draws), bytes(vtx), bytes(idx), bytes(pixels)):
        at = (at + 63) & ~63
        offs.append(at)
        parts.append((at, part))
        at += len(part)
    out = bytearray(at)
    HEAD.pack_into(out, 0, b"ROOM", 1, len(tex_rows), len(draws), nv, ni, *offs, len(pixels))
    struct.pack_into("<20f", out, HEAD.size, *(x for r in view for x in r), *lens)
    for o, part in parts:
        out[o:o + len(part)] = part
    return bytes(out)


p3d_identity = struct.pack("<16f", *(float(i % 5 == 0) for i in range(16)))


def check(room, wide):
    """draws room.bin as the Vita's shaders do; wide: 16:9 with the height kept"""
    magic, ver, nt, nd, nv, ni, ot, od, ov, oi, op, size = HEAD.unpack_from(room)
    f = struct.unpack_from("<20f", room, HEAD.size)
    view, lens = [f[k:k + 4] for k in (0, 4, 8, 12)], f[16:]
    p3d.W, p3d.H = 960, 544
    img, zbuf = bytearray(960 * 544 * 3), [0.0] * (960 * 544)
    const = bytearray(512)
    F4.pack_into(const, 0x110, 480 * lens[0] * wide, -272 * lens[1], 0, 0)
    tex = []
    for k in range(nt):
        w, h, d, pal = struct.unpack_from("<2H2I", room, ot + 12 * k)
        c = [tuple(room[op + pal + 4 * i:op + pal + 4 * i + 4]) for i in range(256)]
        tex.append((w, h, [c[i] for i in room[op + d:op + d + w * h]]))
    n = 0
    for k in range(nd):
        v0, cnt, i0, icnt, t, state, limit, fix, sc, suv, ox, oy, oz, _, *w = DRAW.unpack_from(room, od + DRAW.size * k)
        m = times([w[j:j + 4] for j in (0, 4, 8, 12)], view)
        pts = []
        for q in range(cnt):
            x, y, z, _, u, v, *c = VERTEX.unpack_from(room, ov + VERTEX.size * (v0 + q))
            e = p3d.mul((x * sc + ox, y * sc + oy, z * sc + oz, 1.0), m)
            pts.append(([e[0], e[1], 0, e[2]], [a / 128 for a in c] + [u * suv, v * suv]))
        alpha = (0x2A, 0x44, 0x68, 0x42, 0xA1)[state & 15] | int(fix * 128) << 32
        test = (1 | 5 << 1 | int(limit) << 4) if state & 16 else 0
        lk = (tex[t], alpha, test, state >> 5 & 1, state >> 6 & 1)
        for a, b, c in struct.iter_unpack("<3H", room[oi + 2 * i0:oi + 2 * (i0 + icnt)]):
            poly = [pts[a], pts[b], pts[c]]
            if min(q[0][3] for q in poly) < 0.4:
                cut = []
                for (r, cr), (s, cs) in zip(poly, poly[1:] + poly[:1]):
                    if r[3] >= 0.4:
                        cut.append((r, cr))
                    if (r[3] >= 0.4) != (s[3] >= 0.4):
                        g = (0.4 - r[3]) / (s[3] - r[3])
                        cut.append(([x + (y - x) * g for x, y in zip(r, s)], [x + (y - x) * g for x, y in zip(cr, cs)]))
                poly = cut
            scr = [(p3d.project(q, const), c) for q, c in poly]
            for j in range(1, len(scr) - 1):
                p3d.fill(img, zbuf, scr[0], scr[j], scr[j + 1], lk)
            n += 1
    return img, n


if __name__ == "__main__":
    if len(sys.argv) < 3:
        raise SystemExit(__doc__)
    ram = os.path.join(os.path.dirname(os.path.abspath(sys.argv[1])), "p3d_ram.bin")
    room = convert(p3d.records(sys.argv[1]), p3d.Textures(open(ram, "rb").read()))
    with open(sys.argv[2], "wb") as f:
        f.write(room)
    h = HEAD.unpack_from(room)
    print("%d textures (%d KB), %d draws, %d vertices, %d triangles stored, %.2f MB" %
          (h[2], h[11] // 1024, h[3], h[4], h[5] // 3, len(room) / 1048576))
    if len(sys.argv) > 3:
        img, n = check(room, 0.75)
        p3d.write_png(sys.argv[3], [img])
        print("%d triangles drawn" % n)
