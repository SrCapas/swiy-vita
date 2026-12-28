"""Extrai da imagem do disco os blocos de codigo MWo3 (Metrowerks) ligados as janelas deste executavel.

uso: python ps2rc_extract_overlays.py <PS2RC> <ELF> <ISO> <pasta de saida>
So aceita um bloco se o endereco e o tamanho em memoria baterem com a janela do ELF.
"""
import hashlib
import mmap
import os
import re
import struct
import sys

sys.path.insert(0, sys.argv[1])
from ps2rc.image import load_elf  # noqa: E402


def main():
    img = load_elf(sys.argv[2])
    out = sys.argv[4]
    os.makedirs(out, exist_ok=True)
    slots = {s.memsz: s for s in img.overlay_slots}          # os numeros do disco (6 a 11) nao sao os do ELF
    if len(slots) != len(img.overlay_slots):
        sys.exit("janelas com tamanhos repetidos")
    print("janelas:", ["%d@%08x+%x" % (s.index, s.vaddr, s.memsz) for s in slots.values()])
    found, other = {}, 0
    with open(sys.argv[3], "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        for hit in re.finditer(b"MWo3", m):
            p = hit.start()
            head = m[p:p + 64]
            ov, load, text, data, bss = struct.unpack_from("<5I", head, 4)
            size = 64 + text + data + bss
            s = slots.get(size)
            if s is None or load != s.vaddr:
                other += 1
                continue
            raw = m[p:p + 64 + text + data]
            name = head[32:].split(b"\0")[0].decode("ascii", "replace")
            found.setdefault(size, {}).setdefault(raw, []).append((p, name, ov))
    print("blocos de outras ligacoes ignorados:", other)
    for size in slots:
        variants = found.get(size, {})
        if len(variants) != 1:
            sys.exit("janela %x: %d conteudos diferentes, esperado 1" % (size, len(variants)))
        raw, where = next(iter(variants.items()))
        ov = where[0][2]
        path = os.path.join(out, "ov%d.bin" % ov)
        with open(path, "wb") as f:
            f.write(raw)
        print("ov%d %-22s %6d bytes copias=%d iso=0x%x sha1=%s" % (
            ov, where[0][1], len(raw), len(where), where[0][0], hashlib.sha1(raw).hexdigest()[:12]))


main()
