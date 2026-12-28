"""Tests of the engine glue: fibers, alarms, VU0 instructions, overlays, pad, suspended DMA, frame pacing.

    python run_tests.py [--stock | --all-edits]
        --stock: the DMA and pad tests on the core without core-edits (they must fail)
        --all-edits: every core-edits/*.json of the pack, not only engine.json

The core (a scratch copy with core-edits/engine.json applied, each edit exactly once), the game's own fiber, lock and
MFIFO functions (translated here, only those) and src/scar_*.c are built with the PC gcc and the Windows layer
(src/win), then run. Everything goes to out/ps2rc/engine-test."""
import json
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(R, "tools"))
import ps2rc_translate as P  # noqa: E402

P._core_on_path()
P.install()
CORE = P._core_dir()
sys.path.append(os.path.join(CORE, "tests"))
STOCK, ALL = "--stock" in sys.argv, "--all-edits" in sys.argv
OUT = os.path.join(R, "out", "ps2rc", "engine-test")
W = os.path.join(OUT, "stock" if STOCK else "all" if ALL else "edited")
GCC = os.path.join(R, "toolchain", "w64devkit", "bin", "gcc.exe")
GAME = [0x762910, 0x762A40, 0x762AB0, 0x762BE0, 0x762CF0, 0x762DA0, 0x72DA10, 0x736B60, 0x736BB8, 0x72DB60, 0x72DB40,
        0x72D900, 0x72D910, 0x632A80, 0x632AF0, 0x633020, 0x633180, 0x6332C0]
HOOKS = {0x762AB0: "scar_fiber_switch", 0x762A40: "scar_fiber_destroy", 0x645EA0: "scar_swap_buffers"}


def run(cmd, **kw):
    env = dict(os.environ, PATH=os.path.dirname(GCC) + os.pathsep + os.environ["PATH"], PYTHONDONTWRITEBYTECODE="1")
    p = subprocess.run(cmd, capture_output=True, text=True, errors="replace", env=env, **kw)
    if p.returncode:
        sys.exit("FAILED (%d): %s\n%s%s" % (p.returncode, " ".join(cmd)[:300], p.stdout[-3000:], p.stderr[-5000:]))
    return p.stdout + p.stderr


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write(text)


def copy_core():
    shutil.copytree(os.path.join(CORE, "hle", "core"), os.path.join(W, "core", "hle", "core"))
    if STOCK:
        return
    d = os.path.join(R, "ps2rc-pack", "SLUS-21111_v1.00", "core-edits")
    names = sorted(f for f in os.listdir(d) if f.endswith(".json")) if ALL else ["engine.json"]
    for e in [e for f in names for e in json.load(open(os.path.join(d, f), encoding="utf-8"))]:
        if not e["file"].startswith("hle/core/"):              # the Windows host and the header generator are not part of this test
            print("not used by this test: edit of", e["file"])
            continue
        path = os.path.join(W, "core", *e["file"].split("/"))
        text = open(path, encoding="utf-8", newline="").read().replace("\r\n", "\n")
        if text.count(e["old"]) != 1:
            sys.exit("core edit of %s: old text found %d times:\n%s" % (e["file"], text.count(e["old"]), e["old"]))
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text.replace(e["old"], e["new"]))
    print("core edits of %s: each applied once" % ", ".join(names))


def vi_program(variant):
    """VU0 integer and window instructions: one function each, inputs in vi1 / vi2, result in vi3 (see test_engine.c)."""
    from ps2rc.analysis.functions import discover_functions
    from ps2rc.analysis.width import argument_livein, narrowing_plan
    from ps2rc.backend_c import emit_program
    from ps2rc.r5900.decode import decode
    from r5900_enc import NOP, RA, image, jr

    def op(funct, fd, fs, ft):
        return 0x4A000000 | ft << 16 | fs << 11 | fd << 6 | funct

    def special2(code, fs, ft, dest=15):
        return 0x4A000000 | dest << 21 | ft << 16 | fs << 11 | (code >> 2) << 6 | 0x3C | code & 3
    words = {"viadd": op(0x30, 3, 1, 2), "visub": op(0x31, 3, 1, 2), "viaddi": op(0x32, 0x1D, 1, 3),   # imm5 = -3
             "viand": op(0x34, 3, 1, 2), "vior": op(0x35, 3, 1, 2), "visub_same": op(0x31, 1, 1, 1),
             "viadd_vi0": op(0x30, 0, 1, 2), "viadd_from0": op(0x30, 3, 0, 2),
             "vsqi": special2(0x35, 5, 1), "vlqi": special2(0x34, 1, 6)}                               # vf5, (vi1++)
    prog, names = {}, []
    for k, (name, w) in enumerate(words.items()):
        got = decode(w, 0x1000)
        if got.mnem.split(".")[0] != name.split("_")[0]:
            sys.exit("encoding of %s decodes as %s" % (name, got.text))
        prog[0x1000 + 0x20 * k] = [w, jr(RA), NOP]
        names.append(name)
    img = image(prog)
    fs = discover_functions(img, [(0x1000, 0x2000)], extra_seeds=sorted(prog))
    opts = {}
    if variant != "v0":
        opts = {"cache": True, "fpu_fast": True, "abi": True,
                "narrow": narrowing_plan(img, fs.functions, abi=True, roots=set(prog)),
                "livein": argument_livein(img, fs.functions)}
    src, _h = emit_program(img, fs, roots=sorted(prog), prefix="t%s_" % variant, lookup=True, **opts)
    return src, names


def translate():
    gen, prep = os.path.join(W, "gen"), os.path.join(W, "prep")
    subprocess_out = run([sys.executable, os.path.join(R, "tools", "ps2rc_translate.py"), "--only",
                          ",".join("%08x" % a for a in GAME), "--out", gen, "--variant", "v5s4ks"])
    print(subprocess_out.strip())
    write(os.path.join(W, "hooks_gen.def"), "".join("HOOK(%08x, %s)\n" % h for h in HOOKS.items() if h[0] in GAME))
    write(os.path.join(W, "hooks.def"), "".join("HOOK(%08x, %s)\n" % h for h in HOOKS.items()))
    write(os.path.join(W, "trapset.txt"), "".join("fn_%08x\n" % a for a in GAME if 0x632000 <= a < 0x634000))   # MMIO
    os.remove(os.path.join(gen, "only_bodies.txt"))
    run([sys.executable, os.path.join(CORE, "ps2rc", "pipeline", "prepare_gen.py"), gen,
         os.path.join(W, "hooks_gen.def"), prep, "--trapset", os.path.join(W, "trapset.txt")])
    run([sys.executable, os.path.join(CORE, "ps2rc", "pipeline", "patch_rt_header.py"),
         os.path.join(CORE, "runtime", "r5900_rt.h"), os.path.join(W, "rt", "r5900_rt.h"), "--mode", "psp", "--alias", "call",
         "--maskbase"])
    names = None
    for v in ("v0", "v4"):
        src, names = vi_program(v)
        write(os.path.join(prep, "vi_%s.c" % v), src)
    write(os.path.join(W, "rt", "vi_names.h"), "static const char *const vi_names[] = {%s};\n"
          % ", ".join('"%s"' % n for n in names))
    return prep


def main():
    shutil.rmtree(W, ignore_errors=True)
    for d in ("rt", "obj", "gen"):
        os.makedirs(os.path.join(W, d))
    copy_core()
    prep = translate()
    core = os.path.join(W, "core", "hle", "core")
    run([sys.executable, os.path.join(CORE, "ps2rc", "bind.py"), os.path.join(W, "hooks.def"),
         os.path.join(W, "rt", "hle_bind.h"), core, os.path.join(R, "src")])
    win = os.path.join(R, "src", "win")
    inc = ["-I" + x for x in (os.path.join(win, "include"), os.path.join(W, "rt"), W, core, os.path.join(R, "src"), win)]
    # hle_traces.c would define TRACE wrappers only; hle_host.c is replaced by the test's small platform
    srcs = [os.path.join(core, f) for f in sorted(os.listdir(core)) if f.endswith(".c")]
    srcs += [os.path.join(prep, f) for f in sorted(os.listdir(prep)) if f.endswith(".c") and f != "hle_fnmap.c"]
    srcs += [os.path.join(W, "rt", f) for f in sorted(os.listdir(os.path.join(W, "rt"))) if f.endswith(".c")]
    srcs += [os.path.join(CORE, "runtime", "r5900_rt.c"), os.path.join(CORE, "hle", "host", "hle_mcfs_host.c")]
    srcs += [os.path.join(win, f) for f in sorted(os.listdir(win)) if f.endswith((".c", ".S"))]
    mine = [os.path.join(R, "src", "scar_engine.c"), os.path.join(R, "src", "scar_fiber.c"), os.path.join(R, "src", "scar_speed.c"), os.path.join(R, "src", "scar_probe.c"),
            os.path.join(HERE, "test_engine.c")]
    jobs, objs = [], []
    for s in srcs + mine:
        o = os.path.join(W, "obj", os.path.basename(s) + ".o")
        objs.append(o)
        warn = ["-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-parentheses"] if s in mine else ["-w"]
        jobs.append([GCC, "-c", "-O2", "-g", "-std=gnu11", "-frounding-math", "-ffp-contract=off", *warn,
                     *(["-DSTOCK"] if STOCK else []), *inc, s, "-o", o])
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(4) as ex:
        for s, text in zip(srcs + mine, ex.map(run, jobs)):
            if text.strip() and s in mine:
                print(text)
    exe = os.path.join(W, "test_engine.exe")
    run([GCC, "-o", exe, *objs, "-lm", "-ldbghelp"])
    if "--build-only" in sys.argv:
        return
    p = subprocess.run([exe, os.path.join(R, "out", "ps2rc", "overlays")], capture_output=True, text=True,
                       errors="replace", timeout=120, stdin=subprocess.DEVNULL)
    print((p.stdout + p.stderr)[-12000:])
    print("exit code %d" % p.returncode)
    sys.exit(p.returncode)


if __name__ == "__main__":
    main()