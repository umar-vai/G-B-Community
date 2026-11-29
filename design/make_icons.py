"""Draws GB's "GnB Uplink" line icons as tdesktop icon masks.

  python make_icons.py <Telegram/Resources/icons/gb>

Every icon is the prototype's own SVG (design/gnb-uplink.html): the same
`d` paths, circles and stroke width on the 24-unit grid. Paths are parsed
here (M L H V C S Q A Z, absolute and relative) and flattened to line
segments, then stroked with 4x4 supersampling.

tdesktop icons are masks taken from the *brightness* of an RGB PNG, so the
output is white strokes on black. A white glyph on a transparent PNG would
make the whole square take the icon color.

Each icon group has its own cell size at 1x (rail 36 px with the 24-unit
glyph scaled to 24 px, header/buttons 18-24 px) and is written as .png,
@2x and @3x.
"""
import math
import os
import re
import struct
import sys
import zlib

# ---------------------------------------------------------------- SVG paths

TOKEN = re.compile(r'[MmLlHhVvCcSsQqTtAaZz]|-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?')


def flatten_path(d):
    """Returns a list of polylines (lists of (x, y)) for an SVG path."""
    tokens = TOKEN.findall(d)
    i = 0
    polys = []
    cur = []
    x = y = sx = sy = 0.0
    last_ctrl = None
    cmd = None

    def num():
        nonlocal i
        v = float(tokens[i])
        i += 1
        return v

    def flag():
        # Arc flags may be glued: "0 0 1" or "011".
        nonlocal i
        t = tokens[i]
        if len(t) > 1 and t[0] in '01' and not t.startswith('0.'):
            tokens[i] = t[1:]
            return int(t[0])
        i += 1
        return int(float(t))

    def is_num(k):
        return k < len(tokens) and not tokens[k].isalpha()

    while i < len(tokens):
        if tokens[i].isalpha():
            cmd = tokens[i]
            i += 1
        rel = cmd.islower()
        c = cmd.upper()
        if c == 'Z':
            if cur:
                cur.append((sx, sy))
                polys.append(cur)
            cur = [(sx, sy)]
            x, y = sx, sy
            last_ctrl = None
            continue
        if c == 'M':
            nx, ny = num(), num()
            if rel:
                nx += x
                ny += y
            if len(cur) > 1:
                polys.append(cur)
            cur = [(nx, ny)]
            x, y = sx, sy = nx, ny
            cmd = 'l' if rel else 'L'
            last_ctrl = None
        elif c == 'L':
            nx, ny = num(), num()
            if rel:
                nx += x
                ny += y
            cur.append((nx, ny))
            x, y = nx, ny
            last_ctrl = None
        elif c == 'H':
            nx = num() + (x if rel else 0)
            cur.append((nx, y))
            x = nx
            last_ctrl = None
        elif c == 'V':
            ny = num() + (y if rel else 0)
            cur.append((x, ny))
            y = ny
            last_ctrl = None
        elif c in 'CS':
            if c == 'C':
                x1, y1 = num(), num()
                if rel:
                    x1 += x
                    y1 += y
            else:
                x1, y1 = (2 * x - last_ctrl[0], 2 * y - last_ctrl[1]) if last_ctrl else (x, y)
            x2, y2, nx, ny = num(), num(), num(), num()
            if rel:
                x2 += x
                y2 += y
                nx += x
                ny += y
            for k in range(1, 25):
                t = k / 24
                mt = 1 - t
                cur.append((
                    mt ** 3 * x + 3 * mt * mt * t * x1 + 3 * mt * t * t * x2 + t ** 3 * nx,
                    mt ** 3 * y + 3 * mt * mt * t * y1 + 3 * mt * t * t * y2 + t ** 3 * ny))
            last_ctrl = (x2, y2)
            x, y = nx, ny
        elif c in 'QT':
            if c == 'Q':
                x1, y1 = num(), num()
                if rel:
                    x1 += x
                    y1 += y
            else:
                x1, y1 = (2 * x - last_ctrl[0], 2 * y - last_ctrl[1]) if last_ctrl else (x, y)
            nx, ny = num(), num()
            if rel:
                nx += x
                ny += y
            for k in range(1, 25):
                t = k / 24
                mt = 1 - t
                cur.append((mt * mt * x + 2 * mt * t * x1 + t * t * nx,
                            mt * mt * y + 2 * mt * t * y1 + t * t * ny))
            last_ctrl = (x1, y1)
            x, y = nx, ny
        elif c == 'A':
            rx, ry, rot = num(), num(), num()
            large, sweep = flag(), flag()
            nx, ny = num(), num()
            if rel:
                nx += x
                ny += y
            cur.extend(arc_points(x, y, rx, ry, rot, large, sweep, nx, ny))
            x, y = nx, ny
            last_ctrl = None
        else:
            raise ValueError('unsupported path command ' + cmd)
        # implicit repeat of the same command
        if not is_num(i):
            continue
    if len(cur) > 1:
        polys.append(cur)
    return polys


def arc_points(x1, y1, rx, ry, phi, fa, fs, x2, y2):
    """SVG endpoint arc -> points (F.6.5 of the SVG spec)."""
    if rx == 0 or ry == 0:
        return [(x2, y2)]
    rx, ry = abs(rx), abs(ry)
    p = math.radians(phi)
    cp, sp = math.cos(p), math.sin(p)
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    x1p = cp * dx + sp * dy
    y1p = -sp * dx + cp * dy
    lam = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry)
    if lam > 1:
        s = math.sqrt(lam)
        rx *= s
        ry *= s
    num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p
    den = rx * rx * y1p * y1p + ry * ry * x1p * x1p
    co = math.sqrt(max(0.0, num / den)) if den else 0.0
    if fa == fs:
        co = -co
    cxp = co * rx * y1p / ry
    cyp = -co * ry * x1p / rx
    cx = cp * cxp - sp * cyp + (x1 + x2) / 2
    cy = sp * cxp + cp * cyp + (y1 + y2) / 2

    def ang(ux, uy, vx, vy):
        a = math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
        return a
    t1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dt = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if not fs and dt > 0:
        dt -= 2 * math.pi
    elif fs and dt < 0:
        dt += 2 * math.pi
    steps = max(8, int(abs(dt) / (math.pi / 24)))
    out = []
    for k in range(1, steps + 1):
        t = t1 + dt * k / steps
        out.append((cx + rx * math.cos(t) * cp - ry * math.sin(t) * sp,
                    cy + rx * math.cos(t) * sp + ry * math.sin(t) * cp))
    return out


def circle(cx, cy, r):
    pts = [(cx + r * math.cos(2 * math.pi * k / 64), cy + r * math.sin(2 * math.pi * k / 64))
           for k in range(65)]
    return [pts]


# ----------------------------------------------------------- the icon set
# (path d strings and circles exactly as in design/gnb-uplink.html)

P = flatten_path
ICONS = {
    # left rail
    'gb_home': P('M12 3v12m0 0-5-5m5 5 5-5M4 17v3h16v-3'),
    'gb_feed': circle(12, 12, 2.2) + P(
        'M7.8 16.2a6 6 0 0 1 0-8.4m8.4 0a6 6 0 0 1 0 8.4'
        'M4.9 19.1a10 10 0 0 1 0-14.2m14.2 0a10 10 0 0 1 0 14.2'),
    'gb_chats': P('M4 5h16v11H9l-5 4z') + P('M8 9.5h8M8 12.5h5'),
    'gb_xfer': P('M4 8h13l-3-3M20 16H7l3 3'),
    'gb_sys': circle(12, 12, 3) + P(
        'M12 2v3m0 14v3M2 12h3m14 0h3M4.9 4.9 7 7m10 10 2.1 2.1M4.9 19.1 7 17M17 7l2.1-2.1'),
    # header tabs
    'gb_tab_feed': P('M4 11 12 4l8 7v9h-5v-6H9v6H4z'),
    'gb_tab_need': circle(11, 11, 6) + P('m20 20-4.5-4.5'),
    'gb_tab_have': P('M6 3h8l4 4v14H6z') + P('M14 3v4h4'),
    'gb_tab_groups': circle(9, 9, 3) + circle(17, 10, 2.4) + P(
        'M3 19c.8-3.2 3.2-5 6-5s5.2 1.8 6 5m1-4.6c2.2.2 3.8 1.7 4.4 4.6'),
    'gb_tab_trending': P('m3 17 6-6 4 4 8-8M15 7h6v6'),
    # header buttons
    'gb_messages': P('M12 3.5c-4.9 0-8.5 3.5-8.5 8 0 2.4 1 4.5 2.7 6V21l3-1.6c.9.3 1.8.4 2.8.4 '
                     '4.9 0 8.5-3.5 8.5-8s-3.6-8.3-8.5-8.3z') + P('m7.5 13.5 3-3 2.3 2 3.7-3'),
    'gb_bell': P('M6 16V11a6 6 0 0 1 12 0v5l2 2H4zM10 21h4'),
    # post actions
    'gb_like': P('M7 10v10H4V10zm0 0 4-7c1.6 0 2.4 1 2 2.6L12.4 9H19a1.8 1.8 0 0 1 1.8 2.1l-1.3 '
                 '7A2.2 2.2 0 0 1 17.3 20H7'),
    'gb_comment': P('M4 5h16v11H9l-5 4z'),
    'gb_share': P('M14 5l7 7-7 7v-4c-5 0-8 1.5-10 5 0-6 3-10 10-11z'),
    'gb_download': P('M12 3v12m0 0-5-5m5 5 5-5M4 17v3h16v-3'),
    # chat window
    'gb_call': P('M5 4h4l2 5-2.5 1.5a11 11 0 0 0 5 5L15 13l5 2v4a2 2 0 0 1-2 2A16 16 0 0 1 3 6a2 2 0 0 1 2-2'),
    'gb_close': P('M6 6l12 12M18 6 6 18'),
}

# name -> (1x size in px, glyph scale: how many px one grid unit is at 1x,
#          offset in grid units, stroke width in grid units)
GROUPS = {
    'rail': (36, 1.0, 6.0, 1.6),
    'tab': (18, 0.75, 0.0, 1.6),
    'btn': (18, 0.75, 0.0, 1.6),
    'act': (18, 0.75, 0.0, 1.6),
    'small': (16, 16 / 24, 0.0, 1.8),
}
GROUP_OF = {
    'gb_home': 'rail', 'gb_feed': 'rail', 'gb_chats': 'rail', 'gb_xfer': 'rail', 'gb_sys': 'rail',
    'gb_tab_feed': 'tab', 'gb_tab_need': 'tab', 'gb_tab_have': 'tab', 'gb_tab_groups': 'tab',
    'gb_tab_trending': 'tab',
    'gb_messages': 'btn', 'gb_bell': 'btn',
    'gb_like': 'act', 'gb_comment': 'act', 'gb_share': 'act', 'gb_download': 'act',
    'gb_call': 'small', 'gb_close': 'small',
}


def seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    ll = dx * dx + dy * dy
    if ll == 0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / ll))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def segments(polys):
    out = []
    for poly in polys:
        for a, b in zip(poly, poly[1:]):
            out.append((a[0], a[1], b[0], b[1]))
    return out


def render(polys, size, unit, offset, stroke):
    segs = segments(polys)
    half = stroke / 2
    rows = []
    for j in range(size):
        row = bytearray(b'\x00')
        for i in range(size):
            hits = 0
            for sj in range(4):
                for si in range(4):
                    x = (i + (si + .5) / 4) / unit - offset
                    y = (j + (sj + .5) / 4) / unit - offset
                    for s in segs:
                        if seg_dist(x, y, *s) <= half:
                            hits += 1
                            break
            v = round(hits * 255 / 16)
            row += bytes((v, v, v))
        rows.append(bytes(row))

    def chunk(tag, data):
        return (struct.pack('>I', len(data)) + tag + data
                + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))
    return (b'\x89PNG\r\n\x1a\n'
            + chunk(b'IHDR', struct.pack('>IIBBBBB', size, size, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(b''.join(rows), 9))
            + chunk(b'IEND', b''))


def main(out, only=None):
    os.makedirs(out, exist_ok=True)
    count = 0
    for name, polys in ICONS.items():
        if only and name not in only:
            continue
        size, unit, offset, stroke = GROUPS[GROUP_OF[name]]
        for suffix, k in (('', 1), ('@2x', 2), ('@3x', 3)):
            with open(os.path.join(out, f'{name}{suffix}.png'), 'wb') as f:
                f.write(render(polys, size * k, unit * k, offset, stroke))
            count += 1
    print('wrote', count, 'icons to', out)


if __name__ == '__main__':
    main(sys.argv[1], set(sys.argv[2:]) or None)
