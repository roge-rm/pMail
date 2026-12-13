#!/usr/bin/env python3
"""Turns the ARM blob's ELF (linked from 0 with arm/blob.ld and ld -q) into
Palm resources for palm/armlet.c.

Usage: armblob.py blob.elf OUTDIR
       armblob.py --filler FILE.c

Writes OUTDIR/armh0000.bin (the header), armc0001.bin and on (the image
in pieces of at most 60000 bytes) and armr0001.bin and on (the offsets of
the absolute words, big-endian). Only R_ARM_ABS32 needs the base added;
branches and PC-relative words are already right wherever the image
goes, and anything else (GOT, PLT) means it wasn't built with -fno-pic.

Header, big-endian 32-bit words: magic "pmA1", image bytes, bss bytes,
entry offset, image pieces, relocations, relocation pieces.

--filler writes the C file of the over-64 KB test table (arm/pm_arm.h).
"""
import pathlib, struct, sys

PIECE = 60000
R_ARM_NONE, R_ARM_PC24, R_ARM_ABS32, R_ARM_REL32 = 0, 1, 2, 3
R_ARM_PLT32, R_ARM_CALL, R_ARM_JUMP24, R_ARM_V4BX = 27, 28, 29, 40
PC_RELATIVE = {R_ARM_NONE, R_ARM_PC24, R_ARM_REL32, R_ARM_PLT32, R_ARM_CALL, R_ARM_JUMP24, R_ARM_V4BX}
SHT_PROGBITS, SHT_SYMTAB, SHT_NOBITS, SHT_REL = 1, 2, 8, 9
SHF_ALLOC = 2
SHN_ABS = 0xfff1


def filler(path):
    n = 80000
    data = bytes(((i * 7 + (i >> 8)) & 0xff) for i in range(n))
    rows = ',\n'.join(','.join(str(b) for b in data[i:i + 32]) for i in range(0, n, 32))
    pathlib.Path(path).write_text(
        '/* Made by tools/armblob.py --filler: the over-64 KB test table. */\n'
        f'const unsigned char pm_arm_big[{n}] = {{\n{rows}\n}};\n'
        'const unsigned char *const pm_arm_big_at[3] = {\n'
        f'\tpm_arm_big, pm_arm_big + 40000, pm_arm_big + {n - 1}\n}};\n')


def main():
    if sys.argv[1] == '--filler':
        filler(sys.argv[2])
        return
    elf = pathlib.Path(sys.argv[1]).read_bytes()
    out = pathlib.Path(sys.argv[2])
    if elf[:4] != b'\x7fELF' or elf[4] != 1 or elf[5] != 1:
        sys.exit('armblob: not a 32-bit little-endian ELF')
    entry, = struct.unpack_from('<I', elf, 24)
    shoff, = struct.unpack_from('<I', elf, 32)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', elf, 46)
    secs = [struct.unpack_from('<IIIIIIIIII', elf, shoff + i * shentsize) for i in range(shnum)]
    strtab = secs[shstrndx]
    name = lambda s: elf[strtab[4] + s[0]:elf.index(b'\0', strtab[4] + s[0])].decode()

    # The image: every allocated section with contents at its address, bss after.
    image = bytearray()
    bss_end = 0
    for s in secs:
        _, typ, flags, addr, off, size = s[:6]
        if not flags & SHF_ALLOC or size == 0:
            continue
        if typ == SHT_NOBITS:
            bss_end = max(bss_end, addr + size)
            continue
        if addr < len(image):
            sys.exit(f'armblob: {name(s)} overlaps')
        image += bytes(addr - len(image)) + elf[off:off + size]
    while len(image) % 4:
        image.append(0)
    bss = max(0, bss_end - len(image))

    symtab = next((s for s in secs if s[1] == SHT_SYMTAB), None)
    relocs = []
    for s in secs:
        if s[1] != SHT_REL:
            continue
        target = secs[s[7]]
        if not target[2] & SHF_ALLOC:
            continue
        for i in range(s[5] // 8):
            r_off, info = struct.unpack_from('<II', elf, s[4] + i * 8)
            typ, sym = info & 0xff, info >> 8
            if typ in PC_RELATIVE:
                continue
            if typ != R_ARM_ABS32:
                sys.exit(f'armblob: relocation type {typ} in {name(target)}; build with -fno-pic')
            if symtab and sym:
                shndx, = struct.unpack_from('<H', elf, symtab[4] + sym * 16 + 14)
                if shndx == SHN_ABS:
                    continue
            # ld -q gives the address in the output for an executable.
            if not target[3] <= r_off < target[3] + target[5]:
                r_off += target[3]
            if r_off % 4 or r_off + 4 > len(image):
                sys.exit(f'armblob: relocation at {r_off:#x} outside the image')
            word, = struct.unpack_from('<I', image, r_off)
            if word > len(image) + bss:
                sys.exit(f'armblob: word {word:#x} at {r_off:#x} points outside the image')
            relocs.append(r_off)
    relocs = sorted(set(relocs))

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
