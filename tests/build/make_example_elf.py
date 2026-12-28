"""Assembles the PS2RC example program (games/example/src/example.S) without a MIPS toolchain: just the instructions and
directives that file uses, laid out as its example.ld says.

    python make_example_elf.py <core checkout> <out dir>      -> <out>/disc/EXAMPLE.ELF, <out>/discmap.txt

Any instruction or directive it does not know is an error."""
import os
import re
import struct
import sys

BASE = {".text": 0x00100000, ".text.frame": 0x00100E00, ".text.lib": 0x00100F00, ".data": 0x00108000}
END, FILE_END = 0x0010A000, 0x00109000


def reg(s):
    m = re.fullmatch(r"\$(\d+)", s.strip())
    assert m and int(m.group(1)) < 32, s
    return int(m.group(1))


def main(core, out):
    src = open(os.path.join(core, "games", "example", "src", "example.S"), encoding="utf-8").read()
    data = {"start": bytearray(), ".text": bytearray(), ".text.frame": bytearray(), ".text.lib": bytearray(), ".data": bytearray()}
    syms, local, fix, cur = {}, [], [], None               # local: (number, section, offset)
    for ln in src.split("\n"):
        ln = re.sub(r"#(?=([^\"]*\"[^\"]*\")*[^\"]*$).*", "", ln).strip()
        m = re.match(r"(\w+):\s*(.*)$", ln)
        if m:
            if m.group(1).isdigit():
                local.append((m.group(1), cur, len(data[cur])))
            else:
                assert m.group(1) not in syms, m.group(1)
                syms[m.group(1)] = (cur, len(data[cur]))
            ln = m.group(2).strip()
        if not ln:
            continue
        op, _, rest = ln.partition("\t")
        if " " in op:
            op, _, r2 = ln.partition(" ")
            rest = r2
        rest = rest.strip()
        d = data[cur] if cur else None
        if op in (".set", ".globl", ".ent", ".end"):
            continue
        if op == ".section":
            cur = {".text.start": "start"}.get(rest.split(",")[0], rest.split(",")[0])
            assert cur in data, cur
        elif op in (".text", ".data"):
            cur = op
        elif op == ".align":
            d.extend(b"\0" * (-len(d) % (1 << int(rest))))
        elif op == ".space":
            d.extend(b"\0" * int(rest, 0))
        elif op == ".word":
            for x in rest.split(","):
                d.extend(struct.pack("<I", int(x, 0)))
        elif op in (".ascii", ".asciz"):
            d.extend(rest[1:-1].encode("ascii").decode("unicode_escape").encode("ascii") + (b"\0" if op == ".asciz" else b""))
        else:
            assert not op.startswith("."), ln
            fix.append((cur, len(d), op, [x.strip() for x in rest.split(",")] if rest else []))
            d.extend(b"\0\0\0\0")
    base = dict(BASE, start=BASE[".text"])
    base[".text"] += len(data["start"])
    addr = {k: base[s] + o for k, (s, o) in syms.items()}
    addr["_gp"], addr["_end"] = BASE[".data"] + 0x7FF0, END

    def value(s):
        m = re.fullmatch(r"%(hi|lo)\((\w+)\)", s)
        if m:
            a = addr[m.group(2)]
            return ((a + 0x8000) >> 16) & 0xFFFF if m.group(1) == "hi" else a & 0xFFFF
        m = re.fullmatch(r"(\w+) - (\w+)", s)
        return addr[m.group(1)] - addr[m.group(2)] if m else int(s, 0)

    def target(s, sec, off):
        m = re.fullmatch(r"(\d+)([bf])", s)
        if not m:
            return addr[s]
        c = [o for n, q, o in local if n == m.group(1) and q == sec and (o <= off if m.group(2) == "b" else o > off)]
        return base[sec] + (max(c) if m.group(2) == "b" else min(c))

    R3 = {"addu": 0x21, "subu": 0x23, "nor": 0x27}
    IMM = {"addiu": 9, "slti": 10, "andi": 12, "ori": 13}
    MEM = {"lq": 30, "sq": 31, "lb": 32, "lw": 35, "lbu": 36, "sb": 40, "sw": 43, "ld": 55, "sd": 63}
    for sec, off, op, a in fix:
        pc = base[sec] + off
        if op == "nop":
            w = 0
        elif op == "syscall":
            w = 12
        elif op == "move":                                   # daddu rd, rs, $0
            w = reg(a[1]) << 21 | reg(a[0]) << 11 | 0x2D
        elif op == "jr":
            w = reg(a[0]) << 21 | 8
        elif op == "jal":
            w = 3 << 26 | (addr[a[0]] >> 2) & 0x3FFFFFF
        elif op in ("beq", "bne"):
            w = (4 if op == "beq" else 5) << 26 | reg(a[0]) << 21 | reg(a[1]) << 16 | ((target(a[2], sec, off) - pc - 4) >> 2) & 0xFFFF
        elif op in ("sll", "srl"):
            w = reg(a[1]) << 16 | reg(a[0]) << 11 | int(a[2], 0) << 6 | (0 if op == "sll" else 2)
        elif op == "lui":
            w = 15 << 26 | reg(a[0]) << 16 | value(a[1])
        elif op == "mult":                                   # R5900: rd = LO
            w = reg(a[1]) << 21 | reg(a[2]) << 16 | reg(a[0]) << 11 | 0x18
        elif op == "paddw":
            w = 28 << 26 | reg(a[1]) << 21 | reg(a[2]) << 16 | reg(a[0]) << 11 | 8
        elif op in R3:
            w = reg(a[1]) << 21 | reg(a[2]) << 16 | reg(a[0]) << 11 | R3[op]
        elif op in IMM:
            v = value(a[2])
            assert -0x8000 <= v <= 0xFFFF
            w = IMM[op] << 26 | reg(a[1]) << 21 | reg(a[0]) << 16 | v & 0xFFFF
        elif op in MEM:
            m = re.fullmatch(r"(.+)\((\$\d+)\)", a[1])
            w = MEM[op] << 26 | reg(m.group(2)) << 21 | reg(a[0]) << 16 | value(m.group(1)) & 0xFFFF
        else:
            sys.exit("unknown instruction %s %s" % (op, a))
        struct.pack_into("<I", data[sec], off, w)
    img = bytearray(FILE_END - BASE[".text"])
    for s, d in data.items():
        o = base[s] - BASE[".text"]
        assert not any(img[o:o + len(d)]) and o + len(d) <= len(img)
        img[o:o + len(d)] = d
    eh = b"\x7fELF\1\1\1" + b"\0" * 9 + struct.pack("<HHIIIIIHHHHHH", 2, 8, 1, addr["_start"], 52, 0, 0x20924001, 52, 32, 1, 40, 0, 0)
    ph = struct.pack("<8I", 1, 0x1000, BASE[".text"], BASE[".text"], len(img), END - BASE[".text"], 7, 0x1000)
    elf = (eh + ph).ljust(0x1000, b"\0") + bytes(img)
    os.makedirs(os.path.join(out, "disc"), exist_ok=True)
    open(os.path.join(out, "disc", "EXAMPLE.ELF"), "wb").write(elf)
    open(os.path.join(out, "discmap.txt"), "w", newline="\n").write("24 %d EXAMPLE.ELF EXAMPLE.ELF\n" % len(elf))
    # the addresses the pack's hooks.def gives (the check of build_elf.sh)
    want = {"write": 0x00100F00, "DelayThread": 0x00100F08, "Exit": 0x00100F10, "frame": 0x00100E00}
    assert all(addr[k] == v for k, v in want.items()), {k: hex(addr[k]) for k in want}
    print("EXAMPLE.ELF: %d instructions, entry %08x, hooks.def addresses match" % (len(fix), addr["_start"]))


main(sys.argv[1], sys.argv[2])
