/* ChaCha20, Poly1305 and the ChaCha20-Poly1305 AEAD (RFC 8439). */
#include <string.h>

#include "pm_crypto.h"

#define ROL(x, n)  (((x) << (n)) | ((x) >> (32 - (n))))

#define QR(a, b, c, d) \
	a += b; d ^= a; d = ROL(d, 16); \
	c += d; b ^= c; b = ROL(b, 12); \
	a += b; d ^= a; d = ROL(d, 8); \
	c += d; b ^= c; b = ROL(b, 7)

static pm_u32
le32(const unsigned char *p)
{
	return (pm_u32)p[0] | ((pm_u32)p[1] << 8) | ((pm_u32)p[2] << 16)
		| ((pm_u32)p[3] << 24);
}

static void
put_le32(unsigned char *p, pm_u32 v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

static const unsigned char zero64[64] = { 0 };

static void
chacha_state(pm_u32 s[16], const unsigned char key[32], pm_u32 counter,
	const unsigned char nonce[12])
{
	int i;

	s[0] = 0x61707865UL; s[1] = 0x3320646eUL;
	s[2] = 0x79622d32UL; s[3] = 0x6b206574UL;
	for (i = 0; i < 8; i ++) {
		s[4 + i] = le32(key + 4 * i);
	}
	s[12] = counter;
	for (i = 0; i < 3; i ++) {
		s[13 + i] = le32(nonce + 4 * i);
	}
}

#ifdef PM_ASM_68K
/* palm/pm_crypto68k.s: the same as chacha_xor64 below. */
void pm_chacha20_68k(const pm_u32 st[16], unsigned char *out,
	const unsigned char *in);
#define chacha_xor64 pm_chacha20_68k
#else
/* out = in XOR the block of state s, 64 bytes; out may be in. */
static void
chacha_xor64(const pm_u32 s[16], unsigned char *out, const unsigned char *in)
{
	pm_u32 x[16];
	unsigned char ks[4];
	int i, j;

	memcpy(x, s, sizeof x);
	for (i = 0; i < 10; i ++) {
		QR(x[0], x[4], x[8], x[12]);
		QR(x[1], x[5], x[9], x[13]);
		QR(x[2], x[6], x[10], x[14]);
		QR(x[3], x[7], x[11], x[15]);
		QR(x[0], x[5], x[10], x[15]);
		QR(x[1], x[6], x[11], x[12]);
		QR(x[2], x[7], x[8], x[13]);
		QR(x[3], x[4], x[9], x[14]);
	}
	for (i = 0; i < 16; i ++) {
		put_le32(ks, x[i] + s[i]);
		for (j = 0; j < 4; j ++) {
			out[4 * i + j] = (unsigned char)(in[4 * i + j] ^ ks[j]);
		}
	}
	pm_wipe(x, sizeof x);
	pm_wipe(ks, sizeof ks);
}
#endif

void
pm_chacha20_block(const unsigned char key[32], pm_u32 counter,
	const unsigned char nonce[12], unsigned char out[64])
{
	pm_u32 s[16];

	chacha_state(s, key, counter, nonce);
	chacha_xor64(s, out, zero64);
	pm_wipe(s, sizeof s);
}

void
pm_chacha20_xor(const unsigned char key[32], pm_u32 counter,
	const unsigned char nonce[12], const unsigned char *data,
	unsigned char *out, unsigned long len)
{
	pm_u32 s[16];
	unsigned char ks[64];
	unsigned long i;

	chacha_state(s, key, counter, nonce);
	while (len >= 64) {
		chacha_xor64(s, out, data);
		s[12] ++;
		data += 64;
		out += 64;
		len -= 64;
	}
	if (len > 0) {
		chacha_xor64(s, ks, zero64);
		for (i = 0; i < len; i ++) {
			out[i] = (unsigned char)(data[i] ^ ks[i]);
		}
		pm_wipe(ks, sizeof ks);
	}
	pm_wipe(s, sizeof s);
}

/*
 * Poly1305 with ten 13-bit limbs, so every product is a 16x16 multiply
 * (MULU.W on the 68000) and a column sum of five fits 32 bits.
 */
#define MUL16(x, y)  ((pm_u32)(unsigned short)(x) * (pm_u32)(unsigned short)(y))

static pm_u32
le16(const unsigned char *p)
{
	return (pm_u32)p[0] | ((pm_u32)p[1] << 8);
}

/* Split 16 bytes into ten 13-bit limbs; hibit goes in at bit 128. */
static void
limbs(unsigned short *l, const unsigned char *m, unsigned int hibit)
{
	pm_u32 t0, t1, t2, t3, t4, t5, t6, t7;

	t0 = le16(m); t1 = le16(m + 2); t2 = le16(m + 4); t3 = le16(m + 6);
	t4 = le16(m + 8); t5 = le16(m + 10); t6 = le16(m + 12); t7 = le16(m + 14);
	l[0] = (unsigned short)(t0 & 0x1fff);
	l[1] = (unsigned short)(((t0 >> 13) | (t1 << 3)) & 0x1fff);
	l[2] = (unsigned short)(((t1 >> 10) | (t2 << 6)) & 0x1fff);
	l[3] = (unsigned short)(((t2 >> 7) | (t3 << 9)) & 0x1fff);
	l[4] = (unsigned short)(((t3 >> 4) | (t4 << 12)) & 0x1fff);
	l[5] = (unsigned short)((t4 >> 1) & 0x1fff);
	l[6] = (unsigned short)(((t4 >> 14) | (t5 << 2)) & 0x1fff);
	l[7] = (unsigned short)(((t5 >> 11) | (t6 << 5)) & 0x1fff);
	l[8] = (unsigned short)(((t6 >> 8) | (t7 << 8)) & 0x1fff);
	l[9] = (unsigned short)((t7 >> 5) | hibit);
}

void
pm_poly1305_init(pm_poly1305 *c, const unsigned char key[32])
{
	unsigned char r[16];
	int i;

	memcpy(r, key, 16);
	r[3] &= 15; r[7] &= 15; r[11] &= 15; r[15] &= 15;
	r[4] &= 252; r[8] &= 252; r[12] &= 252;
	limbs(c->s + 9, r, 0);
	for (i = 0; i < 9; i ++) {
		c->s[i] = (unsigned short)(5 * c->s[i + 10]);
	}
	for (i = 0; i < 10; i ++) {
		c->h[i] = 0;
	}
	for (i = 0; i < 8; i ++) {
		c->pad[i] = le16(key + 16 + 2 * i);
	}
	c->used = 0;
	pm_wipe(r, sizeof r);
}

#ifdef PM_ASM_68K
/* palm/pm_crypto68k.s: poly_block below for n blocks; it reads s at 0 and h at 38. */
void pm_poly1305_68k(pm_poly1305 *c, const unsigned char *m, unsigned long n,
	unsigned int hibit);
typedef char pm_poly1305_h_at_38[sizeof(unsigned short) == 2
	&& (unsigned long)&((pm_poly1305 *)0)->h == 38 ? 1 : -1];
#define poly_blocks pm_poly1305_68k
#else
/*
 * h = (h + block) * r mod 2^130 - 5. Limbs of h + block are under 2^14
 * and of 5 r under 2^16, so five products add up to under 2^32; each
 * column carries after its first five.
 */
static void
poly_block(pm_poly1305 *c, const unsigned char *m, unsigned int hibit)
{
	unsigned short a[10];
	const unsigned short *s;
	pm_u32 d, carry;
	int i;

	limbs(a, m, hibit);
	for (i = 0; i < 10; i ++) {
		a[i] = (unsigned short)(a[i] + c->h[i]);
	}
	carry = 0;
	for (i = 0; i < 10; i ++) {
		s = c->s + 9 + i;
		d = carry + MUL16(a[0], s[0]) + MUL16(a[1], s[-1])
			+ MUL16(a[2], s[-2]) + MUL16(a[3], s[-3]) + MUL16(a[4], s[-4]);
		carry = d >> 13;
		d = (d & 0x1fff) + MUL16(a[5], s[-5]) + MUL16(a[6], s[-6])
			+ MUL16(a[7], s[-7]) + MUL16(a[8], s[-8]) + MUL16(a[9], s[-9]);
		carry += d >> 13;
		c->h[i] = (unsigned short)(d & 0x1fff);
	}
	d = c->h[0] + carry * 5;
	c->h[0] = (unsigned short)(d & 0x1fff);
	c->h[1] = (unsigned short)(c->h[1] + (d >> 13));
	pm_wipe(a, sizeof a);
}

static void
poly_blocks(pm_poly1305 *c, const unsigned char *m, unsigned long n,
	unsigned int hibit)
{
	while (n -- > 0) {
		poly_block(c, m, hibit);
		m += 16;
	}
}
#endif

void
pm_poly1305_update(pm_poly1305 *c, const void *data, unsigned long len)
{
	const unsigned char *p;
	unsigned int n;

	p = (const unsigned char *)data;
	while (len > 0) {
		if (c->used == 0 && len >= 16) {
			n = (unsigned int)(len >> 4);
			poly_blocks(c, p, n, 1U << 11);
			p += 16 * (unsigned long)n;
			len -= 16 * (unsigned long)n;
			continue;
		}
		n = 16 - c->used;
		if (n > len) {
			n = (unsigned int)len;
		}
		memcpy(c->buf + c->used, p, n);
		c->used += n;
		p += n;
		len -= n;
		if (c->used == 16) {
			poly_blocks(c, c->buf, 1, 1U << 11);
			c->used = 0;
		}
	}
}

void
pm_poly1305_final(pm_poly1305 *c, unsigned char tag[16])
{
	pm_u32 h[10], g[10], mask, carry, f, w[8];
	int i;

	if (c->used > 0) {
		c->buf[c->used] = 1;
		memset(c->buf + c->used + 1, 0, 15 - c->used);
		poly_blocks(c, c->buf, 1, 0);
	}
	for (i = 0; i < 10; i ++) {
		h[i] = c->h[i];
	}
	/* Carry all the way round. */
	carry = h[1] >> 13;
	h[1] &= 0x1fff;
	for (i = 2; i < 10; i ++) {
		h[i] += carry;
		carry = h[i] >> 13;
		h[i] &= 0x1fff;
	}
	h[0] += carry * 5;
	carry = h[0] >> 13;
	h[0] &= 0x1fff;
	h[1] += carry;
	carry = h[1] >> 13;
	h[1] &= 0x1fff;
	h[2] += carry;
	/* g = h + 5 - 2^130; use g if that didn't go negative. */
	g[0] = h[0] + 5;
	carry = g[0] >> 13;
	g[0] &= 0x1fff;
	for (i = 1; i < 9; i ++) {
		g[i] = h[i] + carry;
		carry = g[i] >> 13;
		g[i] &= 0x1fff;
	}
	/* Limb 9 keeps its carry so the subtraction can come out non-negative. */
	g[9] = h[9] + carry - (1UL << 13);
	mask = (g[9] >> 31) - 1;
	for (i = 0; i < 10; i ++) {
		h[i] = (h[i] & ~mask) | (g[i] & mask);
	}
	w[0] = h[0] | (h[1] << 13);
	w[1] = (h[1] >> 3) | (h[2] << 10);
	w[2] = (h[2] >> 6) | (h[3] << 7);
	w[3] = (h[3] >> 9) | (h[4] << 4);
	w[4] = (h[4] >> 12) | (h[5] << 1) | (h[6] << 14);
	w[5] = (h[6] >> 2) | (h[7] << 11);
	w[6] = (h[7] >> 5) | (h[8] << 8);
	w[7] = (h[8] >> 8) | (h[9] << 5);
	f = 0;
	for (i = 0; i < 8; i ++) {
		f = (w[i] & 0xffff) + c->pad[i] + (f >> 16);
		tag[2 * i] = (unsigned char)f;
		tag[2 * i + 1] = (unsigned char)(f >> 8);
	}
	pm_wipe(c, sizeof *c);
	pm_wipe(h, sizeof h);
	pm_wipe(g, sizeof g);
}

/* The tag over aad, ciphertext and their lengths. */
static void
aead_tag(const unsigned char key[32], const unsigned char nonce[12],
	const unsigned char *aad, unsigned long aadlen,
	const unsigned char *ct, unsigned long len, unsigned char tag[16])
{
	static const unsigned char zeros[16] = { 0 };
	unsigned char pk[64], lens[16];
	pm_poly1305 p;

	pm_chacha20_block(key, 0, nonce, pk);
	pm_poly1305_init(&p, pk);
	pm_wipe(pk, sizeof pk);
	pm_poly1305_update(&p, aad, aadlen);
	pm_poly1305_update(&p, zeros, (16 - (aadlen & 15)) & 15);
	pm_poly1305_update(&p, ct, len);
	pm_poly1305_update(&p, zeros, (16 - (len & 15)) & 15);
	memset(lens, 0, sizeof lens);
	put_le32(lens, (pm_u32)aadlen);
	put_le32(lens + 8, (pm_u32)len);
	pm_poly1305_update(&p, lens, 16);
	pm_poly1305_final(&p, tag);
}

void
pm_aead_seal(const unsigned char key[32], const unsigned char nonce[12],
	const unsigned char *aad, unsigned long aadlen, unsigned char *data,
	unsigned long len, unsigned char tag[16])
{
	pm_chacha20_xor(key, 1, nonce, data, data, len);
	aead_tag(key, nonce, aad, aadlen, data, len, tag);
}

int
pm_aead_open(const unsigned char key[32], const unsigned char nonce[12],
	const unsigned char *aad, unsigned long aadlen, unsigned char *data,
	unsigned long len, const unsigned char tag[16])
{
	unsigned char mine[16];
	int ok;

	aead_tag(key, nonce, aad, aadlen, data, len, mine);
	ok = pm_ct_equal(mine, tag, 16);
	pm_wipe(mine, sizeof mine);
	if (!ok) {
		return PM_ERR_TLS;
	}
	pm_chacha20_xor(key, 1, nonce, data, data, len);
	return PM_OK;
}
