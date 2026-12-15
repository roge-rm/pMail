#!/usr/bin/env python3
"""Reads a Windows CE 2.0 ROM (a raw nk.bin, as for Frond's HP 360LX) in place.

  ce-exports.py ROM list                   the modules in the ROM
  ce-exports.py ROM def DLL OUT.def        a .def of DLL's exports, by ordinal
  ce-exports.py ROM check EXE              every import of EXE is in the ROM

The .def files are for LINK /lib /def, so pMail imports by the ROM's own ordinals.
The ROM is only read, never copied.
"""
import struct, sys

BASE = 0x80000000   # the SH3's P1 view of the flash at physical 0


class Rom:
    def __init__(self, path):
        with open(path, 'rb') as f:
            self.d = f.read()
        self.mods = self._toc()

    def u32(self, a):
        return struct.unpack_from('<I', self.d, a - BASE)[0]

    def u16(self, a):
        return struct.unpack_from('<H', self.d, a - BASE)[0]

    def cstr(self, a):
        o = a - BASE
        if not 0 <= o < len(self.d):
            raise ValueError
        return self.d[o:self.d.index(b'\0', o)].decode('latin-1')

    def _name_at(self, a):
        try:
            n = self.cstr(self.u32(a + 16))
        except (ValueError, struct.error):
            return None
        return n if n.lower().endswith(('.exe', '.dll', '.cpl')) else None

    def _toc(self):
        """The TOC entries (32 bytes each: attributes, time, size, name, e32, o32, load)
        start with nk.exe."""
        o = self.d.find(b'nk.exe\0')
        while o >= 0:
            p = self.d.find(struct.pack('<I', BASE + o))
            while p >= 0:
                a = BASE + p - 16
                if self._name_at(a) == 'nk.exe' and self._name_at(a + 32):
                    mods = {}
                    while self._name_at(a):
                        mods[self._name_at(a).lower()] = a
                        a += 32
                    return mods
                p = self.d.find(struct.pack('<I', BASE + o), p + 1)
            o = self.d.find(b'nk.exe\0', o + 1)
        sys.exit('no module table found in the ROM')

    def exports(self, dll):
        """{ordinal: name} for a ROM DLL."""
        a = self.mods[dll.lower()]
        e32, o32 = self.u32(a + 20), self.u32(a + 24)
        secs = [[self.u32(o32 + 24 * i + 4 * k) for k in range(6)] for i in range(self.u16(e32))]

        def at(rva):
            for vsize, srva, psize, data, _, flags in secs:
                if srva <= rva < srva + max(vsize, psize):
                    if flags & 0x2000:
                        raise ValueError('export table in a compressed section')
                    return data + rva - srva
            raise ValueError(f'rva {rva:#x} in no section')

        # CE 2.0's e32_rom: the export unit (rva, size) is at offset 24.
        ed = at(self.u32(e32 + 24))
        base, nfun, nname = self.u32(ed + 16), self.u32(ed + 20), self.u32(ed + 24)
        funcs, names, ords = at(self.u32(ed + 28)), at(self.u32(ed + 32)), at(self.u32(ed + 36))
        out = {}
        for i in range(nname):
            out[self.u16(ords + 2 * i) + base] = self.cstr(at(self.u32(names + 4 * i)))
        return {o: n for o, n in out.items() if self.u32(funcs + 4 * (o - base))}


def pe_imports(path):
    """[(dll, ordinal or name)] from a PE file's import table."""
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    nsec = struct.unpack_from('<H', d, pe + 6)[0]
    optsize = struct.unpack_from('<H', d, pe + 20)[0]
    opt = pe + 24
    imp_rva = struct.unpack_from('<I', d, opt + 96 + 8)[0]
    secs = [struct.unpack_from('<IIII', d, opt + optsize + 40 * i + 8) for i in range(nsec)]

    def off(rva):
        for vsize, va, rsize, raw in secs:
            if va <= rva < va + max(vsize, rsize):
                return raw + rva - va
        raise ValueError(f'rva {rva:#x} in no section')

    def cstr(o):
        return d[o:d.index(b'\0', o)].decode('latin-1')

    out = []
    if not imp_rva:
        return out
    p = off(imp_rva)
    while True:
        ilt, _, _, name, iat = struct.unpack_from('<5I', d, p)
        if not name:
            break
        dll = cstr(off(name))
        q = off(ilt or iat)
        while True:
            e = struct.unpack_from('<I', d, q)[0]
            if not e:
                break
            out.append((dll, e & 0xffff if e & 0x80000000 else cstr(off(e) + 2)))
            q += 4
        p += 20
    return out


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    rom = Rom(sys.argv[1])
    cmd = sys.argv[2]
    if cmd == 'list':
        print(' '.join(rom.mods))
    elif cmd == 'def':
        dll, out = sys.argv[3], sys.argv[4]
        exp = rom.exports(dll)
        lines = [f'LIBRARY {dll.upper().rsplit(".", 1)[0]}', 'EXPORTS']
        lines += [f'    {n} @{o} NONAME' for o, n in sorted(exp.items(), key=lambda x: x[1])]
        open(out, 'w', newline='\r\n').write('\n'.join(lines) + '\n')
        print(f'{out}: {len(exp)} exports of {dll}')
    elif cmd == 'check':
        bad = 0
        for dll, what in pe_imports(sys.argv[3]):
            exp = rom.exports(dll) if dll.lower() in rom.mods else None
            if exp is None:
                print(f'{dll}: not in the ROM'); bad += 1
            elif isinstance(what, int):
                print(f'{dll} @{what} {exp.get(what, "MISSING")}')
                bad += what not in exp
            else:
                print(f'{dll} {what} {"" if what in exp.values() else "MISSING"}')
                bad += what not in exp.values()
        sys.exit(1 if bad else 0)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
