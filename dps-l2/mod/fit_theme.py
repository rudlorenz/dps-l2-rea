#!/usr/bin/env python3
"""
Fit a litegui theme to the stock canvas sizes.

hiby_player draws every icon at hard-coded coordinates that assume the stock
image size (e.g. top bar: 19 px tall canvases, battery fill 21x19 drawn over the
25x19 frame).  The custom theme crops its icons to the visible pixels, so they
land shifted (battery fill outside the frame, "BAL" touching the headphone icon).

For every PNG whose size differs from the stock one, the theme image is placed on
a transparent canvas of the stock size so that its visible content sits where the
stock content sits:
  vertical  : centred on the stock content box (same height -> exact match)
  horizontal: topbar/* left-aligned to the stock content box (status text stays
              next to the previous icon), everything else centred on it
Images with the stock size are copied unchanged.

usage: fit_theme.py <stock litegui dir> <theme dir> <out dir>
"""
import os, shutil, sys
from PIL import Image

def content_box(im):
    return im.getchannel('A').point(lambda a: 255 if a > 16 else 0).getbbox() or (0, 0) + im.size

def fit(stock_path, theme_path, rel):
    st = Image.open(stock_path).convert('RGBA')
    th = Image.open(theme_path).convert('RGBA')
    sx0, sy0, sx1, sy1 = content_box(st)
    tx0, ty0, tx1, ty1 = content_box(th)
    content = th.crop((tx0, ty0, tx1, ty1))
    cw, ch = content.size
    W, H = st.size
    if cw > W or ch > H:                      # bigger than the stock canvas: keep as is
        return None
    if rel.startswith('theme1/topbar/'):
        x = sx0
    else:
        x = (sx0 + sx1 - cw) // 2
    y = (sy0 + sy1 - ch) // 2
    x = max(0, min(x, W - cw)); y = max(0, min(y, H - ch))
    out = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    out.paste(content, (x, y))
    return out, (x, y)

def main(stock, theme, dst):
    if os.path.exists(dst): shutil.rmtree(dst)
    nfit = 0
    for root, dirs, files in os.walk(theme):
        dirs[:] = [d for d in dirs if d != 'fail']
        for f in files:
            if f == '.DS_Store' or f.endswith('.bat'): continue
            src = os.path.join(root, f)
            rel = os.path.relpath(src, theme).replace(os.sep, '/')
            out = os.path.join(dst, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            sp = os.path.join(stock, rel)
            if f.endswith('.png') and os.path.exists(sp) and Image.open(sp).size != Image.open(src).size:
                r = fit(sp, src, rel)
                if r:
                    r[0].save(out, optimize=True)
                    nfit += 1
                    print(f'fit {rel}: {Image.open(src).size} -> {r[0].size} at {r[1]}')
                    continue
                print(f'keep {rel}: larger than stock canvas')
            shutil.copyfile(src, out)
    print(f'{nfit} images fitted to stock canvas')

if __name__ == '__main__':
    main(*sys.argv[1:4])
