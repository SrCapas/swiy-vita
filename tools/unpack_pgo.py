"""The profile a Vita build recorded (pgo-a.bin / pgo-b.bin, tools/profile-vita/scar_pgo.c) -> one .gcda a unit, for -fprofile-use.

    python unpack_pgo.py OBJ_GEN_DIR pgo.bin [pgo.bin ...]      the newest whole file (END1) wins; the others are only spares

Prints the file used and how many units. Only counters and checksums, no code of the game; the files stay in out\\ all the same.
"""
import os
import struct
import sys


def read(p):
    d = open(p, "rb").read()
    if d[:4] != b"PGO1":
        return None
    o, r = 4, {}
    while d[o:o + 4] != b"END1":
        if o + 4 > len(d):
            return None
        n, = struct.unpack_from("<I", d, o)
        name = d[o + 4:o + 4 + n].decode("utf-8", "replace").replace("\\", "/").split("/")[-1]
        o += 4 + n
        if n > 1024 or o + 4 > len(d):
            return None
        n, = struct.unpack_from("<I", d, o)
        o += 4
        if o + n > len(d) or d[o:o + 4] != b"adcg":
            return None
        r[name] = d[o:o + n]
        o += n
    return r


best = None
for p in sorted(sys.argv[2:], key=os.path.getmtime, reverse=True):
    best = read(p)
    if best:
        break
    print("unpack_pgo: %s is not whole" % p)
if not best:
    sys.exit("unpack_pgo: no whole profile")
os.makedirs(sys.argv[1], exist_ok=True)
for name, d in best.items():
    q = os.path.join(sys.argv[1], name)
    if not os.path.exists(q) or open(q, "rb").read() != d:
        open(q, "wb").write(d)
print("unpack_pgo: %s: %d units" % (os.path.basename(p), len(best)))