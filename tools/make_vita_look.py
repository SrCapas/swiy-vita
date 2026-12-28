"""make_vita_look.py - desenha o PS Vita e os botoes dele no lugar do DualShock 2 nos avisos do jogo, e troca os nomes nos textos.

uso: python make_vita_look.py ISO SAIDA.h [amostra.png]

As figuras sao desenhadas aqui, por formulas; do jogo so se usa ONDE cada uma fica no disco (SLUS-21111 v1.00) e o formato (16 cores, pixels na ordem do
PS2, de baixo para cima). SAIDA.h tem posicao no disco + bytes novos; src/scar_look.c os poe por cima do que o jogo le. O disco nao e mudado.
"""
import math
import os
import re
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "..", "src", "scar_gs.c"), encoding="utf8").read()


def table(name):
    m = re.search(r"\b" + name + r"\s*((?:\[\d+\])+)\s*=\s*\{(.*?)\};", SRC, re.S)
    n = int(re.findall(r"\d+", m.group(1))[1])
    v = [int(x) for x in re.findall(r"\b\d+\b", re.sub(r"/\*.*?\*/", "", m.group(2), flags=re.S))]
    return [v[i:i + n] for i in range(0, len(v), n)]


bt32, ct32, bt16, ct4 = map(table, ("bt32", "ct32", "bt16", "ct4"))


def order(w):
    """onde fica no arquivo o meio byte de cada pixel (enviado como pixels de 32 bits, lido como de 4)"""
    W, H = {128: (64, 32), 32: (16, 8)}[w]
    at = {bt32[y >> 3 & 3][x >> 3 & 7] * 64 + ct32[y & 7][x & 7]: (y * W + x) * 8 for y in range(H) for x in range(W)}
    n = lambda x, y: bt16[y >> 4 & 7][x >> 5 & 3] * 512 + ct4[y & 7][x & 31] + ((y & 8) << 5)
    return [[at[n(x, y) >> 3] + (n(x, y) & 7) for x in range(w)] for y in range(w)]


# ---------------------------------------------------------------- desenho: distancias (negativo = dentro) e tinta, 1 unidade = 1 pixel
def box(cx, cy, hx, hy, r):
    return lambda x, y: math.hypot(max(abs(x - cx) - hx + r, 0), max(abs(y - cy) - hy + r, 0)) + min(max(abs(x - cx) - hx + r, abs(y - cy) - hy + r), 0) - r


def dot(cx, cy, r):
    return lambda x, y: math.hypot(x - cx, y - cy) - r


def seg(ax, ay, bx, by, r):
    def d(x, y):
        k = max(0, min(1, ((x - ax) * (bx - ax) + (y - ay) * (by - ay)) / ((bx - ax) ** 2 + (by - ay) ** 2)))
        return math.hypot(x - ax - k * (bx - ax), y - ay - k * (by - ay)) - r
    return d


def ring(d, w):
    return lambda x, y: abs(d(x, y)) - w / 2


def both(a, b):
    return lambda x, y: max(a(x, y), b(x, y))


def any_(*ds):
    return lambda x, y: min(d(x, y) for d in ds)


def paint(size, layers):
    """[(distancia, cor, alfa 0-128, borda macia)] de tras para a frente -> [[(r, g, b, a)]]"""
    out = []
    for y in range(size):
        row = []
        for x in range(size):
            R = G = B = A = 0.0
            for d, c, al, soft in layers:
                k = max(0.0, min(1.0, 0.5 - d(x + .5, y + .5) / soft)) * al / 128
                if k > 0:
                    a = k + A * (1 - k)
                    R, G, B = ((c[i] * k + (R, G, B)[i] * A * (1 - k)) / a for i in range(3))
                    A = a
            row.append((R, G, B, A * 128))
        out.append(row)
    return out


FONT = {"S": "0111 1000 0110 0001 1110", "T": "1111 0110 0110 0110 0110", "A": "0110 1001 1111 1001 1001", "R": "1110 1001 1110 1010 1001",
        "E": "1111 1000 1110 1000 1111", "L": "1000 1000 1000 1000 1111", "C": "0111 1000 1000 1000 0111"}


def word(s, x0, y0):
    on = {(x0 + i * 5 + x, y0 + y) for i, ch in enumerate(s) for y, l in enumerate(FONT[ch].split()) for x, v in enumerate(l) if v == "1"}
    return lambda x, y: -1 if (int(x), int(y)) in on else 1


W, K, RED, GLOW, GREY = (254, 254, 254), (0, 0, 0), (165, 2, 2), (106, 106, 79), (169, 169, 169)


def letter(ch, x, y, h):
    w = h * .62
    if ch == "L":
        return any_(seg(x - w / 2, y - h / 2, x - w / 2, y + h / 2, 1.7), seg(x - w / 2, y + h / 2, x + w / 2, y + h / 2, 1.7))
    r = h * .27
    bowl = both(ring(box(x - .3, y - h / 2 + r, w / 2 + .3, r, r), 3.4), lambda a, b: x - w / 2 - 1.7 - a)
    return any_(seg(x - w / 2, y - h / 2, x - w / 2, y + h / 2, 1.7), bowl, seg(x, y + r * .4, x + w / 2, y + h / 2, 1.7))


def vita(red):
    """o aparelho visto de frente, no lugar do desenho do controle (128 x 128)"""
    body = box(64, 66, 61, 27, 25)
    line = 1.9
    left, right = box(24, 40.5, 14, 6, 5), box(104, 40.5, 14, 6, 5)
    out = lambda d: both(d, lambda x, y: -body(x, y))
    L = [(out(left), RED if red == "L" else K, 128 if red == "L" else 0, 1), (out(right), RED if red == "R" else K, 128 if red == "R" else 0, 1)]
    pad = any_(box(17, 58, 2.6, 7, 1), box(17, 58, 7, 2.6, 1))
    face = [ring(dot(111 + dx, 58 + dy, 2.7), 1.5) for dx, dy in ((0, -6), (0, 6), (-6, 0), (6, 0))]
    small = [ring(box(107, 87, 2.6, 1.4, 1.2), 1.1), ring(box(114, 85, 2.6, 1.4, 1.2), 1.1)]
    if red == "S":
        L.append((dot(107, 74, 5.6), RED, 128, 1))
    L += [(d, W, 128, 1.1) for d in (ring(body, line), out(ring(left, line)), out(ring(right, line)), ring(box(63, 66, 34, 20, 1.5), line), ring(pad, 1.4),
                                     ring(dot(20, 74, 5.6), line), ring(dot(107, 74, 5.6), line), *face, *small)]
    return paint(128, L)


def shoulder(ch):
    """L e R: a tecla de ombro do Vita, com o canto de fora bem redondo"""
    s = 1 if ch == "L" else -1
    a = box(16 + 2 * s, 16, 12, 9, 3)
    b = box(16 - 1 * s, 19, 13, 12, 11)
    shape = lambda x, y: max(min(a(x, y), 99), -99) if (x - 16) * s > 0 else max(b(x, y), y - 25)
    return paint(32, [(lambda x, y: shape(x, y) - 1.2, GLOW, 80, 2.2), (shape, K, 128, 1), (letter(ch, 16.5, 16, 10), W, 128, 1)])


def touch(side, up):
    """tocar a borda da tela: L2, L3, R2, R3 (--pad-map do nucleo: esquerda/direita, metade de cima/de baixo)"""
    scr = box(16, 16, 14, 9.5, 2.5)
    part = both(scr, box(5.5 if side == "L" else 26.5, 11 if up else 21, 4.3, 4.6, .5))
    return paint(32, [(lambda x, y: scr(x, y) - 1.2, GLOW, 80, 2.2), (scr, K, 128, 1), (part, (225, 40, 30), 128, 1), (ring(scr, 1.4), W, 118, 1)])


def pill(s):
    b = box(16, 11, 8, 4.6, 4.6)
    return paint(32, [(lambda x, y: b(x, y) - 1.4, GLOW, 80, 2.4), (b, K, 128, 1), (ring(b, 1.6), GREY, 128, 1),
                      (word(s, 16 - len(s) * 5 // 2, 21), GREY, 128, 1)])


# ---------------------------------------------------------------- 16 cores
def reduce(px):
    """paleta de 16 (a transparente e fixa) por medias repetidas, e o indice de cada pixel"""
    pts = {}
    for row in px:
        for p in row:
            q = tuple(int(v + .5) for v in p)
            if q[3] > 1:
                pts[q] = pts.get(q, 0) + 1
    far = lambda p, c: sum((p[i] * p[3] / 128 - c[i] * c[3] / 128) ** 2 for i in range(3)) + (p[3] - c[3]) ** 2 * 3
    pal = [max(pts, key=pts.get)]
    while len(pal) < min(15, len(pts)):
        pal.append(max(pts, key=lambda p: min(far(p, c) for c in pal) * pts[p] ** .5))
    for _ in range(12):
        g = [[] for _ in pal]
        for p, n in pts.items():
            g[min(range(len(pal)), key=lambda k: far(p, pal[k]))].append((p, n))
        pal = [tuple(sum(p[i] * n for p, n in s) / sum(n for _, n in s) for i in range(4)) if s else pal[k] for k, s in enumerate(g)]
    pal = [(0, 0, 0, 0)] + [tuple(int(v + .5) for v in c) for c in pal]
    pal += [(0, 0, 0, 0)] * (16 - len(pal))
    return pal, [[min(range(16), key=lambda k: far(p, pal[k])) if p[3] > 1 else 0 for p in row] for row in px]


def packed(px):
    """paleta + pixels como no arquivo; e a figura com as 16 cores, para a amostra"""
    pal, ix = reduce(px)
    w = len(px)
    o, out = order(w), bytearray(w * w // 2)
    for y in range(w):
        for x in range(w):
            n = o[y][x]
            out[n >> 1] |= ix[w - 1 - y][x] << 4 * (n & 1)                # de baixo para cima
    return b"".join(bytes(c) for c in pal) + bytes(out), [[pal[k] for k in row] for row in ix]


# ---------------------------------------------------------------- o disco
f = open(sys.argv[1], "rb")
CEMENT = 818505 * 2048


def read(at, n):
    f.seek(at)
    return f.read(n)


def files():
    h = read(CEMENT, 0x3C)
    d, _ds, n, ns, _z, c = struct.unpack_from("<6I", h, 0x24)
    ents = sorted(struct.unpack_from("<3I", read(CEMENT + d, 12 * c), 12 * i)[1:] for i in range(c))
    b, q, r = read(CEMENT + n, ns), 8, {}
    for i in range(c):
        l, = struct.unpack_from("<I", b, q + 12)
        r[b[q + 16:q + 16 + l].split(b"\0")[0].decode("latin-1").lower()] = ents[i]
        q += 19 + l
    return r


F = files()


def images(name):
    """[(nome, posicao da paleta no disco, lado)]"""
    off, size = F[name]
    d, r = read(CEMENT + off, size), []
    for m in re.finditer(b"P3DI", d):
        _k, w, h, _bpp, pal, pix = struct.unpack_from("<6I", d, m.start() + 4)
        s = d[max(0, m.start() - 120):m.start()]
        r.append((s, CEMENT + off + m.start() + 28, w, h, pal, pix))
    return r


patches, shown = [], []


def put(at, px):
    data, seen = packed(px)
    patches.append((at, data))
    shown.append(seen)


tut, font = images("frontend\\tutorial.p3d"), [i for i in images("frontend\\font.p3d") if i[2] == 32]
assert len(font) == 20 and all(i[4] == 64 for i in tut + font)
for name, red in ((b"controller_R.tga", "S"), (b"controller_L1.tga", "L"), (b"controller_R1.tga", "R")):
    (at,), = [[i[1]] for i in tut if name in i[0] and i[2] == 128]
    put(at, vita(red))
(at,), = [[i[1]] for i in tut if b"Ps2_start.tga" in i[0] and i[2] == 32]
put(at, pill("START"))
for k, px in ((0, pill("START")), (1, pill("SELECT")), (8, shoulder("L")), (9, touch("L", 1)), (10, touch("L", 0)), (11, shoulder("R")),
              (12, touch("R", 1)), (13, touch("R", 0))):
    put(font[k][1], px)

# textos: (antigo, novo, quantas vezes aparece). O novo cabe no lugar do antigo; sobra vira fim de texto. As frases do cartao sao montadas pelo jogo em
# pedacos, "[SGM_SAVE1] [MEMCARD] [SGM_SAVE2] [MEMCARD] [SGM_SAVE3]": "Saving to the SD card" + "in your PS Vita" + "now.  Please do not remove the
# SD card" + "in your PS Vita" + "or turn off the system."
SLOT = "in MEMORY CARD slot 1"
WORDS = {
    "platform": (
        ("the L1 button", "the L button", 1), ("the R1 button", "the R button", 1), ("the L2 button", "upper-L touch", 1),
        ("the L3 button", "lower-L touch", 1), ("press the L3 button", "touch the lower L", 1), ("press the R3 button", "touch the lower R", 1),
        ("the R2 button", "upper-R touch", 1), ("the R3 button", "lower-R touch", 1),
        ("DUALSHOCK\xae2 analog controller", "PS Vita", 1), ("PlayStation\xae2", "PS Vita", 1), ("CONTROLLER", "CONTROLS", 1),
        ("Please insert a [DUALSHOCK] to controller port 1.", "The buttons are not responding.", 1),
        ("The [DUALSHOCK] is not detected.", "The buttons are not detected.", 1),
        ("(8MB)(for PlayStation\xae2)", "in your PS Vita", 1),
        ("The memory card", "The SD card", 4), (") on memory card", ") on the SD card", 1), ("on memory card", "on SD card", 1),
        ("Loading from memory card", "Loading from the SD card", 1), ("Saving to memory card", "Saving to the SD card", 1),
        ("Checking memory card", "Checking the SD card", 1), ("Formatting the memory card", "Formatting the SD card", 1),
        ("Deleting saved game on memory card", "Deleting saved game on the SD card", 1),
        ("Load Failed! Check memory card.", "Load failed! Check the SD card", 1), ("Save Failed! Check memory card.", "Save failed! Check the SD card", 1),
        ("No Scarface save data present on memory card", "No Scarface save data present on the SD card", 1),
        ("There is insufficient space on the memory card", "There is insufficient space on the SD card", 1),
        ("Are you sure you wish to load this saved game from memory card", "Are you sure you wish to load this saved game from the SD card", 1),
        ("Are you sure you wish to delete this saved game on memory card", "Are you sure you wish to delete this saved game on the SD card", 1),
        ("Please Check the memory card in MEMORY CARD slot 1 and try again.", "Please check the SD card and try again.", 1),
        ("Format failed! Please check memory card (8MB)(for PlayStation\xae2) in MEMORY CARD slot 1 and try again.",
         "Format failed! Please check the SD card in your PS Vita and try again.", 1),
        ("The status of the memory card (8MB)(for PlayStation\xae2) in MEMORY CARD slot 1 has changed. Process cancelled.",
         "The status of the SD card in your PS Vita has changed. Process cancelled.", 1),
        ("Wrong media in MEMORY CARD slot 1.", "Wrong media in your PS Vita.", 1),
        (SLOT + ".  Please do not remove the memory card", "now.  Please do not remove the SD card", 3),
        (SLOT + ", reset, or switch off the console.", "or turn off the system.", 3),
        (SLOT + " and please try again.", "and please try again.", 2), (SLOT + " is corrupted. ", "is corrupted. ", 1), (SLOT + " is corrupted.", "is corrupted.", 1),
        (SLOT + " is unformatted.", "is unformatted.", 1), (SLOT + " is unformatted.  Do you want to format it?", "is unformatted.  Do you want to format it?", 1),
        ("is not inserted " + SLOT + ".", "is not available.", 1), (SLOT + ".  At least", "right now.  At least", 1),
        (SLOT + "?  All unsaved progress will be lost.", "now?  All unsaved progress will be lost.", 1),
        (SLOT + "?", "now?", 2), (SLOT + ".", "at this time.", 1), (SLOT, "at this time", 2),
        ("The disc tray is open.  Please close it and press [BUTTON_TEXT_X] to continue.", "The game data was not found.  Press [BUTTON_TEXT_X] to continue.", 1),
        ("There\u2019s a problem with the disc you\u2019re using. It may be dirty or damaged. Press [BUTTON_TEXT_X] to continue.",
         "There\u2019s a problem reading the game data (DISC.ISO). Press [BUTTON_TEXT_X] to continue.", 1)),
    "global": (("There is a problem reading the disc.  Please check the disc or reset your console.", "There is a problem reading the game data.  Please check DISC.ISO.", 1),),
    "pause": (("Controller Options and Controls", "Control Options and Buttons", 1), ("CONTROLLER OPTIONS", "CONTROL OPTIONS", 1)),
}
for book, words in WORDS.items():
    off, size = F["textbible\\%s_textbible_e.p3d" % book]
    bible = read(CEMENT + off, size)
    for old, new, times in words:
        a = ("\0" + old + "\0").encode("utf-16-le")
        at = [m.start() for m in re.finditer(re.escape(a), bible)]
        assert len(at) == times and len(new) <= len(old), (old, len(at))
        for p in at:
            patches.append((CEMENT + off + p + 2, new.encode("utf-16-le").ljust(2 * len(old), b"\0")))
# nada de PS2 pode sobrar nos textos: refaz os livros com as trocas e procura
for book in sorted(k for k in F if "textbible" in k and k.endswith("_e.p3d")):
    off, size = F[book]
    b = bytearray(read(CEMENT + off, size))
    for at, data in patches:
        if CEMENT + off <= at < CEMENT + off + size:
            b[at - CEMENT - off:at - CEMENT - off + len(data)] = data
    for shift in (0, 1):
        left = re.findall(r"(?i)[^\0]*(?:memory card|dualshock\xae|playstation|the [LR][123] button|controller port)[^\0]*", bytes(b[shift:]).decode("utf-16-le", "replace"))
        assert not left, (book, left)
patches.sort()
with open(sys.argv[2], "w", newline="\n") as o:
    o.write("/* made by tools/make_vita_look.py: where on the disc, how many bytes, and the new ones (drawn there; nothing of the game) */\n")
    blob = b"".join(d for _a, d in patches)
    o.write("static const struct { uint32_t sector, at, n; } look[] = {\n" + "".join("    {%d, %d, %d},\n" % (a // 2048, a % 2048, len(d)) for a, d in patches) + "};\n")
    o.write("static const uint8_t look_bytes[] = {\n" + "".join(",".join(map(str, blob[i:i + 48])) + ",\n" for i in range(0, len(blob), 48)) + "};\n")
print("%d trocas, %d bytes" % (len(patches), len(blob)))

if len(sys.argv) > 3:                                                # amostra: como ficam, com as 16 cores
    H, X = 270, 4
    cv = [bytearray(b"\x28\x40\x50" * 1300) for _ in range(H)]
    for k, px in enumerate(shown):
        w, S = len(px), 2 if len(px) == 128 else 3
        Y = 4 if k < 3 else 4 + 100 * ((k - 3) % 2)
        for y in range(w * S):
            for x in range(w * S):
                c, j = px[y // S][x // S], (X + x) * 3
                if Y + y < H and j + 3 <= len(cv[0]):
                    cv[Y + y][j:j + 3] = bytes(int((c[i] * c[3] + cv[Y + y][j + i] * (128 - c[3])) / 128) for i in range(3))
        X += w * S + 6 if k < 3 else 102 * ((k - 3) % 2)
    ch = lambda t, x: struct.pack(">I", len(x)) + t + x + struct.pack(">I", zlib.crc32(t + x))
    open(sys.argv[3], "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", 1300, H, 8, 2, 0, 0, 0)) +
                                  ch(b"IDAT", zlib.compress(b"".join(b"\0" + bytes(l) for l in cv))) + ch(b"IEND", b""))