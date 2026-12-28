"""Confere a conversao: funcao 'exata' tem de estar exata dos dois lados (quem e chamado e quem chama).

    python tools/check_exact_calls.py [out/ps2rc]        le non_abi.json e trans_uhxm; sai com erro se um bloco extra ficou de fora

Quem chama uma funcao exata rele todos os registradores do contexto depois. Se ela foi traduzida pela convencao, s0-s7 ficam estragados no contexto
e o jogo para com 'indirect jump to unknown guest address' (o menu MUSIC, 27/12/2026).
"""
import glob
import json
import os
import re
import sys

W = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "out", "ps2rc")
START = re.compile(r"^void ((?:ov\d+_)?fn_[0-9a-f]{8})\(R5900Ctx \*c\)$")
CALL = re.compile(r"((?:ov\d+_)?fn_[0-9a-f]{8})\(c\)|rc_dispatch\(c, ([^)]*)\)")


def main():
    exact = set()
    for unit, addrs in json.load(open(os.path.join(W, "non_abi.json")))["exact_starts"].items():
        pre = "" if unit == "main" else "ov%s_" % re.search(r"(\d+)\.bin", unit)[1]
        exact |= {"%sfn_%s" % (pre, a) for a in addrs}
    seen, bad = set(), {}
    files = sorted(glob.glob(os.path.join(W, "trans_uhxm", "*_[0-9][0-9][0-9].c")))
    for f in files:
        name = None
        for line in open(f):
            m = START.match(line)
            if m:
                name = m[1]
                seen.add(name)
            elif name in exact:
                for c in CALL.finditer(line):                        # a call, not a jump out of the function, with nothing kept around it
                    if c[1] not in exact and "return" not in line[c.end():c.end() + 12] and "rt_cs_save" not in line[max(0, c.start() - 60):c.start()]:
                        bad.setdefault(name, c[1] or c[2])
    missing = sorted(exact - seen)
    for n, t in sorted(bad.items()):
        print("FALHOU: %s devia ser exata, mas chama %s sem guardar os registradores" % (n, t))
    for n in missing:
        print("FALHOU: %s nao esta na traducao" % n)
    print("%d funcoes exatas em %d arquivos, %d erradas" % (len(exact), len(files), len(bad) + len(missing)))
    return 1 if bad or missing or not files else 0


if __name__ == "__main__":
    sys.exit(main())
