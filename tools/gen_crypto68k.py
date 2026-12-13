#!/usr/bin/env python3
"""Writes palm/pm_crypto68k.s, the 68000 ChaCha20, Poly1305 and SHA-256 block code.

Usage: gen_crypto68k.py [OUT.s]

The C in core/pm_chacha.c and core/pm_sha256.c is the reference; the Palm build uses these
when PM_ASM_68K is set. palm/cryptocheck.c checks they give the same
output on the Dana. gcc's calling convention: arguments on the stack,
d0-d1/a0-a1 free to clobber, the rest saved.
"""
import pathlib, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / 'palm' / 'pm_crypto68k.s'

D = [f'%d{i}' for i in range(8)]
A = [f'%a{i}' for i in range(7)]
MEM = 'M'        # the one state word that lives on the stack, at 0(%sp)


class Chacha:
    """ChaCha20's 16 words in d0-d7, a0-a6 and 0(%sp); the 8 words of two
    quarter rounds go into the data registers before each pair."""

    COLS = [(0, 4, 8, 12), (1, 5, 9, 13), (2, 6, 10, 14), (3, 7, 11, 15)]
    DIAG = [(0, 5, 10, 15), (1, 6, 11, 12), (2, 7, 8, 13), (3, 4, 9, 14)]
    GROUPS = [COLS[:2], COLS[2:], DIAG[:2], DIAG[2:]]

    def __init__(self):
        self.out = []
        # word -> location; d0-d7 w0-w7, a1-a6 w8-w13, w14 on the stack, a0 w15
        self.loc = {}
        for w in range(8):
            self.loc[w] = D[w]
        for w in range(8, 14):
            self.loc[w] = A[w - 7]
        self.loc[14] = MEM
        self.loc[15] = '%a0'

    def emit(self, s):
        self.out.append('\t' + s)

    def where(self, w):
        return self.loc[w]

    def swap(self, w1, w2):
        """Swaps the places of two words."""
        l1, l2 = self.loc[w1], self.loc[w2]
        if l1 == l2:
            return
        if MEM in (l1, l2):
            r = l2 if l1 == MEM else l1
            # 0(%sp) and r change places: push r, take the old slot, pop into it.
            self.emit(f'move.l {r},-(%sp)')
            self.emit(f'move.l 4(%sp),{r}')
            self.emit('move.l (%sp)+,(%sp)')
        else:
            self.emit(f'exg {l1},{l2}')
        self.loc[w1], self.loc[w2] = l2, l1

    def bring_in(self, words):
        """Puts the given 8 words in data registers."""
        need = [w for w in words if not self.loc[w].startswith('%d')]
        spare = [w for w in self.loc if self.loc[w].startswith('%d') and w not in words]
        for w, s in zip(need, spare):
            self.swap(w, s)

    def to_layout(self, target):
        """Moves every word to where target has it."""
        for w in range(16):
            if self.loc[w] != target[w]:
                other = next(v for v in range(16) if self.loc[v] == target[w])
                self.swap(w, other)

    def rot(self, r, n):
        if n == 16:
            self.emit(f'swap {r}')
        elif n == 12:
            self.emit(f'swap {r}')
            self.emit(f'ror.l #4,{r}')
        else:
            self.emit(f'rol.l #{n},{r}')

    def qr(self, a, b, c, d):
        a, b, c, d = (self.loc[w] for w in (a, b, c, d))
        for x, y, z, n in ((a, b, d, 16), (c, d, b, 12), (a, b, d, 8), (c, d, b, 7)):
            self.emit(f'add.l {y},{x}')
            self.emit(f'eor.l {x},{z}')
            self.rot(z, n)

    def body(self):
        e = self.emit
        self.out.append('''
| void pm_chacha20_68k(const pm_u32 st[16], unsigned char *out,
|     const unsigned char *in)
| out = in XOR the ChaCha20 block of st (words in host order), 64 bytes.
| out may be in. Frame: 0 the stack word, 4 the round count, 8-71 the
| block before the XOR.
	.text
	.even
	.globl pm_chacha20_68k
pm_chacha20_68k:''')
        e('movem.l %d2-%d7/%a2-%a6,-(%sp)')
        e('lea -72(%sp),%sp')
        e('move.l 120(%sp),%a0')          # st
        e('move.l 56(%a0),(%sp)')
        e('move.w #10,4(%sp)')
        e('movem.l (%a0),%d0-%d7/%a1-%a6')
        e('move.l 60(%a0),%a0')
        self.bring_in([w for q in self.GROUPS[0] for w in q])
        top = dict(self.loc)
        self.out.append('.Lcc_round:')
        for i, g in enumerate(self.GROUPS):
            if i:
                self.bring_in([w for q in g for w in q])
            for q in g:
                self.qr(*q)
        self.bring_in([w for q in self.GROUPS[0] for w in q])
        self.to_layout(top)
        e('subq.w #1,4(%sp)')
        e('bne .Lcc_round')
        # Store the words in order at 8(%sp) on, the stack word last.
        for w in range(16):
            if self.loc[w] != MEM:
                e(f'move.l {self.loc[w]},{8 + 4 * w}(%sp)')
        mw = next(w for w in range(16) if self.loc[w] == MEM)
        e(f'move.l (%sp),{8 + 4 * mw}(%sp)')
        e('clr.l (%sp)')
        e('move.l 120(%sp),%a0')          # st
        e('move.l 128(%sp),%a1')          # in
        e('move.l 124(%sp),%a2')          # out
        e('lea 8(%sp),%a3')
        e('moveq #15,%d2')
        self.out.append('.Lcc_out:')
        e('move.l (%a3),%d0')
        e('clr.l (%a3)+')
        e('add.l (%a0)+,%d0')
        # Bytes low first: low byte, ror.w gives the second, swap the third, ror.w the fourth.
        for k in range(4):
            e('move.b (%a1)+,%d1')
            e('eor.b %d0,%d1')
            e('move.b %d1,(%a2)+')
            if k < 3:
                e('swap %d0' if k == 1 else 'ror.w #8,%d0')
        e('dbra %d2,.Lcc_out')
        e('moveq #0,%d0')
        e('moveq #0,%d1')
        e('lea 72(%sp),%sp')
        e('movem.l (%sp)+,%d2-%d7/%a2-%a6')
        e('rts')
        return '\n'.join(self.out) + '\n'


def poly1305():
    """pm_poly1305_68k: the C poly_block, n blocks in a row."""
    out = []

    def e(x):
        out.append('\t' + x)

    out.append('''
| void pm_poly1305_68k(pm_poly1305 *c, const unsigned char *m,
|     unsigned long blocks, unsigned int hibit)
| h = (h + block) * r mod 2^130 - 5 for each 16-byte block of m, as
| poly_block in core/pm_chacha.c. c->s (19 words) is at 0, c->h (10
| words) at 38. Limbs of h + block go in d2-d7/a2-a4/a6, d1 adds up a
| column, a5 holds its carry.
	.text
	.even
	.globl pm_poly1305_68k
pm_poly1305_68k:''')
    e('movem.l %d2-%d7/%a2-%a6,-(%sp)')
    # args: c 48(%sp), m 52, blocks 56, hibit 60 (low word 62)
    out.append('.Lpb_block:')
    e('move.l 52(%sp),%a0')
    # w0: bytes 3, 2, 1, 0 into d1 so it holds m[0..3] as a little-endian long.
    def le_long(off, r):
        e(f'move.b {off + 3}(%a0),{r}')
        e(f'lsl.w #8,{r}')
        e(f'move.b {off + 2}(%a0),{r}')
        e(f'swap {r}')
        e(f'move.b {off + 1}(%a0),{r}')
        e(f'lsl.w #8,{r}')
        e(f'move.b {off}(%a0),{r}')
    le_long(0, '%d1')
    # l0 = w0 bits 0-12, l1 = 13-25
    e('move.w %d1,%d2')
    e('and.w #0x1fff,%d2')
    e('move.l %d1,%d3')
    e('lsl.l #3,%d3')
    e('swap %d3')
    e('and.w #0x1fff,%d3')
    # l2 = w0 bits 26-31, w1 bits 0-6
    e('move.l %d1,%d4')
    e('rol.l #6,%d4')
    e('and.w #0x3f,%d4')
    le_long(4, '%d1')
    e('move.w %d1,%d0')
    e('lsl.w #6,%d0')
    e('and.w #0x1fc0,%d0')
    e('or.w %d0,%d4')
    # l3 = w1 bits 7-19
    e('move.l %d1,%d5')
    e('lsr.l #7,%d5')
    e('and.w #0x1fff,%d5')
    # l4 = w1 bits 20-31, w2 bit 0
    e('move.l %d1,%d6')
    e('swap %d6')
    e('lsr.w #4,%d6')
    le_long(8, '%d1')
    e('move.w %d1,%d0')
    e('ror.w #4,%d0')
    e('and.w #0x1000,%d0')
    e('or.w %d0,%d6')
    # l5 = w2 bits 1-13
    e('move.w %d1,%d7')
    e('lsr.w #1,%d7')
    e('and.w #0x1fff,%d7')
    # l6 = w2 bits 14-26
    e('move.l %d1,%d0')
    e('lsl.l #2,%d0')
    e('swap %d0')
    e('and.w #0x1fff,%d0')
    e('move.w %d0,%a2')
    # l7 = w2 bits 27-31, w3 bits 0-7
    e('move.l %d1,%d0')
    e('rol.l #5,%d0')
    e('and.w #0x1f,%d0')
    e('move.w %d0,%a3')
    le_long(12, '%d1')
    e('move.w %d1,%d0')
    e('lsl.w #5,%d0')
    e('and.w #0x1fe0,%d0')
    e('add.w %a3,%d0')
    e('move.w %d0,%a3')
    # l8 = w3 bits 8-20
    e('move.l %d1,%d0')
    e('lsr.l #8,%d0')
    e('and.w #0x1fff,%d0')
    e('move.w %d0,%a4')
    # l9 = w3 bits 21-31 and the high bit
    e('move.l %d1,%d0')
    e('swap %d0')
    e('lsr.w #5,%d0')
    e('or.w 62(%sp),%d0')
    e('move.w %d0,%a6')
    e('lea 16(%a0),%a0')
    e('move.l %a0,52(%sp)')
    # a = limbs + h
    e('move.l 48(%sp),%a1')
    e('lea 38(%a1),%a1')
    R = ['%d2', '%d3', '%d4', '%d5', '%d6', '%d7', '%a2', '%a3', '%a4', '%a6']
    for i, r in enumerate(R):
        if r.startswith('%d'):
            e(f'add.w {2 * i}(%a1),{r}')
        else:
            e(f'adda.w {2 * i}(%a1),{r}')
    # Column i reads s[9 + i] down to s[i]: start one past s[9 + i].
    e('move.l 48(%sp),%a0')
    e('lea 20(%a0),%a0')
    for i in range(10):
        e(f'move.w {R[0]},%d1')
        e('mulu.w -(%a0),%d1')
        if i:
            e('add.l %a5,%d1')
        for j in range(1, 10):
            e(f'move.w {R[j]},%d0')
            e('mulu.w -(%a0),%d0')
            e('add.l %d0,%d1')
            if j == 4:
                e('move.l %d1,%d0')
                e('lsr.l #8,%d0')
                e('lsr.l #5,%d0')
                e('move.l %d0,%a5')
                e('and.l #0x1fff,%d1')
        e('move.l %d1,%d0')
        e('lsr.l #8,%d0')
        e('lsr.l #5,%d0')
        e('add.l %d0,%a5')
        e('and.w #0x1fff,%d1')
        e('move.w %d1,(%a1)+')
        if i < 9:
            e('lea 22(%a0),%a0')
    # h0 += 5 * carry, its carry into h1 (a1 is past h9)
    e('move.l %a5,%d0')
    e('move.l %d0,%d1')
    e('add.l %d1,%d1')
    e('add.l %d1,%d1')
    e('add.l %d0,%d1')
    e('moveq #0,%d0')
    e('move.w -20(%a1),%d0')
    e('add.l %d1,%d0')
    e('move.w %d0,%d1')
    e('and.w #0x1fff,%d1')
    e('move.w %d1,-20(%a1)')
    e('lsr.l #8,%d0')
    e('lsr.l #5,%d0')
    e('add.w %d0,-18(%a1)')
    e('subq.l #1,56(%sp)')
    e('jbne .Lpb_block')
    e('moveq #0,%d0')
    e('moveq #0,%d1')
    e('movem.l (%sp)+,%d2-%d7/%a2-%a6')
    e('rts')
    return '\n'.join(out) + '\n'


SHA_K = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2]


def sha256():
    """pm_sha256_68k: one compression, as sha_block in core/pm_sha256.c."""
    out = []

    def e(x):
        out.append('\t' + x)

    out.append('''
| void pm_sha256_68k(pm_u32 st[8], const unsigned char block[64])
| One SHA-256 compression. The 64 schedule words go on the stack at
| 0(%sp). In the rounds b, c, e and g are in data registers and a, d, f
| and h in address registers, d0-d1 are scratch, a0 walks K and a1 W.
	.text
	.even
	.globl pm_sha256_68k
pm_sha256_68k:''')
    e('movem.l %d2-%d7/%a2-%a6,-(%sp)')
    e('lea -256(%sp),%sp')
    # args: st 304(%sp), block 308(%sp)
    e('move.l 308(%sp),%a0')
    e('move.l %sp,%a1')
    e('move.w %a0,%d0')
    e('btst #0,%d0')
    e('jbne .Lsha_odd')
    for _ in range(16):
        e('move.l (%a0)+,(%a1)+')
    e('jbra .Lsha_sched')
    out.append('.Lsha_odd:')
    e('moveq #63,%d0')
    out.append('.Lsha_copy:')
    e('move.b (%a0)+,(%a1)+')
    e('dbra %d0,.Lsha_copy')
    out.append('.Lsha_sched:')
    # W[i] = s1(W[i-2]) + W[i-7] + s0(W[i-15]) + W[i-16], a1 at W[i]
    e('moveq #47,%d7')
    out.append('.Lsha_w:')
    e('move.l -8(%a1),%d0')
    e('move.l %d0,%d1')
    e('swap %d1')
    e('ror.l #1,%d1')          # ror 17
    e('move.l %d1,%d2')
    e('ror.l #2,%d2')          # ror 19
    e('eor.l %d2,%d1')
    e('lsr.l #8,%d0')
    e('lsr.l #2,%d0')          # >> 10
    e('eor.l %d0,%d1')
    e('add.l -28(%a1),%d1')
    e('add.l -64(%a1),%d1')
    e('move.l -60(%a1),%d0')
    e('move.l %d0,%d2')
    e('ror.l #7,%d2')          # ror 7
    e('move.l %d0,%d3')
    e('swap %d3')
    e('ror.l #2,%d3')          # ror 18
    e('eor.l %d3,%d2')
    e('lsr.l #3,%d0')          # >> 3
    e('eor.l %d0,%d2')
    e('add.l %d2,%d1')
    e('move.l %d1,(%a1)+')
    e('dbra %d7,.Lsha_w')
    # The rounds.
    roles = 'abcdefgh'
    need_d = set('bceg')
    reg = dict(zip(roles, ['%a2', '%d2', '%d3', '%a3', '%d4', '%a4', '%d5', '%a5']))
    e('move.l 304(%sp),%a0')
    for i, r in enumerate(roles):
        e(f'move.l {4 * i}(%a0),{reg[r]}')
    e('lea .Lsha_k(%pc),%a0')
    e('move.l %sp,%a1')
    e('moveq #7,%d7')
    top = dict(reg)
    out.append('.Lsha_round:')
    for rnd in range(8):
        a, b, c, d, ee, f, g, h = (reg[r] for r in roles)
        # T1 = h + S1(e) + Ch(e, f, g) + K + W, built in h
        e(f'move.l {ee},%d0')
        e('ror.l #6,%d0')
        e('move.l %d0,%d1')
        e('ror.l #5,%d1')            # ror 11
        e('eor.l %d1,%d0')
        e('swap %d1')
        e('rol.l #2,%d1')            # ror 25
        e('eor.l %d1,%d0')
        e(f'adda.l %d0,{h}')
        e(f'move.l {f},%d0')
        e(f'eor.l {g},%d0')
        e(f'and.l {ee},%d0')
        e(f'eor.l {g},%d0')
        e(f'adda.l %d0,{h}')
        e(f'adda.l (%a0)+,{h}')
        e(f'adda.l (%a1)+,{h}')
        e(f'adda.l {h},{d}')
        # + S0(a) + Maj(a, b, c)
        e(f'move.l {a},%d0')
        e('ror.l #2,%d0')
        e('move.l %d0,%d1')
        e('swap %d1')
        e('rol.l #5,%d1')            # ror 13
        e('eor.l %d1,%d0')
        e('swap %d1')
        e('rol.l #7,%d1')            # ror 22
        e('eor.l %d1,%d0')
        e(f'adda.l %d0,{h}')
        e(f'move.l {a},%d0')
        e(f'eor.l {b},%d0')
        e(f'move.l {b},%d1')
        e(f'eor.l {c},%d1')
        e('and.l %d1,%d0')
        e(f'eor.l {b},%d0')
        e(f'adda.l %d0,{h}')
        # h is the new a, d the new e; the rest move down one.
        reg = {'a': h, 'b': a, 'c': b, 'd': c, 'e': d, 'f': ee, 'g': f, 'h': g}
        # b, c, e and g have to be in data registers: swap with ones that don't.
        bad = [r for r in roles if r in need_d and not reg[r].startswith('%d')]
        spare = [r for r in roles if r not in need_d and reg[r].startswith('%d')]
        for r1, r2 in zip(bad, spare):
            e(f'exg {reg[r1]},{reg[r2]}')
            reg[r1], reg[r2] = reg[r2], reg[r1]
    # Back to the layout at the top of the loop.
    for r in roles:
        if reg[r] != top[r]:
            other = next(q for q in roles if reg[q] == top[r])
            e(f'exg {reg[r]},{reg[other]}')
            reg[r], reg[other] = reg[other], reg[r]
    e('dbra %d7,.Lsha_round')
    e('move.l 304(%sp),%a0')
    for r in roles:
        if reg[r].startswith('%d'):
            e(f'add.l {reg[r]},(%a0)+')
        else:
            e(f'move.l {reg[r]},%d0')
            e('add.l %d0,(%a0)+')
    # Wipe the schedule.
    e('move.l %sp,%a1')
    e('moveq #15,%d0')
    out.append('.Lsha_wipe:')
    for _ in range(4):
        e('clr.l (%a1)+')
    e('dbra %d0,.Lsha_wipe')
    e('moveq #0,%d0')
    e('moveq #0,%d1')
    e('lea 256(%sp),%sp')
    e('movem.l (%sp)+,%d2-%d7/%a2-%a6')
    e('rts')
    e('.even')
    out.append('.Lsha_k:')
    for i in range(0, 64, 4):
        e('.long ' + ', '.join(f'0x{k:08x}' for k in SHA_K[i:i + 4]))
    return '\n'.join(out) + '\n'


def main():
    text = ('| Generated by tools/gen_crypto68k.py, edit that and not this.\n'
            '| 68000 ChaCha20, Poly1305 and SHA-256 for the Palm build (PM_ASM_68K).\n')
    text += Chacha().body()
    text += poly1305()
    text += sha256()
    OUT.write_text(text)


if __name__ == '__main__':
    main()
