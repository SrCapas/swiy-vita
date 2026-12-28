"""List the file system of a DECRYPTED NKit v01 Wii image and extract main.dol / single files.

Never decrypts anything: if the data partition is not in plain form, it stops.
The image is only opened for reading.

usage: python -I wii_disc_list.py <image.nkit.iso> <out dir> [--extract NAME ...]
"""
import argparse
import csv
import os
import struct
import sys

WII_MAGIC = 0x5D1C9EA3


class Image:
    def __init__(self, path):
        self.f = open(path, "rb")
        self.size = os.path.getsize(path)

    def read(self, off, n):
        self.f.seek(off)
        b = self.f.read(n)
        if len(b) != n:
            raise SystemExit("short read at %#x" % off)
        return b

    def u32(self, off):
        return struct.unpack(">I", self.read(off, 4))[0]


def partitions(img):
    for g in range(4):
        count, off = struct.unpack(">II", img.read(0x40000 + g * 8, 8))
        for i in range(count):
            po, kind = struct.unpack(">II", img.read(off * 4 + i * 8, 8))
            yield g, po * 4, kind


def read_fst(img, base):
    fst_off, fst_size = (v * 4 for v in struct.unpack(">II", img.read(base + 0x424, 8)))
    fst = img.read(base + fst_off, fst_size)
    total = struct.unpack(">I", fst[8:12])[0]
    if fst[0] != 1 or total * 12 > fst_size:
        raise SystemExit("FST is not valid; stopping")
    names = total * 12
    out, stack = [], [(total, "")]
    for i in range(1, total):
        while i >= stack[-1][0]:
            stack.pop()
        a, off, size = struct.unpack(">III", fst[i * 12:i * 12 + 12])
        p = names + (a & 0xFFFFFF)
        path = stack[-1][1] + fst[p:fst.index(b"\0", p)].decode("latin-1")
        if a >> 24:
            stack.append((size, path + "/"))
        else:
            out.append((path, base + off * 4, size))
    return out


def copy(img, off, size, dest):
    img.f.seek(off)
    with open(dest, "wb") as o:
        while size:
            b = img.f.read(min(size, 1 << 22))
            if not b:
                raise SystemExit("image ended early")
            o.write(b)
            size -= len(b)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("out")
    ap.add_argument("--extract", nargs="*", default=[])
    a = ap.parse_args()
    img = Image(a.image)
    print("disc id", img.read(0, 6), "nkit marker", img.read(0x200, 8))
    if img.u32(0x18) != WII_MAGIC:
        raise SystemExit("no Wii magic")
    data = None
    for g, off, kind in partitions(img):
        start = off + img.u32(off + 0x2B8) * 4
        plain = img.u32(start + 0x18) == WII_MAGIC
        print("partition group %d at %#x type %d data at %#x plain=%s" % (g, off, kind, start, plain))
        if kind == 0:
            if not plain:
                raise SystemExit("data partition is encrypted; stopping (no keys are used)")
            data = start
    if data is None:
        raise SystemExit("no data partition")

    files = read_fst(img, data)
    os.makedirs(a.out, exist_ok=True)
    with open(os.path.join(a.out, "files.csv"), "w", newline="") as o:
        w = csv.writer(o)
        w.writerow(["path", "image_offset", "size", "first16_hex"])
        for path, off, size in files:
            head = img.read(off, min(16, size))
            w.writerow([path, "%#x" % off, size, head.hex()])
            print("%12d %#11x %s  %s %r" % (size, off, path, head[:8].hex(), head))
    print("files", len(files), "bytes", sum(f[2] for f in files))

    dol = data + img.u32(data + 0x420) * 4
    h = struct.unpack(">64I", img.read(dol, 256))
    size = max(h[i] + h[36 + i] for i in range(18))
    copy(img, dol, size, os.path.join(a.out, "main.dol"))
    print("main.dol at %#x size %d" % (dol, size))

    for want in a.extract:
        for path, off, size in files:
            if path.lower() == want.lower():
                copy(img, off, size, os.path.join(a.out, os.path.basename(path)))
                print("extracted", path)


if __name__ == "__main__":
    sys.exit(main())
