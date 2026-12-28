"""Resume a velocidade de um ou mais .log do Vita (ux0:data/scarfacewiy/logs), para comparar montagens pela mesma conta.

    python tools/speed_report.py log1.log [log2.log ...] [--from S --to S]      (S: segundos do jogo)

Le as linhas SPEED (uma por janela de --speed), DRAW time, GXM present, AB e o relatorio do fim. As janelas sao juntadas pelo numero de quadros;
p95 e p99 de janelas nao se somam: sai a mediana e a pior janela. "1% low" = 1000 / p99. Dois passeios diferentes pela cidade NAO sao comparaveis:
para saber se uma opcao ajuda, usar as linhas AB (src/scar_ab.c)."""
import argparse
import re
import statistics

SPEED = re.compile(r"SPEED game ([\d.]+)-([\d.]+) s: frames (\d+), blanks (\d+), ms mean ([\d.]+) p50 ([\d.]+) p95 ([\d.]+) p99 ([\d.]+) "
                   r"max ([\d.]+), within 33\.3 ms ([\d.]+)%(?:, at the blanks ([\d.]+))?(?:.*?, place (-?\d+) (-?\d+) (-?\d+))?")
DRAW = re.compile(r"DRAW time \(.*?\): CPU ([\d.]+) ms, GPU ([\d.]+) ms; the last: (\d+) draws")
MORE = re.compile(r", people ([\d.]+) \(([\d.]+) think, ([\d.]+) ms, max ([\d.]+)\), cars ([\d.]+), city ([\d.]+) ms \(max ([\d.]+)\)")   # src/scar_budget.c
DISC = re.compile(r", disc (\d+) KB apart, (\d+) KB with the game stopped ([\d.]+) ms \(max ([\d.]+)\)")                                       # src/scar_disc.c
KEEP = re.compile(r"^.*?((?:AB \w+ |SPEED whole run|DRAW: the game waited|DRAW GPU:|IOP core1: |FAST: |CONFIG core).*)$")


def report(path, first, last):
    wins, draws, tail, crowd, disc = [], [], {}, [], []
    for line in open(path, encoding="utf-8", errors="replace"):
        m = SPEED.search(line)
        if m:
            v = [float(x) if x else None for x in m.groups()]
            if v[0] >= first and v[1] <= last:
                wins.append(v)
                m = MORE.search(line)
                if m:
                    crowd.append([v[2]] + [float(x) for x in m.groups()])
                m = DISC.search(line)
                if m:
                    disc.append([float(x) for x in m.groups()])
            continue
        m = DRAW.search(line)
        if m:
            if not wins or wins[-1][1] <= last:          # a linha nao diz a hora: vale a da janela que veio antes
                if first == 0 or wins:
                    draws.append([float(x) for x in m.groups()])
            continue
        m = KEEP.match(line.rstrip())
        if m:
            text = m.group(1)
            tail[re.sub(r"[\d.+-]+", "#", text)[:40]] = text                 # so a ultima de cada tipo
    print("== %s" % path)
    if not wins:
        print("nenhuma linha SPEED nesse trecho (o jogo foi aberto com --speed?)")
        return
    n = sum(w[2] for w in wins)
    mean = sum(w[2] * w[4] for w in wins) / n
    secs = n * mean / 1000
    game = sum(w[3] for w in wins) / 59.94
    print("%d quadros em %d janelas, %.0f s de verdade, %.0f s do jogo (%.0f%% da velocidade)" % (n, len(wins), secs, game, 100 * game / secs))
    print("%-34s %8.2f ms  (%.1f FPS)" % ("media", mean, 1000 / mean))
    print("%-34s %8.2f ms" % ("p50, mediana das janelas", statistics.median(w[5] for w in wins)))
    for k, name in ((6, "p95"), (7, "p99")):
        a, b = statistics.median(w[k] for w in wins), max(w[k] for w in wins)
        print("%-34s %8.2f ms  (%.1f FPS); pior janela %.2f" % (name + ", mediana das janelas", a, 1000 / a, b))
    print("%-34s %8.1f %%" % ("quadros em ate 33,3 ms", sum(w[2] * w[9] for w in wins) / n))
    if all(w[10] is not None for w in wins):
        print("%-34s %8.2f ms" % ("nos blanks (som, tela, espera)", sum(w[2] * w[10] for w in wins) / n))
    if disc:
        print("%-34s %.0f KB sem parar o jogo; %.0f KB com o jogo parado, %.0f ms ao todo (pior %.0f)" % ("leituras do cartao", sum(d[0] for d in disc),
              sum(d[1] for d in disc), sum(d[2] for d in disc), max(d[3] for d in disc)))
    if draws:
        print("%-34s CPU %.2f ms, GPU %.2f ms (pior GPU %.2f), ate %d desenhos" % ("desenho, media das amostras", statistics.mean(d[0] for d in draws),
              statistics.mean(d[1] for d in draws), max(d[1] for d in draws), max(d[2] for d in draws)))
    if crowd:
        k = sum(w[0] for w in crowd)
        a = [sum(w[0] * w[i] for w in crowd) / k for i in range(8)]
        print("%-34s %.1f pessoas (%.1f pensam por quadro, %.2f ms), %.1f carros; ate %.0f pessoas e %.0f carros" % ("ruas, media", a[1], a[2], a[3], a[5], max(w[1] for w in crowd), max(w[5] for w in crowd)))
        print("%-34s %8.2f ms  (pior quadro %.1f)" % ("cidade que chega do disco", a[6], max(w[7] for w in crowd)))
    print("piores janelas (s do jogo: ms):", ", ".join("%.0f-%.0f: %.1f%s" % (w[0], w[1], w[4], " em x %.0f z %.0f" % (w[11], w[13]) if w[11] is not None else "") for w in sorted(wins, key=lambda w: -w[4])[:5]))
    for t in tail.values():
        print(t)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("logs", nargs="+")
    p.add_argument("--from", dest="first", type=float, default=0)
    p.add_argument("--to", dest="last", type=float, default=1e9)
    a = p.parse_args()
    for f in a.logs:
        report(f, a.first, a.last)
