"""PS2RC's translator (ps2rc/pipeline/translate.py) with what SLUS_211.11 needs on top, without editing the core.

    python ps2rc_translate.py --seeds [--out extra_seeds.json]     the extra function seeds (static initialiser table)
    python ps2rc_translate.py --only ADDR[,ADDR] --out DIR [--variant V] [--jobs N]
                                                                    translate just these functions (a check, not a build)
    python ps2rc_translate.py [translate.py's own options]          the pack's translation, with the additions below

    python ps2rc_translate.py --trapset FILE                        names of the main functions that build a hardware
                                                                    address themselves (prepare_gen.py --trapset)

    common options: --core DIR (or PS2RC_CORE): the PS2RC checkout; --elf FILE; --code LO-HI[,LO-HI]

Additions (install() puts them into the imported core modules):
  1. extra_seeds: pointer tables that sit inside the code ranges. Function discovery only takes pointers from data, or
     from words of the code ranges that no function owns (overlay mode); the game's table of 455 static initialisers
     lies between two code sections.
  2. VU0 integer macro instructions VIADD VISUB VIADDI VIAND VIOR (16-bit VI registers, VI00 = 0, no flags).
  3. The VU0 data-memory instructions reach the window onto VU1's registers (quadword addresses with bit 0x400, bytes
     0x4000-0x43ff): scar_vu1_window (src/scar_engine.h) instead of a fatal error.

Worker processes: Windows starts them fresh, so they import the core without the additions. The pool the core creates is
replaced by one whose initialiser installs them first (worker_init); running this file as a script gives a second,
independent path (multiprocessing re-imports the main file, and importing it installs them).

Based on the interfaces of PS2RC (SandstoneDev, PS2RC licence; the Vita tree by Handsome-B). The core is not modified.
"""
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEFAULT_CORE = os.path.join(ROOT, "third_party", "ffxii-vita-ref", "PS2RC-Vita-custom")
DEFAULT_ELF = os.path.join(ROOT, "input", "ps2", "SLUS_211.11")
DEFAULT_SEEDS = os.path.join(ROOT, "out", "ps2rc", "extra_seeds.json")
# SLUS_211.11 v1.00: the main code, and the section of static initialisers + inline functions (0x1a0000) with the
# small section after its table (0x245280). 0x246e80-0x37a780 is data.
CODE_RANGES = ((0x0037A780, 0x00769FC0), (0x001A0000, 0x00246E80))


def _core_dir(argv=()):
    if "--core" in argv:
        return os.path.abspath(argv[list(argv).index("--core") + 1])
    return os.path.abspath(os.environ.get("PS2RC_CORE") or DEFAULT_CORE)


def _core_on_path(argv=()):
    try:
        import ps2rc  # noqa: F401      (a worker, or a caller that already chose its core)
        return
    except ImportError:
        pass
    d = _core_dir(argv)
    if not os.path.isfile(os.path.join(d, "ps2rc", "backend_c.py")):
        raise SystemExit("ps2rc_translate: no PS2RC core in %s (--core / PS2RC_CORE)" % d)
    sys.path.insert(0, d)


# ------------------------------------------------------------------ 1. seeds
MIN_RUN = 4             # words in a row that are code addresses
MIN_PLAUSIBLE = 0.75    # ... of which this part looks like function starts


def pointer_tables(img, code_ranges):
    """[(table address, [targets])]: runs of at least MIN_RUN aligned words inside the code ranges, all of them
    addresses of valid instructions in the code ranges, at least MIN_PLAUSIBLE of them plausible function starts.
    A run is judged as a whole: an initialiser that follows the constants of its neighbour does not look like a start
    on its own. Words that discovery gave to some function count like any other. Encoded instructions that happen to be
    code addresses (AND / DSLLV ... with small registers) come in ones and twos and point into function bodies."""
    from ps2rc.analysis import functions as F
    code = F._Code(img, [tuple(r) for r in code_ranges])

    def target(a):
        try:
            v = img.word(a)
        except Exception:
            return None
        return v if v and code.inside(v) and code.get(v)[0].valid else None

    out = []
    for lo, hi in code.ranges:
        a = lo
        while a < hi:
            run = []
            while a < hi:
                v = target(a)
                if v is None:
                    break
                run.append(v)
                a += 4
            if len(run) >= MIN_RUN:
                good = sum(F._plausible_start(code, v, pointer=True) for v in run)
                if good >= MIN_PLAUSIBLE * len(run):
                    out.append((a - 4 * len(run), run))
            a += 4
    return out


def extra_seeds(img, code_ranges=CODE_RANGES):
    """Sorted function starts taken from the pointer tables inside the code ranges."""
    return sorted({v for _t, run in pointer_tables(img, code_ranges) for v in run})


# ------------------------------------------------------------------ 2./3. VU0 macro instructions
_INT3 = {"viadd": "+", "visub": "-", "viand": "&", "vior": "|"}


def _vi(n):
    return "c->vu0.vi[%d]" % n if n else "0u"


def _int_stmt(base, o):
    d, s = o[0][1], o[1][1]
    if d == 0:
        return ";"                                       # VI00 is read-only
    if base == "viaddi":
        return "c->vu0.vi[%d] = (%s + 0x%xu) & 0xFFFFu;" % (d, _vi(s), o[2][1] & 0xFFFF)
    return "c->vu0.vi[%d] = (%s %s %s) & 0xFFFFu;" % (d, _vi(s), _INT3[base], _vi(o[2][1]))


_WINDOW_OLD = re.compile(
    r'if \(a0_ & 0x400u\) rt_fatal\(c, "vu0 data address in the VU1 register window", 0x[0-9a-f]+u, a0_\); '
    r'uint32_t a_ = a0_ & 0xFFu;')
_WINDOW_NEW = ("extern uint8_t scar_vu1_window[]; "
               "uint8_t *const p_ = a0_ & 0x400u ? scar_vu1_window + (a0_ & 0x3Fu) * 16u "
               ": rt_vu0_mem + (a0_ & 0xFFu) * 16u;")


def _window_stmt(text, pc):
    """The core's statement for a VU0 data-memory instruction with its address turned into a pointer (p_)."""
    new, n = _WINDOW_OLD.subn(_WINDOW_NEW, text)
    new = new.replace("rt_vu0_mem + a_ * 16u", "p_").replace("(void)a_;", "(void)p_;")
    if n != 1 or re.search(r"\ba_\b", new):
        raise RuntimeError("ps2rc_translate: the core's VU0 data-memory statement changed (at %08x): %s" % (pc, text))
    return new


def install():
    """Put the additions into the imported core modules (idempotent). Returns True when this call did it."""
    _core_on_path()
    from ps2rc.pipeline import parallel
    from ps2rc.vu import macro
    if getattr(macro, "_scar_installed", False):
        return False
    orig = macro._extra

    def _extra(insn, get, put):
        base = macro.base_mnem(insn.mnem)
        if base in _INT3 or base == "viaddi":
            return _int_stmt(base, insn.ops)
        s = orig(insn, get, put)
        if s is not None and base in macro._VUMEM:
            s = _window_stmt(s, insn.pc)
        return s

    macro._extra = _extra
    macro._scar_installed = True

    real_pool = parallel.ProcessPoolExecutor

    def pool(max_workers=None, initializer=None, initargs=(), **kw):
        import ps2rc_translate as me                     # by name: the child imports this module, not __main__
        return real_pool(max_workers=max_workers, initializer=me.worker_init,
                         initargs=(initializer, tuple(initargs)), **kw)

    if HERE not in sys.path:                             # (children get the parent's sys.path)
        sys.path.append(HERE)
    parallel.ProcessPoolExecutor = pool
    return True


def worker_init(initializer, initargs):
    install()
    if initializer is not None:
        initializer(*initargs)


def install_seeds():
    """translate.py's own discovery of the main program gets the extra seeds."""
    from ps2rc.pipeline import translate as T
    orig = T.discover_functions
    if getattr(orig, "_scar", False):
        return

    def discover(img, code_ranges, extra_seeds=(), frames=False):
        extra = list(extra_seeds)
        if img.entry in extra:                           # the main program (overlays pass no entry point)
            more = globals()["extra_seeds"](img, code_ranges)
            print("  scar: %d extra function seeds from pointer tables in the code" % len(more), flush=True)
            extra += more
        return orig(img, code_ranges, extra_seeds=extra, frames=frames)

    discover._scar = True
    T.discover_functions = discover


# ------------------------------------------------------------------ command line
def _opt(argv, flag, default=None):
    return argv[argv.index(flag) + 1] if flag in argv else default


def _ranges(argv):
    s = _opt(argv, "--code")
    if not s:
        return CODE_RANGES
    return tuple(tuple(int(x, 16) for x in part.split("-")) for part in s.split(","))


def cmd_seeds(argv):
    from ps2rc.image import load_elf
    elf, ranges = _opt(argv, "--elf", DEFAULT_ELF), _ranges(argv)
    img = load_elf(elf).stripped()
    tables = pointer_tables(img, ranges)
    seeds = extra_seeds(img, ranges)
    out = os.path.abspath(_opt(argv, "--out", DEFAULT_SEEDS))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="ascii", newline="\n") as f:
        json.dump({"elf": os.path.basename(elf), "code": [["%08x" % a for a in r] for r in ranges],
                   "tables": [{"address": "%08x" % t, "entries": len(run)} for t, run in tables],
                   "seeds": ["%08x" % a for a in seeds]}, f, indent=1)
        f.write("\n")
    for t, run in tables:
        print("table %08x: %d entries" % (t, len(run)))
    print("%d seeds -> %s" % (len(seeds), out))


def cmd_only(argv):
    """Discover the whole program, then translate only the given functions (fatal if one is rejected)."""
    from ps2rc import backend_c
    from ps2rc.analysis.functions import FunctionSet, discover_functions
    from ps2rc.analysis.width import analyse_program, narrowable
    from ps2rc.image import load_elf
    from ps2rc.pipeline import parallel
    from ps2rc.pipeline.translate import variant_opts
    want = [int(x, 16) for x in _opt(argv, "--only").split(",")]
    out, variant = os.path.abspath(_opt(argv, "--out")), _opt(argv, "--variant", "v0")
    jobs = int(_opt(argv, "--jobs", "1"))
    ranges = _ranges(argv)
    img = load_elf(_opt(argv, "--elf", DEFAULT_ELF)).stripped()
    funcs = discover_functions(img, ranges, extra_seeds=[img.entry] + extra_seeds(img, ranges)).functions
    missing = [a for a in want if a not in funcs]
    if missing:
        raise SystemExit("not function starts: %s" % ["%08x" % a for a in missing])
    starts, sub = set(funcs), {a: funcs[a] for a in want}
    plan, livein = {}, None
    if variant != "v0":                                  # callees outside the set: every argument live (safe)
        res, livein = analyse_program(img, sub)
        plan = {a: narrowable(img, sub[a], starts, livein, res.wide_args, res.wide_rets, abi=True) for a in want}
    opts = variant_opts(variant, plan, livein)
    os.makedirs(out, exist_ok=True)
    if jobs > 1:                                         # the real worker path of the translation
        backend_c._LOCAL.update(prefix="", dispatch="rc_dispatch", starts=starts, external={}, exempt=frozenset())
        lv = opts.get("v5") or frozenset()
        bodies, bad = parallel.emit_bodies(img, sub, want, starts, opts.get("cache", False), opts.get("narrow"),
                                           opts.get("fpu_fast", False), opts.get("abi", False), frozenset(), livein,
                                           lv, backend_c._LOCAL, backend_c.VFLOC_SKIP, True, jobs)
        text = "".join(t for _a, t in bodies)
    else:
        files, bad, _todo = backend_c.emit_units(img, FunctionSet(sub, []), "only", roots=None, per_unit=150, **opts)
        text = "".join(t for n, t in sorted(files.items()) if re.search(r"_\d+\.c$", n))
        for n, t in files.items():
            with open(os.path.join(out, n), "w", encoding="ascii", newline="\n") as f:
                f.write(t)
    with open(os.path.join(out, "only_bodies.txt"), "w", encoding="ascii", newline="\n") as f:
        f.write(text)
    for a, msg in bad:
        print("REJECTED %08x: %s" % (a, msg))
    print("%d of %d functions translated (%s, %d job%s) -> %s" % (len(want) - len(bad), len(want), variant, jobs,
                                                                 "" if jobs == 1 else "s", out))
    if bad:
        raise SystemExit(1)


def hardware_functions(img, funcs):
    """Functions that form an address of EE registers (0x1000xxxx), VU memory (0x1100xxxx) or GS registers
    (0x1200xxxx) from a LUI. A function that gets such an address as an argument is not found here: the core's host
    check build (patch_rt_header.py --mode check, hle_alias_check) reports those."""
    from ps2rc.r5900.decode import decode
    out = []
    for a, fn in sorted(funcs.items()):
        hi = {}
        for pc in sorted(fn.addrs):
            x = decode(img.word(pc), pc)
            if x.mnem == "lui":
                hi[x.ops[0][1]] = x.ops[1][1] << 16
                continue
            v = None
            if x.mnem in ("ori", "addiu", "daddiu") and x.ops[1][1] in hi:
                h = hi[x.ops[1][1]]
                v = h | x.ops[2][1] if x.mnem == "ori" else h + x.ops[2][1]
            elif x.ops and x.ops[-1][0] == "mem" and x.ops[-1][1] in hi:
                v = hi[x.ops[-1][1]] + x.ops[-1][2]
            if v is not None and (0x10000000 <= v < 0x10010000 or 0x11000000 <= v < 0x11010000 or
                                  0x12000000 <= v < 0x12002000):
                out.append(a)
                break
    return out


def cmd_trapset(argv):
    from ps2rc.analysis.functions import discover_functions
    from ps2rc.image import load_elf
    img, ranges = load_elf(_opt(argv, "--elf", DEFAULT_ELF)).stripped(), _ranges(argv)
    funcs = discover_functions(img, ranges, extra_seeds=[img.entry] + extra_seeds(img, ranges)).functions
    names = hardware_functions(img, funcs)
    with open(_opt(argv, "--trapset"), "w", encoding="ascii", newline="\n") as f:
        f.writelines("fn_%08x\n" % a for a in names)
    print("%d functions -> %s" % (len(names), _opt(argv, "--trapset")))


def main(argv):
    _core_on_path(argv)
    install()
    if "--seeds" in argv:
        cmd_seeds(argv)
    elif "--only" in argv:
        cmd_only(argv)
    elif "--trapset" in argv:
        cmd_trapset(argv)
    else:
        rest = list(argv)
        if "--core" in rest:
            k = rest.index("--core")
            del rest[k:k + 2]
        install_seeds()
        from ps2rc.pipeline import translate
        translate.main(rest)


if __name__ == "__main__":
    main(sys.argv[1:])
elif __name__ == "__mp_main__":                          # a worker started by this script
    _core_on_path()
    install()
