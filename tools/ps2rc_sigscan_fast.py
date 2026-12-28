"""Mesma busca de ps2rc_sigscan.py, em paralelo e com um descarte exato antes do hash.

O descarte nao muda o resultado: numa assinatura com realocacao R_MIPS_26 a palavra tem de ser j/jal, e numa HI16 tem
de ser lui; se nao for, o hash nunca bateria. Os trechos so com zeros tambem saem.

uso: python ps2rc_sigscan_fast.py <PS2RC> <ELF> <sce_symbol_database_data.h> <saida.json> [processos]
"""
import collections
import json
import multiprocessing as mp
import os
import struct
import sys

sys.path[:0] = [sys.argv[1], os.path.join(sys.argv[1], "tools", "ps2elf")]
import sce_sigscan as S  # noqa: E402
from ps2rc.image import load_elf  # noqa: E402

G = {}


def init(elf, header):
    groups = collections.defaultdict(lambda: collections.defaultdict(set))
    for s in S.load_db(header):
        groups[(s["size"], tuple(s["rel"]))][s["hash"]].add((s["lib"], s["name"]))
    pats = []
    for (size, rel), hashes in groups.items():
        ops = [(o, (2, 3) if t == "MIPS_26" else (15,)) for o, t in rel if t in ("MIPS_26", "MIPS_HI16")]
        pats.append((size, rel, ops, hashes))
    G["pats"] = pats
    G["segs"] = [(s.vaddr, s.data[:s.filesz]) for s in load_elf(elf).segments]


def work(job):
    seg, addrs = job
    base, blob = G["segs"][seg]
    n = len(blob) // 4
    ws = struct.unpack("<%dI" % n, blob[:n * 4])
    found = []
    for a in addrs:
        off = a - base
        i0 = off >> 2
        if i0 >= n or not ws[i0]:
            continue
        hits = {}
        for size, rel, ops, hashes in G["pats"]:
            if off + size > len(blob):
                continue
            if any(o & 3 == 0 and (ws[i0 + (o >> 2)] >> 26) not in ok for o, ok in ops if o + 4 <= size):
                continue
            h = S.sha_masked(blob, off, {"size": size, "rel": rel})
            for key in hashes.get(h, ()):
                hits[key] = max(size, hits.get(key, 0))
        if hits:
            (lib, name), size = max(hits.items(), key=lambda kv: kv[1])
            r = {"addr": "%08x" % a, "lib": lib, "name": name, "size": size, "where": "%08x" % base}
            if len(hits) > 1:
                r["ambiguous"] = sorted("%s:%s" % k for k in hits)
            found.append(r)
    return found


def main():
    elf, header, out = sys.argv[2:5]
    jobs = []
    for i, s in enumerate(load_elf(elf).segments):
        c = S.candidates(s.data[:s.filesz], s.vaddr)
        jobs += [(i, c[k:k + 200]) for k in range(0, len(c), 200)]
    with mp.Pool(int(sys.argv[5]) if len(sys.argv) > 5 else 4, init, (elf, header)) as pool:
        found = [f for part in pool.imap(work, jobs) for f in part]
    json.dump(found, open(out, "w"), indent=1)
    print("total", len(found), "ambiguas", sum("ambiguous" in f for f in found))
    print(collections.Counter(f["where"] for f in found))
    print(collections.Counter(f["lib"] for f in found).most_common(40))


if __name__ == "__main__":
    main()
