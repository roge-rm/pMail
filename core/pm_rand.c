#include <string.h>

#include "pm_rand.h"
#include "pm_plat.h"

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

int
pm_rand_mix(pm_rand *r, const unsigned char *seed, unsigned long seed_len,
	const unsigned char *ent, unsigned long ent_len)
{
	static const char tag[] = "pMail rand v1";

	r->ready = 0;
	if (seed_len == 0 && ent_len == 0) {
		return PM_ERR_RANDOM;
	}
	br_hmac_drbg_init(&r->drbg, &br_sha256_vtable, tag, sizeof tag - 1);
	if (seed_len > 0) {
		br_hmac_drbg_update(&r->drbg, seed, (size_t)seed_len);
	}
	if (ent_len > 0) {
		br_hmac_drbg_update(&r->drbg, ent, (size_t)ent_len);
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
		br_hmac_drbg_update(&r->drbg, ent, (size_t)en);
	}
	wipe(ent, sizeof ent);
}

void
pm_rand_bytes(pm_rand *r, void *out, unsigned long len)
{
	br_hmac_drbg_generate(&r->drbg, out, (size_t)len);
}

int
pm_rand_save_seed(pm_rand *r)
{
	unsigned char seed[PM_SEED_LEN];
	int err;

	br_hmac_drbg_generate(&r->drbg, seed, sizeof seed);
	err = pm_plat_seed_save(seed, sizeof seed);
	wipe(seed, sizeof seed);
	return err;
}

int
pm_rand_inject(pm_rand *r, br_ssl_engine_context *eng)
{
	unsigned char buf[32];

	if (!r->ready) {
		return PM_ERR_RANDOM;
	}
	pm_rand_stir(r);
	br_hmac_drbg_generate(&r->drbg, buf, sizeof buf);
	br_ssl_engine_inject_entropy(eng, buf, sizeof buf);
	wipe(buf, sizeof buf);
	return pm_rand_save_seed(r);
}
