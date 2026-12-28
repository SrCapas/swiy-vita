"""MONTAR.bat em Linux: do disco da propria pessoa ate o VPK. Se parar, rode de novo que ele continua.

    python3 tools/linux/montar.py --so-ferramentas            baixa e confere as ferramentas
    python3 tools/linux/montar.py --iso /pasta/jogo.iso
    python3 tools/linux/montar.py --drive LINK                baixa antes a imagem de um link do Google Drive (arquivo compartilhado por link)

Precisa: Linux x86-64 com gcc, make, zlib (zlib1g-dev), curl, tar e Python 3.11 ou mais novo; uns 20 GB livres; a imagem do SEU disco (SLUS-21111, 1.00).
A imagem fica em input/ps2 e o resultado em out/vita-pronto; as duas pastas ficam fora do git. Nao passe adiante o que sair em out/.

As versoes e os hashes das ferramentas, os modulos de som, as opcoes do jogo e o LEIA-ME sao lidos dos scripts do Windows, que sao a referencia.
"""
import argparse
import glob
import hashlib
import os
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import build                                                    # noqa: E402
import perfil                                                   # noqa: E402
sys.path.insert(0, os.path.join(build.R, "tools"))
import custom_art                                               # noqa: E402

R, CORE, SDK, PACK = build.R, build.CORE, build.SDK, build.DEFAULT_PACK
TOOLS, DOWN = os.path.join(R, "tools"), os.path.join(R, "toolchain", "downloads")
CUSTOM = os.path.join(R, "custom")
W, INPUT = os.path.join(R, "out", "ps2rc"), os.path.join(R, "input", "ps2")
PY = build.PY
T0 = time.time()
# a mesma versao do vitasdk de Montar-Scarface.ps1 (release sdk-snapshot-20261220.1024.1, um so build_id), na edicao de Linux
SDK_URL = ("https://github.com/vitasdk/autobuilds/releases/download/sdk-snapshot-20261220.1024.1/vitasdk-x86_64-linux-gnu-2026-12-20_22-00-28.tar.bz2",
           "6852ccd08c3c95291370670f1d723f455283be5c8109ac16e57b31c0619f87fa")


def say(s):
    print("[%5.1f min] %s" % ((time.time() - T0) / 60, s), flush=True)


def die(s):
    sys.exit("PAROU: " + s)


def ps1(name):
    return build.read(os.path.join(TOOLS, name)).replace("\r\n", "\n")


def find(pattern, text, what):
    m = re.search(pattern, text)
    if not m:
        die("nao achei %s no script do Windows: ele mudou, atualize tools/linux/montar.py" % what)
    return m


def run(what, cmd, **kw):
    if subprocess.run(cmd, **kw).returncode:
        die(what + " falhou")


def python(what, script, *args, **kw):
    run(what, [*PY, os.path.join(TOOLS, script), *args], **kw)


def done(path, text="ok"):
    with open(path, "w") as f:
        f.write(text)


# ---------------------------------------------------------------- 1. ferramentas
def get(name, url, want):
    f = os.path.join(DOWN, name)
    if not os.path.exists(f):
        say("baixando " + name)
        run("baixar " + name, ["curl", "-fsSL", "--retry", "3", "-o", f + ".parte", url])
        os.replace(f + ".parte", f)
    if want and build.sha_file(f) != want:
        os.remove(f)
        die("%s nao e o arquivo esperado (o endereco pode ter um mais novo). Apaguei o que baixou" % name)
    return f


def tools():
    for x in ("gcc", "make", "curl", "tar"):
        if not shutil.which(x):
            die("falta o programa " + x)
    os.makedirs(DOWN, exist_ok=True)
    text = ps1("Montar-Scarface.ps1")
    base = find(r"\$sdk = '([^']+)'", text, "o endereco dos pacotes do vitasdk")[1]
    ready = os.path.join(SDK, ".pronto")
    if not os.path.exists(ready):
        # as bibliotecas sao de ARM, iguais nos dois sistemas: mesmo arquivo e mesmo hash
        libs = [get(n + ".tar.xz", "%s/%s.tar.xz" % (base, n), find(r'\$sdk/%s\.tar\.xz", \'(\w{64})\'' % n, text, "o hash de " + n)[1])
                for n in ("zlib", "vitaShaRK", "SceShaccCgExt", "taihen")]
        sdk = get(os.path.basename(SDK_URL[0]), *SDK_URL)
        say("abrindo o vitasdk")
        shutil.rmtree(SDK, ignore_errors=True)
        run("vitasdk", ["tar", "-xjf", sdk, "-C", os.path.dirname(SDK)])
        for f in libs:
            run(f, ["tar", "-xJf", f, "-C", os.path.join(SDK, "arm-vita-eabi")])
        done(ready)
    if not os.path.isdir(os.path.join(build.PYLIB, "elftools")):
        m = find(r"\('(pyelftools-[^']+\.whl)', '([^']+)', '(\w{64})'\)", text, "o pyelftools")
        shutil.unpack_archive(get(*m.groups()), build.PYLIB, "zip")
    if not os.path.exists(os.path.join(CORE, "ps2rc", "pipeline", "translate.py")):
        rev = find(r"\$rev = '(\w{40})'", text, "a versao do nucleo")[1]
        t = get("PS2RC-Vita-custom-%s.tar.gz" % rev, "https://github.com/Handsome-B/PS2RC-Vita-custom/archive/%s.tar.gz" % rev, "")
        os.makedirs(CORE, exist_ok=True)
        run("nucleo", ["tar", "-xzf", t, "-C", CORE, "--strip-components=1"])
    for f in (os.path.join(SDK, "bin", "arm-vita-eabi-gcc"), os.path.join(SDK, "arm-vita-eabi", "include", "zlib.h"), os.path.join(CORE, "LICENSE")):
        if not os.path.exists(f):
            die("falta " + f)
    say("ferramentas prontas")


# ---------------------------------------------------------------- 2. o disco da pessoa
def fetch_drive(link):
    m = re.search(r"/d/([\w-]{20,})", link) or re.search(r"[?&]id=([\w-]{20,})", link)
    if not m:
        die("nao entendi o link do Drive: preciso do link de um arquivo, nao de uma pasta")
    f = os.path.join(INPUT, "scarface.iso")
    if os.path.exists(f):
        return
    say("baixando a imagem do Drive")
    run("baixar do Drive", ["curl", "-fL", "--retry", "5", "-C", "-", "-sS", "-o", f + ".parte",
                            "https://drive.usercontent.google.com/download?id=%s&export=download&confirm=t" % m[1]])
    with open(f + ".parte", "rb") as h:
        head = h.read(512)
    if b"<html" in head.lower() or b"<!doctype" in head.lower():
        os.remove(f + ".parte")
        die("o Drive devolveu uma pagina, nao o arquivo: confira se o link esta como 'qualquer pessoa com o link' e se o arquivo nao passou da cota")
    os.replace(f + ".parte", f)


def disc(iso):
    has = glob.glob(os.path.join(INPUT, "*.[iI][sS][oO]"))
    if not has:
        if not iso:
            die("diga onde esta a imagem do seu disco: --iso ou --drive")
        to = os.path.join(INPUT, "scarface.iso")
        try:
            os.link(iso, to)
        except OSError:
            say("copiando a imagem")
            shutil.copyfile(iso, to)
        has = [to]
    if len(has) != 1:
        die("deixe uma unica .iso em input/ps2")
    iso, d, c = has[0], os.path.join(W, "disc"), os.path.join(W, "conv")
    with open(iso, "rb") as f:
        f.seek(16 * 2048 + 1)
        if f.read(5) != b"CD001":
            die("isto nao e uma imagem .iso comum (se for .zip, .7z, .chd, .cso ou .bin, converta antes para .iso)")
    boot = os.path.join(d, "disc", "SLUS_211.11")
    if not os.path.exists(os.path.join(d, "iso_meta.bin")) or not os.path.exists(boot):
        say("lendo o disco")
        python("a leitura do disco", "ps2rc_disc_map.py", "--core", CORE, "--iso", iso, "--out", d)
    want = find(r'elf_sha256 = "(\w+)"', build.read(os.path.join(PACK, "pack.toml")), "o hash do jogo")[1]
    if not os.path.exists(boot) or build.sha_file(boot) != want:
        die("este disco e de outra versao: so serve a americana 1.00 (SLUS-21111)")
    os.makedirs(os.path.join(c, "overlays"), exist_ok=True)
    for f in ("SLUS_211.11", "SYSTEM.CNF"):
        shutil.copyfile(os.path.join(d, "disc", f), os.path.join(c, f))
    if len(glob.glob(os.path.join(c, "overlays", "ov*.bin"))) != 6:
        python("os blocos extras", "ps2rc_extract_overlays.py", CORE, os.path.join(c, "SLUS_211.11"), iso, os.path.join(W, "overlays"))
        for k in range(6, 12):
            shutil.copyfile(os.path.join(W, "overlays", "ov%d.bin" % k), os.path.join(c, "overlays", "ov%d.bin" % k))
    return iso


# ---------------------------------------------------------------- 3. conversao
def iop_modules():
    """A tabela de Convert-Iop.ps1: [(arquivo, simbolo, base, md5)]."""
    t = re.findall(r"File = '([^']+)';\s*Sym = '(\w+)';\s*Base = (0x[0-9A-Fa-f]+);\s*Md5 = '(\w{32})'", ps1("Convert-Iop.ps1"))
    if len(t) != 3:
        die("nao achei os tres modulos de som em Convert-Iop.ps1")
    return [(f, s, int(b, 16), m) for f, s, b, m in t]


def convert_iop(iso):
    """Convert-Iop.ps1: tira os IRX do disco e converte os tres do jogo, cada um no seu endereco."""
    out = os.path.join(W, "iop")
    irx, end = os.path.join(out, "irx"), 0x1000
    os.makedirs(irx, exist_ok=True)
    head = "import sys, os; sys.path.insert(0, %r); " % CORE
    run("os modulos IRX", [*PY, "-c", head + "from ps2rc.convert.iso9660 import IsoImage\n"
        "with IsoImage(sys.argv[1]) as iso:\n"
        "    es = [e for e in iso.files() if e.path.upper().startswith('IRX/') and e.path.upper().endswith('.IRX')]\n"
        "    for e in es: iso.copy_to(e, os.path.join(sys.argv[2], e.path.split('/')[-1].upper()))\n"
        "sys.exit(0 if es else 1)", iso, irx])
    made = []
    for name, sym, base, md5 in iop_modules():
        f = os.path.join(irx, name)
        if not os.path.exists(f):
            die(name + " nao esta no disco")
        with open(f, "rb") as h:
            got = hashlib.md5(h.read()).hexdigest()
        if got != md5:
            die("%s: md5 %s, esperado %s (outra versao do jogo?)" % (name, got, md5))
        c = os.path.join(out, sym + ".c")
        run("a conversao de " + name, [*PY, "-c", head + "from ps2rc.iop.__main__ import main; sys.exit(main(sys.argv[1:]))",
                                       "gen", f, "--base", hex(base), "-o", c + ".parte", "--sym", sym])
        t = build.read(c + ".parte")
        m = re.search(r'const IopModule\s+%s\s*=\s*\{\s*"[^"]*",\s*\w+,\s*"[0-9a-f]{32}",\s*(0x[0-9a-fA-F]+)u?,\s*(0x[0-9a-fA-F]+)u?,' % sym, t)
        if not m or md5 not in t:
            die("%s: o descritor nao saiu na forma esperada" % c)
        if int(m[1], 16) != base or base < end:
            die("%s: endereco %s errado ou por cima do modulo anterior" % (name, m[1]))
        end = base + int(m[2], 16)
        made.append(c)
    for c in made:
        os.replace(c + ".parte", c)


def convert(iso, jobs):
    if not all(os.path.exists(os.path.join(W, "iop", s + ".c")) for _f, s, _b, _m in iop_modules()):
        say("convertendo os modulos de som")
        convert_iop(iso)
    c, seeds, mark = os.path.join(W, "conv"), os.path.join(W, "extra_seeds.json"), os.path.join(W, "trans_uhxm", ".pronto")
    ver = "".join(build.sha_file(os.path.join(TOOLS, x))[:8] for x in ("ps2rc_translate.py", "ps2rc_functions.py")).upper()
    if not os.path.exists(mark) or build.read(mark) != ver:
        say("convertendo o jogo (varios minutos)")
        python("a lista de inicio", "ps2rc_translate.py", "--core", CORE, "--elf", os.path.join(c, "SLUS_211.11"), "--seeds", "--out", seeds)
        python("a busca de funcoes", "ps2rc_functions.py", CORE, c, W, "--seeds", seeds)
        python("a conversao", "ps2rc_translate.py", "--pack", PACK,
               env=dict(os.environ, PS2RC_CORE=CORE, PS2RC_WORK=W, PS2RC_DISC=c, PS2RC_TRANSLATE_JOBS=str(min(jobs, 6)),
                        PS2RC_LOCAL=os.path.join(W, "no-local.toml")))
        python("a conferencia da conversao", "check_exact_calls.py", W)
        done(mark, ver)


def make(*args):
    if build.main([str(x) for x in args]):
        die("a montagem falhou")


def play(iso, name, pad, seconds, extra):
    """Play-Ps2rc.ps1: o jogo no PC com um roteiro de botoes. Devolve a pasta da partida."""
    d = os.path.join(W, "runs", name)
    for x in ("frames", "card"):
        os.makedirs(os.path.join(d, x), exist_ok=True)
    pad = ",".join(x for x in ("5-5.3:0008,7-7.3:4000,9-9.3:0008,11-11.3:4000", pad) if x)
    cmd = [os.path.join(W, "build-pc", "ps2rc_host"), "--elf", os.path.join(W, "disc", "disc", "SLUS_211.11"), "--disc", os.path.join(W, "disc", "disc"),
           "--discmap", os.path.join(W, "disc", "discmap.txt"), "--disc-override", "DISC.ISO=" + iso, "--log", "run.log",
           "--max-seconds", str(seconds), "--memcard", "card", "--pad", pad, *extra]
    with open(os.path.join(d, "saida.txt"), "w") as o, open(os.path.join(d, "erros.txt"), "w") as e:
        try:
            subprocess.run(cmd, cwd=d, stdout=o, stderr=e, stdin=subprocess.DEVNULL, timeout=seconds + 12)
        except subprocess.TimeoutExpired:
            say(name + ": encerrado depois do limite")
    return d


def vu0(iso, jobs):
    """Os programas da VU0 so aparecem com o jogo andando: uma partida curta no PC, sem imagem."""
    d = os.path.join(W, "vu0")
    if os.path.exists(os.path.join(d, ".pronto")):
        return
    dump = os.path.join(d, "dump")
    os.makedirs(dump, exist_ok=True)
    python("a tabela da VU0", "convert_vu0.py", R)
    say("montando a versao de PC (para a partida curta)")
    make("-t", "pc", "--jobs", jobs)
    say("partida curta")
    text = ps1("Montar-Scarface.ps1")
    run_dir = play(iso, "montar", find(r"\$pad = '([^']+)'", text, "o roteiro da partida curta")[1], 120,
                   ["--gfx", "0", "--native", "1", "--fields", "2", "--max-frames", "5000", "--vu0-dump", dump])
    if not glob.glob(os.path.join(dump, "*.bin")):
        die("a partida curta nao chegou ao jogo: veja %s/run.log" % run_dir)
    python("os programas da VU0", "convert_vu0.py", R)
    done(os.path.join(d, ".pronto"))


# ---------------------------------------------------------------- 4. o VPK, como Make-VitaImage.ps1 -SoJogo
def official():
    """(titulo, nome, opcoes) do scarface.vpk em Make-VitaImage.ps1."""
    t = ps1("Make-VitaImage.ps1")
    m = find(r"Pack 'scarface\.vpk' \"[^\"]*build-vita-lto\" '(\w{9})' '([^']+)' \"([^\"]+)\"", t, "o scarface.vpk")
    opts = m[3].replace("$igual", find(r"\$igual = '([^']+)'", t, "as opcoes do jogo")[1])
    if "$" in opts:
        die("as opcoes do scarface.vpk mudaram de forma: " + opts)
    return m[1], m[2], opts


def pack_vpk(eboot_dir, out, title, name, opts):
    """Um VPK com a capa e as opcoes dentro. Devolve o id da montagem."""
    capa, pics = [], os.path.join(R, "out", "capa")
    try:
        name = custom_art.prepare(pics, CUSTOM) or name
    except custom_art.Refused as e:
        die(str(e))
    for q in ("icon0.png", "pic0.png", "livearea/contents/bg.png", "livearea/contents/startup.png", "livearea/contents/template.xml"):
        if not os.path.exists(os.path.join(pics, q)):
            die("falta capa/" + q)
        capa += ["-a", "%s=sce_sys/%s" % (os.path.join(pics, q), q)]
    d = os.path.dirname(out)
    os.makedirs(d, exist_ok=True)
    done(os.path.join(d, "args.txt"), opts + "\n")
    env = dict(os.environ, VITASDK=SDK)
    try:
        run("param.sfo", [os.path.join(SDK, "bin", "vita-mksfoex"), "-s", "TITLE_ID=" + title, "-s", "APP_VER=01.00", name, "param.sfo"], cwd=d, env=env)
        run(out, [os.path.join(SDK, "bin", "vita-pack-vpk"), "-s", "param.sfo", "-b", os.path.join(eboot_dir, "eboot.bin"), "-a", "args.txt=args.txt",
                  *capa, os.path.basename(out)], cwd=d, env=env, stdout=subprocess.DEVNULL)
    finally:
        for f in ("param.sfo", "args.txt"):
            if os.path.exists(os.path.join(d, f)):
                os.remove(os.path.join(d, f))
    return build.read(os.path.join(eboot_dir, "build_id.txt")).strip()


def image(iso):
    out, d = os.path.join(R, "out", "vita-pronto"), os.path.join(W, "disc")
    bid = pack_vpk(os.path.join(W, "build-vita-lto"), os.path.join(out, "scarface.vpk"), *official())
    text = find(r'(?s)if \(\$SoJogo\) \{\n    \$texto = @"\n(.*?)\n"@', ps1("Make-VitaImage.ps1"), "o LEIA-ME")[1].replace("$oficial", bid)
    with open(os.path.join(out, "LEIA-ME.txt"), "w", encoding="utf-8", newline="\r\n") as f:
        f.write(text)
    v = os.path.join(out, "COPIAR PARA ux0 data", "scarfacewiy")
    os.makedirs(os.path.join(v, "memcard"), exist_ok=True)
    for f in ("discmap.txt", "iso_meta.bin"):
        shutil.copyfile(os.path.join(d, f), os.path.join(v, f))
    shutil.copytree(os.path.join(d, "disc"), os.path.join(v, "disc"), dirs_exist_ok=True)
    whole = os.path.join(v, "disc", "DISC.ISO")
    if not os.path.exists(whole):
        os.link(iso, whole)
    say("PRONTO: %s (%s)" % (out, bid))


def main():
    ap = argparse.ArgumentParser(description="MONTAR.bat em Linux")
    ap.add_argument("--iso")
    ap.add_argument("--drive", metavar="LINK")
    ap.add_argument("--jobs", type=int, default=0)
    ap.add_argument("--so-ferramentas", action="store_true")
    ap.add_argument("--sem-perfil", action="store_true", help="nao mede o jogo: o VPK sai mais lento")
    a = ap.parse_args()
    mem = os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / (1 << 30)
    jobs = a.jobs or max(1, min(10, os.cpu_count() or 1, int(mem / 1.5)))
    for d in (W, INPUT):
        os.makedirs(d, exist_ok=True)
    tools()
    if a.so_ferramentas:
        return
    if a.drive:
        fetch_drive(a.drive)
    iso = disc(a.iso)
    convert(iso, jobs)
    vu0(iso, jobs)
    if a.sem_perfil:
        say("AVISO: --sem-perfil: o VPK sai sem os ajustes de velocidade medidos no PC (out/ps2rc/ordem)")
    elif not perfil.ready():
        say("medindo o jogo no PC para os ajustes de velocidade (duas montagens de contagem e tres cenas)")
        try:
            perfil.profile(iso, jobs)
        except build.Fail as e:
            die("%s\nO VPK nao foi montado: sem esses ajustes ele sairia mais lento (--sem-perfil monta assim mesmo)" % e)
    say("montando para o Vita")
    make("-t", "vita", "--lto", "--beside", "--jobs", jobs, "--build-dir", os.path.join(W, "build-vita-lto"))
    image(iso)


if __name__ == "__main__":
    main()
