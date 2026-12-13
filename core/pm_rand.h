/*
 * Random numbers for TLS: platform entropy mixed with a saved seed
 * into a ChaCha20 key. Each call takes its output and the next key from
 * one keystream and drops the old key, so earlier output can't be
 * worked out from the state. The seed is replaced after each use so the
 * same output never comes out twice, even with weak entropy.
 */
#ifndef PM_RAND_H
#define PM_RAND_H

#include <stddef.h>

#define PM_SEED_LEN     32
#define PM_ENTROPY_LEN  64

typedef struct pm_rand {
	unsigned char key[32];
	int ready;
} pm_rand;

/* Load the seed, gather entropy, mix them and save a new seed. */
int pm_rand_init(pm_rand *r);

/*
 * Mix a seed and entropy into a fresh key. pm_rand_init uses this;
 * tests call it directly. Returns PM_ERR_RANDOM if both are empty.
 */
int pm_rand_mix(pm_rand *r, const unsigned char *seed, unsigned long seed_len,
	const unsigned char *ent, unsigned long ent_len);

/* Add fresh platform entropy to the state. */
void pm_rand_stir(pm_rand *r);

/* Fills len bytes; all zero if the state was never seeded. */
void pm_rand_bytes(pm_rand *r, void *out, unsigned long len);

/* Write a new seed from the generator and save it. */
int pm_rand_save_seed(pm_rand *r);

/* Before a TLS connect: stir, then save a new seed. */
int pm_rand_refresh(pm_rand *r);

/* mbedTLS's f_rng: fills out from the pm_rand p. Returns 0. */
int pm_rand_fill(void *p, unsigned char *out, size_t len);

#endif
