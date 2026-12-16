#!/usr/bin/env python3
"""
Small fixes applied to the installed theme (after fit_theme.py), in place.

1. Now Playing: one solid background colour = the top bar colour.
   playing/buttom_bg.png (cassette panel, 280x160, flat grey 45) is narrower than
   the 320 px screen, so 20 px strips at both sides and the area under it show
   playing/bg.png (flat grey 22).  Both are set to the top bar grey
   (topbar/topbar_bg.png, 25), so the whole screen is as dark as the status bar:
     - buttom_bg.png: only its flat grey (opaque 44..46 grey) pixels are
       replaced; the brown bars, their dark inner frame lines, the tape window
       and the semi-transparent glare are left alone (the grey has no
       anti-aliased edges against them - the borders are solid lines)
     - bg.png: shifted by the difference (22 -> 25); the 2 px separator under the
       top bar (11) stays proportionally darker (14).  bg.png has no
       anti-aliasing, so a uniform shift is exact.

usage: theme_tweaks.py <installed litegui dir>
"""
import os, sys
from PIL import Image

def is_grey(c):
    return c[0] == c[1] == c[2]

def solid_playing_bg(lg):
    t1 = os.path.join(lg, 'theme1')
    target = Image.open(os.path.join(t1, 'topbar/topbar_bg.png')).convert('RGBA').getpixel((160, 15))[:3]
    pp = os.path.join(t1, 'playing/buttom_bg.png')
    bgp = os.path.join(t1, 'playing/bg.png')
    panel = Image.open(pp).convert('RGBA')
    bg = Image.open(bgp).convert('RGBA')
    pcol = panel.getpixel((0, panel.height // 2))[:3]          # panel edge colour
    body = bg.getpixel((bg.width // 2, bg.height // 2))[:3]
    if not (is_grey(target) and is_grey(pcol) and is_grey(body)):
        print(f'theme_tweaks: non-grey colours (topbar {target}, panel {pcol}, bg {body}) - skipped')
        return
    T = target[0]

    # panel: flat grey -> T
    P = pcol[0]
    src = panel.copy().load()
    px = panel.load(); W, H = panel.size; n = ne = 0
    flat = lambda c: c[3] >= 250 and c[0] == c[1] == c[2] and abs(c[0] - P) <= 1
    for y in range(H):
        for x in range(W):
            if flat(src[x, y]):
                px[x, y] = (T, T, T, src[x, y][3]); n += 1
    # 1 px anti-aliased edges against the grey (e.g. tape window, frame lines):
    # p = q*(1-t) + P*t with q = the colour on the other side -> q*(1-t) + T*t
    for y in range(1, H - 1):
        for x in range(1, W - 1):
            p = src[x, y]
            if p[3] < 250 or flat(p):
                continue
            for dx, dy in ((1, 0), (0, 1)):
                a, b = src[x - dx, y - dy], src[x + dx, y + dy]
                q = b if flat(a) else a if flat(b) else None
                if q is None or q[3] < 250 or flat(q):
                    continue
                c = max(range(3), key=lambda i: abs(P - q[i]))
                if abs(P - q[c]) < 8:
                    continue
                t = (p[c] - q[c]) / (P - q[c])
                if not 0 < t < 1 or max(abs(q[i] * (1 - t) + P * t - p[i]) for i in range(3)) > 3:
                    continue
                px[x, y] = tuple(round(q[i] * (1 - t) + T * t) for i in range(3)) + (p[3],); ne += 1
                break
    panel.save(pp, optimize=True)
    n = f'{n} + {ne} edge'

    # bg: uniform shift
    d = T - body[0]
    lut = [max(0, min(255, v + d)) for v in range(256)]
    r, g, b, a = bg.split()
    Image.merge('RGBA', (r.point(lut), g.point(lut), b.point(lut), a)).save(bgp, optimize=True)
    print(f'theme_tweaks: Now Playing background -> top bar grey {T}'
          f' (panel {pcol[0]} -> {T}, {n} px; bg.png {body[0]} -> {T})')

if __name__ == '__main__':
    solid_playing_bg(sys.argv[1])
