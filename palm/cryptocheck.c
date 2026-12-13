/*
 * Crypto check for the 68k build, on with -DPM_CRYPTO_CHECK: seals,
 * opens and MACs a set of fixed inputs at launch and compares a SHA-256
 * of everything against the digest the host gets (tools/frond-run.py
 * --crypto computes it with Python's cryptography). Logs "Crypto check
 * ok" or "Crypto check FAILED".
 */
#ifdef PM_CRYPTO_CHECK

#include <PalmOS.h>
#include <string.h>
#include "plat_palm.h"
#include "applog.h"
#include "cryptocheck.h"
#include "pm_crypto.h"

/* SHA-256 of all the outputs below, from tools/frond-run.py --crypto. */
static const unsigned char want[32] = {
	0x4b, 0x1a, 0x90, 0x45, 0xe9, 0xa0, 0x6f, 0xa5,
	0x82, 0x7a, 0xe9, 0x31, 0x0e, 0xa5, 0x47, 0x05,
	0x5b, 0x00, 0x8b, 0xb9, 0xa8, 0x79, 0x1e, 0xbf,
	0x71, 0xcd, 0x6d, 0xab, 0x4f, 0xf9, 0xd4, 0xc7
};

static const unsigned short lens[] = {
	0, 1, 15, 16, 17, 31, 63, 64, 65, 127, 255, 256, 257, 1000, 4096
};

static void
fill(unsigned char *p, unsigned long n, unsigned int a, unsigned int b)
{
	unsigned long i;

	for (i = 0; i < n; i ++) {
		p[i] = (unsigned char)(i * a + b);
	}
}


void
cryptocheck_run(void)
{
	unsigned char key[32], nonce[12], aad[5], tag[16], got[32];
	unsigned char *buf;
	pm_sha256 h;
	pm_poly1305 p;
	unsigned int i;
	unsigned long n, k, step;
	int ok;

	buf = (unsigned char *)pm_palm_new(4096 + 64);
	if (buf == NULL) {
		applog("Crypto check: no memory");
		return;
	}
	ok = 1;
	pm_sha256_init(&h);
	for (i = 0; i < sizeof lens / sizeof lens[0]; i ++) {
		n = lens[i];
		fill(key, 32, 13, n);
		fill(nonce, 12, 1, n);
		fill(aad, 5, 5, n);
		/* AEAD seal, then open must give the text back. */
		fill(buf, n, 7, 3 * n);
		pm_aead_seal(key, nonce, aad, 5, buf, n, tag);
		pm_sha256_update(&h, buf, n);
		pm_sha256_update(&h, tag, 16);
		if (pm_aead_open(key, nonce, aad, 5, buf, n, tag) != PM_OK) {
			ok = 0;
		}
		fill(got, 32, 0, 0);
		for (k = 0; k < n; k ++) {
			got[0] |= (unsigned char)(buf[k] ^ (unsigned char)(k * 7 + 3 * n));
		}
		if (got[0] != 0) {
			ok = 0;
		}
		/* A wrong tag must fail and leave the text alone. */
		tag[i & 15] ^= 1;
		if (pm_aead_open(key, nonce, aad, 5, buf, n, tag) == PM_OK) {
			ok = 0;
		}
		/* ChaCha20 from counter 7. */
		pm_chacha20_xor(key, 7, nonce, buf, buf, n);
		pm_sha256_update(&h, buf, n);
		/* Poly1305 alone, fed in pieces of i + 1 bytes. */
		fill(buf, n, 11, i);
		pm_poly1305_init(&p, key);
		step = i + 1;
		for (k = 0; k < n; k += step) {
			pm_poly1305_update(&p, buf + k, n - k < step ? n - k : step);
		}
		pm_poly1305_final(&p, tag);
		pm_sha256_update(&h, tag, 16);
	}
	pm_sha256_final(&h, got);
	/* A block at an odd address gives the same as at an even one. */
	{
		pm_u32 st1[8], st2[8];

		fill(buf, 65, 9, 1);
		for (k = 0; k < 8; k ++) {
			st1[k] = st2[k] = (pm_u32)k * 0x9e3779b9UL;
		}
		pm_sha256_block(st1, buf + 1);
		memmove(buf, buf + 1, 64);
		pm_sha256_block(st2, buf);
		if (!pm_ct_equal(st1, st2, sizeof st1)) {
			ok = 0;
		}
	}
	if (!ok || !pm_ct_equal(got, want, 32)) {
		char s[80];

		/* %ld and %lx: int args are 32 bits here (-mnoshort). */
		StrPrintF(s, "Crypto check FAILED %ld %02lx%02lx%02lx%02lx", (long)ok,
			(unsigned long)got[0], (unsigned long)got[1], (unsigned long)got[2],
			(unsigned long)got[3]);
		applog(s);
	} else {
		applog("Crypto check ok");
	}
	MemPtrFree(buf);
}

#endif
