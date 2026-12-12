#!/usr/bin/env python3
"""Spreads gcc's 68k assembly over prc-tools code sections, one file per section.

Usage: palmseg.py SEGMAP OUTDIR FILE.s ...

SEGMAP lists "SECTION: name name ..." (file names without .s). Files not in it
stay in .text, the first code resource. Each file's .text goes into its
section, and calls and address loads that reach another section go through
that section's base in __text__SECTION, as gcc does for functions with a
section attribute:

    bsr.w f            ->  move.l __text__seg@END.w(%a5),%a0; add.l #f,%a0; jsr (%a0)
    lea f(%pc),%aN     ->  move.l __text__seg@END.w(%a5),%aN; add.l #f,%aN
    lea c@END.w(%a5),%aN, for an extern const c gcc put in code, the same
    pea f(%pc)         ->  move.l __text__seg@END.w(%a5),-(%sp); add.l #f,(%sp)

%a0 is free at a call: gcc passes every argument on the stack and treats
%a0 as clobbered by calls and libcalls. Symbols defined in no file (libgcc,
crt0) are in .text.
"""
import pathlib, re, sys

LABEL = re.compile(r'^([A-Za-z_.$][\w.$]*):')
SECTION = re.compile(r'^\s*(\.text|\.data|\.bss|\.section\s+([\w.]+).*)\s*$')
BSR = re.compile(r'^(\s*)(?:bsr\.w|bsr|jbsr|jsr)\s+([A-Za-z_.][\w.$]*)\s*(/\*.*\*/)?\s*$')
LEA = re.compile(r'^(\s*)lea\s+([A-Za-z_.][\w.$]*)([+-]\d+)?\(%pc\),(%a[0-6])\s*(/\*.*\*/)?\s*$')
PEA = re.compile(r'^(\s*)pea\s+([A-Za-z_.][\w.$]*)([+-]\d+)?\(%pc\)\s*(/\*.*\*/)?\s*$')
LEA_A5 = re.compile(r'^(\s*)lea\s+([A-Za-z_.][\w.$]*)@END\.w\(%a5\),(%a[0-6])\s*(/\*.*\*/)?\s*$')
PCREF = re.compile(r'([A-Za-z_.][\w.$]*)([+-]\d+)?\(%pc')
A5REF = re.compile(r'([A-Za-z_.][\w.$]*)@END')


def read_map(path):
    """SECTION: names, with more names on indented lines after it."""
    seg, name = {}, None
    for line in pathlib.Path(path).read_text().splitlines():
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        if ':' in line:
            name, line = (s.strip() for s in line.split(':', 1))
        if name is None:
            sys.exit(f'palmseg: {path}: names before a section')
        for f in line.split():
            if f in seg:
                sys.exit(f'palmseg: {path}: {f} is listed twice')
            seg[f] = name
    return seg


def scan(lines):
    """Global symbols a file defines, with 'code' or 'data' for where they sit."""
    globs, where, sect = set(), {}, 'code'
    for line in lines:
        m = SECTION.match(line)
        if m:
            sect = 'code' if (m.group(1) == '.text' or (m.group(2) and m.group(2) not in ('.data', '.bss'))) else 'data'
            continue
        s = line.strip()
        if s.startswith('.globl'):
            globs.add(s.split()[1])
        elif s.startswith(('.comm', '.lcomm')):
            where[s.split()[1].split(',')[0]] = 'data'
        m = LABEL.match(line)
        if m:
            where[m.group(1)] = sect
    return {g: where.get(g, 'data') for g in globs}


def main():
    segmap, outdir, files = sys.argv[1], pathlib.Path(sys.argv[2]), sys.argv[3:]
    seg = read_map(segmap)
    outdir.mkdir(parents=True, exist_ok=True)
    srcs = {}
    owner = {}          # global code symbol -> section ('' for .text)
    datasyms = set()
    for f in files:
        name = pathlib.Path(f).stem
        lines = []
        for line in pathlib.Path(f).read_text().splitlines():
            # gcc joins some pairs with ';' ("pea f(%pc); move.l (%sp)+,..").
            if ';' in line and '"' not in line and not line.strip().startswith('.'):
                ind = line[:len(line) - len(line.lstrip())]
                lines += [ind + part.strip() for part in line.split(';')]
            else:
                lines.append(line)
        srcs[f] = (name, lines)
        for sym, kind in scan(lines).items():
            if kind == 'code':
                owner[sym] = seg.get(name, '')
            else:
                datasyms.add(sym)
    unknown = set(seg) - {srcs[f][0] for f in files}
    if unknown:
        sys.exit(f'palmseg: {segmap} names missing files: {" ".join(sorted(unknown))}')

    for f in files:
        name, lines = srcs[f]
        mine = seg.get(name, '')
        local = set()
        for line in lines:
            m = LABEL.match(line)
            if m:
                local.add(m.group(1))
        out = []

        def base(sym):
            s = owner.get(sym, '')
            return '__text__' + s if s else '__text__'

        def far(sym):
            # Defined here, or in the same section: plain pc-relative works.
            return sym not in local and owner.get(sym, '') != mine

        for line in lines:
            m = SECTION.match(line)
            if m and m.group(1) == '.text' and mine:
                out.append(f'.section\t{mine},"x"')
                continue
            m = LEA_A5.match(line)
            if m and m.group(2) not in local and owner.get(m.group(2)) is not None:
                # An extern const that gcc took for data but put in code.
                ind, sym, reg = m.group(1), m.group(2), m.group(3)
                if far(sym):
                    out += [f'{ind}move.l {base(sym)}@END.w(%a5),{reg}', f'{ind}add.l #{sym},{reg}']
                else:
                    out.append(f'{ind}lea {sym}(%pc),{reg}')
                continue
            for sym in A5REF.findall(line):
                if sym not in local and owner.get(sym) is not None:
                    sys.exit(f'palmseg: {name}.s reads code-section symbol {sym} as A5 data')
            m = BSR.match(line)
            if m and far(m.group(2)):
                ind, sym = m.group(1), m.group(2)
                out += [f'{ind}move.l {base(sym)}@END.w(%a5),%a0', f'{ind}add.l #{sym},%a0', f'{ind}jsr (%a0)']
                continue
            m = LEA.match(line)
            if m and far(m.group(2)):
                ind, sym, off, reg = m.group(1), m.group(2), m.group(3) or '', m.group(4)
                out += [f'{ind}move.l {base(sym)}@END.w(%a5),{reg}', f'{ind}add.l #{sym}{off},{reg}']
                continue
            m = PEA.match(line)
            if m and far(m.group(2)):
                ind, sym, off = m.group(1), m.group(2), m.group(3) or ''
                out += [f'{ind}move.l {base(sym)}@END.w(%a5),-(%sp)', f'{ind}add.l #{sym}{off},(%sp)']
                continue
            for sym, _ in PCREF.findall(line):
                if far(sym) and sym != 'pc':
                    sys.exit(f'palmseg: {name}.s: no rewrite for "{line.strip()}"')
            out.append(line)
        (outdir / (name + '.s')).write_text('\n'.join(out) + '\n')


main()
