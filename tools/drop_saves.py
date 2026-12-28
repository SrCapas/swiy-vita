"""Takes out of the converted code the stores nobody reads: a PS2 function first saves the registers it is going to use (s0 to s7, fp, ra) on the
game's stack and takes them back at its end. Here every function has them in variables of its own, and the translator already left the taking back
out; the saving, 16 bytes each at the start of nearly every function, stayed.

    python drop_saves.py GEN_DIR [--count]       changes main_*.c and ov*_*.c in place; --count: leaves a counter in the place of each store

A save goes only if, in the whole function:
  - it is a store of one of those registers (f20 to f31 too), not given a new value yet, through the stack pointer, before the first label, call or
    branch;
  - no other access through the stack pointer touches its bytes, and none has an offset that is not a plain number;
  - no address inside its bytes is made from the stack pointer;
  - the stack pointer changes once at the start and only at the ends otherwise.
What is left on the game's stack below is then different from before: only a function that reads its variables before writing them would see it.
"""
import glob
import os
import re
import sys

START = re.compile(r"^(?:extern inline |__attribute__\(\(cold\)\) )*void ((?:ov\d+_)?fn_[0-9a-f]{8}(?:__guest)?)\(R5900Ctx \*c\)\s*$")
SP = r"\(uint32_t\)(?:\(\(uint64_t\)\(int64_t\)r29\)|r29)"
QUAD = re.compile(r"^    \{ R5900Reg128 q_; q_\.d\[0\] = \(\(uint64_t\)\(int64_t\)r(1[6-9]|2[0-3]|30)\); q_\.d\[1\] = h\1; rmb_sq\(m_, " + SP + r", (-?\d+), &q_\); \}$")
QUAD2 = re.compile(r"^    \{ R5900Reg128 q_; q_\.d\[0\] = r(1[6-9]|2[0-3]|30); q_\.d\[1\] = h\1; rmb_sq\(m_, " + SP + r", (-?\d+), &q_\); \}$")
RA = re.compile(r"^    rmb_sd\(m_, " + SP + r", (-?\d+), (?:\(\(uint64_t\)\(int64_t\)r31\)|r31)\);$")
FLOAT = re.compile(r"^    rmb_sw\(m_, " + SP + r", (-?\d+), (f(?:2[0-9]|3[01]))\);$")
# taking them back right before an end that hands none of them on: the translator's own leftovers
BACK = (re.compile(r"^    (r31) = (?:\(int32_t\)\()?rmb_ld\(m_, " + SP + r", -?\d+\)\)?;$"),
        re.compile(r"^    \{ R5900Reg128 q_; rmb_lq\(m_, " + SP + r", -?\d+, &q_\); (r(?:1[6-9]|2[0-3]|30)) = (?:\(int32_t\)\(q_\.d\[0\]\)|q_\.d\[0\]); h\d+ = q_\.d\[1\]; \}$"),
        re.compile(r"^    (f(?:2[0-9]|3[01])) = rmb_lw\(m_, " + SP + r", -?\d+\);$"))
END = re.compile(r"\breturn;\s*$")
ACCESS = re.compile(r"\b(rmb?_[a-z0-9]+)\(m_, ([^,;]*\br29\b[^,;]*), ([^,;)]+)")
SIZE = {"b": 1, "h": 2, "w": 4, "d": 8, "q": 16}
MADE = re.compile(r"\(uint32_t\)(?:\(\(uint64_t\)\(int64_t\)r29\)|r29) \+ \(uint32_t\)(?:\(uint64_t\)\(int64_t\))?(-?\d+)")
STOP = re.compile(r"goto |^L_|\bfn_[0-9a-f]{8}|rc_dispatch|\breturn\b|hle_|rt_")


def spans(body, skip):
    """bytes of the stack touched by all but line skip; None: not known"""
    out = []
    for k, line in enumerate(body):
        if k == skip or "r29" not in line:
            continue
        rest = line
        for m in ACCESS.finditer(line):
            if not re.fullmatch(SP, m[2].strip()):
                return None
            try:
                o = int(m[3])
            except ValueError:
                return None
            name = m[1].split("_", 1)[1]
            if name in ("lwl", "lwr", "swl", "swr", "ldl", "ldr", "sdl", "sdr"):
                out.append((o - 8, o + 16))
            else:
                n = SIZE.get(name.rstrip("u")[-1])
                if n is None:
                    return None
                out.append((o, o + n))
            rest = rest.replace(m[0], "", 1)
        if re.search(r"\br29 = \(int32_t\)\(SX32\(\(uint32_t\)\(\(uint64_t\)\(int64_t\)r29\) \+ \(uint32_t\)-?\d+\)\);", rest):   # the frame made or given back
            rest = re.sub(r"\br29 = \(int32_t\)\(SX32\([^;]*;", "", rest)
        for m in MADE.finditer(rest):
            out.append((int(m[1]), int(m[1]) + 1))
        rest = MADE.sub("", rest)
        rest = re.sub(r"c->r\[29\]\.\w+(\[0\])? = \(uint(32|64)_t\)(\(int64_t\))?r29;|\br29 = \(int32_t\)c->r\[29\]\.\w+(\[0\])?[;,]?|if \(r29 & 15\)[^;]*;", "", rest)
        if re.search(r"\br29\b", rest):                                  # moved to another register, compared ..: its whole frame may be read
            return None
    return out


def function(body, count):
    n = 0
    for e in range(3, len(body)):
        if END.search(body[e]):
            k = e - 1
            while k > 2:
                m = next((q.match(body[k]) for q in BACK if q.match(body[k])), None)
                if m:
                    name = "c->r[%s]" % m[1][1:] if m[1][0] == "r" else "c->fpr[%s]" % m[1][1:]
                    if name in body[e] or re.search(r"\b%s\b" % m[1], body[e]):
                        break
                    body[k] = "    ;"
                elif body[k].strip(" ;"):
                    break
                k -= 1
    end = next((k for k in range(2, len(body)) if STOP.search(body[k]) and not body[k].lstrip().startswith(("uint", "int", "const"))), len(body))
    for k in range(2, end):
        m = QUAD.match(body[k]) or QUAD2.match(body[k])
        size = 16
        if not m:
            m, size = RA.match(body[k]), 8
            name = "r31"
            if not m:
                m, size = FLOAT.match(body[k]), 4
                if not m:
                    continue
                name = m[2]
            o = int(m[1])
        else:
            name, o = "r" + m[1], int(m[2])
        if any(re.search(r"\b%s = " % name, x) for x in body[2:k] if not x.lstrip().startswith(("uint", "int"))):
            continue
        s = spans(body, k)
        if s is None:
            break
        if any(a < o + size and b > o for a, b in s):
            continue
        body[k] = "    rt_saves++;" if count else "    ;"
        n += 1
    return n


def main():
    count = "--count" in sys.argv
    total = seen = changed = 0
    for p in sorted(glob.glob(os.path.join(sys.argv[1], "*.c"))):
        if not re.match(r"(main|ov\d+)_", os.path.basename(p)):
            continue
        with open(p, encoding="utf-8", newline="") as f:
            text = f.read()
        eol = "\r\n" if "\r\n" in text else "\n"
        lines = text.split(eol)
        i = here = 0
        while i < len(lines):
            if START.match(lines[i]):
                j = i
                while lines[j] != "}":
                    j += 1
                body = lines[i:j + 1]
                seen += 1
                n = function(body, count)
                if n:
                    lines[i:j + 1] = body
                    here += n
                    changed += 1
                i = j
            i += 1
        if here:
            with open(p, "w", encoding="utf-8", newline="") as f:
                f.write(("extern unsigned long long rt_saves;" + eol if count else "") + eol.join(lines))
            total += here
    print("drop_saves: %d stores taken out of %d of %d functions" % (total, changed, seen))


main()