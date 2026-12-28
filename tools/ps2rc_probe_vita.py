"""Compila todas as unidades convertidas para o Vita e soma o tamanho. Nao liga nem executa: so acha erros de compilacao.

uso: python ps2rc_probe_vita.py <raiz do projeto> [processos] [otimizacao, padrao -O2]
"""
import collections
import concurrent.futures as cf
import glob
import os
import re
import subprocess
import sys
import time

R = sys.argv[1]
JOBS = int(sys.argv[2]) if len(sys.argv) > 2 else 4
OPT = sys.argv[3] if len(sys.argv) > 3 else "-O2"
CORE = R + r"\third_party\ffxii-vita-ref\PS2RC-Vita-custom"
TRANS = R + r"\out\ps2rc\trans"
OUT = R + r"\out\ps2rc\vita-probe" + OPT
BIN = R + r"\toolchain\vitasdk\bin\arm-vita-eabi-"
# as mesmas opcoes de mk/Makefile.vita (ARCH + FPFLAGS)
FLAGS = [OPT, "-mcpu=cortex-a9", "-mfpu=neon", "-mthumb", "-std=gnu11", "-w", "-fno-fast-math", "-fno-math-errno",
         "-frounding-math", "-ffp-contract=off", "-fno-strict-aliasing", "-I" + CORE + r"\runtime", "-I" + TRANS]


def build(src):
    obj = os.path.join(OUT, os.path.basename(src)[:-2] + ".o")
    t = time.time()
    p = subprocess.run([BIN + "gcc.exe", "-c", *FLAGS, src, "-o", obj], capture_output=True, text=True, errors="replace",
                       creationflags=subprocess.BELOW_NORMAL_PRIORITY_CLASS)
    return src, obj, p.returncode, p.stderr, time.time() - t


def main():
    os.makedirs(OUT, exist_ok=True)
    t0, srcs = time.time(), sorted(glob.glob(TRANS + r"\*.c"))
    with cf.ThreadPoolExecutor(JOBS) as ex:
        res = list(ex.map(build, srcs))
    bad = [r for r in res if r[2]]
    for src, _o, rc, err, _t in bad:
        print("ERRO", os.path.basename(src), rc, err[:500])
    size = collections.Counter()
    for _s, obj, rc, _e, _t in res:
        if rc:
            continue
        line = subprocess.run([BIN + "size.exe", obj], capture_output=True, text=True).stdout.splitlines()[1].split()
        group = re.match(r"[a-z]+\d*", os.path.basename(obj)).group()
        size[group] += int(line[0])
    print("%s: %d unidades, %d com erro, %.0f s" % (OPT, len(srcs), len(bad), time.time() - t0))
    print("texto por grupo:", dict(size), "total %.1f MB" % (sum(size.values()) / 1e6))
    print("mais lentas:", [(os.path.basename(r[0]), round(r[4])) for r in sorted(res, key=lambda r: -r[4])[:4]])


if __name__ == "__main__":
    main()
