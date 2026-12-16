#!/usr/bin/env python3
"""
Put a Latin/Cyrillic/Greek UI font (Sony SST, mod/fonts/SSTRg.TTF) into the
player's main font without losing CJK.

hiby_player loads its fonts by fixed paths (z:\\fonts\\msyh.ttf, Korean.ttf,
Thai.ttf).  msyh.ttf (Microsoft YaHei) draws all Latin/Cyrillic UI text and the
CJK in track tags.  SST has no CJK, so replacing the file outright would show
boxes for Chinese/Japanese titles.  So the SST outlines are copied into msyh,
replacing YaHei's outline for every code point both fonts map.  Everything else
(CJK, kana, symbols, the font's vertical metrics) stays YaHei.

  - scale: SST cap height -> YaHei cap height (717/1000 em -> 1549/2048 em), so
    text keeps the same visual size and fits the boxes laid out for YaHei
  - composites are decomposed; TrueType instructions are dropped from the copied
    glyphs (they call SST's fpgm/cvt, which are not in this font), so these
    glyphs render unhinted (grey-scale anti-aliased, same as the stock rendering)
  - kerning: YaHei pairs that touch a replaced glyph are removed from 'kern',
    SST's own 'kern' pairs are added (scaled).  GPOS/GSUB are only used by
    shaping engines, which the player has not; YaHei's Latin GPOS kerning is
    dropped so it cannot misapply either.

usage: merge_font.py <msyh.ttf> <SSTRg.TTF> <out.ttf>      (needs fontTools)
"""
import sys
from fontTools.ttLib import TTFont
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.recordingPen import DecomposingRecordingPen


def main(base_path, add_path, out_path):
    base = TTFont(base_path)
    add = TTFont(add_path)
    bcmap = base.getBestCmap()
    acmap = add.getBestCmap()
    bglyf, bhmtx = base['glyf'], base['hmtx']
    ags = add.getGlyphSet()
    ahmtx = add['hmtx']

    s = base['OS/2'].sCapHeight / add['OS/2'].sCapHeight
    print(f'merge_font: scale {s:.4f} (cap {add["OS/2"].sCapHeight}/{add["head"].unitsPerEm}'
          f' -> {base["OS/2"].sCapHeight}/{base["head"].unitsPerEm})')

    # base glyph name -> add glyph name (first code point wins for shared glyphs)
    repl = {}
    for cp, an in sorted(acmap.items()):
        bn = bcmap.get(cp)
        if bn is None or bn in repl or bn == '.notdef':
            continue
        repl[bn] = an
    missing = sorted(cp for cp in acmap if cp not in bcmap)

    for bn, an in repl.items():
        pen = TTGlyphPen(None)
        rec = DecomposingRecordingPen(ags)                    # composites -> plain outlines
        ags[an].draw(rec)
        rec.replay(TransformPen(pen, (s, 0, 0, s, 0, 0)))
        g = pen.glyph()                                       # no instructions
        bglyf[bn] = g
        lsb = 0
        if g.numberOfContours:
            g.recalcBounds(bglyf)
            lsb = g.xMin
        bhmtx[bn] = (round(ahmtx[an][0] * s), lsb)

    # kerning
    nk_drop = nk_add = 0
    if 'kern' in base:
        bk = base['kern'].kernTables[0].kernTable
        for pair in [p for p in bk if p[0] in repl or p[1] in repl]:
            del bk[pair]; nk_drop += 1
        if 'kern' in add:
            back = {}
            for bn, an in repl.items():
                back.setdefault(an, []).append(bn)
            for (l, r), v in add['kern'].kernTables[0].kernTable.items():
                for bl in back.get(l, ()):
                    for br in back.get(r, ()):
                        bk[(bl, br)] = round(v * s); nk_add += 1
    if 'GPOS' in base:
        del base['GPOS']

    base['head'].checkSumAdjustment = 0
    base.save(out_path)
    print(f'merge_font: {len(repl)} glyphs replaced, kern -{nk_drop} +{nk_add},'
          f' {len(missing)} SST code points without a YaHei slot skipped -> {out_path}')


if __name__ == '__main__':
    main(*sys.argv[1:4])
