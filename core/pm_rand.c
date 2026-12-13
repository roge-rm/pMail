#include <string.h>

#include "pm_rand.h"
#include "pm_plat.h"
#include "mbedtls/sha256.h"

/* Wipe a buffer so seed material doesn't linger on the stack. */
static void
wipe(void *p, unsigned long len)
{
	volatile unsigned char *v;

	v = (volatile unsigned char *)p;
	while (len -- > 0) {
		*v ++ = 0;
	}
}

/*
 * The DRBG's entropy source. The first call (seeding) takes the hashed
 * seed and entropy from pm_rand_mix; any later reseed takes fresh
 * platform entropy, hashed down to what's asked.
 */
static int
entropy_cb(void *p, unsigned char *out, size_t len)
{
	pm_rand *r;
	unsigned char ent[PM_ENTROPY_LEN];
	unsigned char h[32];
	unsigned long en;

	r = (pm_rand *)p;
	if (len > sizeof h) {
		return MBEDTLS_ERR_CTR_DRBG_ENTROPY_SOURCE_FAILED;
	}
	if (r->has_pending) {
		memcpy(out, r->pending, len);
		wipe(r->pending, sizeof r->pending);
		r->has_pending = 0;
		return 0;
	}
	en = pm_plat_entropy(ent, sizeof ent);
	if (en > sizeof ent) {
		en = sizeof ent;
	}
	mbedtls_sha256(ent, (size_t)en, h, 0);
	memcpy(out, h, len);
	wipe(ent, sizeof ent);
	wipe(h, sizeof h);
	return 0;
}

int
pm_rand_mix(pm_rand *r, const unsigned char *seed, unsigned long seed_len,
	const unsigned char *ent, unsigned long ent_len)
{
	static const char tag[] = "pMail rand v2";
	mbedtls_sha256_context sha;
	int ret;

	r->ready = 0;
	if (seed_len == 0 && ent_len == 0) {
		return PM_ERR_RANDOM;
	}
	mbedtls_sha256_init(&sha);
	mbedtls_sha256_starts(&sha, 0);
	if (seed_len > 0) {
		mbedtls_sha256_update(&sha, seed, (size_t)seed_len);
	}
	if (ent_len > 0) {
		mbedtls_sha256_update(&sha, ent, (size_t)ent_len);
	}
	mbedtls_sha256_finish(&sha, r->pending);
	mbedtls_sha256_free(&sha);
	r->has_pending = 1;

	mbedtls_ctr_drbg_init(&r->drbg);
	mbedtls_ctr_drbg_set_entropy_len(&r->drbg, sizeof r->pending);
	mbedtls_ctr_drbg_set_nonce_len(&r->drbg, 0);
	ret = mbedtls_ctr_drbg_seed(&r->drbg, entropy_cb, r,
		(const unsigned char *)tag, sizeof tag - 1);
	wipe(r->pending, sizeof r->pending);
	r->has_pending = 0;
	if (ret != 0) {
		return PM_ERR_RANDOM;
	}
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
	wipe(seed, sizeof seed);
	wipe(ent, sizeof ent);
	if (err != PM_OK) {
		return err;
	}
	return pm_rand_save_seed(r);
}

void
pm_rand_stir(pm_rand *r)
{
	unsigned char ent[PM_ENTROPY_LEN];
	unsigned long en;

	en = pm_plat_entropy(ent, sizeof ent);
	if (en > sizeof ent) {
		en = sizeof ent;
	}
	if (en > 0) {
		mbedtls_ctr_drbg_update(&r->drbg, ent, (size_t)en);
	}
	wipe(ent, sizeof ent);
}

void
pm_rand_bytes(pm_rand *r, void *out, unsigned long len)
{
	unsigned char *p;
	size_t n;

	/* At most MBEDTLS_CTR_DRBG_MAX_REQUEST bytes a call. */
	p = (unsigned char *)out;
	while (len > 0) {
		n = len > 1024 ? 1024 : (size_t)len;
		mbedtls_ctr_drbg_random(&r->drbg, p, n);
		p += n;
		len -= n;
	}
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
	wipe(seed, sizeof seed);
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
