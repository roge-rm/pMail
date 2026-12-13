/* SHA-256, HMAC-SHA256, HKDF and the TLS 1.3 label helpers. */
#include <string.h>

#include "pm_crypto.h"

typedef char pm_u32_is_32_bits[sizeof(pm_u32) == 4 ? 1 : -1];

void
pm_wipe(void *p, unsigned long len)
{
	volatile unsigned char *v;

	v = (volatile unsigned char *)p;
	while (len -- > 0) {
		*v ++ = 0;
	}
}

int
pm_ct_equal(const void *a, const void *b, unsigned long n)
{
	const unsigned char *x, *y;
	unsigned int d;

	x = (const unsigned char *)a;
	y = (const unsigned char *)b;
	d = 0;
	while (n -- > 0) {
		d |= (unsigned int)(*x ++ ^ *y ++);
	}
	return d == 0;
}

#ifdef PM_ASM_68K
/* palm/pm_crypto68k.s: the same as sha_block below. */
void pm_sha256_68k(pm_u32 st[8], const unsigned char block[64]);
#define sha_block pm_sha256_68k
#else
static const pm_u32 K[64] = {
	0x428a2f98UL, 0x71374491UL, 0xb5c0fbcfUL, 0xe9b5dba5UL,
	0x3956c25bUL, 0x59f111f1UL, 0x923f82a4UL, 0xab1c5ed5UL,
	0xd807aa98UL, 0x12835b01UL, 0x243185beUL, 0x550c7dc3UL,
	0x72be5d74UL, 0x80deb1feUL, 0x9bdc06a7UL, 0xc19bf174UL,
	0xe49b69c1UL, 0xefbe4786UL, 0x0fc19dc6UL, 0x240ca1ccUL,
	0x2de92c6fUL, 0x4a7484aaUL, 0x5cb0a9dcUL, 0x76f988daUL,
	0x983e5152UL, 0xa831c66dUL, 0xb00327c8UL, 0xbf597fc7UL,
	0xc6e00bf3UL, 0xd5a79147UL, 0x06ca6351UL, 0x14292967UL,
	0x27b70a85UL, 0x2e1b2138UL, 0x4d2c6dfcUL, 0x53380d13UL,
	0x650a7354UL, 0x766a0abbUL, 0x81c2c92eUL, 0x92722c85UL,
	0xa2bfe8a1UL, 0xa81a664bUL, 0xc24b8b70UL, 0xc76c51a3UL,
	0xd192e819UL, 0xd6990624UL, 0xf40e3585UL, 0x106aa070UL,
	0x19a4c116UL, 0x1e376c08UL, 0x2748774cUL, 0x34b0bcb5UL,
	0x391c0cb3UL, 0x4ed8aa4aUL, 0x5b9cca4fUL, 0x682e6ff3UL,
	0x748f82eeUL, 0x78a5636fUL, 0x84c87814UL, 0x8cc70208UL,
	0x90befffaUL, 0xa4506cebUL, 0xbef9a3f7UL, 0xc67178f2UL
};

#define ROR(x, n)  (((x) >> (n)) | ((x) << (32 - (n))))

static void
sha_block(pm_u32 *st, const unsigned char *p)
{
	pm_u32 w[16];
	pm_u32 a, b, c, d, e, f, g, h, t1, t2, s0, s1;
	int i;

	a = st[0]; b = st[1]; c = st[2]; d = st[3];
	e = st[4]; f = st[5]; g = st[6]; h = st[7];
	for (i = 0; i < 64; i ++) {
		if (i < 16) {
			w[i] = ((pm_u32)p[4 * i] << 24) | ((pm_u32)p[4 * i + 1] << 16)
				| ((pm_u32)p[4 * i + 2] << 8) | (pm_u32)p[4 * i + 3];
		} else {
			s0 = w[(i + 1) & 15];
			s0 = ROR(s0, 7) ^ ROR(s0, 18) ^ (s0 >> 3);
			s1 = w[(i + 14) & 15];
			s1 = ROR(s1, 17) ^ ROR(s1, 19) ^ (s1 >> 10);
			w[i & 15] += s0 + w[(i + 9) & 15] + s1;
		}
		t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25))
			+ ((e & f) ^ (~e & g)) + K[i] + w[i & 15];
		t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22))
			+ ((a & b) ^ (a & c) ^ (b & c));
		h = g; g = f; f = e; e = d + t1;
		d = c; c = b; b = a; a = t1 + t2;
	}
	st[0] += a; st[1] += b; st[2] += c; st[3] += d;
	st[4] += e; st[5] += f; st[6] += g; st[7] += h;
	pm_wipe(w, sizeof w);
}

#endif

void
pm_sha256_block(pm_u32 st[8], const unsigned char block[64])
{
	sha_block(st, block);
}

void
pm_sha256_init(pm_sha256 *c)
{
	c->h[0] = 0x6a09e667UL; c->h[1] = 0xbb67ae85UL;
	c->h[2] = 0x3c6ef372UL; c->h[3] = 0xa54ff53aUL;
	c->h[4] = 0x510e527fUL; c->h[5] = 0x9b05688cUL;
	c->h[6] = 0x1f83d9abUL; c->h[7] = 0x5be0cd19UL;
	c->total = 0;
	c->used = 0;
}

void
pm_sha256_update(pm_sha256 *c, const void *data, unsigned long len)
{
	const unsigned char *p;
	unsigned int n;

	p = (const unsigned char *)data;
	c->total += (pm_u32)len;
	while (len > 0) {
		n = 64 - c->used;
		if (n > len) {
			n = (unsigned int)len;
		}
		memcpy(c->buf + c->used, p, n);
		c->used += n;
		p += n;
		len -= n;
		if (c->used == 64) {
			sha_block(c->h, c->buf);
			c->used = 0;
		}
	}
}

void
pm_sha256_final(pm_sha256 *c, unsigned char out[32])
{
	pm_u32 hi, lo;
	unsigned char pad[72];
	unsigned int n, i;

	hi = c->total >> 29;
	lo = c->total << 3;
	n = c->used < 56 ? 56 - c->used : 120 - c->used;
	memset(pad, 0, sizeof pad);
	pad[0] = 0x80;
	pad[n] = (unsigned char)(hi >> 24);
	pad[n + 1] = (unsigned char)(hi >> 16);
	pad[n + 2] = (unsigned char)(hi >> 8);
	pad[n + 3] = (unsigned char)hi;
	pad[n + 4] = (unsigned char)(lo >> 24);
	pad[n + 5] = (unsigned char)(lo >> 16);
	pad[n + 6] = (unsigned char)(lo >> 8);
	pad[n + 7] = (unsigned char)lo;
	pm_sha256_update(c, pad, n + 8);
	for (i = 0; i < 8; i ++) {
		out[4 * i] = (unsigned char)(c->h[i] >> 24);
		out[4 * i + 1] = (unsigned char)(c->h[i] >> 16);
		out[4 * i + 2] = (unsigned char)(c->h[i] >> 8);
		out[4 * i + 3] = (unsigned char)c->h[i];
	}
	pm_wipe(c, sizeof *c);
}

void
pm_sha256_hash(const void *data, unsigned long len, unsigned char out[32])
{
	pm_sha256 c;

	pm_sha256_init(&c);
	pm_sha256_update(&c, data, len);
	pm_sha256_final(&c, out);
}

void
pm_hmac_init(pm_hmac *c, const void *key, unsigned long keylen)
{
	unsigned char k[64];
	unsigned int i;

	memset(k, 0, sizeof k);
	if (keylen > 64) {
		pm_sha256_hash(key, keylen, k);
	} else {
		memcpy(k, key, keylen);
	}
	for (i = 0; i < 64; i ++) {
		c->opad[i] = (unsigned char)(k[i] ^ 0x5c);
		k[i] ^= 0x36;
	}
	pm_sha256_init(&c->sha);
	pm_sha256_update(&c->sha, k, 64);
	pm_wipe(k, sizeof k);
}

void
pm_hmac_update(pm_hmac *c, const void *data, unsigned long len)
{
	pm_sha256_update(&c->sha, data, len);
}

void
pm_hmac_final(pm_hmac *c, unsigned char out[32])
{
	unsigned char in[32];

	pm_sha256_final(&c->sha, in);
	pm_sha256_init(&c->sha);
	pm_sha256_update(&c->sha, c->opad, 64);
	pm_sha256_update(&c->sha, in, 32);
	pm_sha256_final(&c->sha, out);
	pm_wipe(in, sizeof in);
	pm_wipe(c->opad, sizeof c->opad);
}

void
pm_hmac_sha256(const void *key, unsigned long keylen, const void *data,
	unsigned long len, unsigned char out[32])
{
	pm_hmac c;

	pm_hmac_init(&c, key, keylen);
	pm_hmac_update(&c, data, len);
	pm_hmac_final(&c, out);
}

void
pm_hkdf_extract(const void *salt, unsigned long saltlen,
	const void *ikm, unsigned long ikmlen, unsigned char prk[32])
{
	static const unsigned char zeros[32] = { 0 };

	if (saltlen == 0) {
		salt = zeros;
		saltlen = 32;
	}
	pm_hmac_sha256(salt, saltlen, ikm, ikmlen, prk);
}

int
pm_hkdf_expand(const unsigned char *prk, unsigned long prklen,
	const void *info, unsigned long infolen, unsigned char *out,
	unsigned long outlen)
{
	pm_hmac c;
	unsigned char t[32];
	unsigned char ctr;
	unsigned long n;

	if (outlen > 255UL * 32) {
		return PM_ERR_PARAM;
	}
	ctr = 0;
	n = 0;
	while (outlen > 0) {
		ctr ++;
		pm_hmac_init(&c, prk, prklen);
		if (ctr > 1) {
			pm_hmac_update(&c, t, 32);
		}
		pm_hmac_update(&c, info, infolen);
		pm_hmac_update(&c, &ctr, 1);
		pm_hmac_final(&c, t);
		n = outlen < 32 ? outlen : 32;
		memcpy(out, t, n);
		out += n;
		outlen -= n;
	}
	pm_wipe(t, sizeof t);
	return PM_OK;
}

int
pm_hkdf_expand_label(const unsigned char secret[32], const char *label,
	const unsigned char *context, unsigned long ctxlen, unsigned char *out,
	unsigned long outlen)
{
	unsigned char info[2 + 1 + 6 + 32 + 1 + 64];
	unsigned long ll, n;

	ll = strlen(label);
	if (ll > 32 || ctxlen > 64 || outlen > 0xffffUL) {
		return PM_ERR_PARAM;
	}
	n = 0;
	info[n ++] = (unsigned char)(outlen >> 8);
	info[n ++] = (unsigned char)outlen;
	info[n ++] = (unsigned char)(6 + ll);
	memcpy(info + n, "tls13 ", 6);
	n += 6;
	memcpy(info + n, label, ll);
	n += ll;
	info[n ++] = (unsigned char)ctxlen;
	if (ctxlen > 0) {
		memcpy(info + n, context, ctxlen);
		n += ctxlen;
	}
	return pm_hkdf_expand(secret, 32, info, n, out, outlen);
}

int
pm_derive_secret(const unsigned char secret[32], const char *label,
	const unsigned char hash[32], unsigned char out[32])
{
	return pm_hkdf_expand_label(secret, label, hash, 32, out, 32);
}
