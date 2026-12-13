/*
 * X25519 (RFC 7748). Field elements are twenty 13-bit limbs (260 bits,
 * 2^260 = 608 mod 2^255 - 19), kept in unsigned shorts so the inner
 * loop is a 16x16 -> 32 multiply, which is all a 68000 has. Column sums
 * stay under 2^31 while limbs are at most about 2^13. No secret-
 * dependent branches or indexes.
 */
#include <string.h>

#include "pm_crypto.h"
#include "pm_prog.h"

#define NL  20

typedef unsigned short fe[NL];

/* A multiple of p (2p, adjusted) with every limb above 8194, added in subtraction. */
static const unsigned short KP[NL] = {
	15130, 16382, 16382, 16382, 16382, 16382, 16382, 16382, 16382, 16382,
	16382, 16382, 16382, 16382, 16382, 16382, 16382, 16382, 16382, 16894
};

/* Carry t into 13-bit limbs of r, folding the top back in times 608. */
static void
norm(fe r, pm_u32 *t)
{
	pm_u32 c, v;
	int i;

	c = 0;
	for (i = 0; i < NL; i ++) {
		v = t[i] + c;
		r[i] = (unsigned short)(v & 0x1fff);
		c = v >> 13;
	}
	v = r[0] + c * 608;
	r[0] = (unsigned short)(v & 0x1fff);
	v = r[1] + (v >> 13);
	r[1] = (unsigned short)(v & 0x1fff);
	r[2] = (unsigned short)(r[2] + (v >> 13));
}

static void
fe_add(fe r, const fe a, const fe b)
{
	pm_u32 t[NL];
	int i;

	for (i = 0; i < NL; i ++) {
		t[i] = (pm_u32)a[i] + b[i];
	}
	norm(r, t);
}

static void
fe_sub(fe r, const fe a, const fe b)
{
	pm_u32 t[NL];
	int i;

	for (i = 0; i < NL; i ++) {
		t[i] = (pm_u32)a[i] + KP[i] - b[i];
	}
	norm(r, t);
}

/*
 * Reduce the 39 columns of a product into r: carry them into 13-bit
 * limbs (the last carry is limb 39), then limb i + 20 counts 608 times
 * in limb i.
 */
static void
reduce(fe r, pm_u32 *c)
{
	pm_u32 t[NL];
	pm_u32 carry, v;
	int i;

	carry = 0;
	for (i = 0; i < 2 * NL - 1; i ++) {
		v = c[i] + carry;
		c[i] = v & 0x1fff;
		carry = v >> 13;
	}
	for (i = 0; i < NL; i ++) {
		t[i] = c[i] + 608 * (i == NL - 1 ? carry : 0)
			+ 608 * (i + NL < 2 * NL - 1 ? c[i + NL] : 0);
	}
	norm(r, t);
}

static void
fe_mul(fe r, const fe a, const fe b)
{
	pm_u32 c[2 * NL - 1];
	int i, j;

	memset(c, 0, sizeof c);
	for (i = 0; i < NL; i ++) {
		for (j = 0; j < NL; j ++) {
			c[i + j] += (pm_u32)a[i] * b[j];
		}
	}
	reduce(r, c);
}

static void
fe_sq(fe r, const fe a)
{
	pm_u32 c[2 * NL - 1];
	int i, j;

	memset(c, 0, sizeof c);
	for (i = 0; i < NL; i ++) {
		for (j = i + 1; j < NL; j ++) {
			c[i + j] += (pm_u32)a[i] * a[j];
		}
	}
	for (i = 0; i < 2 * NL - 1; i ++) {
		c[i] <<= 1;
	}
	for (i = 0; i < NL; i ++) {
		c[2 * i] += (pm_u32)a[i] * a[i];
	}
	reduce(r, c);
}

/* r = a * 121665 */
static void
fe_mul_a24(fe r, const fe a)
{
	pm_u32 t[NL];
	int i;

	for (i = 0; i < NL; i ++) {
		t[i] = (pm_u32)a[i] * 121665UL;
	}
	norm(r, t);
}

static void
fe_swap(fe a, fe b, unsigned int swap)
{
	unsigned short mask, t;
	int i;

	mask = (unsigned short)(0 - swap);
	for (i = 0; i < NL; i ++) {
		t = (unsigned short)(mask & (a[i] ^ b[i]));
		a[i] ^= t;
		b[i] ^= t;
	}
}

static void
fe_copy(fe r, const fe a)
{
	memcpy(r, a, sizeof(fe));
}

static void
fe_sqn(fe r, const fe a, int n)
{
	fe_sq(r, a);
	while (-- n > 0) {
		fe_sq(r, r);
	}
}

/* r = a^(p - 2), the inverse. */
static void
fe_inv(fe r, const fe z)
{
	fe z2, z9, z11, t, a, b;

	fe_sq(z2, z);
	fe_sqn(t, z2, 2);
	fe_mul(z9, t, z);
	fe_mul(z11, z9, z2);
	fe_sq(t, z11);
	fe_mul(a, t, z9);            /* 2^5 - 1 */
	fe_sqn(t, a, 5);
	fe_mul(b, t, a);             /* 2^10 - 1 */
	fe_sqn(t, b, 10);
	fe_mul(a, t, b);             /* 2^20 - 1 */
	fe_sqn(t, a, 20);
	fe_mul(t, t, a);             /* 2^40 - 1 */
	fe_sqn(t, t, 10);
	fe_mul(b, t, b);             /* 2^50 - 1 */
	fe_sqn(t, b, 50);
	fe_mul(a, t, b);             /* 2^100 - 1 */
	fe_sqn(t, a, 100);
	fe_mul(t, t, a);             /* 2^200 - 1 */
	fe_sqn(t, t, 50);
	fe_mul(t, t, b);             /* 2^250 - 1 */
	fe_sqn(t, t, 5);
	fe_mul(r, t, z11);
}

static void
fe_from_bytes(fe r, const unsigned char *s)
{
	pm_u32 acc;
	unsigned int bits;
	int i, n;

	acc = 0;
	bits = 0;
	n = 0;
	for (i = 0; i < 32; i ++) {
		acc |= (pm_u32)(i == 31 ? s[i] & 127 : s[i]) << bits;
		bits += 8;
		while (bits >= 13 && n < NL) {
			r[n ++] = (unsigned short)(acc & 0x1fff);
			acc >>= 13;
			bits -= 13;
		}
	}
	while (n < NL) {
		r[n ++] = (unsigned short)(acc & 0x1fff);
		acc >>= 13;
	}
}

/* Fully reduce mod p and write 32 bytes. */
static void
fe_to_bytes(unsigned char *s, const fe a)
{
	fe r, g;
	pm_u32 c, v, mask, acc;
	unsigned int bits;
	int i, pass, n;

	fe_copy(r, a);
	for (pass = 0; pass < 3; pass ++) {
		c = 0;
		for (i = 0; i < NL - 1; i ++) {
			v = r[i] + c;
			r[i] = (unsigned short)(v & 0x1fff);
			c = v >> 13;
		}
		v = r[NL - 1] + c;
		r[NL - 1] = (unsigned short)(v & 0xff);
		r[0] = (unsigned short)(r[0] + (v >> 8) * 19);
	}
	c = 0;
	for (i = 0; i < NL - 1; i ++) {
		v = r[i] + c;
		r[i] = (unsigned short)(v & 0x1fff);
		c = v >> 13;
	}
	r[NL - 1] = (unsigned short)(r[NL - 1] + c);
	/* r < 2^255 now; g = r + 19 and bit 255 of g says r >= p. */
	c = 19;
	for (i = 0; i < NL - 1; i ++) {
		v = r[i] + c;
		g[i] = (unsigned short)(v & 0x1fff);
		c = v >> 13;
	}
	g[NL - 1] = (unsigned short)(r[NL - 1] + c);
	mask = 0 - ((pm_u32)(g[NL - 1] >> 8) & 1);
	g[NL - 1] &= 0xff;
	for (i = 0; i < NL; i ++) {
		r[i] = (unsigned short)((r[i] & ~mask) | (g[i] & mask));
	}
	acc = 0;
	bits = 0;
	n = 0;
	for (i = 0; i < NL; i ++) {
		acc |= (pm_u32)r[i] << bits;
		bits += 13;
		while (bits >= 8 && n < 32) {
			s[n ++] = (unsigned char)acc;
			acc >>= 8;
			bits -= 8;
		}
	}
	pm_wipe(r, sizeof r);
	pm_wipe(g, sizeof g);
}

int
pm_x25519(unsigned char out[32], const unsigned char scalar[32],
	const unsigned char point[32])
{
	unsigned char k[32];
	fe x1, x2, z2, x3, z3, a, aa, b, bb, e, cc, d, da, cb;
	unsigned int swap, bit;
	unsigned char acc;
	int t, i, stop;

	memcpy(k, scalar, 32);
	k[0] &= 248;
	k[31] &= 127;
	k[31] |= 64;
	fe_from_bytes(x1, point);
	memset(x2, 0, sizeof x2);
	x2[0] = 1;
	memset(z2, 0, sizeof z2);
	fe_copy(x3, x1);
	memset(z3, 0, sizeof z3);
	z3[0] = 1;
	swap = 0;
	stop = 0;
	for (t = 254; t >= 0; t --) {
		/* A ladder takes seconds on a 68000: a chance to stop every 4 bits (about 0.13 s on the Dana). */
		if ((t & 3) == 0 && pm_prog(PM_PROG_ALIVE, 0, 0)) {
			stop = 1;
			break;
		}
		bit = (k[t >> 3] >> (t & 7)) & 1;
		swap ^= bit;
		fe_swap(x2, x3, swap);
		fe_swap(z2, z3, swap);
		swap = bit;
		fe_add(a, x2, z2);
		fe_sq(aa, a);
		fe_sub(b, x2, z2);
		fe_sq(bb, b);
		fe_sub(e, aa, bb);
		fe_add(cc, x3, z3);
		fe_sub(d, x3, z3);
		fe_mul(da, d, a);
		fe_mul(cb, cc, b);
		fe_add(x3, da, cb);
		fe_sq(x3, x3);
		fe_sub(z3, da, cb);
		fe_sq(z3, z3);
		fe_mul(z3, z3, x1);
		fe_mul(x2, aa, bb);
		fe_mul_a24(z2, e);
		fe_add(z2, z2, aa);
		fe_mul(z2, z2, e);
	}
	if (stop) {
		memset(out, 0, 32);
	} else {
		fe_swap(x2, x3, swap);
		fe_swap(z2, z3, swap);
		fe_inv(z2, z2);
		fe_mul(x2, x2, z2);
		fe_to_bytes(out, x2);
	}
	acc = 0;
	for (i = 0; i < 32; i ++) {
		acc |= out[i];
	}
	pm_wipe(k, sizeof k);
	pm_wipe(x2, sizeof x2);
	pm_wipe(z2, sizeof z2);
	pm_wipe(x3, sizeof x3);
	pm_wipe(z3, sizeof z3);
	pm_wipe(a, sizeof a);
	pm_wipe(b, sizeof b);
	pm_wipe(e, sizeof e);
	pm_wipe(d, sizeof d);
	pm_wipe(da, sizeof da);
	pm_wipe(cb, sizeof cb);
	pm_wipe(aa, sizeof aa);
	pm_wipe(bb, sizeof bb);
	pm_wipe(cc, sizeof cc);
	pm_wipe(x1, sizeof x1);
	if (stop) {
		return PM_ERR_CANCEL;
	}
	if (acc == 0) {
		return PM_ERR_TLS;
	}
	return PM_OK;
}

int
pm_x25519_base(unsigned char out[32], const unsigned char scalar[32])
{
	unsigned char nine[32];

	memset(nine, 0, sizeof nine);
	nine[0] = 9;
	return pm_x25519(out, scalar, nine);
}
