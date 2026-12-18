"""A picture as the Vita takes it: vita_png.py IN.png OUT.png. IN is already of the right size (8 bits, RGB or RGBA, not
interlaced); OUT has a palette of 256 colours, the only kind that installs. What is see-through goes over a dark blue."""
import struct
import sys
import zlib

UNDER = (4, 32, 94)


def read(path):
    d = open(path, "rb").read()
    w, h, depth, kind, _, _, lace = struct.unpack(">IIBBBBB", d[16:29])
    if depth != 8 or kind not in (2, 6) or lace:
        sys.exit("vita_png.py: not a picture this reads")
    at, z = 8, b""
    while at < len(d):
        n = struct.unpack(">I", d[at:at + 4])[0]
        if d[at + 4:at + 8] == b"IDAT":
            z += d[at + 8:at + 8 + n]
        at += n + 12
    z, b = zlib.decompress(z), 4 if kind == 6 else 3
    n, up, px = w * b, bytearray(w * b), []
    for y in range(h):
        f, r = z[y * (n + 1)], bytearray(z[y * (n + 1) + 1:(y + 1) * (n + 1)])
        for i in range(n):
            a, c = (r[i - b], up[i - b]) if i >= b else (0, 0)
            u = up[i]
            if f == 1:
                r[i] = (r[i] + a) & 255
            elif f == 2:
                r[i] = (r[i] + u) & 255
            elif f == 3:
                r[i] = (r[i] + (a + u) // 2) & 255
            elif f == 4:
                p, q, s = abs(u - c), abs(a - c), abs(a + u - 2 * c)
                r[i] = (r[i] + (a if p <= q and p <= s else u if q <= s else c)) & 255
        for x in range(0, n, b):
            o = r[x + 3] if b == 4 else 255
            px.append(tuple((r[x + k] * o + UNDER[k] * (255 - o)) // 255 for k in range(3)))
        up = r
    return w, h, px


def palette(px):
    def weighed(b):  # (what there is to gain by cutting it, where, and the box)
        wide = [max(p[c] for p in b) - min(p[c] for p in b) for c in range(3)]
        return max(wide) * len(b) ** .5, wide.index(max(wide)), b
    boxes = [weighed(px[::max(1, len(px) // 40000)])]
    while len(boxes) < 256:  # (the box with the most to gain is cut at its middle)
        most = max(range(len(boxes)), key=lambda i: boxes[i][0])
        if boxes[most][0] == 0:
            break
        _, c, b = boxes.pop(most)
        b = sorted(b, key=lambda p: p[c])
        boxes += [weighed(b[:len(b) // 2]), weighed(b[len(b) // 2:])]
    return [tuple(round(sum(p[c] for p in b) / len(b)) for c in range(3)) for _, _, b in boxes]


def main():
    w, h, px = read(sys.argv[1])
    pal, known, raw = palette(px), {}, bytearray()
    down = [[0.0] * 3 for _ in range(w + 2)]
    for y in range(h):  # (Floyd and Steinberg's dither: what a pixel is off by goes to those around it)
        raw.append(0)
        now, down = down, [[0.0] * 3 for _ in range(w + 2)]
        for x in range(w):
            p = [min(255, max(0, px[y * w + x][c] + now[x + 1][c])) for c in range(3)]
            key = tuple(int(v) >> 2 for v in p)
            if key not in known:
                known[key] = min(range(len(pal)), key=lambda i: sum((key[c] * 4 + 2 - pal[i][c]) ** 2 for c in range(3)))
            i = known[key]
            raw.append(i)
            for c in range(3):
                e = (p[c] - pal[i][c]) / 16
                now[x + 2][c] += e * 7
                down[x][c] += e * 3
                down[x + 1][c] += e * 5
                down[x + 2][c] += e

    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b))
    with open(sys.argv[2], "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0)) +
                chunk(b"PLTE", bytes(v for p in pal for v in p)) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


main()
