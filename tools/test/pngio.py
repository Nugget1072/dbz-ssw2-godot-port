"""PNG reading / writing and pixel comparison with the Python standard library only (part 49: the test tools run
on the bundled tools/Python3.14.8, which has no Pillow / numpy).

    read_png(path)          -> (w, h, rgb bytes)          (8-bit RGB / RGBA; alpha dropped)
    write_png(path, w, h, data, alpha=False)              (data: RGB or RGBA bytes, row by row)
    diff_px(a, b, w)        -> number of differing pixels of two RGB buffers of the same size
    Img(w, h, rgb)          a picture: .save(path), .getpixel((x, y)), .width / .height / .rgb
    Canvas(w, h)            an RGBA picture to paint: px = c.load(); px[x, y] = (r, g, b, a); c.save(path)
"""
import struct, zlib

_SIG = b"\x89PNG\r\n\x1a\n"


def read_png(path):
    data = open(path, "rb").read()
    if data[:8] != _SIG:
        raise ValueError("not a PNG: " + path)
    pos, idat, w, h, bpp = 8, [], 0, 0, 3
    while pos < len(data):
        ln, typ = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + ln]
        if typ == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
            if depth != 8 or ctype not in (2, 6) or body[12] != 0:
                raise ValueError("unsupported PNG format in " + path)
            bpp = 3 if ctype == 2 else 4
        elif typ == b"IDAT":
            idat.append(body)
        pos += 12 + ln
    raw = zlib.decompress(b"".join(idat))
    stride = w * bpp
    out, prev, i = bytearray(), bytearray(stride), 0
    for _ in range(h):
        f = raw[i]; line = bytearray(raw[i + 1:i + 1 + stride]); i += 1 + stride
        if f == 2:
            line = bytearray((a + b) & 255 for a, b in zip(line, prev))
        elif f:
            for x in range(stride):
                a = line[x - bpp] if x >= bpp else 0
                b = prev[x]
                if f == 1: line[x] = (line[x] + a) & 255
                elif f == 3: line[x] = (line[x] + (a + b) // 2) & 255
                elif f == 4:
                    c = prev[x - bpp] if x >= bpp else 0
                    p = a + b - c; pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out += line; prev = line
    if bpp == 4:   # RGB only
        del out[3::4]
    return w, h, bytes(out)


def write_png(path, w, h, data, alpha=False):
    bpp = 4 if alpha else 3
    stride = w * bpp
    raw = b"".join(b"\x00" + data[y * stride:(y + 1) * stride] for y in range(h))

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    with open(path, "wb") as f:
        f.write(_SIG + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6 if alpha else 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def diff_px(a, b, w=0):
    """Differing pixels of two RGB buffers of the same size (whole-buffer integer arithmetic: C speed)."""
    if a == b:
        return 0
    n = len(a) // 3
    m = 0
    for c in range(3):
        m |= int.from_bytes(a[c::3], "little") ^ int.from_bytes(b[c::3], "little")
    return n - m.to_bytes(n, "little").count(0)


class Img:
    def __init__(self, w, h, rgb):
        self.width, self.height, self.rgb = w, h, rgb

    @classmethod
    def open(cls, path):
        return cls(*read_png(path))

    def save(self, path):
        write_png(path, self.width, self.height, self.rgb)

    def getpixel(self, xy):
        k = (xy[1] * self.width + xy[0]) * 3
        return tuple(self.rgb[k:k + 3])


class Canvas:
    def __init__(self, w, h):
        self.width, self.height, self.buf = w, h, bytearray(w * h * 4)

    def load(self):
        return self

    def __setitem__(self, xy, v):
        k = (xy[1] * self.width + xy[0]) * 4
        self.buf[k:k + 4] = bytes(v)

    def __getitem__(self, xy):
        k = (xy[1] * self.width + xy[0]) * 4
        return tuple(self.buf[k:k + 4])

    def save(self, path):
        write_png(path, self.width, self.height, bytes(self.buf), alpha=True)


def sheet(imgs, gap=8):
    """Side by side (white gaps), as one Img."""
    w = sum(i.width + gap for i in imgs); h = max(i.height for i in imgs)
    rows = [bytearray(b"\xff" * (w * 3)) for _ in range(h)]
    x = 0
    for i in imgs:
        for y in range(i.height):
            rows[y][x * 3:(x + i.width) * 3] = i.rgb[y * i.width * 3:(y + 1) * i.width * 3]
        x += i.width + gap
    return Img(w, h, b"".join(rows))
