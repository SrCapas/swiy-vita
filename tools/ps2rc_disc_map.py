"""Disc map for the PS2RC runtime (hle/core/hle_disc.c) from the player's own ISO.

Writes to OUT:
    discmap.txt     "lsn size ISO_PATH rel/path" lines
    iso_meta.bin    the image's own sectors 0 .. first file - 1 (volume descriptor, path tables, directories)
    disc/           the small files (boot program, SYSTEM.CNF, IRX, IOPRP), extracted

Layout: the entry at sector 0 is the whole image ("0 <bytes> DISC.ISO DISC.ISO"). A file larger than --inline-from
keeps its own line, so it is found by name, but names DISC.ISO as its file: hle_disc.c (with core-edits/iop.json)
reads it at its sector inside the image, through the image's single handle. The image itself is never copied, linked
or changed: on the PC pass --disc-override "DISC.ISO=<the .iso>", on the Vita put it at <data dir>/disc/DISC.ISO.

    python ps2rc_disc_map.py --core CORE --iso GAME.iso --out OUT [--inline-from BYTES] [--verify-only]
"""
import argparse
import os
import random
import sys

SECTOR = 2048
WHOLE = "DISC.ISO"


def die(msg):
    sys.exit("ps2rc_disc_map: ERROR: " + msg)


class Map:
    """discmap.txt + iso_meta.bin with the reading rules of hle_disc.c."""

    def __init__(self, out, iso_path):
        self.iso_path = iso_path
        self.disc = os.path.join(out, "disc")
        self.rows = []
        with open(os.path.join(out, "discmap.txt"), encoding="ascii") as fh:
            for line in fh:
                a = line.split()
                if len(a) != 4 or len(a[2]) > 95 or len(a[3]) > 95:
                    die("discmap.txt: bad line %r" % line)
                self.rows.append((int(a[0]), int(a[1]), a[2], a[3]))
        self.rows.sort()
        with open(os.path.join(out, "iso_meta.bin"), "rb") as fh:
            self.meta = fh.read()
        self.whole = next((r for r in self.rows if r[0] == 0), None)
        self.h = {}

    def _pread(self, row, off, n):
        inside = self.whole is not None and row[3] == self.whole[3]
        path = self.iso_path if inside else os.path.join(self.disc, *row[3].split("/"))
        if path not in self.h:
            self.h[path] = open(path, "rb")
        h = self.h[path]
        h.seek((row[0] * SECTOR if inside else 0) + off)
        n = min(n, row[1] - off)
        b = h.read(n)
        if len(b) != n:
            die("%s is shorter than the map says" % path)
        return b

    def sector(self, lsn):
        if lsn < len(self.meta) // SECTOR:
            return self.meta[lsn * SECTOR:(lsn + 1) * SECTOR], "iso_meta.bin"
        best = None
        for r in self.rows:
            if r[0] <= lsn:
                best = r
        if best is None or lsn >= best[0] + max(1, (best[1] + SECTOR - 1) // SECTOR):
            best = self.whole
        if best is None:
            die("sector %d is not mapped" % lsn)
        return self._pread(best, (lsn - best[0]) * SECTOR, SECTOR).ljust(SECTOR, b"\0"), best[2]

    def close(self):
        for h in self.h.values():
            h.close()


def verify(out, iso_path, samples):
    """Read sectors through the map and compare them with the image: every sector of the metadata and of the extracted
    files, first / last sectors of the big ones, the gaps between files, and random sectors."""
    m = Map(out, iso_path)
    total = os.path.getsize(iso_path) // SECTOR
    want = set(range(len(m.meta) // SECTOR))
    prev = len(m.meta) // SECTOR
    for lsn, size, iso, rel in m.rows:
        if lsn == 0:
            continue
        n = max(1, (size + SECTOR - 1) // SECTOR)
        want.update(range(prev, min(lsn, prev + 4)))
        want.update(range(lsn, lsn + n) if rel != WHOLE else
                    list(range(lsn, lsn + 4)) + list(range(lsn + n - 4, lsn + n)))
        prev = lsn + n
    want.update(range(prev, min(total, prev + 4)))
    want.add(total - 1)
    rnd = random.Random(21111)
    want.update(rnd.randrange(total) for _ in range(samples))
    bad, tails, by = [], 0, {}
    with open(iso_path, "rb") as iso:
        for lsn in sorted(want):
            got, src = m.sector(lsn)
            iso.seek(lsn * SECTOR)
            ref = iso.read(SECTOR)
            by[src] = by.get(src, 0) + 1
            if got != ref:
                row = next(r for r in m.rows if r[2] == src) if src != "iso_meta.bin" else None
                used = row[1] - (lsn - row[0]) * SECTOR if row else SECTOR
                if used < SECTOR and got[:used] == ref[:used]:
                    tails += 1                       # non-zero padding after the file's last byte: not file data
                else:
                    bad.append((lsn, src))
    m.close()
    for src in sorted(by):
        print("  %-22s %6d sectors read" % (src, by[src]))
    print("verify: %d sectors compared, %d differ, %d last sectors with other padding after the file's end"
          % (len(want), len(bad), tails))
    if bad:
        die("sectors differ: %s" % bad[:10])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--core", required=True, help="the PS2RC core (its ps2rc package reads the image)")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--inline-from", type=int, default=16 << 20, help="files of at least this size stay in the image")
    ap.add_argument("--samples", type=int, default=4000)
    ap.add_argument("--verify-only", action="store_true")
    a = ap.parse_args()
    sys.dont_write_bytecode = True                   # the core folder stays as it is
    sys.path.insert(0, a.core)
    from ps2rc.convert import disc as discmod
    if not a.verify_only:
        d = discmod.open_disc(a.iso)
        if d.kind != "iso" or d.iso.raw:
            die("a plain 2048-byte-sector .iso is needed (files are read in place)")
        if d.iso.image_size % SECTOR or d.iso.image_size >= 1 << 32:
            die("image size %d: not whole sectors, or over the 32-bit size field of the map" % d.iso.image_size)
        rows = ["0 %d %s %s" % (d.iso.image_size, WHOLE, WHOLE)]
        kept = 0
        for f in d.files:
            if f.lsn == 0 or f.iso.upper() == WHOLE:
                die("file %s collides with the whole-image entry" % f.iso)
            if len(d._entries[f.iso].extents) != 1:
                die("file %s has several extents" % f.iso)
            iso = f.iso.upper()
            if len(iso) > 95 or any(ch.isspace() for ch in iso + f.rel):
                die("file name %r does not fit the map format" % f.iso)
            if f.size >= a.inline_from:
                rows.append("%d %d %s %s" % (f.lsn, f.size, iso, WHOLE))
            else:
                rows.append("%d %d %s %s" % (f.lsn, f.size, iso, f.rel))
                d.copy_to(f, os.path.join(a.out, "disc", *f.rel.split("/")))
                kept += f.size
        os.makedirs(a.out, exist_ok=True)
        with open(os.path.join(a.out, "discmap.txt"), "w", encoding="ascii", newline="\n") as fh:
            fh.write("\n".join(rows) + "\n")
        meta = discmod.iso_meta(d, "real")
        with open(os.path.join(a.out, "iso_meta.bin"), "wb") as fh:
            fh.write(meta)
        d.close()
        print("discmap.txt: %d entries, iso_meta.bin: sectors 0-%d, extracted: %d bytes"
              % (len(rows), len(meta) // SECTOR - 1, kept))
    verify(a.out, a.iso, a.samples)


if __name__ == "__main__":
    main()
