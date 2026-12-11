/*
 * Random numbers for TLS: platform entropy mixed with a saved seed
 * through HMAC-DRBG (SHA-256). The seed is replaced after each use so
 * the same output never comes out twice, even with weak entropy.
 */
#ifndef PM_RAND_H
#define PM_RAND_H

#include "bearssl.h"

#define PM_SEED_LEN     32
#define PM_ENTROPY_LEN  64

typedef struct {
	br_hmac_drbg_context drbg;
	int ready;
} pm_rand;

/* Load the seed, gather entropy, mix them and save a new seed. */
int pm_rand_init(pm_rand *r);

/*
 * Mix a seed and entropy into a fresh DRBG. pm_rand_init uses this;
 * tests call it directly. Returns PM_ERR_RANDOM if both are empty.
 */
int pm_rand_mix(pm_rand *r, const unsigned char *seed, unsigned long seed_len,
	const unsigned char *ent, unsigned long ent_len);

/* Add fresh platform entropy to the state. */
void pm_rand_stir(pm_rand *r);

void pm_rand_bytes(pm_rand *r, void *out, unsigned long len);

/* Write a new seed from the DRBG and save it. */
int pm_rand_save_seed(pm_rand *r);

/* Stir, give the engine 32 bytes, then save a new seed. */
int pm_rand_inject(pm_rand *r, br_ssl_engine_context *eng);

#endif
