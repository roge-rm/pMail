#!/usr/bin/env python3
"""Turn the icon grids in art/*.txt into BMPs for pilrc and a 4x preview.

Grid characters: . white, l light grey, m mid grey, d dark grey, # black.
-1 grids become 1-bit BMPs, -4 grids 4-bit grey BMPs (index 0 white, 15 black, as Palm OS uses).
"""
import pathlib, sys
from PIL import Image

LEVEL = {'.': 0, 'l': 4, 'm': 8, 'd': 11, '#': 15}  # Palm grey index, 0 white to 15 black
ROOT = pathlib.Path(__file__).resolve().parent.parent
ART = ROOT / 'art'
OUT = ROOT / 'build' / 'art'


def load(path):
    rows = [r for r in path.read_text().splitlines() if r]
    if len({len(r) for r in rows}) != 1:
        sys.exit(f'{path.name}: rows differ in length')
    return rows


def grey(index):
    return 255 - index * 17


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    previews = []
    for src in sorted(ART.glob('icon-*.txt')):
        rows = load(src)
        w, h = len(rows[0]), len(rows)
        idx = [[LEVEL[c] for c in r] for r in rows]
        if src.stem.endswith('-1'):
            im = Image.new('1', (w, h), 1)
            for y in range(h):
                for x in range(w):
                    if idx[y][x]:
                        im.putpixel((x, y), 0)
        else:
            im = Image.new('P', (w, h))
            pal = []
            for i in range(16):
                pal += [grey(i)] * 3
            im.putpalette(pal + [0] * (768 - len(pal)))
            for y in range(h):
                for x in range(w):
                    im.putpixel((x, y), idx[y][x])
        im.save(OUT / f'{src.stem}.bmp')
        previews.append(im.convert('L'))
    # one sheet with every icon at 4x
    s = 4
    pw = sum(p.width * s + 8 for p in previews) + 8
    ph = max(p.height for p in previews) * s + 16
    sheet = Image.new('L', (pw, ph), 200)
    x = 8
    for p in previews:
        sheet.paste(p.resize((p.width * s, p.height * s), Image.NEAREST), (x, 8))
        x += p.width * s + 8
    sheet.save(OUT / 'icons-preview.png')
    print(f'wrote {len(previews)} icons and icons-preview.png to {OUT}')


if __name__ == '__main__':
    main()
