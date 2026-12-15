#!/usr/bin/env python3
"""Makes a Win32 .res file of 4-bit bitmaps and icons from ce/bitmaps.txt, for
the CE build's linker (CVTRES turns it into an object). The toolchain has no RC.

Usage: ce-res.py ce/bitmaps.txt build/ce/pmail.res
"""
import struct
import sys

# Pixel characters and their colours; '.' is each strip's key colour.
COLOURS = {'#': (0, 0, 0), '+': (128, 128, 128), '-': (192, 192, 192), 'o': (255, 255, 255)}
SIZE = 16


def read(path):
    """[(kind, id, key colour, [rows per image])]; a bitmap's images are 16
    square, an icon's are named for their size."""
    strips, rows, size = [], None, SIZE
    for n, line in enumerate(open(path, encoding='ascii'), 1):
        line = line.rstrip('\n')
        if not line or line.startswith('#') and not set(line) <= set('#+-o.'):
            continue
        if line.startswith('bitmap '):
            _, ident, key = line.split()
            strips.append(('bitmap', int(ident), tuple(int(key[i:i + 2], 16) for i in (0, 2, 4)), []))
        elif line.startswith('icon '):
            strips.append(('icon', int(line.split()[1]), None, []))
        elif line.startswith('image '):
            rows = []
            size = int(line.split()[1]) if strips[-1][0] == 'icon' else SIZE
            strips[-1][3].append(rows)
        else:
            if len(line) != size or rows is None or len(rows) == size:
                sys.exit(f'{path}:{n}: rows are {size} pixels, {size} to an image')
            rows.append(line)
    for kind, ident, _, images in strips:
        for im in images:
            if len(im) != len(im[0]):
                sys.exit(f'{path}: {kind} {ident} has an image short of rows')
    return strips


def dib(key, images):
    """A packed DIB: header, 16-colour palette, rows bottom up."""
    palette = [key] + sorted(set(COLOURS.values()) - {key})
    index = {'.': 0}
    for ch, rgb in COLOURS.items():
        index[ch] = palette.index(rgb)
    palette += [(0, 0, 0)] * (16 - len(palette))
    w = SIZE * len(images)
    stride = (w // 2 + 3) & ~3
    pixels = bytearray()
    for y in reversed(range(SIZE)):
        line = ''.join(im[y] for im in images)
        row = bytearray(stride)
        for x, ch in enumerate(line):
            if ch not in index:
                sys.exit(f'unknown pixel {ch!r}')
            row[x // 2] |= index[ch] << (0 if x & 1 else 4)
        pixels += row
    head = struct.pack('<IiiHHIIiiII', 40, w, SIZE, 1, 4, 0, len(pixels), 0, 0, 16, 16)
    pal = b''.join(struct.pack('<BBBB', b, g, r, 0) for r, g, b in palette)
    return head + pal + bytes(pixels)


def icon(rows):
    """An icon image: header (twice the height), palette, colour rows, then
    the mask, 1 where it's see-through."""
    size = len(rows)
    palette = [(0, 0, 0)] + sorted(set(COLOURS.values()) - {(0, 0, 0)})
    index = {ch: palette.index(rgb) for ch, rgb in COLOURS.items()}
    index['.'] = 0
    palette += [(0, 0, 0)] * (16 - len(palette))
    stride = (size // 2 + 3) & ~3
    mstride = (size + 31) // 32 * 4
    pixels, mask = bytearray(), bytearray()
    for y in reversed(range(size)):
        row, mrow = bytearray(stride), bytearray(mstride)
        for x, ch in enumerate(rows[y]):
            if ch not in index:
                sys.exit(f'unknown pixel {ch!r}')
            row[x // 2] |= index[ch] << (0 if x & 1 else 4)
            if ch == '.':
                mrow[x // 8] |= 0x80 >> (x & 7)
        pixels += row
        mask += mrow
    head = struct.pack('<IiiHHIIiiII', 40, size, 2 * size, 1, 4, 0, len(pixels) + len(mask), 0, 0, 16, 0)
    pal = b''.join(struct.pack('<BBBB', b, g, r, 0) for r, g, b in palette)
    return head + pal + bytes(pixels) + bytes(mask)


def entry(rtype, ident, data):
    head = struct.pack('<II', len(data), 32) + struct.pack('<HHHH', 0xffff, rtype, 0xffff, ident)
    head += struct.pack('<IHHII', 0, 0x1030, 0x0409, 0, 0)
    pad = b'\0' * (-len(data) & 3)
    return head + data + pad


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.strip())
    out = struct.pack('<II', 0, 32) + struct.pack('<HHHH', 0xffff, 0, 0xffff, 0) + bytes(16)
    part = 1
    for kind, ident, key, images in read(sys.argv[1]):
        if kind == 'bitmap':
            out += entry(2, ident, dib(key, images))   # RT_BITMAP
            continue
        group = struct.pack('<HHH', 0, 1, len(images))
        for rows in images:
            data = icon(rows)
            out += entry(3, part, data)                # RT_ICON
            group += struct.pack('<BBBBHHIH', len(rows), len(rows), 16, 0, 1, 4, len(data), part)
            part += 1
        out += entry(14, ident, group)                 # RT_GROUP_ICON
    open(sys.argv[2], 'wb').write(out)


if __name__ == '__main__':
    main()
