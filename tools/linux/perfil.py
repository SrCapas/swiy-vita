"""Refaz out/ps2rc/ordem, os ajustes de velocidade medidos com o jogo andando no PC. Chamado por montar.py; precisa do jogo ja convertido.

    python3 tools/linux/perfil.py [--jobs N] [--so-partidas]      --so-partidas: aproveita as montagens de contagem que ja existem

Tres arquivos, que Build-Ps2rc.ps1 e tools/linux/build.py usam sozinhos na montagem do Vita:
  order.ld      as funcoes que rodam a cada quadro juntas na memoria (o cache de instrucoes tem 32 KB)
  inline.txt    as pequenas e muito chamadas, que o -Lto poe dentro de quem as chama
  branches.txt  para que lado vai cada desvio: o caminho comum em linha reta; liga tambem a pilha alinhada e -fno-schedule-insns
Como: duas montagens de PC que contam (--tags com SCAR_ORDER: quem chama quem; --count: cada desvio), as mesmas cenas nas duas, e as contas de
tools/make_order.py e tools/make_branches.py. Os numeros vem do jogo rodando: ficam em out/, nunca no repositorio.
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import build                                                    # noqa: E402

R, W = build.R, os.path.join(build.R, "out", "ps2rc")
TOOLS, ORDER = os.path.join(R, "tools"), os.path.join(W, "ordem")
CALLS, COUNT, SIZES = (os.path.join(W, "build-" + x) for x in ("pc-ordem", "pc-conta", "vita-tamanhos"))
FILES = ("order.ld", "inline.txt", "branches.txt")
X = "4000"


def presses(a, b, step=2, button=X):
    return ["%d-%d.3:%s" % (t, t, button) for t in range(a, b, step)]


# o caminho ate o tiroteio da mansao, o mesmo de Test-Cenas.ps1 (-Pad cidade)
START = ["5-5.3:0008", "7-7.3:4000", "9-9.3:0008", "11-11.3:4000", "14-14.3:4000", "16.5-16.8:4000", "19-19.3:1000"] + presses(21, 47)
SKIP = ["2100 $gTonyIsInvincible = true;", "2110 mission_finish();"]
# nome: comandos do console do jogo ("blank comando"), botoes, fim, janela das chamadas em blanks (59,94 por segundo; 2 por quadro), e quantas malhas
# o jogo tem de ter carregado: parada num menu, a cena acabaria "bem" (a cidade parada na mensagem do save: 688; andando: 1.723)
SCENES = {
    "mansao": ([], START, 2760, (2160, 2700), 300),
    "jardim": (SKIP, START, 3060, (2460, 3000), 600),
    # resumo da missao, save e "Save Successful" (triangulo fecha), S02, a rua; e correr atravessando o transito
    "cidade": (SKIP + ["3100 mission_finish();", "6300 MainCharacter.position = '-1855.6860 7.5414190 -922.16690';"],
               START + presses(53, 70) + presses(71, 74, 2, "1000") + presses(75, 98) + ["112-140:0@00,80"], 8400, (6780, 8340), 1200),
}


def tool(what, *cmd):
    print(build.run(what, [*build.PY, *cmd], W), flush=True)


def make(*args):
    if build.main([str(a) for a in args]):
        raise build.Fail("FALHOU: montagem de contagem")


def check_run(name, folder, script, rc, output, meshes):
    """Uma partida so vale se chegou ao fim, sem erro, e se todos os comandos rodaram."""
    log = os.path.join(folder, "run.log")
    t = build.read(log) if os.path.exists(log) else ""
    bad = re.findall(r"(?m)^(?:FATAL|HOST SIGNAL|WATCHDOG).*$", t)
    ran = [x for x in script if "SCRIPT: blank" in t and x.split(" ", 1)[1] in t]
    m = re.search(r"DRAW: \d+ frames, \d+ draws; (\d+) meshes made", t)
    seen, there = int(m[1]) if m else 0, os.path.exists(os.path.join(folder, output))
    if rc or bad or len(ran) != len(script) or seen < meshes or not there:
        raise build.Fail("FALHOU: cena %s: codigo %s, %d de %d comandos, %d malhas (minimo %d), %s %s%s; veja %s" % (
            name, rc, len(ran), len(script), seen, meshes, output, "gravado" if there else "ausente", ", " + bad[0][:200] if bad else "", log))


def play(job):
    """Uma cena numa das duas montagens; devolve o arquivo de contagem."""
    name, exe_dir, output, iso = job
    script, pad, end, window, meshes = SCENES[name]
    d = os.path.join(W, "runs", "perfil-%s-%s" % (os.path.basename(exe_dir), name))
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(os.path.join(d, "card"))
    with open(os.path.join(d, "script.txt"), "w", newline="\n") as f:
        f.write("".join(x + "\n" for x in script))
    disc = os.path.join(W, "disc")
    cmd = [os.path.join(exe_dir, "ps2rc_host"), "--elf", os.path.join(disc, "disc", "SLUS_211.11"), "--disc", os.path.join(disc, "disc"),
           "--discmap", os.path.join(disc, "discmap.txt"), "--disc-override", "DISC.ISO=" + iso, "--log", "run.log", "--memcard", "card",
           "--max-seconds", "1800", "--max-frames", str(end), "--pad", ",".join(pad), "--gfx", "0", "--native", "1", "--fields", "2",
           "--think-us", "0", "--load-us", "0"]          # sem os limites pelo relogio, a partida se repete quadro a quadro
    env = dict(os.environ, PS2RC_CALLS="%d-%d" % window, SCAR_SCRIPT=os.path.join(d, "script.txt") if script else "")
    with open(os.path.join(d, "saida.txt"), "w") as o:
        try:
            rc = subprocess.run(cmd, cwd=d, env=env, stdout=o, stderr=o, stdin=subprocess.DEVNULL, timeout=1900).returncode
        except subprocess.TimeoutExpired:
            rc = "tempo esgotado"
    check_run(name, d, script, rc, output, meshes)
    return os.path.join(d, output)


def sizes(build_dir, out):
    """O tamanho de cada funcao convertida no Vita, tirado dos objetos: nao precisa ligar."""
    objs = sorted(glob.glob(os.path.join(build_dir, "obj", "gen", "*.o")))
    with open(out, "w") as f:
        f.write(build.run("nm", [os.path.join(build.SDK, "bin", "arm-vita-eabi-nm"), "-S", "--defined-only", *objs], build_dir) + "\n")


def reduce(calls, counts, branch_map, size_file, out, first):
    """As contas; so troca out/ quando os tres arquivos ficaram prontos."""
    new = out + ".novo"
    shutil.rmtree(new, ignore_errors=True)
    os.makedirs(new)
    tool("make_order", os.path.join(TOOLS, "make_order.py"), "--primeiro", str(first), os.path.join(new, "order.ld"), size_file, *calls)
    tool("make_branches", os.path.join(TOOLS, "make_branches.py"), "join", os.path.join(new, "branches.txt"), branch_map, *counts)
    for f in FILES:
        if not os.path.exists(os.path.join(new, f)) or os.path.getsize(os.path.join(new, f)) < 10:
            raise build.Fail("FALHOU: %s saiu vazio" % f)
    shutil.rmtree(out, ignore_errors=True)
    os.replace(new, out)


def ready():
    return all(os.path.exists(os.path.join(ORDER, f)) for f in FILES)


def profile(iso, jobs, only_runs=False):
    if not only_runs:
        plain = ["--jobs", jobs, "--branches", "none", "--order-dir", os.path.join(W, "sem-ordem")]
        make("-t", "pc", "--tags", "--gen-ee=-DSCAR_ORDER", "--define", "SCAR_ORDER", "--build-dir", CALLS, *plain)
        make("-t", "pc", "--count", "--build-dir", COUNT, *plain)
        make("-t", "vita", "--no-link", "--build-dir", SIZES, *plain)
    todo = [(s, d, o, iso) for s in SCENES for d, o in ((CALLS, "calls.txt"), (COUNT, "branch-counts.txt"))]
    with ThreadPoolExecutor(max(1, min(3, jobs - 1))) as ex:
        got = list(ex.map(play, todo))
    sizes(SIZES, os.path.join(W, "tamanhos.txt"))
    frames = min((b - a) // 2 for _s, _p, _e, (a, b), _m in SCENES.values())
    reduce(got[0::2], got[1::2], os.path.join(COUNT, "map.txt"), os.path.join(W, "tamanhos.txt"), ORDER, frames)


def main():
    ap = argparse.ArgumentParser(description="refaz os ajustes de velocidade medidos no PC")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 1)
    ap.add_argument("--so-partidas", action="store_true")
    a = ap.parse_args()
    iso = glob.glob(os.path.join(R, "input", "ps2", "*.[iI][sS][oO]"))
    try:
        if len(iso) != 1 or not os.path.exists(os.path.join(W, "vu0", ".pronto")):
            raise build.Fail("FALHOU: rode antes tools/linux/montar.py, que le o disco e converte o jogo")
        profile(iso[0], a.jobs, a.so_partidas)
    except build.Fail as e:
        sys.exit(str(e))


if __name__ == "__main__":
    main()
