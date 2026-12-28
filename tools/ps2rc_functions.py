"""Acha as funcoes do executavel e dos blocos extras e separa as que fogem da convencao de chamada.

uso: python ps2rc_functions.py <PS2RC> <conv: ELF + overlays/> <work> [--seeds extra_seeds.json]
Grava <work>/functions.pkl (entrada do tradutor) e <work>/non_abi.json (funcoes em modo exato).
"""
import glob
import json
import os
import pickle
import sys
import time

sys.path.insert(0, sys.argv[1])
from ps2rc.analysis.abi import Unit, analyse  # noqa: E402
from ps2rc.analysis.functions import discover_functions  # noqa: E402
from ps2rc.image import load_elf  # noqa: E402
from ps2rc.pipeline.translate import overlay_unit  # noqa: E402

RANGES = [(0x001A0000, 0x00246E80), (0x0037A780, 0x0076A780), (0x00786780, 0x0078E780)]
JR_RA = 0x03E00008
# A troca de fibra e o dynamic_cast: ver em main()
CLEAN = (0x762AB0, 0x6E8FF0)


def trim(img, lo, hi):
    """Encolhe a faixa ate o ultimo retorno (jr ra) dentro dela."""
    last = max(a for a in range(lo, hi, 4) if img.word(a) == JR_RA)
    return lo, last + 8


def seeds_from(path):
    data = json.load(open(path))
    if isinstance(data, dict):
        data = data.get("seeds", data)
    return {int(x["addr"] if isinstance(x, dict) else x, 16) if not isinstance(x, int) else x for x in data}


def main():
    t0, work = time.time(), sys.argv[3]
    conv = sys.argv[2]
    img = load_elf(os.path.join(conv, "SLUS_211.11")).stripped()
    code = [trim(img, *r) for r in RANGES]
    seeds = {img.entry}
    if "--seeds" in sys.argv:
        seeds |= seeds_from(sys.argv[sys.argv.index("--seeds") + 1])
    print("faixas", ["%08x-%08x" % r for r in code], "sementes", len(seeds), flush=True)
    fns = discover_functions(img, code, extra_seeds=sorted(seeds)).functions
    print("funcoes %d, instrucoes %d (%.0f s)" % (
        len(fns), sum(len(f.addrs) for f in fns.values()), time.time() - t0), flush=True)
    pickle.dump(fns, open(os.path.join(work, "functions.pkl"), "wb"))
    known = [0x3909E0, 0x1A0630, 0x237580, 0x668920, 0x762AB0, 0x762C70]
    print("conferencia:", {"%08x" % a: a in fns for a in known}, flush=True)
    units = [Unit("main", img, fns)]
    for path in sorted(glob.glob(os.path.join(conv, "overlays", "ov*.bin"))):
        _ov, oimg, ofs, _c = overlay_unit(img, path)
        # o nome tem de ser o da lista [overlays] files do pack.toml: com outro, o tradutor nao acha as funcoes exatas do bloco, traduz pela convencao
        # e quem as chama le registradores estragados (era o que derrubava o menu MUSIC)
        units.append(Unit("overlays/" + os.path.basename(path), oimg, ofs.functions))
    print("blocos:", {u.name: len(u.functions) for u in units[1:]}, flush=True)
    exact = {}
    why = {}
    # Duas funcoes devolvem a quem chama todos os registradores que a convencao manda guardar, mas a analise nao tem como ver: a troca de fibra (762ab0) os devolve
    # quando a fibra volta (setjmp e longjmp do jogo; aqui e scar_fiber.c, com uma pilha para cada fibra), e o dynamic_cast (6e8ff0; aqui, scar_fast.c) so os deixa
    # trocados quando lanca uma excecao, e ai nao volta. Tomadas por funcoes que os estragam, levavam para o modo exato, mais lento, umas 280 que apenas passam por
    # elas: leitura de ruas, colisoes, pessoas. Fora da lista a analise as toma por funcoes comuns; elas mesmas continuam exatas
    seen = [Unit("main", img, {a: f for a, f in fns.items() if a not in CLEAN}), *units[1:]]
    for addr in CLEAN:
        exact.setdefault("main", []).append("%08x" % addr)
        why["main:%08x" % addr] = {"kept": True}
    for (unit, addr), v in analyse(seen, window=(0x845480, 0x84EA80)).items():
        if v.exact:
            exact.setdefault(unit, []).append("%08x" % addr)
            why["%s:%08x" % (unit, addr)] = v.reasons
    json.dump({"exact_starts": {u: sorted(a) for u, a in exact.items()}, "why": why},
              open(os.path.join(work, "non_abi.json"), "w"), indent=0, default=str)
    print("modo exato:", {u: len(a) for u, a in exact.items()}, "(%.0f s)" % (time.time() - t0))


if __name__ == "__main__":
    main()
