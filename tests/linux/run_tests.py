"""Testes da montagem em Linux (tools/linux), sem nada do jogo. Uns 3 minutos. So usa out/ps2rc/tests/linux.

    python3 tests/linux/run_tests.py        (antes: python3 tools/linux/montar.py --so-ferramentas)

  1. as opcoes de compilador e de ligacao sao as mesmas de Build-Ps2rc.ps1;
  2. o programa de exemplo do PS2RC: convertido, montado, executado no PC e empacotado em VPK (como tests/build/Test-Build.ps1);
  3. o runtime do Scarface inteiro compila para PC e Vita, e no Vita so ficam faltando na ligacao os nomes do codigo convertido;
  4. perfil.py: contagens de chamadas e desvios do exemplo viram order.ld, inline.txt e branches.txt, e a montagem do Vita obedece aos tres;
  5. montar.py: imagem errada recusada, e o VPK oficial com a capa e as opcoes.
"""
import contextlib
import io
import os
import re
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
R = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(R, "tools", "linux"))
import build                                                    # noqa: E402
import montar                                                   # noqa: E402
import perfil                                                   # noqa: E402

W = os.path.join(R, "out", "ps2rc", "tests", "linux")
P, C = os.path.join(W, "pack"), build.CORE
bad = 0


def check(what, ok, out=""):
    global bad
    print("ok   " if ok else "FAIL ", what, flush=True)
    if not ok:
        bad += 1
        print("\n".join("      | " + x for x in str(out).splitlines()[-25:]))


def sh(*cmd, **kw):
    p = subprocess.run(cmd, capture_output=True, text=True, errors="replace", **kw)
    return p.returncode, p.stdout + p.stderr


def make(target, *more, pack=P):
    return sh(*build.PY, os.path.join(R, "tools", "linux", "build.py"), "-t", target, "--pack", pack, "--work", W,
              "--build-dir", os.path.join(W, "build-" + target), *more)


def put(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def options(text):
    """Palavras que parecem opcao do gcc ou biblioteca, sem os valores montados na hora."""
    return {x for x in re.findall(r"(?<![\w-])-(?:[OWfml]|std|param|DHLE|DRMB)[\w=+,.:-]*", text)}


def same_options():
    win = montar.ps1("Build-Ps2rc.ps1").split("# ------------------------------------------------------------ 4. compilacao")[1]
    # fora: a parte do PC do Windows e as montagens de medicao, que nao existem aqui
    drop = r"\$win = .*|.*\$PgoRecord.*|(?s:        if \(\$PgoUse\) \{\n.*?\n        \}\n)|.*ps2rc_host\.exe.*"
    a = options(re.sub(drop, "", win))
    b = options(build.read(os.path.join(R, "tools", "linux", "build.py")).split('"""', 2)[2])
    # do PowerShell, do readelf, e duas que aqui sao escritas em partes 
    other = {"-lW", "-lt", "-like", "-match", "-fno-reorder-functions:", "-fdebug-prefix-map=", "-fmacro-prefix-map="}
    miss = sorted(a - b - other)
    check("opcoes do compilador: todas as %d do script do Windows estao aqui" % len(a), not miss and len(a) > 40, miss)


def example():
    shutil.rmtree(W, ignore_errors=True)
    os.makedirs(os.path.join(P, "src"))
    shutil.copyfile(os.path.join(C, "games", "example", "hooks.def"), os.path.join(P, "hooks.def"))
    put(os.path.join(P, "pack.toml"), build.read(os.path.join(C, "games", "example", "pack.toml")).replace("[build]", '[build]\nsources = ["src"]'))
    shutil.copyfile(os.path.join(R, "tests", "build", "test_pack.c"), os.path.join(P, "src", "test_pack.c"))
    put(os.path.join(P, "src", "test_pack.h"), "#define TEST_VALUE 41\n")
    rc, o = make("pc")
    check("sem conversao: recusado", rc == 1 and "nao ha traducao" in o, o)
    rc, o = sh(*build.PY, os.path.join(R, "tests", "build", "make_example_elf.py"), C, os.path.join(W, "example"))
    check("example.S montado", rc == 0, o)
    rc, o = sh(*build.PY, os.path.join(R, "tools", "ps2rc_translate.py"), "--pack", P)
    check("convertido com os acrescimos do Scarface: 9 funcoes", rc == 0 and "9 translated, 0 stubbed" in o, o)
    with ThreadPoolExecutor(2) as ex:
        pc, vita = ex.map(lambda t: make(t, "--jobs", "2", *(["--lto"] if t == "vita" else [])), ("pc", "vita"))
    check("montagem de PC", pc[0] == 0, pc[1])
    check("montagem do Vita com -Lto", vita[0] == 0, vita[1])


def play(*more, exe=None):
    exe = exe or os.path.join(W, "build-pc")
    d = os.path.join(W, "example")
    log = os.path.join(W, "run.log")
    rc, o = sh(os.path.join(exe, "ps2rc_host"), "--elf", os.path.join(d, "disc", "EXAMPLE.ELF"), "--disc", os.path.join(d, "disc"),
               "--discmap", os.path.join(d, "discmap.txt"), "--log", log, "--max-seconds", "20", *more, timeout=60, stdin=subprocess.DEVNULL, cwd=exe)
    return rc, build.read(log) if os.path.exists(log) else o


def run_example():
    rc, t = play("--psp-layout")
    check("executa: codigo 0 e a saida esperada", rc == 0 and "TTY: PS2RC example: hello from a PS2 program translated to C" in t and
          "state 90afa006 000006ea c069b4d7 00011242 fffff8da" in t and "guest Exit(0)" in t and
          "main-loop iterations (0x100E00 calls): 60" in t, t)
    check("o modulo do pack entrou", "test pack: value 41," in t, t)
    rc, t = play("--test", "crash")
    # em Linux o relatorio so da nome as funcoes exportadas: quem caiu e estatica, vale quem a chamou
    check("queda: sinal 11, codigo 6 e os nomes no relatorio", rc == 6 and "HOST SIGNAL 11" in t and
          "(hle_pack_frame_tick+" in t and "(fn_00100e00+" in t, t)
    z = zipfile.ZipFile(os.path.join(W, "build-vita", "ps2rc.vpk"))
    check("o VPK tem o programa e o param.sfo", {"eboot.bin", "sce_sys/param.sfo"} <= set(z.namelist()) and z.read("eboot.bin")[:3] == b"SCE")


def incremental():
    line = lambda o: (re.findall(r"compilados: (\d+) de \d+ convertidas, (\d+) de", o) or [("?", "?")])[0]     # noqa: E731
    rc, o = make("pc")
    check("nada mudou: nada compilado nem ligado", rc == 0 and line(o) == ("0", "0") and "ligacao: sem mudancas" in o, o)
    rc, o = make("vita", "--lto", "--jobs", "2")
    check("Vita, nada mudou: idem", rc == 0 and line(o) == ("0", "0") and "ligacao: sem mudancas" in o, o)
    put(os.path.join(P, "src", "test_pack.h"), "#define TEST_VALUE 42\n")
    os.utime(os.path.join(P, "src", "test_pack.h"), (1e9, 1e9))
    rc, o = make("pc")
    check("cabecalho mudou: so quem o usa", rc == 0 and line(o) == ("0", "1"), o)
    check("o cabecalho novo esta no programa", "test pack: value 42," in play("--psp-layout")[1])
    rc, o = make("pc", "--gen-ee=-DTEST_FLAG")
    check("opcao do codigo convertido: so as unidades dele", rc == 0 and line(o)[0] == "2" and line(o)[1] == "0", o)
    edit = os.path.join(P, "core-edits", "a.json")
    js = '[{"file": "hle/core/hle_main.c", "old": "%s", "new": "guest BREAK (edited) %%u at", "why": "teste"}]'
    put(edit, js % "guest BREAK %u at")
    rc, o = make("pc", "--gen-ee=-DTEST_FLAG")
    check("ajuste do nucleo: na copia, um objeto refeito", rc == 0 and line(o) == ("0", "1") and
          "(edited)" not in build.read(os.path.join(C, "hle", "core", "hle_main.c")), o)
    put(edit, js % "guest break %u at")
    rc, o = make("pc")
    check("ajuste que nao se aplica: recusado", rc == 1 and "a.json ajuste 1: o texto 'old' aparece 0 vezes" in o, o)
    os.remove(edit)
    broken = os.path.join(P, "src", "broken.c")
    put(broken, "int broken(void) { return missing_name; }\n")
    rc, o = make("pc")
    check("erro de compilacao: para e mostra", rc == 1 and "missing_name" in o and "undeclared" in o, o)
    put(broken, "int not_there(void); int broken(void) { return not_there(); }\n")
    rc, o = make("pc")
    check("erro de ligacao: para, mostra e nao deixa programa velho", rc == 1 and "undefined reference to `not_there" in o and
          not os.path.exists(os.path.join(W, "build-pc", "ps2rc_host")), o)
    os.remove(broken)
    rc, o = make("pc")
    check("fonte removida: monta de novo", rc == 0 and not os.path.exists(os.path.join(W, "build-pc", "obj", "hle", "broken.o")), o)


def runtime():
    """O runtime do Scarface, com uma tabela vazia no lugar dos programas da VU0 (que saem do jogo)."""
    put(os.path.join(W, "vu0", "scar_vu0_sets.c"), '#include "scar_vu0.h"\nconst ScarVu0Set scar_vu0_sets[] = {\n    { 0, 0, 0 }\n};\n')
    def one(x):
        return sh(*build.PY, os.path.join(R, "tools", "linux", "build.py"), "-t", x[1], "--only-hle", "--jobs", "1", "--work", W,
                  "--build-dir", os.path.join(W, "runtime-" + x[0]), *x[2:])
    with ThreadPoolExecutor(4) as ex:
        pc, vita, count, calls = ex.map(one, (("pc", "pc"), ("vita", "vita"), ("count", "pc", "--count", "--branches", "none"),
                                             ("calls", "pc", "--tags", "--gen-ee=-DSCAR_ORDER", "--define", "SCAR_ORDER", "--branches", "none")))
    check("runtime do Scarface compila para o PC", pc[0] == 0, pc[1])
    check("runtime do Scarface compila para o Vita", vita[0] == 0, vita[1])
    check("runtime do Scarface compila nas duas montagens de contagem", calls[0] == 0 and count[0] == 0, calls[1] + count[1])
    d = os.path.join(W, "runtime-vita")
    objs = [f for f in build.files_in(os.path.join(d, "obj", "hle")) if f.endswith(".o")]
    rc, o = sh(os.path.join(build.SDK, "bin", "arm-vita-eabi-gcc"), *build.ARCH, "-Wl,-q", "-Wl,--warn-unresolved-symbols", *build.WRAP,
               "-o", os.path.join(d, "t.elf"), *objs, *build.LIBS, env=dict(os.environ, VITASDK=build.SDK))
    miss = set(re.findall(r"undefined reference to `([^']+)'", o))
    game = r"fn_[0-9a-f]{8}(__guest)?|(ov\d+_)?rc_\w+|hle_pz_\w+|hle_(n_)?extra_fns|scar_iop_(audio|core|sdrdrv)"
    left = sorted(x for x in miss if not re.fullmatch(game, x))
    check("ligacao do Vita: so faltam os %d nomes do codigo convertido" % len(miss), rc == 0 and miss and not left, left or o)


def tuning():
    """O caminho inteiro dos ajustes de velocidade, com o programa de exemplo no lugar do jogo."""
    q = os.path.join(W, "pack-perfil")
    shutil.rmtree(q, ignore_errors=True)
    shutil.copytree(P, q)
    for f in ("scar_probe.c", "scar_probe.h", "scar_tag.h"):
        shutil.copyfile(os.path.join(R, "src", f), os.path.join(q, "src", f))
    os.makedirs(os.path.join(q, "core-edits"), exist_ok=True)
    shutil.copyfile(os.path.join(build.DEFAULT_PACK, "core-edits", "tags.json"), os.path.join(q, "core-edits", "tags.json"))
    put(os.path.join(q, "src", "report.c"), '#include "scar_probe.h"\nvoid hle_pack_report(void) { scar_probe_report(); }\n')
    d = {x: os.path.join(W, "perfil-" + x) for x in ("calls", "count", "sizes", "vita", "ordem")}
    none = ("--branches", "none", "--order-dir", os.path.join(W, "nada"), "--jobs", "1")

    def one(x):
        return sh(*build.PY, os.path.join(R, "tools", "linux", "build.py"), "--pack", q, "--work", W, "--build-dir", d[x[0]], *none, *x[1:])
    with ThreadPoolExecutor(3) as ex:
        got = list(ex.map(one, (("calls", "-t", "pc", "--tags", "--gen-ee=-DSCAR_ORDER", "--define", "SCAR_ORDER"),
                                ("count", "-t", "pc", "--count"), ("sizes", "-t", "vita", "--no-link"))))
    check("montagens de contagem e de tamanhos", all(rc == 0 for rc, _o in got), "\n".join(o for rc, o in got if rc))
    for x, out in (("calls", "calls.txt"), ("count", "branch-counts.txt")):
        rc, t = play("--psp-layout", exe=d[x])
        check("a partida grava " + out, rc == 0 and os.path.exists(os.path.join(d[x], out)) and "guest Exit(0)" in t, t)
    calls = [ln.split() for ln in build.read(os.path.join(d["calls"], "calls.txt")).splitlines()]
    check("quem chama quem: o laco principal foi chamado 60 vezes", sum(int(n) for _a, b, n in calls if b == "00100e00") == 60, calls)
    size_file = os.path.join(W, "tamanhos.txt")
    perfil.sizes(d["sizes"], size_file)
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            perfil.reduce([os.path.join(d["calls"], "calls.txt")], [os.path.join(d["count"], "branch-counts.txt")],
                          os.path.join(d["count"], "map.txt"), size_file, d["ordem"], 60)
        err = ""
    except build.Fail as e:
        err = str(e)
    check("order.ld, inline.txt e branches.txt prontos", not err, err)
    if err:
        return
    shutil.rmtree(d["vita"], ignore_errors=True)
    rc, o = sh(*build.PY, os.path.join(R, "tools", "linux", "build.py"), "-t", "vita", "--lto", "--pack", q, "--work", W, "--build-dir", d["vita"],
               "--order-dir", d["ordem"])
    check("montagem do Vita com os ajustes", rc == 0 and "make_branches: " in o and "funcoes para embutir" in o, o)
    gen = "".join(build.read(f) for f in build.files_in(os.path.join(d["vita"], "gen")) if f.endswith(".c"))
    check("desvios medidos chegam ao compilador", "__builtin_expect_with_probability" in gen, o)
    want = re.findall(r"text\.(fn_[0-9a-f]{8})\)", build.read(os.path.join(d["ordem"], "order.ld")))
    rc, o = sh(os.path.join(build.SDK, "bin", "arm-vita-eabi-nm"), "-n", os.path.join(d["vita"], "ps2rc.elf"))
    # fn_X__guest e a original de uma funcao com gancho: e ela que segue a ordem, nao o gancho
    names = re.findall(r" [tT] (fn_[0-9a-f]{8})(__guest)?$", o, re.M)
    hooked = {x for x, g in names if g}
    have = [x for x, g in names if x in want and (g or x not in hooked)]
    check("as funcoes sairam na ordem medida: " + " ".join(have), len(have) > 2 and have == [x for x in want if x in have], (want, have))


def refused_runs():
    """Uma partida que nao chegou ao fim nao pode virar ajuste."""
    d = os.path.join(W, "partida")
    ok = "SCRIPT: blank 2100: a(); -> \"\"\nDRAW: 9 frames, 99 draws; 500 meshes made (1 again), 2 textures\n"
    for what, log, rc, good in (("completa", ok, 0, True), ("com erro fatal", ok + "FATAL: x\n", 0, False), ("sem o comando", "", 0, False), ("interrompida", ok, 7, False),
                                ("parada num menu", ok.replace("500 meshes", "499 meshes"), 0, False)):
        put(os.path.join(d, "run.log"), log)
        put(os.path.join(d, "calls.txt"), "1 2 3\n")
        try:
            perfil.check_run("teste", d, ["2100 a();"], rc, "calls.txt", 500)
            got = True
        except build.Fail:
            got = False
        check("partida %s: %s" % (what, "aceita" if good else "recusada"), got == good)


def driver():
    d, keep = os.path.join(W, "driver"), montar.INPUT
    montar.INPUT = d
    os.makedirs(d)
    for what, data, say in (("um arquivo que nao e .iso", b"\0" * 40000, "nao e uma imagem .iso"),):
        with open(os.path.join(d, "x.iso"), "wb") as f:
            f.write(data)
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                montar.disc("")
            got = "aceito"
        except SystemExit as e:
            got = str(e)
        check("recusado: " + what, say in got, got)
    montar.INPUT = keep
    out = os.path.join(d, "scarface.vpk")
    mine = montar.CUSTOM = os.path.join(d, "custom")
    title, name, opts = montar.official()
    bid = montar.pack_vpk(os.path.join(W, "build-vita"), out, title, name, opts)
    z = zipfile.ZipFile(out)
    check("VPK oficial: capa, titulo %s, opcoes e id %s" % (title, bid), z.read("args.txt").decode() == opts + "\n" and
          title.encode() in z.read("sce_sys/param.sfo") and z.testzip() is None and
          z.read("sce_sys/icon0.png") == open(os.path.join(R, "capa", "icon0.png"), "rb").read() and
          "sce_sys/livearea/contents/template.xml" in z.namelist(), z.namelist())
    # o nome e as imagens da pessoa
    os.makedirs(mine)
    put(os.path.join(mine, "name.txt"), "\ufeffMeu Jogo\r\n")

    def png(name, w, h, form, line, how=0):
        chunk = lambda k, b: struct.pack(">I", len(b)) + k + b + struct.pack(">I", zlib.crc32(k + b))
        with open(os.path.join(mine, name), "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", w, h, 8, form, 0, 0, 0)) + chunk(b"IDAT", zlib.compress((bytes([how]) + line) * h)) + chunk(b"IEND", b""))

    def built():
        with contextlib.redirect_stdout(io.StringIO()):
            montar.pack_vpk(os.path.join(W, "build-vita"), out, title, name, opts)
        return zipfile.ZipFile(out)
    z = built()
    same = open(os.path.join(R, "capa", "pic0.png"), "rb").read()
    check("custom: so o nome", b"Meu Jogo\0" in z.read("sce_sys/param.sfo") and name.encode() not in z.read("sce_sys/param.sfo") and z.read("sce_sys/pic0.png") == same)
    png("cover.png", 700, 400, 2, bytes((200, 40, 40)) * 350 + bytes((40, 40, 200)) * 350)
    png("icon0.png", 64, 64, 6, bytes((0, 255, 0, 255)) * 64)
    z = built()
    size = {q: struct.unpack(">2I5B", z.read("sce_sys/" + q)[16:29]) for q in ("icon0.png", "pic0.png", "livearea/contents/bg.png", "livearea/contents/startup.png")}
    check("custom: uma imagem para tudo, nos tamanhos e cores do Vita", size == {"icon0.png": (128, 128, 8, 3, 0, 0, 0), "pic0.png": (960, 544, 8, 3, 0, 0, 0),
          "livearea/contents/bg.png": (840, 500, 8, 3, 0, 0, 0), "livearea/contents/startup.png": (280, 158, 8, 3, 0, 0, 0)}, size)
    with open(os.path.join(d, "x.png"), "wb") as f:
        f.write(z.read("sce_sys/icon0.png"))
    p = montar.custom_art.Picture(os.path.join(d, "x.png")).lines[64][:3]
    with open(os.path.join(d, "x.png"), "wb") as f:
        f.write(z.read("sce_sys/pic0.png"))
    q = montar.custom_art.Picture(os.path.join(d, "x.png")).lines[270]
    near = lambda a, b: all(abs(x - y) < 6 for x, y in zip(a, b))
    check("custom: as cores certas em cada lugar", near(p, (0, 255, 0)) and near(q[:3], (200, 40, 40)) and near(q[-3:], (40, 40, 200)), (p, q[:3], q[-3:]))
    for what, file, data in (("nome com acento", "name.txt", "Ação".encode()), ("nome longo", "name.txt", b"x" * 51), ("JPG com nome de PNG", "bg.png", b"\xff\xd8\xff\xe0" * 9),
                             ("PNG cortado", "bg.png", same[:3000]), ("arquivo com outro nome", "capa.jpg", b"x")):
        with open(os.path.join(mine, file), "wb") as f:
            f.write(data)
        try:
            built()
            got = "aceito"
        except SystemExit as e:
            got = str(e)
        os.remove(os.path.join(mine, file))
        check("custom recusado: " + what, "custom/" + file in got, got)


# com nomes na linha de comando, so essas partes, sobre o que a ultima rodada completa deixou em out/
STEPS = (same_options, example, run_example, incremental, runtime, tuning, refused_runs, driver)
if set(sys.argv[1:]) - {x.__name__ for x in STEPS}:
    sys.exit("partes: " + " ".join(x.__name__ for x in STEPS))
os.environ.update(PS2RC_WORK=W, PS2RC_LOCAL=os.path.join(W, "none.toml"))
for step in STEPS:
    if len(sys.argv) == 1 or step.__name__ in sys.argv[1:]:
        step()
print("FALHAS: %d" % bad if bad else "TUDO CERTO")
sys.exit(bool(bad))
