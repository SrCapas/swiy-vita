"""custom_art.py - the pictures and the name of the VPK: the project's (capa/), or what the person put in custom/ (see custom/README.md).

    python custom_art.py OUT_FOLDER [CUSTOM_FOLDER]

Writes the five files of capa/ and name.txt (empty: the usual name) to OUT_FOLDER. Pictures of any size come out in the Vita's sizes and 256 colours.
"""
import os
import shutil
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))      # the small Python of Windows does not look beside the script by itself
import make_livearea                                                # noqa: E402

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLACES = {"icon0.png": ("icon0.png", 128, 128), "pic0.png": ("pic0.png", 960, 544), "bg.png": ("livearea/contents/bg.png", 840, 500),
          "startup.png": ("livearea/contents/startup.png", 280, 158)}
TEMPLATE = "livearea/contents/template.xml"
BUTTON = (280, 139)                      # where the Vita puts startup.png over bg.png
NAME_MOST = 50


class Refused(Exception):
    pass


def name_of(path):
    data = open(path, "rb").read()
    try:
        text = data.decode("utf-16" if data[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig")
    except UnicodeError:
        raise Refused("custom/name.txt: use so letras sem acento")
    lines = [x.strip() for x in text.splitlines() if x.strip()]
    if not lines:
        return ""
    if len(lines) > 1:
        raise Refused("custom/name.txt: o nome tem de caber em uma linha")
    name = lines[0]
    if len(name) > NAME_MOST or name[0] == "-" or any(not " " <= c <= "~" or c in '"\\' for c in name):
        raise Refused("custom/name.txt: ate %d letras, sem acentos, sem aspas nem barra invertida, e sem comecar com -" % NAME_MOST)
    return name


class Picture:
    """A PNG as lines of RGB, what is see-through over black."""

    def __init__(self, path):
        self.path, what = path, "custom/" + os.path.basename(path)
        d = open(path, "rb").read()
        if d[:8] != b"\x89PNG\r\n\x1a\n":
            raise Refused(what + " nao e PNG: abra a imagem em um editor e salve como PNG")
        try:
            self.read(d, what)
        except (struct.error, zlib.error, IndexError, KeyError, UnboundLocalError):
            raise Refused(what + " esta estragado: salve de novo como PNG")

    def read(self, d, what):
        at, packed, colours, clear = 8, [], b"", b""
        while at < len(d):
            n, kind = struct.unpack(">I4s", d[at:at + 8])
            body = d[at + 8:at + 8 + n]
            at += 12 + n
            if kind == b"IHDR":
                w, h, bits, form, _, _, laced = struct.unpack(">2I5B", body)
            elif kind == b"PLTE":
                colours = body
            elif kind == b"tRNS":
                clear = body
            elif kind == b"IDAT":
                packed.append(body)
            elif kind == b"IEND":
                break
        if laced:
            raise Refused(what + " e um PNG entrelacado: salve sem essa opcao")
        if not 0 < w <= 8192 or not 0 < h <= 8192:
            raise Refused(what + " e grande demais: ate 8192 x 8192")
        self.w, self.h, self.ready = w, h, bits == 8 and form == 3
        parts = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[form]
        step, size = max(1, parts * bits // 8), (w * parts * bits + 7) // 8
        raw = zlib.decompress(b"".join(packed))
        if len(raw) < (size + 1) * h:
            raise IndexError
        self.lines, above = [], bytearray(size)
        for y in range(h):
            o = y * (size + 1)
            line = bytearray(raw[o + 1:o + 1 + size])
            self.unfilter(raw[o], line, above, step)
            above = line
            self.lines.append(self.rgb(line, w, bits, form, colours, clear))

    @staticmethod
    def unfilter(how, line, above, step):
        if how == 1:
            for x in range(step, len(line)):
                line[x] = line[x] + line[x - step] & 255
        elif how == 2:
            for x in range(len(line)):
                line[x] = line[x] + above[x] & 255
        elif how == 3:
            for x in range(len(line)):
                line[x] = line[x] + ((line[x - step] if x >= step else 0) + above[x] >> 1) & 255
        elif how == 4:
            for x in range(len(line)):
                a, b, c = (line[x - step], above[x], above[x - step]) if x >= step else (0, above[x], 0)
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                line[x] = line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c) & 255
        elif how:
            raise IndexError

    @staticmethod
    def rgb(line, w, bits, form, colours, clear):
        if bits == 16:
            line = line[::2]
        elif bits < 8:
            most = (1 << bits) - 1
            line = bytes((line[x * bits >> 3] >> 8 - bits - (x * bits & 7) & most) * (1 if form == 3 else 255 // most) for x in range(w))
        out, see = bytearray(3 * w), None
        if form == 3:
            for k in range(3):
                out[k::3] = bytes(line).translate(colours[k::3].ljust(256, b"\0"))
            see = bytes(line).translate(clear.ljust(256, b"\xff")) if clear else None
        elif form in (0, 4):
            for k in range(3):
                out[k::3] = line[::2] if form == 4 else line
            see = line[1::2] if form == 4 else None
        elif form == 2:
            out[:] = line
        else:
            for k in range(3):
                out[k::3] = line[k::4]
            see = line[3::4]
        if see is not None and min(see) < 255:
            for x, a in enumerate(see):
                if a < 255:
                    for k in range(3):
                        out[3 * x + k] = out[3 * x + k] * a // 255
        return bytes(out)

    def cut(self, w, h, box=None):
        """The middle of the picture (or of box: x, y, width, height) in the shape w x h, made that size: the mean of what falls on each point."""
        x0, y0, bw, bh = box or (0, 0, self.w, self.h)
        if bw * h > bh * w:
            x0, bw = x0 + (bw - bh * w / h) / 2, bh * w / h
        else:
            y0, bh = y0 + (bh - bw * h / w) / 2, bw * h / w

        def shares(start, length, n, end):
            out = []
            for i in range(n):
                a, b = start + length * i / n, start + length * (i + 1) / n
                if b - a < 1:                                     # made larger: between the two nearest
                    m = min(max((a + b) / 2 - .5, 0), end - 1)
                    a, b = m, m + 1
                p = [(k, min(b, k + 1) - max(a, k)) for k in range(int(a), min(end, int(b) + 1)) if min(b, k + 1) - max(a, k) > 1e-9]
                t = sum(s for _, s in p)
                out.append([(k, s / t) for k, s in p])
            return out

        across, down = shares(x0, bw, w, self.w), shares(y0, bh, h, self.h)
        kept, px = {}, bytearray()
        for rows in down:
            for y in [y for y in kept if y < rows[0][0]]:
                del kept[y]
            for y, _ in rows:
                if y not in kept:
                    line = self.lines[y]
                    kept[y] = [sum(line[3 * x + k] * s for x, s in p) for p in across for k in range(3)]
            px += bytes(min(255, int(sum(v) + .5)) for v in zip(*([q * s for q in kept[y]] for y, s in rows)))
        return bytes(px)


def prepare(out, custom=None):
    """Fills the folder out; gives the person's name for the VPK, or an empty one."""
    custom = custom or os.path.join(R, "custom")
    here = {x.lower(): os.path.join(custom, x) for x in os.listdir(custom)} if os.path.isdir(custom) else {}
    for f in here:
        if f.endswith((".jpg", ".jpeg", ".webp", ".bmp", ".gif")) or f.endswith(".png") and f not in PLACES and f != "cover.png":
            raise Refused("custom/%s: os nomes aceitos sao cover.png, %s" % (f, ", ".join(PLACES)))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "livearea", "contents"))
    shutil.copyfile(os.path.join(R, "capa", TEMPLATE), os.path.join(out, TEMPLATE))
    read = {}

    def picture(name):
        if name not in read:
            read[name] = Picture(here[name])
        return read[name]

    for name, (to, w, h) in PLACES.items():
        to_file = os.path.join(out, to)
        if name in here:
            p = picture(name)
            if p.ready and (p.w, p.h) == (w, h):
                shutil.copyfile(here[name], to_file)
                continue
            px = p.cut(w, h)
        elif name == "startup.png" and ("bg.png" in here or "cover.png" in here):      # the piece of the background that it covers
            _, bw, bh = PLACES["bg.png"]
            back = picture("bg.png" if "bg.png" in here else "cover.png").cut(bw, bh)
            x, y = BUTTON
            px = b"".join(back[3 * ((y + k) * bw + x):3 * ((y + k) * bw + x + w)] for k in range(h))
        elif "cover.png" in here:
            px = picture("cover.png").cut(w, h)
        else:
            shutil.copyfile(os.path.join(R, "capa", to), to_file)
            continue
        make_livearea.save(to_file, w, h, px)
    name = name_of(here["name.txt"]) if "name.txt" in here else ""
    with open(os.path.join(out, "name.txt"), "w", newline="") as f:
        f.write(name)
    if name or any(x in here for x in (*PLACES, "cover.png")):
        print("custom: %s" % ", ".join(sorted(x for x in here if x in PLACES or x in ("cover.png", "name.txt"))), flush=True)
    return name


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    try:
        prepare(*sys.argv[1:])
    except Refused as e:
        sys.exit("PAROU: %s" % e)
