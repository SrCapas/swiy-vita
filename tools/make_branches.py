"""Which way the conditional branches of the converted code usually go, counted on the PC, for the compiler to lay the usual path out in a line.

    python make_branches.py join OUT MAP counts.txt [counts.txt ...]     MAP: map.txt of the counting build (Build-Ps2rc.ps1 -Count)
    python make_branches.py fit OUT BRANCHES GEN_PREP                    what still holds for this translation, for layout_apply.py --branches

join: each run weighs the same (its counts are scaled to one total). A branch seen fewer than MANY times says nothing sure: its share is drawn
towards a half. A label is called never reached (cold) only in a function that ran a lot, and never when all runs together saw too little of it.
fit: hooks may be new since (fn_X is then fn_X__guest) and functions may have changed: those whose number of branches differs are left out.
The numbers come from the game's own code running: the files stay in out\\, never in the repository.
"""
import collections
import os
import re
import sys

MANY, RAN = 32, 2000
DEF = re.compile(r"^void ((?:ov\d+_)?fn_[0-9a-f]{8}(?:__guest)?(?:__zbody)?(?:__stub)?)\(R5900Ctx \*c\)$")
LABEL = re.compile(r"^(L_[0-9a-f]{8}):;")


def join(out, mapping, files):
    b, l, total = {}, {}, collections.Counter()
    for ln in open(mapping):
        kind, i, fn, x = ln.split()
        if kind == "B":
            b[int(i)] = (fn, int(x))
            total[fn] += 1
        else:
            l[int(i)] = (fn, x)
    B, L = collections.defaultdict(lambda: [0.0, 0.0]), collections.Counter()
    raw = collections.Counter()
    runs = []
    for f in files:
        rows = [ln.split() for ln in open(f)]
        runs.append((rows, sum(int(r[2]) + int(r[3]) for r in rows if r[0] == "B")))
    mean = sum(n for _r, n in runs) / float(len(runs))
    for rows, n in runs:
        k = mean / n
        for r in rows:
            if r[0] == "B":
                x = B[int(r[1])]
                x[0] += k * int(r[2])
                x[1] += k * int(r[3])
                raw[b[int(r[1])][0]] = max(raw[b[int(r[1])][0]], int(r[2]) + int(r[3]))
            else:
                L[int(r[1])] += k * int(r[2])
                raw[l[int(r[1])][0]] = max(raw[l[int(r[1])][0]], int(r[2]))
    ln = []
    for fn, n in sorted(total.items()):
        if raw[fn]:
            ln.append("# N %s %d" % (fn, n))
    for i, (fn, k) in b.items():
        t, n = B.get(i, (0, 0))
        if t + n > 0:
            ln.append("B %s %d %d %d" % (fn, k, round(100 * (t + MANY / 2)), round(100 * (n + MANY / 2))))
    cold = 0
    for i, (fn, lab) in l.items():
        if raw[fn] >= RAN and not L[i]:
            ln.append("L %s %s 0" % (fn, lab))
            cold += 1
    open(out, "w", newline="\n").write("\n".join(ln) + "\n")
    print("make_branches: %d runs, %d functions that ran, %d of %d branches seen, %d labels never reached" % (
        len(files), len(raw), len(B), len(b), cold))


def fit(out, branches, prep):
    have = {}
    for f in sorted(os.listdir(prep)):
        if not f.endswith(".c"):
            continue
        cur = None
        for line in open(os.path.join(prep, f), encoding="ascii"):
            line = line.rstrip("\n")
            m = DEF.match(line)
            if m:
                cur = m.group(1)
                have[cur] = [0, set()]
            elif line == "}":
                cur = None
            elif cur:
                have[cur][0] += line.count("if (t_)")
                m = LABEL.match(line)
                if m:
                    have[cur][1].add(m.group(1))
    name, gone, ln, used = {}, 0, [], set()
    for row in open(branches):
        r = row.split()
        if r[0] == "#":
            fn, n = r[2], int(r[3])
            for q in (fn, fn + "__guest", fn.replace("__guest", "")):
                if q in have and have[q][0] == n:
                    name[fn] = q
                    break
            else:
                gone += 1
        elif r[1] in name and (r[0] == "B" or r[2] in have[name[r[1]]][1]):
            used.add(r[1])
            ln.append(" ".join([r[0], name[r[1]]] + r[2:]))
    text = "\n".join(ln) + "\n"
    if not os.path.exists(out) or open(out).read() != text:
        open(out, "w", newline="\n").write(text)
    print("make_branches: %d functions, %d no longer the same and left out" % (len(used), gone))


if __name__ == "__main__":
    if sys.argv[1] == "join":
        join(sys.argv[2], sys.argv[3], sys.argv[4:])
    else:
        fit(*sys.argv[2:5])