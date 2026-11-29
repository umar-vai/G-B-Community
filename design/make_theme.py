"""Builds GB's "Uplink" palette from Telegram's Night theme.

  python make_theme.py <night.tdesktop-theme> <out.tdesktop-theme>

Night's blue-tinted neutrals become near-black slate, its blue accents
become signal red (filled controls) or pale phosphor ink (text-like
accents), and every other hue (peer colors, file colors, errors, call
buttons) stays as it is. A few keys are set by hand (OVERRIDES).
The archive gets a tiled scanline background (tiled.png).
"""
import colorsys
import re
import struct
import sys
import zipfile
import zlib

INK = (0xE4, 0xEC, 0xF1)
SIGNAL = (0xE5, 0x31, 0x3F)

OVERRIDES = {
    # base surfaces (prototype tokens: void / panel / panel-2)
    'windowBg': '#0a0d0f',
    'windowBgOver': '#12181c',
    'windowBgRipple': '#1a2227',
    'windowFg': '#e4ecf1',
    'windowSubTextFg': '#8e9ba3',
    'windowSubTextFgOver': '#9aa7af',
    'windowBoldFg': '#eef3f6',
    'windowActiveTextFg': '#c9dce6',
    'sideBarBg': '#040506',
    'sideBarBgActive': '#10161a',
    'sideBarBgRipple': '#151c21',
    'sideBarTextFg': '#56646c',
    'sideBarIconFg': '#56646c',
    'sideBarTextFgActive': '#e4ecf1',
    'sideBarIconFgActive': '#e4ecf1',
    'sideBarBadgeBg': '#ff3344',
    'sideBarBadgeFg': '#ffffff',
    'titleBg': '#040506',
    'titleBgActive': '#040506',
    'titleButtonBgActive': '#040506',
    'titleButtonCloseBgActive': '#040506',
    'titleFgActive': '#8e9ba3',
    'dialogsBg': '#070a0c',
    'dialogsBgOver': '#10161a',
    'dialogsBgActive': '#1b252b',
    'dialogsRippleBgActive': '#24313a',
    'dialogsUnreadBg': '#ff3344',
    'dialogsUnreadBgOver': '#ff3344',
    'dialogsUnreadBgActive': '#ff3344',
    'dialogsUnreadFgActive': '#ffffff',
    'dialogsOnlineBadgeFg': '#8ff0bf',
    'contactsStatusFgOnline': '#8ff0bf',
    'historyComposeAreaBg': '#0a0d0f',
    'msgInBg': '#10161a',
    'msgInBgSelected': '#1d2a31',
    'msgOutBg': '#172027',
    'msgOutBgSelected': '#22313b',
    'msgServiceBg': '#0a0d0fcc',
    'menuBg': '#0d1114',
    'boxBg': '#0d1114',
    'boxSearchBg': '#0d1114',
    'contactsBg': '#0d1114',
    'tooltipBg': '#10161a',
    'tooltipBorderFg': '#2a353c',
    'inputBorderFg': '#2a353c',
    'activeLineFg': '#e4ecf1',
    'checkboxFg': '#56646c',
    'toastBg': '#0d1114eb',
    'mainMenuBg': '#0a0d0f',
    'mainMenuCoverBg': '#10161a',
    'introCoverTopBg': '#0a0d0f',
    'introCoverBottomBg': '#10161a',
    'scrollBarBg': '#ffffff3a',
    'scrollBg': '#ffffff10',
}


def hex_to_rgba(v):
    v = v.lstrip('#')
    r, g, b = (int(v[i:i + 2], 16) for i in (0, 2, 4))
    a = v[6:8] if len(v) == 8 else ''
    return r, g, b, a


def rgba_to_hex(r, g, b, a=''):
    c = lambda x: max(0, min(255, round(x)))
    return '#%02x%02x%02x%s' % (c(r), c(g), c(b), a)


def from_hls(h, l, s):
    r, g, b = colorsys.hls_to_rgb(h, l, s)
    return r * 255, g * 255, b * 255


def transform(value):
    r, g, b, a = hex_to_rgba(value)
    h, l, s = colorsys.rgb_to_hls(r / 255, g / 255, b / 255)
    deg = h * 360
    blue = 185 <= deg <= 240
    if blue and s > 0.35 and 0.22 < l < 0.88:
        if l >= 0.6:   # links, online text, icons: pale ink
            return rgba_to_hex(*from_hls(200 / 360, 0.85, 0.28), a)
        if l >= 0.4:   # filled controls: signal red
            return rgba_to_hex(*from_hls(355 / 360, 0.52 + (l - 0.5) * 0.5, 0.78), a)
        # dark selections / outgoing: slate
        return rgba_to_hex(*from_hls(200 / 360, l * 0.55, 0.14), a)
    if blue or s < 0.12:  # neutrals: darken backgrounds, keep text
        nl = l * 0.45 if l < 0.35 else l
        return rgba_to_hex(*from_hls(200 / 360, nl, min(s, 0.1)), a)
    return value


def png(width, height, pixel):
    raw = b''.join(
        b'\x00' + b''.join(bytes(pixel(x, y)) for x in range(width))
        for y in range(height))
    def chunk(tag, data):
        return (struct.pack('>I', len(data)) + tag + data
                + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff))
    return (b'\x89PNG\r\n\x1a\n'
            + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(raw, 9))
            + chunk(b'IEND', b''))


def background(x, y):
    base = (5, 7, 8)
    if x % 48 == 0 and y % 48 == 0:
        return (60, 70, 76)          # grid dot
    if y % 3 == 0:
        return (8, 10, 12)           # scanline
    return base


def main(src, dst):
    text = zipfile.ZipFile(src).read('colors.tdesktop-theme').decode('utf-8')
    out, seen = [], set()
    for line in text.splitlines():
        m = re.match(r'(\s*)(\w+)(\s*:\s*)([^;]+);(.*)', line)
        if not m:
            out.append(line)
            continue
        indent, key, sep, value, rest = m.groups()
        seen.add(key)
        if key in OVERRIDES:
            value = OVERRIDES[key]
        elif value.startswith('#'):
            value = transform(value)
        out.append(f'{indent}{key}{sep}{value};{rest}')
    for key, value in OVERRIDES.items():
        if key not in seen:
            out.append(f'{key}: {value};')
    with zipfile.ZipFile(dst, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('colors.tdesktop-theme', '\n'.join(out) + '\n')
        z.writestr('tiled.png', png(48, 48, background))
    print('wrote', dst)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
