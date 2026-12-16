#!/usr/bin/env python3
"""
Generate the 60-frame "HD" turntable (cassette reel) animation for libdpsmod.

The stock/theme animation is 16 frames, frame k = frame 1 rotated 22.5*k deg
clockwise (verified: rotating 1.png by -90 deg reproduces 5.png to resampling
noise).  60 frames = 6 deg steps.  Frame f is made from the NEAREST original
frame rotated by the small remainder (<= 11.25 deg), so the 4 frames at 0/90/
180/270 deg are the untouched originals and every other one is only one small
resample away from an original.  Rotation is done at 4x supersampling (on
premultiplied alpha, so transparent edge pixels don't bleed dark fringes).

Size: SYSTEM.UBI has a fixed slot in update.upt and PNG barely compresses under
UBIFS lzo, so the frames are trimmed to RGB565-like precision (R/B 5 bits, G and
alpha 6 bits, max error 1/64 per channel; still 8-bit RGBA PNG like every stock
resource): 60 frames ~400 KB instead of ~620 KB.

usage: gen_turntable_hd.py <turntable dir containing 1.png..16.png> [N=60]
writes <dir>/hd/00.png .. <dir>/hd/NN.png
"""
import os, sys
from PIL import Image

SS = 4

def rotate(im, ang):
    if ang == 0:
        return im.copy()
    w, h = im.size
    # premultiply -> rotate -> unpremultiply
    big = im.resize((w * SS, h * SS), Image.LANCZOS)
    r, g, b, a = big.split()
    pm = Image.merge('RGBA', (Image.composite(r, Image.new('L', big.size, 0), a),
                              Image.composite(g, Image.new('L', big.size, 0), a),
                              Image.composite(b, Image.new('L', big.size, 0), a), a))
    rot = pm.rotate(ang, resample=Image.BICUBIC, center=(w * SS / 2, h * SS / 2))
    small = rot.resize((w, h), Image.LANCZOS)
    out = []
    r, g, b, a = small.split()
    ad = a.tobytes()
    chans = []
    for c in (r, g, b):
        cd = c.tobytes()
        chans.append(Image.frombytes('L', small.size,
                     bytes(min(255, (v * 255 + al // 2) // al) if al else 0 for v, al in zip(cd, ad))))
    return Image.merge('RGBA', chans + [a])

BITS = (5, 6, 5, 6)          # R G B A

def trim(im):
    def q(n):
        m = (1 << n) - 1
        return [min(255, ((v >> (8 - n)) * 255 + m // 2) // m) for v in range(256)]
    r, g, b, a = im.split()
    a = a.point(q(BITS[3]))
    z = Image.new('L', im.size, 0)
    vis = a.point(lambda v: 255 if v else 0)       # fully transparent -> RGB 0 (compresses)
    r, g, b = (Image.composite(c.point(q(n)), z, vis) for c, n in zip((r, g, b), BITS))
    return Image.merge('RGBA', (r, g, b, a))

def main(src, n=60):
    fr = [Image.open(os.path.join(src, f'{k}.png')).convert('RGBA') for k in range(1, 17)]
    dst = os.path.join(src, 'hd')
    os.makedirs(dst, exist_ok=True)
    for f in range(n):
        ang = 360.0 * f / n                  # clockwise angle of frame f
        k = round(ang / 22.5) % 16           # nearest original
        rem = ang - 22.5 * round(ang / 22.5)
        trim(rotate(fr[k], -rem)).save(os.path.join(dst, f'{f:02d}.png'), optimize=True)
    print(f'turntable: {n} HD frames -> {dst}')

if __name__ == '__main__':
    main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 60)
