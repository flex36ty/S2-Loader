"""A font of controller buttons, for the shared font games ask the system for by the number 5 ("the Nintendo extension"): runtime/extfont.ttf.

The letters of the real one are Nintendo's and aren't here: these are drawn by this file, plates with letters of 5 by 7 squares cut out
of them, at the same numbers (U+E0E0: A, and so on; which number is which button after nxnative's make_ext_font.py, MIT).

    python tools/extfont.py [out.ttf]
"""
import math
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EM, ASC, DESC = 1000, 880, -120
LETTERS = {
    'A': '01110 10001 10001 11111 10001 10001 10001', 'B': '11110 10001 10001 11110 10001 10001 11110', 'X': '10001 10001 01010 00100 01010 10001 10001',
    'Y': '10001 10001 01010 00100 00100 00100 00100', 'L': '10000 10000 10000 10000 10000 10000 11111', 'R': '11110 10001 10001 11110 10100 10010 10001',
    'Z': '11111 00001 00010 00100 01000 10000 11111', 'S': '01111 10000 10000 01110 00001 00001 11110', '+': '00000 00100 00100 11111 00100 00100 00000',
    '-': '00000 00000 00000 11111 00000 00000 00000', 'H': '10001 10001 10001 11111 10001 10001 10001', 'O': '01110 10001 10001 10001 10001 10001 01110'}


def area(c):
    return sum(c[i][0] * c[i - 1][1] - c[i - 1][0] * c[i][1] for i in range(len(c)))


def way(c, hole):  # (a solid goes one way round, a hole the other)
    return c if (area(c) > 0) != hole else c[::-1]


def circle(x, y, r, n=32):
    return [(round(x + r * math.cos(2 * math.pi * i / n)), round(y + r * math.sin(2 * math.pi * i / n))) for i in range(n)]


def plate(x0, y0, x1, y1, r):
    out = []
    for cx, cy, a in ((x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180), (x1 - r, y0 + r, 270)):
        out += [(round(cx + r * math.cos(math.radians(a + d))), round(cy + r * math.sin(math.radians(a + d)))) for d in (0, 22.5, 45, 67.5, 90)]
    return out


def outlines(rows, size, x, y):
    """The edges of a letter's squares as closed lines, each square's inner edges left out (so that no hairline shows)."""
    on = {(c, r) for r, row in enumerate(rows) for c, v in enumerate(row) if v == '1'}
    edges = {}
    for c, r in on:
        for a, b, beside in (((c, r), (c + 1, r), (c, r - 1)), ((c + 1, r), (c + 1, r + 1), (c + 1, r)), ((c + 1, r + 1), (c, r + 1), (c, r + 1)), ((c, r + 1), (c, r), (c - 1, r))):
            if beside not in on:
                edges.setdefault(a, []).append(b)
    out = []
    while edges:
        start = at = next(iter(edges))
        line, came = [], None
        while True:
            nexts = edges[at]
            # (at a corner two squares only touch by, the turn that stays with the same square)
            k = 0
            if len(nexts) > 1 and came:
                want = (-came[1], came[0])
                k = next((i for i, b in enumerate(nexts) if (b[0] - at[0], b[1] - at[1]) == want), 0)
            b = nexts.pop(k)
            if not nexts:
                del edges[at]
            step = (b[0] - at[0], b[1] - at[1])
            if step != came:
                line.append(at)
            came, at = step, b
            if at == start:
                break
        out.append([(round(x + c * size), round(y - r * size)) for c, r in line])
    return out


def text(words, cx, cy, size):
    """(the outlines as they lie: an outer one the way round that its pixels' edges give it, an inner one the other)"""
    out, w = [], len(words) * 6 - 1
    for k, ch in enumerate(words):
        out += outlines(LETTERS[ch].split(), size, cx - w * size / 2 + k * 6 * size, cy + 3.5 * size)
    return out


def cut(shape, words, cx, cy, size):
    lines = text(words, cx, cy, size)
    # (an outer outline is a hole in the plate, an inner one solid again: the sign of its area says which, all made the same way)
    return [way(shape, False)] + [l[::-1] if area(max(lines, key=lambda l: abs(area(l)))) > 0 else l for l in lines]


def arrow(cx, cy, r, turn):
    a = math.radians(turn)
    return [(round(cx + x * math.cos(a) - y * math.sin(a)), round(cy + x * math.sin(a) + y * math.cos(a))) for x, y in ((0, r), (-r * .8, -r * .5), (r * .8, -r * .5))]


CY = 380
CROSS = [(-.33, 1), (.33, 1), (.33, .33), (1, .33), (1, -.33), (.33, -.33), (.33, -1), (-.33, -1), (-.33, -.33), (-1, -.33), (-1, .33), (-.33, .33)]


def button(words):
    return [cut(circle(500, CY, 420), words, 500, CY, 78)][0]


def shoulder(words):
    w = 820 if len(words) > 1 else 640
    return cut(plate(500 - w // 2, 60, 500 + w // 2, 700, 140), words, 500, CY, 64)


def cross(lit):
    out = [way([(round(500 + x * 420), round(CY + y * 420)) for x, y in CROSS], False)]
    for d in lit:
        dx, dy = {'u': (0, 1), 'd': (0, -1), 'l': (-1, 0), 'r': (1, 0)}[d]
        out.append(way(arrow(500 + dx * 280, CY + dy * 280, 95, {'u': 0, 'd': 180, 'l': 90, 'r': 270}[d]), True))
    return out


def stick(words, turns=()):
    out = [way(circle(500, CY, 300), False), way(circle(500, CY, 240), True)]
    inner = way(circle(500, CY, 200), False)
    out += [inner] if not words else cut(circle(500, CY, 200), words, 500, CY, 34)
    for t in turns:
        a = math.radians(t)
        out.append(way(arrow(500 - 390 * math.sin(a), CY + 390 * math.cos(a), 85, t), False))
    return out


GLYPHS = {}
for at, w in ((0xE0E0, 'A'), (0xE0E1, 'B'), (0xE0E2, 'X'), (0xE0E3, 'Y'), (0xE0A0, 'A'), (0xE0A1, 'B'), (0xE0A2, 'X'), (0xE0A3, 'Y'), (0xE0EF, '+'), (0xE0F0, '-'), (0xE0B3, '+'), (0xE0B4, '-'), (0xE0B5, '+'), (0xE0B6, '-'), (0xE0F4, 'H'), (0xE0B9, 'H'), (0xE0F5, 'O')):
    GLYPHS[at] = button(w)
for at, w in ((0xE0E4, 'L'), (0xE0E5, 'R'), (0xE0E6, 'ZL'), (0xE0E7, 'ZR'), (0xE0E8, 'SL'), (0xE0E9, 'SR'), (0xE0A4, 'L'), (0xE0A5, 'R'), (0xE0A6, 'ZL'), (0xE0A7, 'ZR'), (0xE0A8, 'SL'), (0xE0A9, 'SR')):
    GLYPHS[at] = shoulder(w)
for at, lit in ((0xE0EA, 'udlr'), (0xE0EB, 'u'), (0xE0EC, 'd'), (0xE0ED, 'l'), (0xE0EE, 'r'), (0xE0AA, 'udlr'), (0xE0AB, 'u'), (0xE0AC, 'd'), (0xE0AD, 'l'), (0xE0AE, 'r'), (0xE0AF, 'ud'), (0xE0B0, 'lr'), (0xE110, 'udlr')):
    GLYPHS[at] = cross(lit)
for k, t in enumerate((0, 180, 90, 270)):
    GLYPHS[0xE090 + k] = stick('', (t,))
for k, t in enumerate((45, 315, 135, 225)):
    GLYPHS[0xE094 + k] = stick('', (t,))
for at, w in ((0xE0C0, ''), (0xE0C1, 'L'), (0xE0C2, 'R'), (0xE0C3, ''), (0xE0C4, 'L'), (0xE0C5, 'R'), (0xE100, ''), (0xE101, 'L'), (0xE102, 'R'), (0xE104, 'L'), (0xE105, 'R')):
    GLYPHS[at] = stick(w)


def glyph(lines):
    """A glyph of the glyf table, every point on its line."""
    if not lines:
        return b''
    xs, ys = [p[0] for l in lines for p in l], [p[1] for l in lines for p in l]
    out = struct.pack('>hhhhh', len(lines), min(xs), min(ys), max(xs), max(ys))
    end = -1
    for l in lines:
        end += len(l)
        out += struct.pack('>H', end)
    out += struct.pack('>H', 0) + b'\x01' * (end + 1)
    for axis in (0, 1):
        last = 0
        for l in lines:
            for p in l:
                out += struct.pack('>h', p[axis] - last)
                last = p[axis]
    return out + b'\0' * (-len(out) % 4)


def build():
    codes = [0x20] + sorted(GLYPHS)
    missing = [way(plate(200, 0, 800, 760, 20), False), way(plate(260, 60, 740, 700, 10), True)]
    shapes = [missing, []] + [GLYPHS[c] for c in codes[1:]]
    data = [glyph(s) for s in shapes]
    loca, at = [], 0
    for d in data:
        loca.append(at)
        at += len(d)
    loca.append(at)
    n = len(data)
    widths = [1000, 400] + [1000] * (n - 2)
    bearing = [min([p[0] for l in s for p in l], default=0) for s in shapes]
    boxes = [(min(p[0] for l in s for p in l), min(p[1] for l in s for p in l), max(p[0] for l in s for p in l), max(p[1] for l in s for p in l)) for s in shapes if s]
    x0, y0, x1, y1 = min(b[0] for b in boxes), min(b[1] for b in boxes), max(b[2] for b in boxes), max(b[3] for b in boxes)
    points, lines = max(sum(len(l) for l in s) for s in shapes), max(len(s) for s in shapes)
    runs = []
    for k, c in enumerate(codes):
        if runs and runs[-1][1] + 1 == c and runs[-1][2] + c - runs[-1][0] == k + 1:
            runs[-1][1] = c
        else:
            runs.append([c, c, k + 1])
    segs = runs + [[0xFFFF, 0xFFFF, 0]]
    s2 = len(segs)
    p = 1
    while p * 2 <= s2:
        p *= 2
    sub = struct.pack('>HHHHHHH', 4, 16 + 8 * s2, 0, s2 * 2, p * 2, p.bit_length() - 1, s2 * 2 - p * 2)
    sub += b''.join(struct.pack('>H', s[1]) for s in segs) + b'\0\0' + b''.join(struct.pack('>H', s[0]) for s in segs)
    sub += b''.join(struct.pack('>H', (s[2] - s[0]) & 0xFFFF if s[0] != 0xFFFF else 1) for s in segs) + b'\0\0' * s2
    family = 'nx2 buttons'
    names = [(1, family), (2, 'Regular'), (3, family + ' 1'), (4, family), (5, 'Version 1.0'), (6, 'nx2buttons')]
    records, strings = [], b''
    for platform, enc, lang, coding in ((1, 0, 0, 'latin1'), (3, 1, 0x409, 'utf-16-be')):
        for k, v in names:
            b = v.encode(coding)
            records.append(struct.pack('>HHHHHH', platform, enc, lang, k, len(b), len(strings)))
            strings += b
    tables = {
        b'OS/2': struct.pack('>HhHHHhhhhhhhhhhh', 4, 990, 400, 5, 0, 500, 500, 0, 100, 500, 500, 0, 480, 60, 300, 0) + bytes(10) + struct.pack('>IIII', 0, 0x10000000, 0, 0) + b'nx2 ' +
        struct.pack('>HHHhhhHHIIhhHHH', 0x40, codes[0], codes[-1], ASC, DESC, 0, 1000, 200, 1, 0, 500, 700, 0, 0x20, 1),
        b'cmap': struct.pack('>HHHHIHHI', 0, 2, 0, 3, 20, 3, 1, 20) + sub,
        b'glyf': b''.join(data),
        b'head': struct.pack('>IIIIHHQQhhhhHHhhh', 0x10000, 0x10000, 0, 0x5F0F3CF5, 3, EM, 0, 0, x0, y0, x1, y1, 0, 8, 2, 1, 0),
        b'hhea': struct.pack('>IhhhHhhhhhhhhhhhH', 0x10000, ASC, DESC, 0, 1000, min(bearing), 0, x1, 1, 0, 0, 0, 0, 0, 0, 0, n),
        b'hmtx': b''.join(struct.pack('>Hh', w, b) for w, b in zip(widths, bearing)),
        b'loca': b''.join(struct.pack('>I', v) for v in loca),
        b'maxp': struct.pack('>IHHHHHHHHHHHHHH', 0x10000, n, points, lines, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0),
        b'name': struct.pack('>HHH', 0, len(records), 6 + 12 * len(records)) + b''.join(records) + strings,
        b'post': struct.pack('>IIhhIIIII', 0x30000, 0, -100, 50, 0, 0, 0, 0, 0),
    }

    def total(b):
        b += b'\0' * (-len(b) % 4)
        return sum(struct.unpack('>%dI' % (len(b) // 4), b)) & 0xFFFFFFFF

    count = len(tables)
    p = 1
    while p * 2 <= count:
        p *= 2
    head = struct.pack('>IHHHH', 0x10000, count, p * 16, p.bit_length() - 1, count * 16 - p * 16)
    body, at, listing, places = b'', 12 + 16 * count, b'', {}
    for tag in sorted(tables):
        t = tables[tag]
        places[tag] = at + len(body)
        listing += struct.pack('>4sIII', tag, total(t), at + len(body), len(t))
        body += t + b'\0' * (-len(t) % 4)
    whole = head + listing + body
    k = places[b'head'] + 8
    return whole[:k] + struct.pack('>I', (0xB1B0AFBA - total(whole)) & 0xFFFFFFFF) + whole[k + 4:]


if __name__ == '__main__':
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'runtime', 'extfont.ttf')
    d = build()
    open(out, 'wb').write(d)
    print(out, len(d), 'bytes,', len(GLYPHS), 'buttons')
