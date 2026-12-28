"""Build-Ps2rc.ps1 em Linux: monta o programa convertido, -t pc (executavel de Linux) ou -t vita (.vpk).

    python3 tools/linux/build.py -t vita --lto [--jobs N] [--pack DIR] [--work DIR] [--build-dir DIR] [--extra-sources DIR ...]
    python3 tools/linux/build.py -t vita --only-hle      so compila o runtime: nao precisa do jogo convertido

As mesmas etapas e opcoes de compilador do script do Windows, que e a referencia: mudou uma opcao la, mude aqui
(tests/linux/run_tests.py compara as duas listas). No PC o nucleo ja roda em Linux, sem a camada src/win.
--tags e --count sao montagens de contagem (tools/linux/perfil.py); -Pgo* so existe no script do Windows.
Based on PS2RC by SandstoneDev (mk/build.sh) - https://github.com/SandstoneDev/PS2RC
"""
import argparse
import collections
import fcntl
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
CORE = os.path.join(R, "third_party", "ffxii-vita-ref", "PS2RC-Vita-custom")
SDK = os.path.join(R, "toolchain", "vitasdk")
DEFAULT_PACK = os.path.join(R, "ps2rc-pack", "SLUS-21111_v1.00")
PYLIB = os.path.join(R, "toolchain", "pylib")                    # pyelftools, sem instalar nada no sistema
PY = [sys.executable, "-B", "-X", "utf8"]
T0 = time.time()
os.environ["PYTHONPATH"] = os.pathsep.join(x for x in (PYLIB, os.environ.get("PYTHONPATH")) if x)

INLINE = ["--param=max-inline-insns-single=160", "--param=inline-min-speedup=8"]
WARN = ["-Wall", "-Wno-unused-function", "-Wno-unused-variable"]
ARCH = ["-mcpu=cortex-a9", "-mfpu=neon", "-mthumb"]
WRAP = ["-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=memalign,--wrap=free,--wrap=abort",
        "-Wl,--wrap=sceKernelAllocMemBlock,--wrap=sceKernelFreeMemBlock"]
LIBS = ("-lvitashark -lSceShaccCgExt -ltaihen_stub -lSceShaccCg_stub -lSceGxm_stub -lSceSysmodule_stub -lSceAppMgr_stub -lSceDisplay_stub "
        "-lSceCtrl_stub -lSceTouch_stub -lSceMotion_stub -lScePower_stub -lSceSysmem_stub -lSceIofilemgr_stub -lSceLibKernel_stub "
        "-lSceKernelThreadMgr_stub -lSceNet_stub -lSceNetCtl_stub -lSceRtc_stub -lSceAudio_stub -lz -lm -lstdc++ -lgcov").split()


class Fail(Exception):
    pass


def say(s):
    print("[%6.1f s] %s" % (time.time() - T0, s), flush=True)


def read(p):
    with open(p, encoding="utf-8", newline="") as f:
        return f.read()


def write_if_changed(p, text):
    if not os.path.exists(p) or read(p) != text:
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(text)


def sha(data):
    return hashlib.sha256(data if isinstance(data, bytes) else data.encode()).hexdigest()


def sha_file(p):
    with open(p, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def stamp(p):
    try:
        s = os.stat(p)
    except FileNotFoundError:
        return "-"
    return "%d|%d" % (s.st_size, s.st_mtime_ns)


def shorten(text):
    ln = [x for x in text.splitlines() if x]
    return "\n".join(ln if len(ln) <= 60 else ln[:40] + ["... (%d linhas omitidas) ..." % (len(ln) - 60)] + ln[-20:])


def run(what, cmd, cwd):
    p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, errors="replace")
    if p.returncode:
        raise Fail("FALHOU: %s (codigo %d)\n%s" % (what, p.returncode, shorten(p.stdout + p.stderr)))
    return (p.stdout + p.stderr).strip()


def files_in(d):
    return sorted(e.path for e in os.scandir(d) if e.is_file())


# ---------------------------------------------------------------- ajustes do nucleo
def apply_core_edits(folder, core):
    n = 0
    for j in sorted(f for f in (os.listdir(folder) if os.path.isdir(folder) else []) if f.endswith(".json")):
        try:
            edits = json.loads(read(os.path.join(folder, j)))
        except ValueError as e:
            raise Fail("FALHOU: %s nao e JSON valido: %s" % (j, e))
        for k, e in enumerate(edits if isinstance(edits, list) else [edits], 1):
            who = "%s ajuste %d" % (j, k)
            for f in ("file", "old", "new", "why"):
                if not isinstance(e.get(f), str):
                    raise Fail("FALHOU: %s: falta o texto '%s'" % (who, f))
            p = os.path.normpath(os.path.join(core, e["file"]))
            if not p.startswith(core + os.sep):
                raise Fail("FALHOU: %s: %s fica fora do nucleo" % (who, e["file"]))
            if not os.path.isfile(p):
                raise Fail("FALHOU: %s: o nucleo nao tem %s" % (who, e["file"]))
            t = read(p)
            old, new = (e[x].replace("\r\n", "\n") for x in ("old", "new"))
            if "\r\n" in t:
                old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
            c = t.count(old) if old else 0
            if c != 1:
                raise Fail("FALHOU: %s: o texto 'old' aparece %d vezes em %s (tem de ser 1)" % (who, c, e["file"]))
            with open(p, "w", encoding="utf-8", newline="") as f:
                f.write(t.replace(old, new))
            n += 1
    return n


def pack_values(core, pack, need_translation):
    """Os valores do pack.toml, lidos pelo proprio nucleo."""
    code = r'''
import sys, json
sys.path.insert(0, sys.argv[1])
from ps2rc import pack
p = pack.load(sys.argv[2])
out = {}
for var, key, is_path in pack.SHELL_VARS:
    v = p.get(key)
    many = isinstance(v, list)
    r = []
    for x in ([] if v is None or v == "" else v if many else [v]):
        x = str(x)
        if is_path and many and "=" in x:
            k, q = x.split("=", 1)
            r.append(k + "=" + p.expand(q))
        else:
            r.append(p.expand(x) if is_path else x)
    out[var] = r
out["VITA_TITLEID"] = p.get("id.vita_titleid") or "PSRC00001"
print(json.dumps(out))
'''
    v = json.loads(run("leitura do pack.toml", [*PY, "-c", code, core, pack], core))
    st = os.path.join(v["PACK_TRANS"][0], "stats.json") if v["PACK_TRANS"] else ""
    if os.path.exists(st):
        s = json.loads(read(st))
        v["VARIANT"] = s.get("variant") or ""
        v["TRANS_NAME"] = "%s,%s,exempt=%d" % (s.get("variant"), (s.get("function_set") or "v1").replace("\\", "/").split("/")[-1],
                                              len((s.get("exempt") or {}).get("main", [])))
    elif need_translation:
        raise Fail("FALHOU: nao ha traducao: falta %s ([build] translation)" % (st or "o valor"))
    else:
        v["VARIANT"], v["TRANS_NAME"] = "v5s4", "nenhuma"
    return v


# ---------------------------------------------------------------- compilacao incremental
Unit = collections.namedtuple("Unit", "src obj args key")


def read_deps(p):
    t = read(p).replace("\\\n", " ")
    return [x.replace("\\ ", " ") for x in re.findall(r"(?:\\ |\S)+", t[t.index(": ") + 2:])]


class Build:
    def __init__(self, a):
        self.a, self.B = a, os.path.abspath(a.build_dir or os.path.join(R, "out", "ps2rc", "build-" + a.target))
        self.vita = a.target == "vita"
        self.stamps = {}
        self.cc = os.path.join(SDK, "bin", "arm-vita-eabi-gcc") if self.vita else shutil.which("gcc")

    def p(self, *x):
        return os.path.join(self.B, *x)

    def stamp(self, f):
        if f not in self.stamps:
            self.stamps[f] = stamp(self.p(f))
        return self.stamps[f]

    def unit(self, src, obj, args, headers):
        return Unit(src, obj, args, sha("\n".join([self.cc, stamp(self.cc), headers, *args])))

    def fresh(self, u):
        k = self.p(u.obj + ".key")
        if not os.path.exists(self.p(u.obj)) or not os.path.exists(k):
            return False
        ln = read(k).splitlines()
        return len(ln) > 1 and ln[0] == u.key and all(self.stamp(f) == s for f, s in (x.split("|", 1) for x in ln[1:]))

    def compile(self, units, watched):
        todo = [u for u in units if not self.fresh(u)]
        bad, warned, done, last = [], 0, 0, time.time()

        def one(u):
            if bad:
                return ""
            for x in (u.obj, u.obj + ".key"):
                if os.path.exists(self.p(x)):
                    os.remove(self.p(x))
            # as horas ANTES de compilar: uma fonte trocada durante a compilacao refaz o objeto na vez seguinte
            before = {f: stamp(self.p(f)) for f in [*watched, u.src]}
            q = subprocess.run([self.cc, *u.args, "-MMD", "-MF", u.obj + ".d", "-c", u.src, "-o", u.obj],
                               cwd=self.B, capture_output=True, text=True, errors="replace")
            out = q.stdout + q.stderr
            if q.returncode:
                bad.append("== %s\n%s" % (u.src, out))
            else:
                deps = ["%s|%s" % (f, before.get(f) or stamp(self.p(f))) for f in read_deps(self.p(u.obj + ".d"))]
                with open(self.p(u.obj + ".key"), "w", encoding="utf-8") as f:
                    f.write("\n".join([u.key, *deps]) + "\n")
            return "== %s\n%s\n" % (u.src, out) if out else ""

        with ThreadPoolExecutor(self.a.jobs) as ex, open(self.p("compile.log"), "a", encoding="utf-8") as log:
            for out in ex.map(one, todo):
                log.write(out)
                warned += out.count("warning:")
                done += 1
                if time.time() - last > 30:
                    last = time.time()
                    say("  compilados %d de %d" % (done, len(todo)))
        if bad:
            raise Fail("FALHOU: compilacao (%d arquivos; tudo em %s)\n%s" % (len(bad), self.p("compile.log"), shorten("\n".join(bad))))
        if warned:
            say("  %d avisos do compilador em %s" % (warned, self.p("compile.log")))
        return len(todo)

    # ------------------------------------------------------------ 1. nucleo
    def copy_core(self):
        core = self.p("core")
        shutil.rmtree(core, ignore_errors=True)
        shutil.copytree(CORE, core, ignore=lambda d, names: {n for n in names if n in ("__pycache__", ".git", ".github") or
                                                            (d == CORE and n in ("games", "gui", "docs", "tests"))})
        n = apply_core_edits(self.a.core_edits or os.path.join(self.pack, "core-edits"), core)
        say("nucleo copiado, %d ajustes aplicados" % n)
        return core

    def one(self, name):
        x = self.v.get(name) or []
        return x[0] if x else ""

    # ------------------------------------------------------------ 2. unidades geradas
    def generate(self):
        core, hooks, layout = self.core, self.hooks, self.one("PACK_LAYOUT")
        trans = self.one("PACK_TRANS")
        pipe = os.path.join(core, "ps2rc", "pipeline")
        pg = [os.path.join(pipe, "prepare_gen.py"), trans, hooks, self.p("gen_prep")]
        la = [os.path.join(pipe, "layout_apply.py"), self.p("gen_prep"), self.p("gen")]
        inputs, dirs = [pg[0], la[0], hooks], [trans]
        if self.one("PACK_PATCH_DIR"):
            pg.append(self.one("PACK_PATCH_DIR"))
            dirs.append(pg[-1])
        for opt, name in (("--trapset", "PACK_TRAPSET"), ("--textpatch", "PACK_TEXTPATCH"), ("--zones", "PACK_ZONES"),
                          ("--native", "PACK_NATIVES"), ("--sites", "PACK_SITES")):
            f = self.one(name)
            if f:
                if not os.path.isfile(f):
                    raise Fail("FALHOU: %s: nao existe %s" % (name, f))
                pg += [opt, f]
                inputs.append(f)
        pg.append("--fix-mfc0")
        for c in self.v["PACK_CALLFLUSH"]:
            pg += ["--callflush", c]
        if layout:
            la += ["--cold", os.path.join(layout, "cold.txt")]
            inputs.append(la[-1])
        if self.a.count:
            la += ["--instrument", self.p("map.txt")]
        if self.branches:
            la += ["--branches", self.p("branches.txt")]
            inputs += [self.branches, os.path.join(R, "tools", "make_branches.py")]
        inl = os.path.join(self.order_dir, "inline.txt")
        inl = inl if self.a.lto and os.path.exists(inl) else ""
        if inl:
            inputs.append(inl)
        sig = pg + la + ["%s %s" % (f, sha_file(f)) for f in [*inputs, os.path.join(R, "tools", "drop_saves.py"), os.path.abspath(__file__)]]
        sig += [self.a.saves, "tags %d" % self.a.tags] + ["%s|%s" % (f, stamp(f)) for d in dirs for f in files_in(d)]
        if self.a.beside:
            sig.append("beside " + sha_file(os.path.join(R, "tools", "mark_stores.py")))
        self.sig = sha("\n".join(sig))
        now = lambda: "\n".join("%s|%s" % (f, stamp(f)) for f in files_in(self.p("gen")))      # noqa: E731
        mark = self.p("gen.stamp")
        if os.path.exists(mark) and read(mark) == self.sig + "\n" + now():
            say("codigo convertido: sem mudancas")
            return
        if os.path.exists(mark):
            os.remove(mark)
        say(run("prepare_gen (ganchos e pontos seguros)", [*PY, *pg], self.B))
        if self.branches:
            say(run("make_branches fit", [*PY, os.path.join(R, "tools", "make_branches.py"), "fit", self.p("branches.txt"),
                                          self.branches, self.p("gen_prep")], self.B))
        say(run("layout_apply", [*PY, *la], self.B))
        if self.branches:
            self.align_stack()
        if self.a.saves == "drop":
            say(run("drop_saves", [*PY, os.path.join(R, "tools", "drop_saves.py"), self.p("gen")], self.B))
        if self.a.beside:
            say(run("mark_stores", [*PY, os.path.join(R, "tools", "mark_stores.py"), "gen", self.p("gen")], self.B))
        if inl:
            want, n = set(read(inl).split()), 0
            for g in self.gen_files(r"main_.*\.c"):
                t = read(g)
                t2 = re.sub(r"(?m)^void fn_([0-9a-f]{8})(?=\(R5900Ctx \*c\)\r?\n\{)",
                            lambda m: ("extern inline " if m[1] in want else "") + m[0], t)
                n += t2 != t
                write_if_changed(g, t2)
            say("funcoes para embutir: %d, em %d arquivos" % (len(want), n))
        if self.a.tags:
            n = 0
            for g in self.gen_files(r"(main|ov\d+)_.*\.c"):
                t, k = re.subn(r"(?m)^(void fn_([0-9a-f]{8})(?:__guest)?\(R5900Ctx \*c\)\r?\n\{)", r"\1 SCAR_TAG(0x\2u);", read(g))
                n += k
                write_if_changed(g, '#include "scar_tag.h"\n' + t)
            shutil.copyfile(os.path.join(R, "src", "scar_tag.h"), self.p("gen", "scar_tag.h"))
            say("marcas de medicao em %d funcoes" % n)
        with open(mark, "w", encoding="utf-8") as f:
            f.write(self.sig + "\n" + now())

    def gen_files(self, pattern):
        return [f for f in files_in(self.p("gen")) if re.fullmatch(pattern, os.path.basename(f))]

    def align_stack(self):
        """A pilha do jogo anda de 16 em 16 bytes: dizer isso ao compilador (o PC confere)."""
        die = "__builtin_unreachable()" if self.vita or self.a.model else 'rt_fatal(c, "stack", (uint32_t)c->r[31].d[0], (uint32_t)r29)'
        n = 0
        for g in self.gen_files(r"(main|ov\d+)_.*\.c"):
            parts = re.split(r"(?m)(?=^(?:__attribute__\(\(cold\)\) )?void )", read(g))
            for i, x in enumerate(parts):
                if re.search(r"(?m)^    int32_t [^\n]*\br29 = \(int32_t\)c->r\[29\]", x) and re.search(r"rmb_[sl]q\([^\n]*r29\)", x):
                    parts[i] = re.sub(r"(?m)^    const R5900Mem m_ = \{c->ram, c->ram_mask\};$",
                                      lambda m: "%s\n    if (r29 & 15) %s;" % (m[0], die), x, count=1)
                    n += 1
            write_if_changed(g, "".join(parts))
        say("pilha alinhada em %d funcoes" % n)

    # ------------------------------------------------------------ 3. fontes do HLE
    def collect(self):
        core, files, plat = self.core, {}, "vita" if self.vita else "host"

        def add(path, name=""):
            if not os.path.isfile(path):
                raise Fail("FALHOU: falta a fonte " + path)
            name = name or os.path.basename(path)
            if files.get(name, path) != path:
                say("AVISO: %s de %s substitui o de %s" % (name, path, files[name]))
            files[name] = path

        def add_dir(d):
            if not os.path.isdir(d):
                raise Fail("FALHOU: a pasta de fontes %s nao existe" % d)
            for s in (d, os.path.join(d, plat)):
                for f in files_in(s) if os.path.isdir(s) else ():
                    if f.endswith((".c", ".h", ".S")):
                        add(f)

        add_dir(os.path.join(core, "hle", "core"))
        for d in [*self.v["PACK_SOURCES"], *self.extra]:
            add_dir(d)
        add(os.path.join(core, "runtime", "r5900_rt.c"))
        add(self.hooks, "hooks.def")
        add(os.path.join(core, "hle", "host", "hle_mcfs_host.c"))
        maskbase = self.v["VARIANT"].startswith("v5s4")
        if self.vita:
            add_dir(os.path.join(core, "hle", "vita"))
            add(os.path.join(core, "audio", "audio_stretch.c"))
            add(os.path.join(core, "audio", "audio_stretch.h"))
        else:
            add(os.path.join(core, "hle", "host", "hle_host.c"))
            if maskbase:
                add(os.path.join(core, "hle", "host", "rmb_check.c"))
        defs = ["HLE_BUILD_NUM=21"]
        if self.vita:
            defs.append('VITA_DATA_DIR="ux0:data/scarfacewiy"')
        if self.one("PACK_NATIVES"):
            defs.append("HLE_YNATIVE")
        defs += self.v["PACK_DEFINES"] + self.a.define
        made = {"hle_bind.h", "hle_bind.c", "hle_pack.h"}
        iop = [m.split("=", 1) for m in self.v["PACK_IOP_MODULES"]]
        have_iop = bool(iop)
        if self.a.only_hle:
            iop = [m for m in iop if os.path.isfile(m[1])]
        if have_iop:
            for f in ("iop_rt.c", "iop_rt_libs.c", "iop_rt.h", "iop_rt_int.h"):
                add(os.path.join(core, "ps2rc", "iop", "rt", f))
            for _k, m in iop:
                add(m)
            syms = [(k, os.path.splitext(os.path.basename(m))[0]) for k, m in iop]
            write_if_changed(self.p("hle", "hle_iop_modules.c"),
                             '/* gerado por tools/linux/build.py a partir de [build] iop_modules */\n#include "hle_iop_rt.h"\n' +
                             "".join("extern const IopModule %s;\n" % s for _k, s in syms) + "const HleIopModuleEntry hle_iop_modules[] = {\n" +
                             "".join('    { "%s", &%s },\n' % x for x in syms) + "    { 0, 0 }\n};\n")
            made.add("hle_iop_modules.c")
            defs.append("HLE_HAVE_IOP_RT")
        for e in self.v.get("PACK_EMBED") or []:
            k, f = e.split("=", 1)
            run("embed " + e, [*PY, os.path.join(core, "mk", "embed_c.py"), f, k, self.p("hle", "embed_%s.c" % k)], self.B)
            made.add("embed_%s.c" % k)
        for f in files_in(self.p("hle")):                       # fontes que sairam da lista
            if os.path.basename(f) not in files and os.path.basename(f) not in made:
                os.remove(f)
        for name, f in files.items():                           # so troca se o conteudo mudar: a hora do destino vale para o incremental
            to = self.p("hle", name)
            if not os.path.exists(to) or sha_file(to) != sha_file(f):
                shutil.copyfile(f, to)
        alias, layout, yhdr = self.one("PACK_ALIAS") or "call", self.one("PACK_LAYOUT"), self.one("PACK_Y_HDR")
        name = "%s,alias=%s,layout=%s" % (self.v["TRANS_NAME"], alias, os.path.basename(layout) if layout else "none")
        if yhdr:
            name += ",y=" + yhdr.replace(",", "+")
        defs.append('HLE_TRANSLATION="%s"' % name)
        say(run("bind.py (nomes dos ganchos)", [*PY, os.path.join(core, "ps2rc", "bind.py"), self.hooks, self.p("hle", "hle_bind.h"), self.p("hle")], self.B))
        run("hle_pack.h", [*PY, os.path.join(core, "ps2rc", "pack.py"), "cheader", self.pack, self.p("hle", "hle_pack.h")], self.B)
        yh = ",".join(x for x in yhdr.split(",") if x and x not in ("ca", "ca2"))      # ca / ca2: so do PSP
        header = self.p("hle", "rt", "r5900_rt.h")
        old = (open(header, "rb").read(), os.stat(header)) if os.path.exists(header) else None
        run("patch_rt_header", [*PY, os.path.join(core, "ps2rc", "pipeline", "patch_rt_header.py"), os.path.join(core, "runtime", "r5900_rt.h"),
                                self.p("hle", "rt", "r5900_rt.h"), "--mode", "psp" if self.vita or self.a.model else "check", "--alias", alias,
                                *(["--maskbase"] if maskbase else []), *(["--y", yh] if yh else [])], self.B)
        if self.a.beside:
            run("mark_stores", [*PY, os.path.join(R, "tools", "mark_stores.py"), "header", self.p("hle", "rt", "r5900_rt.h")], self.B)
            defs.append("SCAR_BESIDE")
        if old and open(header, "rb").read() == old[0]:         # escrito de novo e igual: com a hora de antes, o codigo convertido nao se recompila
            os.utime(header, ns=(old[1].st_atime_ns, old[1].st_mtime_ns))
        self.maskbase = maskbase
        return ["-D" + d for d in defs if d]

    # ------------------------------------------------------------ 4. opcoes do compilador
    def flags(self, defs):
        y, jobs = self.one("PACK_Y_GEN").split(), self.a.jobs
        order = os.path.join(self.order_dir, "order.ld")
        self.order = order if self.vita and os.path.exists(order) else ""
        layout_ld = []
        if self.vita:
            fp = ["-fno-fast-math", "-fno-math-errno", "-frounding-math", "-ffp-contract=off", "-fno-strict-aliasing"]
            repro = ["-f%s-prefix-map=%s=%s" % (k, a, b) for a, b in ((self.B, "."), (SDK, "/vitasdk"), (R, "/src")) for k in ("debug", "macro")]
            gen = ["-O2", *ARCH, "-std=gnu11", "-w", *fp, *repro, "-Ihle/rt", "-Igen", *y]
            if self.branches:
                gen.append("-fno-schedule-insns")
            if self.order:
                shutil.copyfile(self.order, self.p("order.ld"))
                gen.append("-ffunction-sections")
                layout_ld.append("-Wl,--section-ordering-file=order.ld")
            if self.a.lto:
                gen += ["-flto", "-fno-fat-lto-objects", *INLINE]
                layout_ld += ["-flto=%d" % jobs, "-O2", "-ffunction-sections", *INLINE]
            hle = ["-O2", "-g", *ARCH, "-std=gnu11", "-DHLE_VITA", *WARN, "-Wno-format", "-Wno-format-truncation", *fp, *repro]
            self.ld = [*ARCH, "-Wl,-q", *layout_ld, *WRAP]
        else:
            fp = ["-frounding-math", "-ffp-contract=off", "-fno-fast-math", "-fno-strict-aliasing"]
            gen = ["-O1", *(["-DRMB_CHECK"] if self.maskbase and not self.a.model else []), "-std=gnu11", "-w", *fp, "-Ihle/rt", "-Igen", *y]
            hle = ["-O2", "-g", "-std=gnu11", *WARN, "-Wno-format-truncation", *fp]
            self.ld = ["-rdynamic"]                             # os nomes das funcoes nos relatorios de erro
            if self.a.lto:
                gen += ["-flto", "-fno-fat-lto-objects", *INLINE]
                self.ld += ["-flto=%d" % jobs, "-O2" if self.a.model else "-O1", *INLINE]
        if self.a.beside:
            gen.append("-g1")                                   # as linhas do C, para tools/make_ahead.py; o codigo gerado e o mesmo
        if self.a.model:
            self.ld.append("-static")
        return gen, [*hle, "-Ihle/rt", "-Ihle", "-Igen", *defs], ARCH if self.vita else []

    def build_id(self, gen, hle):
        if self.a.build_id:
            if re.search(r'[\s"\\]', self.a.build_id):
                raise Fail("FALHOU: --build-id nao pode ter espacos, aspas nem barras invertidas")
            return self.a.build_id
        h = [self.sig, self.cc, stamp(self.cc), *gen, self.a.gen_ee, *hle, *self.v["PACK_VITA_LDFLAGS"], self.v["VITA_TITLEID"], self.one("PACK_TITLE")]
        for d in ("hle", os.path.join("hle", "rt")):
            h += ["%s %s" % (os.path.basename(f), sha_file(f)) for f in files_in(self.p(d))]
        content = sha("\n".join(h))[:8]
        if os.path.exists(self.p("build_id.txt")) and os.path.exists(self.p("ps2rc.vpk")):
            prev = read(self.p("build_id.txt")).strip()
            if prev.endswith("_" + content):
                return prev
        return time.strftime("%m%d-%H%M_") + content

    # ------------------------------------------------------------ 5. ligacao
    def ahead_key(self):
        return "".join(sha_file(f) for f in (self.ahead_lines, os.path.join(R, "tools", "make_ahead.py")) if f) if self.a.beside else ""

    def ahead(self, exe, binutils):
        """a lista do codigo que src/scar_ahead.c busca antes da hora, com os enderecos deste programa"""
        if self.a.beside and self.ahead_lines:
            say(run("make_ahead", [*PY, os.path.join(R, "tools", "make_ahead.py"), "fit", "--binutils", binutils, "--exe", exe, "--lines", self.ahead_lines], self.B))

    def link_vita(self, objs, bid):
        title = self.v["VITA_TITLEID"]
        if self.a.tags:                                         # um icone so dele
            title = title[:8] + str((int(title[8]) + 1) % 10)
        name = "%s %s%s" % (bid.split("_")[0], self.one("PACK_TITLE") or "PS2RC", " MEDIDOR" if self.a.tags else "")
        if not re.fullmatch(r"[A-Z]{4}\d{5}", title):
            raise Fail("FALHOU: [id] vita_titleid '%s' (4 letras maiusculas e 5 numeros)" % title)
        tail = [*self.v["PACK_VITA_LDFLAGS"], *LIBS]
        key = sha("\n".join([self.cc, stamp(self.cc), *self.ld, *tail, objs, title, name, sha_file(self.order) if self.order else "", self.ahead_key()]))
        if self.linked("ps2rc.vpk", key):
            return
        for f in ("ps2rc.elf", "ps2rc.velf", "eboot.bin", "param.sfo", "ps2rc.vpk"):
            if os.path.exists(self.p(f)):
                os.remove(self.p(f))
        tool = lambda n: os.path.join(SDK, "bin", n)            # noqa: E731

        def link(pad):
            extra = []
            if pad:
                with open(self.p("obj", "vita_pad.S"), "w") as f:
                    f.write('\t.section .text.zz_vita_pad,"ax"\n\t.globl ps2rc_vita_pad\nps2rc_vita_pad:\n\t.space %d\n' % pad)
                run("vita_pad.S", [self.cc, *ARCH, "-c", "obj/vita_pad.S", "-o", "obj/vita_pad.o"], self.B)
                extra = ["-Wl,-u,ps2rc_vita_pad", "obj/vita_pad.o"]
            run("ligacao de ps2rc.elf", [self.cc, *self.ld, "-o", "ps2rc.elf", "@objs.rsp", *extra, *tail], self.B)
            out = run("readelf", [tool("arm-vita-eabi-readelf"), "-lW", "ps2rc.elf"], self.B)
            seg = [ln.split() for ln in out.splitlines() if re.match(r"\s*LOAD\s", ln)]
            if len(seg) < 2:
                raise Fail("FALHOU: ps2rc.elf tem %d segmentos LOAD (2 esperados)" % len(seg))
            return int(seg[1][2], 16) - int(seg[0][2], 16) - int(seg[0][4], 16)

        # vita-elf-create poe os dados dele no fim do codigo: precisa de 8 KB livres antes dos dados
        gap = link(12288 if self.a.lto else 0)
        if gap < 8192:
            say("o codigo termina %d bytes antes dos dados: ligando de novo com folga" % gap)
            link(8192)
        self.ahead("ps2rc.elf", os.path.join(SDK, "bin", "arm-vita-eabi-"))
        for t, out, args in (("vita-elf-create", "ps2rc.velf", ["ps2rc.elf", "ps2rc.velf"]),
                             ("vita-make-fself", "eboot.bin", ["-s", "ps2rc.velf", "eboot.bin"]),
                             ("vita-mksfoex", "param.sfo", ["-s", "TITLE_ID=" + title, name, "param.sfo"]),
                             ("vita-pack-vpk", "ps2rc.vpk", ["-s", "param.sfo", "-b", "eboot.bin", "ps2rc.vpk"])):
            o = run(t, [tool(t), *args], self.B)
            if not os.path.exists(self.p(out)):
                raise Fail("FALHOU: %s nao criou %s\n%s" % (t, out, o))
        for f, t in (("build_id.txt", bid), ("link.key", key)):
            with open(self.p(f), "w") as h:
                h.write(t)
        say(run("size", [tool("arm-vita-eabi-size"), "ps2rc.elf"], self.B))
        say("pronto: %s (%.2f MB), id %s, titulo %s" % (self.p("ps2rc.vpk"), os.path.getsize(self.p("ps2rc.vpk")) / 1048576, bid, title))

    def link_pc(self, objs):
        ld = [*self.ld, "-o", "ps2rc_host", "@objs.rsp", *self.v["PACK_HOST_LDFLAGS"], "-lz", "-lm"]
        key = sha("\n".join([self.cc, stamp(self.cc), *ld, objs, self.ahead_key()]))
        if self.linked("ps2rc_host", key):
            return
        if os.path.exists(self.p("ps2rc_host")):
            os.remove(self.p("ps2rc_host"))
        run("ligacao de ps2rc_host", [self.cc, *ld], self.B)
        with open(self.p("ps2rc_host"), "rb") as f:
            arm = f.read(20)[18:] == b"\x28\0"
        if arm:                                                 # so o modelo do processador do Vita (o qemu)
            self.ahead("ps2rc_host", "arm-linux-gnueabihf-")
        with open(self.p("link.key"), "w") as f:
            f.write(key)
        say("pronto: %s (%.1f MB)" % (self.p("ps2rc_host"), os.path.getsize(self.p("ps2rc_host")) / 1048576))

    def linked(self, out, key):
        same = os.path.exists(self.p(out)) and os.path.exists(self.p("link.key")) and read(self.p("link.key")) == key
        if same:
            say("ligacao: sem mudancas")
        elif os.path.exists(self.p("link.key")):
            os.remove(self.p("link.key"))
        return same

    def main(self):
        a = self.a
        self.pack = os.path.abspath(a.pack)
        if not os.path.isfile(os.path.join(self.pack, "pack.toml")):
            raise Fail("FALHOU: nao existe %s/pack.toml" % self.pack)
        self.extra = [os.path.abspath(d) for d in a.extra_sources] if a.extra_sources is not None else \
            [os.path.join(R, "src")] if self.pack == DEFAULT_PACK else []
        if a.count:
            if self.vita:
                raise Fail("FALHOU: --count e so para o PC")
            self.extra.append(os.path.join(R, "tools", "profile"))
            a.define.append("HLE_GPROF")
        self.order_dir = os.path.abspath(a.order_dir or os.path.join(R, "out", "ps2rc", "ordem"))
        lines = os.path.join(self.order_dir, "ahead_lines.txt")
        self.ahead_lines = lines if os.path.exists(lines) else ""
        self.branches = a.branches or (os.path.join(self.order_dir, "branches.txt") if self.vita else "")
        if self.branches == "none" or (not a.branches and not os.path.exists(self.branches)):
            self.branches = ""
        if self.branches and not os.path.isfile(self.branches):
            raise Fail("FALHOU: --branches: nao existe " + self.branches)
        for f in (self.cc, CORE):
            if not f or not os.path.exists(f):
                raise Fail("FALHOU: falta %s (tools/linux/montar.py --so-ferramentas)" % (f or "o gcc"))
        mark = self.p(".ps2rc-build")
        if os.path.isdir(self.B) and os.listdir(self.B) and not os.path.exists(mark):
            raise Fail("FALHOU: %s ja existe e nao e uma pasta de montagem" % self.B)
        for d in ("gen", "gen_prep", "hle/rt", "obj/gen", "obj/hle"):
            os.makedirs(self.p(d), exist_ok=True)
        with open(mark, "w") as f:
            f.write(a.target + "\n")
        self.lock = open(self.p(".lock"), "w")
        try:
            fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise Fail("FALHOU: outra montagem esta usando " + self.B)
        open(self.p("compile.log"), "w").close()
        os.environ.update(PATH=os.path.join(SDK, "bin") + os.pathsep + os.environ["PATH"], VITASDK=SDK, PS2RC_WORK=os.path.abspath(a.work))
        os.environ.setdefault("PS2RC_LOCAL", self.p("no-local.toml"))          # nenhum local.toml e necessario

        self.core = self.copy_core()
        self.v = pack_values(self.core, self.pack, not a.only_hle)
        self.hooks = self.one("PACK_HOOKS")
        if not os.path.isfile(self.hooks):
            raise Fail("FALHOU: nao existe a lista de ganchos " + self.hooks)
        if a.beside:                                                           # o desenho ao lado do jogo tem ganchos proprios
            extra = os.path.join(self.pack, "hooks_beside.def")
            if not os.path.isfile(extra):
                raise Fail("FALHOU: --beside precisa de " + extra)
            both = read(self.hooks) + "\n" + read(extra)
            self.hooks = self.p("hooks_all.def")
            if not os.path.isfile(self.hooks) or read(self.hooks) != both:
                with open(self.hooks, "w", newline="\n") as f:
                    f.write(both)
        self.sig = ""
        if not a.only_hle:
            self.generate()
        gen_args, hle_args, asm_args = self.flags(self.collect())
        if a.tags:
            hle_args = [*hle_args, "-DSCAR_TAGS"]
        bid = self.build_id(gen_args, hle_args) if self.vita else ""

        watched = ["%s/%s" % (d, os.path.basename(f)) for d in ("gen", "hle", "hle/rt") for f in files_in(self.p(d)) if f.endswith((".h", ".def"))]
        low = [x for x in watched if not x.startswith("hle/") or x.startswith("hle/rt/")]
        ee, gen, hle, names = a.gen_ee.split(), [], [], {}
        if not a.only_hle:
            for f in sorted(self.gen_files(r".*\.c"), key=os.path.getsize, reverse=True):
                n = os.path.basename(f)
                gen.append(self.unit("gen/" + n, "obj/gen/%s.o" % n[:-2], gen_args + (ee if re.match(r"(main|ov\d+)_", n) else []), " ".join(low)))
        for f in files_in(self.p("hle")):
            n = os.path.basename(f)
            if not n.endswith((".c", ".S")):
                continue
            if n[:-2] in names:
                raise Fail("FALHOU: .c e .S com o mesmo nome: " + n[:-2])
            names[n[:-2]] = 1
            args = asm_args if n.endswith(".S") else hle_args
            if self.vita and n.endswith(".c") and "HLE_BUILD_ID" in read(f):
                args = [*args, '-DHLE_BUILD_ID="%s"' % bid]
            hle.append(self.unit("hle/" + n, "obj/hle/%s.o" % n[:-2], args, " ".join(watched)))
        say("compilando com %d processos: %d unidades convertidas, %d do HLE" % (a.jobs, len(gen), len(hle)))
        n2 = self.compile(hle, watched)                         # o HLE primeiro: e curto, e um erro nele aparece antes da parte demorada
        n1 = self.compile(gen, low)
        say("compilados: %d de %d convertidas, %d de %d do HLE" % (n1, len(gen), n2, len(hle)))
        if a.only_hle or a.no_link:
            return
        keep = {self.p(u.obj) for u in gen + hle}
        for d in ("gen", "hle"):                                # objetos de fontes que nao existem mais
            for f in files_in(self.p("obj", d)):
                if re.sub(r"\.o\..*$", ".o", f) not in keep:
                    os.remove(f)
        with open(self.p("objs.rsp"), "w", encoding="utf-8") as f:
            f.write("\n".join(u.obj for u in gen + hle) + "\n")
        objs = "\n".join("%s %s" % (u.obj, stamp(self.p(u.obj))) for u in gen + hle)
        self.link_vita(objs, bid) if self.vita else self.link_pc(objs)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Build-Ps2rc.ps1 em Linux")
    ap.add_argument("-t", "--target", choices=("pc", "vita"), default="pc")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    ap.add_argument("--pack", default=DEFAULT_PACK)
    ap.add_argument("--work", default=os.environ.get("PS2RC_WORK") or os.path.join(R, "out", "ps2rc"))
    ap.add_argument("--build-dir")
    ap.add_argument("--core-edits")
    ap.add_argument("--extra-sources", nargs="*")
    ap.add_argument("--gen-ee", default="", help="opcoes extras so para o codigo convertido do jogo")
    ap.add_argument("--define", action="append", default=[])
    ap.add_argument("--lto", action="store_true")
    ap.add_argument("--tags", action="store_true", help="montagem de medicao: cada funcao convertida deixa uma marca (src/scar_tag.h)")
    ap.add_argument("--beside", action="store_true", help="o desenho de um quadro ao lado do jogo do seguinte (src/scar_beside.c)")
    ap.add_argument("--model", action="store_true", help="so no PC, com um gcc de ARM no PATH: o codigo do jogo como no Vita, para o modelo do processador (tools/profile-cpu)")
    ap.add_argument("--count", action="store_true", help="so no PC: a partida grava branch-counts.txt; use outra --build-dir")
    ap.add_argument("--no-link", action="store_true", help="para depois de compilar")
    ap.add_argument("--saves", choices=("drop", "keep"), default="drop")
    ap.add_argument("--order-dir")
    ap.add_argument("--branches")
    ap.add_argument("--build-id")
    ap.add_argument("--only-hle", action="store_true", help="so compila o runtime, sem o jogo convertido e sem ligar")
    try:
        Build(ap.parse_args(argv)).main()
    except Fail as e:
        print(e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
