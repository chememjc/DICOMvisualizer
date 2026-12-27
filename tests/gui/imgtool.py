#!/usr/bin/env python3
# imgtool.py - image checks for the viewer test suites using only the Python standard library
# (no ImageMagick, numpy or PIL needed; works with the macOS system python3).
# usage: python3 -I imgtool.py COMMAND ARGS
#   wh FILE                     WxH (PNG, JPEG, TIFF)
#   depth FILE                  bits per sample (PNG, JPEG, TIFF)
#   opaque FILE                 True if every pixel is fully opaque (PNG; JPEG/TIFF without alpha -> True)
#   std FILE                    standard deviation of the colour samples, normalised to 0..1 (PNG)
#   color_count FILE CROP R G B pixels inside CROP whose RGB equals R G B exactly (alpha ignored) (PNG)
#   diff_count A B CROP         pixels inside CROP that differ in any channel (PNG, equal sizes)
#   mean FILE [CROP]            mean R G B A inside CROP (PNG)
#   nonbg FILE CROP [TOL]       pixels inside CROP whose colour differs by more than TOL (default 30) in any
#                               channel from the background (the pixel 2 px inside the bottom-right corner) (PNG)
# CROP is WxH+X+Y in pixels or percent (100%x100%+0+0 = whole image), like ImageMagick geometry.
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

PNG_SIG = b"\x89PNG\r\n\x1a\n"


def read(path):
    with open(path, "rb") as f:
        return f.read()


def kind(b):
    if b.startswith(PNG_SIG):
        return "png"
    if b[:2] == b"\xff\xd8":
        return "jpeg"
    if b[:4] in (b"II*\x00", b"MM\x00*"):
        return "tiff"
    raise ValueError("unknown image format")


# ------------------------------------------------------------------ PNG
def png_chunks(b):
    p = 8
    while p + 8 <= len(b):
        n, t = struct.unpack(">I4s", b[p:p + 8])
        yield t, b[p + 8:p + 8 + n]
        p += 12 + n


def png_header(b):
    ihdr = next(c for t, c in png_chunks(b) if t == b"IHDR")
    w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", ihdr)
    return w, h, depth, ctype, interlace


CHANNELS = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}


def bmp_decode(b):
    """uncompressed 24 / 32-bit BMP (BI_RGB or BI_BITFIELDS with BGRA masks) -> (w, h, RGBA rows)"""
    off = struct.unpack("<I", b[10:14])[0]
    w, h = struct.unpack("<ii", b[18:26])
    bpp = struct.unpack("<H", b[28:30])[0]
    comp = struct.unpack("<I", b[30:34])[0]
    if bpp not in (24, 32) or comp not in (0, 3):
        raise ValueError("unsupported BMP")
    top_down = h < 0
    h = abs(h)
    n = bpp // 8
    stride = (w * n + 3) & ~3
    rows = []
    for y in range(h):
        src = h - 1 - y if not top_down else y
        r = b[off + src * stride:off + src * stride + w * n]
        rgba = bytearray(w * 4)
        rgba[0::4] = r[2::n]
        rgba[1::4] = r[1::n]
        rgba[2::4] = r[0::n]
        rgba[3::4] = r[3::n] if n == 4 else b"\xff" * w
        rows.append(rgba)
    return w, h, rows


def png_decode(b):
    """-> (w, h, rows) with rows = list of bytearrays of 8-bit RGBA."""
    w, h, depth, ctype, interlace = png_header(b)
    if w * h > 1000000 and shutil.which("sips") and ctype in (2, 6) and depth == 8 and os.environ.get("IMGTOOL_NO_SIPS") is None:
        # large PNGs on macOS: let sips decode (pure-Python unfiltering of Retina screenshots is slow)
        d = tempfile.mkdtemp()
        try:
            src, dst = os.path.join(d, "in.png"), os.path.join(d, "out.bmp")
            with open(src, "wb") as f:
                f.write(b)
            subprocess.run(["sips", "-s", "format", "bmp", src, "--out", dst], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            bw, bh, rows = bmp_decode(read(dst))
            if (bw, bh) == (w, h):
                if ctype == 2:
                    for r in rows:
                        r[3::4] = b"\xff" * w
                return w, h, rows
        except (OSError, ValueError, subprocess.CalledProcessError):
            pass
        finally:
            shutil.rmtree(d, ignore_errors=True)
    if interlace:
        raise ValueError("interlaced PNG not supported")
    plte = b""
    trns = None
    data = []
    for t, c in png_chunks(b):
        if t == b"PLTE":
            plte = c
        elif t == b"tRNS":
            trns = c
        elif t == b"IDAT":
            data.append(c)
    raw = zlib.decompress(b"".join(data))
    nch = CHANNELS[ctype]
    bpp = max(1, nch * depth // 8)
    stride = (w * nch * depth + 7) // 8
    prev = bytearray(stride)
    rows = []
    p = 0
    for _ in range(h):
        ft = raw[p]
        cur = bytearray(raw[p + 1:p + 1 + stride])
        p += 1 + stride
        if ft == 1:
            for i in range(bpp, stride):
                cur[i] = (cur[i] + cur[i - bpp]) & 255
        elif ft == 2:
            cur = bytearray((x + y) & 255 for x, y in zip(cur, prev))
        elif ft == 3:
            for i in range(stride):
                left = cur[i - bpp] if i >= bpp else 0
                cur[i] = (cur[i] + ((left + prev[i]) >> 1)) & 255
        elif ft == 4:
            for i in range(stride):
                a = cur[i - bpp] if i >= bpp else 0
                bb = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                pa = abs(bb - c)
                pb = abs(a - c)
                pc = abs(a + bb - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (bb if pb <= pc else c)
                cur[i] = (cur[i] + pr) & 255
        rows.append(cur)
        prev = cur
    out = []
    for r in rows:
        if depth == 16:
            r = r[0::2]
        elif depth < 8:
            vals = []
            per = 8 // depth
            mask = (1 << depth) - 1
            for byte in r:
                for k in range(per):
                    vals.append((byte >> (8 - depth * (k + 1))) & mask)
            vals = vals[:w * nch]
            if ctype != 3:
                vals = [v * 255 // mask for v in vals]
            r = bytearray(vals)
        rgba = bytearray(w * 4)
        if ctype == 6:
            rgba[:] = r[:w * 4]
        elif ctype == 2:
            rgba[0::4] = r[0::3]
            rgba[1::4] = r[1::3]
            rgba[2::4] = r[2::3]
            rgba[3::4] = b"\xff" * w
        elif ctype == 0:
            rgba[0::4] = r[:w]
            rgba[1::4] = r[:w]
            rgba[2::4] = r[:w]
            rgba[3::4] = b"\xff" * w
        elif ctype == 4:
            rgba[0::4] = r[0::2]
            rgba[1::4] = r[0::2]
            rgba[2::4] = r[0::2]
            rgba[3::4] = r[1::2]
        elif ctype == 3:
            for x in range(w):
                i = r[x]
                rgba[x * 4:x * 4 + 3] = plte[i * 3:i * 3 + 3]
                rgba[x * 4 + 3] = trns[i] if trns is not None and i < len(trns) else 255
        out.append(rgba)
    return w, h, out


# ------------------------------------------------------------------ JPEG / TIFF headers
def jpeg_header(b):
    p = 2
    while p + 4 <= len(b):
        if b[p] != 0xFF:
            p += 1
            continue
        m = b[p + 1]
        if m in (0xD8, 0x01) or 0xD0 <= m <= 0xD7:
            p += 2
            continue
        n = struct.unpack(">H", b[p + 2:p + 4])[0]
        if 0xC0 <= m <= 0xCF and m not in (0xC4, 0xC8, 0xCC):
            prec, h, w, nc = struct.unpack(">BHHB", b[p + 4:p + 10])
            return w, h, prec, nc
        p += 2 + n
    raise ValueError("no JPEG frame header")


def tiff_header(b):
    e = "<" if b[:2] == b"II" else ">"
    off = struct.unpack(e + "I", b[4:8])[0]
    n = struct.unpack(e + "H", b[off:off + 2])[0]
    tags = {}
    sizes = {1: 1, 3: 2, 4: 4}
    for k in range(n):
        tag, typ, cnt, val = struct.unpack(e + "HHI4s", b[off + 2 + 12 * k:off + 14 + 12 * k])
        if tag not in (256, 257, 258, 277, 338) or typ not in (1, 3, 4):
            continue
        sz = sizes.get(typ, 4)
        fmt = {1: "B", 3: "H", 4: "I"}.get(typ, "I")
        if sz * cnt <= 4:
            vals = struct.unpack(e + fmt * cnt, val[:sz * cnt])
        else:
            p = struct.unpack(e + "I", val)[0]
            vals = struct.unpack(e + fmt * cnt, b[p:p + sz * cnt])
        tags[tag] = vals
    w, h = tags[256][0], tags[257][0]
    bits = tags.get(258, (1,))[0]
    spp = tags.get(277, (1,))[0]
    extra = tags.get(338, ())
    return w, h, bits, spp, bool(extra)


# ------------------------------------------------------------------ helpers
def crop_box(spec, w, h):
    size, _, rest = spec.partition("+")
    off = [rest.split("+")[0], rest.split("+")[1]] if rest else ["0", "0"]
    cw, ch = size.split("x")

    def val(s, full):
        return int(round(float(s[:-1]) * full / 100.0)) if s.endswith("%") else int(s)
    x0, y0 = val(off[0], w), val(off[1], h)
    x1, y1 = min(w, x0 + val(cw, w)), min(h, y0 + val(ch, h))
    return max(0, x0), max(0, y0), x1, y1


def main(argv):
    cmd = argv[1]
    if cmd in ("wh", "depth", "opaque"):
        b = read(argv[2])
        k = kind(b)
        if k == "png":
            w, h, depth, ctype, _ = png_header(b)
            if cmd == "opaque":
                if ctype not in (4, 6) and not any(t == b"tRNS" for t, _ in png_chunks(b)):
                    print("True")
                    return 0
                _, _, rows = png_decode(b)
                print("True" if all(min(r[3::4]) == 255 for r in rows) else "False")
                return 0
        elif k == "jpeg":
            w, h, depth, _ = jpeg_header(b)
            if cmd == "opaque":
                print("True")
                return 0
        else:
            w, h, depth, spp, extra = tiff_header(b)
            if cmd == "opaque":
                print("False" if extra else "True")
                return 0
        print("%dx%d" % (w, h) if cmd == "wh" else depth)
        return 0
    if cmd == "std":
        w, h, rows = png_decode(read(argv[2]))
        n = s = s2 = 0
        for r in rows:
            for c in (r[0::4], r[1::4], r[2::4]):
                n += len(c)
                s += sum(c)
                s2 += sum(v * v for v in c)
        mean = s / max(1, n)
        var = max(0.0, s2 / max(1, n) - mean * mean)
        print("%.6f" % (var ** 0.5 / 255.0))
        return 0
    if cmd == "mean":
        w, h, rows = png_decode(read(argv[2]))
        x0, y0, x1, y1 = crop_box(argv[3] if len(argv) > 3 else "100%x100%+0+0", w, h)
        acc = [0, 0, 0, 0]
        n = max(1, (x1 - x0) * (y1 - y0))
        for y in range(y0, y1):
            seg = rows[y][x0 * 4:x1 * 4]
            for c in range(4):
                acc[c] += sum(seg[c::4])
        print(" ".join("%.2f" % (v / n) for v in acc))
        return 0
    if cmd == "nonbg":
        w, h, rows = png_decode(read(argv[2]))
        x0, y0, x1, y1 = crop_box(argv[3], w, h)
        tol = int(argv[4]) if len(argv) > 4 else 30
        ref = rows[h - 3][(w - 3) * 4:(w - 3) * 4 + 3]
        n = 0
        for y in range(y0, y1):
            seg = rows[y][x0 * 4:x1 * 4]
            for i in range(0, len(seg), 4):
                if abs(seg[i] - ref[0]) > tol or abs(seg[i + 1] - ref[1]) > tol or abs(seg[i + 2] - ref[2]) > tol:
                    n += 1
        print(n)
        return 0
    if cmd == "color_count":
        w, h, rows = png_decode(read(argv[2]))
        x0, y0, x1, y1 = crop_box(argv[3], w, h)
        rgb = bytes(int(v) for v in argv[4:7])
        n = 0
        for y in range(y0, y1):
            seg = rows[y][x0 * 4:x1 * 4]
            n += sum(1 for i in range(0, len(seg), 4) if seg[i:i + 3] == rgb)
        print(n)
        return 0
    if cmd == "diff_count":
        wa, ha, ra = png_decode(read(argv[2]))
        wb, hb, rb = png_decode(read(argv[3]))
        if (wa, ha) != (wb, hb):
            print(wa * ha)
            return 1
        x0, y0, x1, y1 = crop_box(argv[4], wa, ha)
        n = 0
        for y in range(y0, y1):
            sa = ra[y][x0 * 4:x1 * 4]
            sb = rb[y][x0 * 4:x1 * 4]
            if sa == sb:
                continue
            n += sum(1 for i in range(0, len(sa), 4) if sa[i:i + 4] != sb[i:i + 4])
        print(n)
        return 0
    print("unknown command " + cmd, file=sys.stderr)
    return 2


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except (OSError, ValueError, KeyError, IndexError, StopIteration, struct.error, zlib.error) as e:
        print("imgtool: %s" % e, file=sys.stderr)
        sys.exit(1)
