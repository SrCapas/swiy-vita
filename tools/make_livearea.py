"""make_livearea.py - pictures for the Vita's home screen out of raw RGB: PNGs of 256 colours, the only ones it takes.

    python make_livearea.py OUT.png WIDTH HEIGHT IN.rgb      IN.rgb: WIDTH x HEIGHT x 3 bytes, top line first
"""
import struct
import sys
import zlib


def palette(px, n):
    """median cut"""
    count = {}
    for i in range(0, len(px), 3):
        c = (px[i] & 0xFC, px[i + 1] & 0xFC, px[i + 2] & 0xFC)
        count[c] = count.get(c, 0) + 1
    boxes = [list(count)]

    def spread(b):
        return max((max(c[k] for c in b) - min(c[k] for c in b), k) for k in range(3))

    while len(boxes) < n:
        best = max(range(len(boxes)), key=lambda i: spread(boxes[i])[0] * sum(count[c] for c in boxes[i]) ** 0.35 if len(boxes[i]) > 1 else -1)
        b = boxes[best]
        if len(b) < 2:
            break
        b.sort(key=lambda c, k=spread(b)[1]: c[k])
        half, total, cut = sum(count[c] for c in b) / 2, 0, 0
        for cut, c in enumerate(b):
            total += count[c]
            if total >= half:
                break
        cut = min(max(cut, 1), len(b) - 1)
        boxes[best:best + 1] = [b[:cut], b[cut:]]
    out = []
    for b in boxes:
        t = sum(count[c] for c in b)
        out.append(tuple(min(255, round(sum((c[k] + (c[k] >> 6)) * count[c] for c in b) / t)) for k in range(3)))
    return out


def save(out, w, h, px):
    pal = palette(px, 256)
    near, rows = {}, bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            o = (y * w + x) * 3
            d = ((x & 1) * 2 + (y & 1) * 3 & 3) - 1.5                # a light pattern hides the steps
            c = tuple(min(255, max(0, int(px[o + k] + d))) >> 1 for k in range(3))
            if c not in near:
                near[c] = min(range(len(pal)), key=lambda i: sum((pal[i][k] - 2 * c[k]) ** 2 for k in range(3)))
            rows.append(near[c])

    def chunk(name, data):
        return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))

    with open(out, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", w, h, 8, 3, 0, 0, 0)) + chunk(b"PLTE", b"".join(bytes(c) for c in pal))
                + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


def main():
    w, h = int(sys.argv[2]), int(sys.argv[3])
    px = open(sys.argv[4], "rb").read()
    if len(px) != w * h * 3:
        raise SystemExit("%s is not %d x %d x 3 bytes" % (sys.argv[4], w, h))
    save(sys.argv[1], w, h, px)


if __name__ == "__main__":
    if len(sys.argv) != 5:
        raise SystemExit(__doc__)
    main()
