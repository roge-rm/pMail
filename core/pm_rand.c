#include <string.h>

#include "pm_rand.h"
#include "pm_plat.h"
#include "pm_crypto.h"

/* The key from a tag, then each input with its length in front. */
static void
derive(unsigned char key[32], const char *tag,
	const unsigned char *a, unsigned long alen,
	const unsigned char *b, unsigned long blen)
{
	pm_sha256 sha;
	unsigned char n[4];

	pm_sha256_init(&sha);
	pm_sha256_update(&sha, tag, strlen(tag));
	n[0] = (unsigned char)(alen >> 24);
	n[1] = (unsigned char)(alen >> 16);
	n[2] = (unsigned char)(alen >> 8);
	n[3] = (unsigned char)alen;
	pm_sha256_update(&sha, n, 4);
	pm_sha256_update(&sha, a, alen);
	n[0] = (unsigned char)(blen >> 24);
	n[1] = (unsigned char)(blen >> 16);
	n[2] = (unsigned char)(blen >> 8);
	n[3] = (unsigned char)blen;
	pm_sha256_update(&sha, n, 4);
	pm_sha256_update(&sha, b, blen);
	pm_sha256_final(&sha, key);
}

int
pm_rand_mix(pm_rand *r, const unsigned char *seed, unsigned long seed_len,
	const unsigned char *ent, unsigned long ent_len)
{
	r->ready = 0;
	if (seed_len == 0 && ent_len == 0) {
		return PM_ERR_RANDOM;
	}
	derive(r->key, "pMail rand v3", seed, seed_len, ent, ent_len);
	r->ready = 1;
	return PM_OK;
}

int
pm_rand_init(pm_rand *r)
{
	unsigned char seed[PM_SEED_LEN];
	unsigned char ent[PM_ENTROPY_LEN];
	unsigned long sn, en;
	int err;

	sn = pm_plat_seed_load(seed, sizeof seed);
	if (sn > sizeof seed) {
		sn = 0;
	}
	en = pm_plat_entropy(ent, sizeof ent);
	if (en > sizeof ent) {
		en = sizeof ent;
	}
	err = pm_rand_mix(r, seed, sn, ent, en);
	pm_wipe(seed, sizeof seed);
	pm_wipe(ent, sizeof ent);
	if (err != PM_OK) {
		return err;
	}
	return pm_rand_save_seed(r);
}

void
pm_rand_stir(pm_rand *r)
{
	unsigned char ent[PM_ENTROPY_LEN];
	unsigned char old[32];
	unsigned long en;

	en = pm_plat_entropy(ent, sizeof ent);
	if (en > sizeof ent) {
		en = sizeof ent;
	}
	if (en > 0) {
		memcpy(old, r->key, sizeof old);
		derive(r->key, "pMail stir v3", old, sizeof old, ent, en);
		pm_wipe(old, sizeof old);
	}
	pm_wipe(ent, sizeof ent);
}

void
pm_rand_bytes(pm_rand *r, void *out, unsigned long len)
{
	static const unsigned char nonce[12] = { 0 };
	unsigned char blk[64];
	unsigned char *p;
	unsigned long n;

	p = (unsigned char *)out;
	if (!r->ready) {
		memset(p, 0, len);
		return;
	}
	/* Block 0 is the next key and the first 32 bytes; the rest follows. */
	pm_chacha20_block(r->key, 0, nonce, blk);
	n = len < 32 ? len : 32;
	memcpy(p, blk + 32, n);
	if (len > n) {
		memset(p + n, 0, len - n);
		pm_chacha20_xor(r->key, 1, nonce, p + n, p + n, len - n);
	}
	memcpy(r->key, blk, 32);
	pm_wipe(blk, sizeof blk);
}

int
pm_rand_fill(void *p, unsigned char *out, size_t len)
{
	pm_rand_bytes((pm_rand *)p, out, (unsigned long)len);
	return 0;
}

int
pm_rand_save_seed(pm_rand *r)
{
	unsigned char seed[PM_SEED_LEN];
	int err;

	pm_rand_bytes(r, seed, sizeof seed);
	err = pm_plat_seed_save(seed, sizeof seed);
	pm_wipe(seed, sizeof seed);
	return err;
}

int
pm_rand_refresh(pm_rand *r)
{
	if (!r->ready) {
		return PM_ERR_RANDOM;
	}
	pm_rand_stir(r);
	return pm_rand_save_seed(r);
}
