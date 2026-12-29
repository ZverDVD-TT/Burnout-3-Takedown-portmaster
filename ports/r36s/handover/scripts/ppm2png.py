#!/usr/bin/env python3
"""ppm2png.py IN.ppm OUT.png [scale_div] - binary P6 to PNG with the standard library only."""
import struct, sys, zlib

def main():
    src, dst = sys.argv[1], sys.argv[2]
    div = int(sys.argv[3]) if len(sys.argv) > 3 else 1
    d = open(src, 'rb').read()
    parts, i = [], 0
    while len(parts) < 4:
        while d[i:i+1].isspace(): i += 1
        j = i
        while not d[j:j+1].isspace(): j += 1
        parts.append(d[i:j]); i = j
    i += 1
    w, h = int(parts[1]), int(parts[2])
    px = d[i:i + w * h * 3]
    rows = []
    for y in range(0, h, div):
        row = px[y * w * 3:(y + 1) * w * 3]
        if div > 1:
            row = b''.join(row[x * 3:x * 3 + 3] for x in range(0, w, div))
        rows.append(b'\x00' + row)
    ow, oh = len(range(0, w, div)), len(rows)
    def chunk(t, b): return struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)
    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', ow, oh, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b''.join(rows), 6)) + chunk(b'IEND', b'')
    open(dst, 'wb').write(png)
    print(dst, ow, oh)

main()
