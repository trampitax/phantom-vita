#!/usr/bin/env python3
"""The desktop's screenshots (ph_bench --set shots=N, .ppm) as .png, beside them: ppm2png.py FILE.ppm..."""
import struct
import sys
import zlib


def convert(src, dst):
    data = open(src, 'rb').read()
    magic, w, h, _, px = data.split(maxsplit=4)
    assert magic == b'P6'
    w, h = int(w), int(h)
    raw = b''.join(b'\0' + px[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xffffffff)
    open(dst, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                          chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b''))


for f in sys.argv[1:]:
    convert(f, f[:-4] + '.png')
