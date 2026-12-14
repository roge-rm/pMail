#!/usr/bin/env python3
"""Turns the ARM blob's ELF (linked with arm/blob.ld) into Palm resources
for palm/armlet.c.

Usage: armblob.py blob.elf blob-high.elf OUTDIR
       armblob.py --filler FILE.c

blob.elf is linked from 0 and blob-high.elf the same from 0x10000000.
The words that differ by that much are the absolute addresses that
need the base added; branches and PC-relative words are the same in
both. Any other difference (GOT, PLT) means it wasn't built with -fno-pic.
Two links take the place of ld -q, as ld 2.14 with -q doesn't drop
unused sections with --gc-sections.

Writes OUTDIR/armh0000.bin (the header), armc0001.bin and on (the image
in pieces of at most 60000 bytes) and armr0001.bin and on (the offsets of
the absolute words, big-endian).

Header, big-endian 32-bit words: magic "pmA1", image bytes, bss bytes,
entry offset, image pieces, relocations, relocation pieces.

--filler writes the C file of the over-64 KB test table (arm/pm_arm.h).
"""
import pathlib, struct, sys

PIECE = 60000
SHT_NOBITS = 8
SHF_ALLOC = 2


def filler(path):
    n = 80000
    data = bytes(((i * 7 + (i >> 8)) & 0xff) for i in range(n))
    rows = ',\n'.join(','.join(str(b) for b in data[i:i + 32]) for i in range(0, n, 32))
    pathlib.Path(path).write_text(
        '/* Made by tools/armblob.py --filler: the over-64 KB test table. */\n'
        f'const unsigned char pm_arm_big[{n}] = {{\n{rows}\n}};\n'
        'const unsigned char *const pm_arm_big_at[3] = {\n'
        f'\tpm_arm_big, pm_arm_big + 40000, pm_arm_big + {n - 1}\n}};\n')


HIGH = 0x10000000


def load(path, base):
    """The image (every allocated section with contents at its address
    less base, padded to 4 bytes), the bss bytes after it and the entry."""
    elf = pathlib.Path(path).read_bytes()
    if elf[:4] != b'\x7fELF' or elf[4] != 1 or elf[5] != 1:
        sys.exit(f'armblob: {path} is not a 32-bit little-endian ELF')
    entry, = struct.unpack_from('<I', elf, 24)
    shoff, = struct.unpack_from('<I', elf, 32)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', elf, 46)
    secs = [struct.unpack_from('<IIIIIIIIII', elf, shoff + i * shentsize) for i in range(shnum)]
    strtab = secs[shstrndx]
    name = lambda s: elf[strtab[4] + s[0]:elf.index(b'\0', strtab[4] + s[0])].decode()
    image = bytearray()
    bss_end = 0
    for s in secs:
        _, typ, flags, addr, off, size = s[:6]
        if not flags & SHF_ALLOC or size == 0:
            continue
        if addr < base:
            sys.exit(f'armblob: {name(s)} is below {base:#x}')
        addr -= base
        if typ == SHT_NOBITS:
            bss_end = max(bss_end, addr + size)
            continue
        if addr < len(image):
            sys.exit(f'armblob: {name(s)} overlaps')
        image += bytes(addr - len(image)) + elf[off:off + size]
    while len(image) % 4:
        image.append(0)
    return image, max(0, bss_end - len(image)), entry - base


def main():
    if sys.argv[1] == '--filler':
        filler(sys.argv[2])
        return
    image, bss, entry = load(sys.argv[1], 0)
    high, hbss, hentry = load(sys.argv[2], HIGH)
    out = pathlib.Path(sys.argv[3])
    if len(high) != len(image) or hbss != bss or hentry != entry:
        sys.exit('armblob: the two links differ in layout')

    # A word that is HIGH more in the second link is an address in the image.
    relocs = []
    for off in range(0, len(image), 4):
        a, = struct.unpack_from('<I', image, off)
        b, = struct.unpack_from('<I', high, off)
        if a == b:
            continue
        if (b - a) & 0xffffffff != HIGH:
            sys.exit(f'armblob: word at {off:#x} differs by {(b - a) & 0xffffffff:#x}; '
                     'an address that is not a whole aligned word, or PIC code')
        if a > len(image) + bss:
            sys.exit(f'armblob: word {a:#x} at {off:#x} points outside the image')
        relocs.append(off)

    for old in list(out.glob('armh*.bin')) + list(out.glob('armc*.bin')) + list(out.glob('armr*.bin')):
        old.unlink()
    pieces = [image[i:i + PIECE] for i in range(0, len(image), PIECE)]
    rel = b''.join(struct.pack('>I', r) for r in relocs)
    rpieces = [rel[i:i + PIECE] for i in range(0, len(rel), PIECE)]
    (out / 'armh0000.bin').write_bytes(struct.pack('>IIIIIII', 0x706d4131, len(image), bss, entry,
                                                    len(pieces), len(relocs), len(rpieces)))
    for i, p in enumerate(pieces):
        (out / f'armc{i + 1:04x}.bin').write_bytes(p)
    for i, p in enumerate(rpieces):
        (out / f'armr{i + 1:04x}.bin').write_bytes(p)
    print(f'ARM blob: image {len(image)} bytes in {len(pieces)} pieces, bss {bss}, '
          f'{len(relocs)} relocations, entry {entry:#x}')


if __name__ == '__main__':
    main()
