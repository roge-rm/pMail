#!/usr/bin/env python3
"""Prints the size of each code section and the data of a linked Palm app.

Usage: palmsizes.py build/pMail. Fails if a code section is 32 KB or more.
"""
import subprocess, sys

out = subprocess.run(['m68k-palmos-objdump', '-h', sys.argv[1]], capture_output=True,
                     text=True, check=True).stdout
sizes = {}
for line in out.splitlines():
    f = line.split()
    if len(f) >= 3 and f[0].isdigit():
        sizes[f[1]] = int(f[2], 16)
code = {k: v for k, v in sizes.items() if k not in ('.data', '.bss', '.trap', '.disposn', '.reloc')}
print('code:', ', '.join(f'{k} {v}' for k, v in code.items()),
      f'| data {sizes.get(".data", 0)} bss {sizes.get(".bss", 0)}')
big = [k for k, v in code.items() if v >= 32768]
if big:
    sys.exit(f'palmsizes: over 32 KB: {" ".join(big)}')
