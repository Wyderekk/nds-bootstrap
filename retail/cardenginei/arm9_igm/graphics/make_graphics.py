"""Writes source/igmGraphicsData.c: the in-game menu's fonts and icons as coverage.

The fonts are Inter (SIL Open Font License 1.1, see Inter-OFL.txt), drawn by FreeType:
12 px in 4 bits for the menu, 10 px in 2 bits for the RAM viewer's bytes. The icons
are drawn here from simple shapes at 4x4 samples per pixel.

    pip install freetype-py
    python make_graphics.py path/to/Inter-Medium.ttf
"""
import math
import os
import sys

import freetype

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'source', 'igmGraphicsData.c')
EXTRA = [0x203A, 0x2039]  # glyph 95 is the right chevron, 96 the left one
ICON = 12


def glyphs(ttf, size, codes, top):
    face = freetype.Face(ttf)
    face.set_pixel_sizes(0, size)
    out = []
    for code in codes:
        face.load_char(chr(code), freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_LIGHT)
        g = face.glyph
        bm = g.bitmap
        levels = [round(bm.buffer[y * bm.pitch + x] * top / 255) for y in range(bm.rows) for x in range(bm.width)]
        out.append((code, bm.width, bm.rows, g.bitmap_left, g.bitmap_top, round(g.advance.x / 64), levels))
    return out


def rrect(x0, y0, x1, y1, r):
    def f(x, y):
        cx = min(max(x, x0 + r), x1 - r)
        cy = min(max(y, y0 + r), y1 - r)
        return x0 <= x <= x1 and y0 <= y <= y1 and (x - cx) ** 2 + (y - cy) ** 2 <= r * r
    return f


def seg(ax, ay, bx, by, w):
    def f(x, y):
        dx, dy = bx - ax, by - ay
        t = max(0, min(1, ((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy)))
        return math.hypot(x - ax - t * dx, y - ay - t * dy) <= w / 2
    return f


def ring(cx, cy, r, w, a0=0, a1=360):
    def f(x, y):
        d = math.hypot(x - cx, y - cy)
        ang = math.degrees(math.atan2(y - cy, x - cx)) % 360
        inside = (a0 <= ang <= a1) if a0 <= a1 else (ang >= a0 or ang <= a1)
        return abs(d - r) <= w / 2 and inside
    return f


def tri(pts):
    def f(x, y):
        s = []
        for i in range(3):
            (ax, ay), (bx, by) = pts[i], pts[(i + 1) % 3]
            s.append((bx - ax) * (y - ay) - (by - ay) * (x - ax) >= 0)
        return all(s) or not any(s)
    return f


def union(*fs):
    return lambda x, y: any(g(x, y) for g in fs)


def camera(x, y):
    body = rrect(x + .5, y + 2.5, x + 11.5, y + 10.5, 2)
    top = rrect(x + 3.5, y + 1, x + 8.5, y + 3, .8)
    lens = lambda px, py: math.hypot(px - x - 6, py - y - 6.5)
    return lambda px, py: (body(px, py) and lens(px, py) > 3.2) or lens(px, py) <= 1.8 or top(px, py)


def icons():
    x = y = 0
    c = (6, 6)
    return [  # in MenuItem order
        tri([(x + 3, y + 1.5), (x + 3, y + 10.5), (x + 10.5, y + 6)]),
        union(ring(c[0], c[1], 4.2, 1.5, 300, 210), tri([(x + 1, y + 2), (x + 5.5, y + 1.5), (x + 2.5, y + 6)])),
        camera(x, y),
        union(seg(1, 2.5, 5.5, 3.5, 1.4), seg(11, 2.5, 6.5, 3.5, 1.4), seg(1, 2.5, 1, 9.5, 1.4), seg(11, 2.5, 11, 9.5, 1.4),
              seg(1, 9.5, 6, 10.5, 1.4), seg(11, 9.5, 6, 10.5, 1.4), seg(6, 3.5, 6, 10.5, 1.2)),
        union(seg(6, 1, 6, 7.5, 1.5), seg(3, 5, 6, 8, 1.5), seg(9, 5, 6, 8, 1.5), seg(1.5, 8.5, 1.5, 10.8, 1.5),
              seg(1.5, 10.8, 10.5, 10.8, 1.5), seg(10.5, 8.5, 10.5, 10.8, 1.5)),
        union(ring(6, 6, 3.4, 1.6), *[seg(6 + math.cos(math.radians(a)) * 4, 6 + math.sin(math.radians(a)) * 4,
                                          6 + math.cos(math.radians(a)) * 5.6, 6 + math.sin(math.radians(a)) * 5.6, 2.0)
                                      for a in range(0, 360, 45)]),
        union(ring(5, 5, 3.6, 1.5), seg(7.8, 7.8, 11, 11, 1.7)),
        union(ring(6, 6.5, 4.4, 1.5, 300, 240), seg(6, .8, 6, 5.5, 1.5)),
    ]


def coverage(f):
    ss = 4
    out = []
    for py in range(ICON):
        for px in range(ICON):
            n = sum(f(px + (sx + .5) / ss, py + (sy + .5) / ss) for sy in range(ss) for sx in range(ss))
            out.append(round(n * 15 / (ss * ss)))
    return out


def pack(levels, bits=4):
    per = 8 // bits
    levels = levels + [0] * (-len(levels) % per)
    return [sum(levels[i + k] << (k * bits) for k in range(per)) for i in range(0, len(levels), per)]


def font(name, gs, bits):
    data, table = [], []
    for code, w, h, left, top, adv, levels in gs:
        table.append('\t{%5d, %2d, %2d, %2d, %2d, %2d}, // U+%04X' % (len(data), w, h, left, top, adv, code))
        data += pack(levels, bits)
    return ('const IgmGlyph %sGlyphs[%d] = {\n%s\n};\n\n' % (name, len(table), '\n'.join(table))
            + 'const u8 %sGlyphBits[%d] = {\n%s\n};\n\n' % (name, len(data), rows(data))), len(data)


def rows(data, indent='\t'):
    return '\n'.join(indent + ', '.join('0x%02X' % b for b in data[i:i + 16]) + ',' for i in range(0, len(data), 16))


def main():
    ascii_codes = list(range(0x20, 0x7F))
    menu, menu_size = font('igm', glyphs(sys.argv[1], 12, ascii_codes + EXTRA, 15), 4)
    small, small_size = font('igmSmall', glyphs(sys.argv[1], 10, ascii_codes, 3), 2)
    icon_bits = [pack(coverage(f)) for f in icons()]
    with open(OUT, 'w', newline='\n') as f:
        f.write('// Generated by graphics/make_graphics.py. Fonts: Inter, SIL Open Font License 1.1 (graphics/Inter-OFL.txt).\n')
        f.write('#ifdef B4DS\n#include "igmGfx.h"\n\n')
        f.write(menu)
        f.write(small)
        f.write('const u8 igmIcons[%d][%d] = {\n' % (len(icon_bits), ICON * ICON // 2))
        for data in icon_bits:
            f.write('\t{\n%s\n\t},\n' % rows(data, '\t\t'))
        f.write('};\n#endif\n')
    print('glyph bytes', menu_size, 'small', small_size, 'icons', len(icon_bits))


main()
