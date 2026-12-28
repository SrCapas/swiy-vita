"""Tests of the memory card: the game's sequence of calls for saving, saving over, loading and for the saves of earlier versions.

    python run_tests.py [PS2RC folder] [--stock]
        --stock: the core without the pack's core-edits; every mode that counts files must fail

The core's hle_memcard.c, with every edit of ps2rc-pack/.../core-edits for it (each exactly once, as the build), and the core's own test helpers.
No game data. On Windows: the gcc of toolchain/w64devkit. Everything goes to out/ps2rc/memcard-test."""
import json
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.dirname(os.path.dirname(HERE))
args = [a for a in sys.argv[1:] if a != "--stock"]
STOCK = "--stock" in sys.argv
CORE = os.path.abspath(args[0]) if args else os.path.join(R, "third_party", "ffxii-vita-ref", "PS2RC-Vita-custom")
OUT = os.path.join(R, "out", "ps2rc", "memcard-test")
EDITS = os.path.join(R, "ps2rc-pack", "SLUS-21111_v1.00", "core-edits")
FILE = "hle/core/hle_memcard.c"
own = os.path.join(R, "toolchain", "w64devkit", "bin", "gcc.exe")
GCC = own if os.path.exists(own) else "gcc"
env = dict(os.environ, PATH=os.path.dirname(own) + os.pathsep + os.environ["PATH"])

shutil.rmtree(OUT, ignore_errors=True)
os.makedirs(OUT)
text = open(os.path.join(CORE, *FILE.split("/")), encoding="utf-8", newline="").read().replace("\r\n", "\n")
for name in [] if STOCK else sorted(os.listdir(EDITS)):
    for e in json.load(open(os.path.join(EDITS, name), encoding="utf-8")) if name.endswith(".json") else []:
        if e["file"] == FILE:
            if text.count(e["old"]) != 1:
                sys.exit("FAILED: %s: the text to change is there %d times" % (name, text.count(e["old"])))
            text = text.replace(e["old"], e["new"])
card = os.path.join(OUT, "hle_memcard.c")
open(card, "w", encoding="utf-8", newline="\n").write(text)
exe = os.path.join(OUT, "card_test.exe")
inc = ["-I" + os.path.join(CORE, *d.split("/")) for d in ("hle/core", "runtime", "tests/memcard")]
if os.name == "nt":
    inc += ["-I" + os.path.join(R, "src", "win", "include")]
p = subprocess.run([GCC, "-O1", "-g", "-std=gnu11", "-Wall", "-Wno-unused-function", "-Wno-parentheses", "-Wno-format-truncation", *inc, os.path.join(HERE, "card_test.c"),
                    card, os.path.join(CORE, "hle", "host", "hle_mcfs_host.c"), "-o", exe], env=env, capture_output=True, text=True, errors="replace")
if p.returncode:
    sys.exit("FAILED: gcc\n" + p.stderr[-4000:])
print(p.stderr, end="")
bad = 0
for mode in ("save", "load", "old", "partial", "other"):
    folder = os.path.join(OUT, "card-" + ("save" if mode == "load" else mode))
    p = subprocess.run([exe, mode, folder], env=env, capture_output=True, text=True, errors="replace")
    good = not p.returncode and "PASS " + mode in p.stdout
    bad += not good
    print("%-8s %s" % (mode, "ok" if good else "FAILED (%d)\n%s" % (p.returncode, p.stdout[-1200:])))
sys.exit("%d of 5 failed" % bad if bad else 0)
