/* Offline tests for core/: random seed mixing, error mapping, trust anchors. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_tls.h"
#include "pm_plat.h"
#include "trust_anchors.h"

extern unsigned long pm_host_fake_time;

static int failures;

/* Seed file used by the tests, removed after. */
static const char seed_file[] = "build/host/test-seed.bin";

#define CHECK(cond) check((cond), #cond, __LINE__)

static void
check(int ok, const char *what, int line)
{
	if (!ok) {
		printf("FAIL line %d: %s\n", line, what);
		failures ++;
	}
}

static void
test_rand_mix(void)
{
	static const unsigned char seed[4] = { 1, 2, 3, 4 };
	static const unsigned char ent1[4] = { 5, 6, 7, 8 };
	static const unsigned char ent2[4] = { 5, 6, 7, 9 };
	pm_rand a, b;
	unsigned char x[16], y[16];

	CHECK(pm_rand_mix(&a, NULL, 0, NULL, 0) == PM_ERR_RANDOM);

	/* Same inputs give the same stream. */
	CHECK(pm_rand_mix(&a, seed, 4, ent1, 4) == PM_OK);
	CHECK(pm_rand_mix(&b, seed, 4, ent1, 4) == PM_OK);
	pm_rand_bytes(&a, x, sizeof x);
	pm_rand_bytes(&b, y, sizeof y);
	CHECK(memcmp(x, y, sizeof x) == 0);

	/* Next output differs from the first. */
	pm_rand_bytes(&a, y, sizeof y);
	CHECK(memcmp(x, y, sizeof x) != 0);

	/* One bit of entropy changes everything. */
	CHECK(pm_rand_mix(&b, seed, 4, ent2, 4) == PM_OK);
	pm_rand_bytes(&b, y, sizeof y);
	CHECK(memcmp(x, y, sizeof x) != 0);

	/* Seed alone or entropy alone is enough. */
	CHECK(pm_rand_mix(&a, seed, 4, NULL, 0) == PM_OK);
	CHECK(pm_rand_mix(&a, NULL, 0, ent1, 4) == PM_OK);
}

static unsigned long
load_seed(unsigned char *buf)
{
	return pm_plat_seed_load(buf, PM_SEED_LEN);
}

static void
test_seed_round_trip(void)
{
	pm_rand r;
	br_ssl_client_context cc;
	unsigned char s1[PM_SEED_LEN], s2[PM_SEED_LEN], s3[PM_SEED_LEN];
	pm_rand r2;
	unsigned char x[16], y[16];

	remove(seed_file);
	CHECK(load_seed(s1) == 0);

	/* First run: no seed, entropy only; a seed gets saved. */
	CHECK(pm_rand_init(&r) == PM_OK);
	CHECK(load_seed(s1) == PM_SEED_LEN);

	/* Each injection replaces the seed. */
	br_ssl_client_zero(&cc);
	br_ssl_engine_set_hash(&cc.eng, br_sha256_ID, &br_sha256_vtable);
	CHECK(pm_rand_inject(&r, &cc.eng) == PM_OK);
	CHECK(cc.eng.rng_init_done == 2);
	CHECK(load_seed(s2) == PM_SEED_LEN);
	CHECK(memcmp(s1, s2, PM_SEED_LEN) != 0);

	/* A later start reads the saved seed and saves a new one. */
	CHECK(pm_rand_init(&r2) == PM_OK);
	CHECK(load_seed(s3) == PM_SEED_LEN);
	CHECK(memcmp(s2, s3, PM_SEED_LEN) != 0);

	/* Saved seed feeds the mix: same seed, same entropy, same output. */
	CHECK(pm_rand_mix(&r, s3, PM_SEED_LEN, NULL, 0) == PM_OK);
	CHECK(pm_rand_mix(&r2, s3, PM_SEED_LEN, NULL, 0) == PM_OK);
	pm_rand_bytes(&r, x, sizeof x);
	pm_rand_bytes(&r2, y, sizeof y);
	CHECK(memcmp(x, y, sizeof x) == 0);

	remove(seed_file);
}

static void
test_error_map(void)
{
	unsigned long now, past;

	now = PM_BUILD_TIME + 86400UL;
	past = PM_BUILD_TIME - 86400UL;

	CHECK(pm_tls_map_error(BR_ERR_OK, PM_OK, now) == PM_OK);
	CHECK(pm_tls_map_error(BR_ERR_OK, PM_ERR_TIMEOUT, now) == PM_ERR_TIMEOUT);
	CHECK(pm_tls_map_error(BR_ERR_IO, PM_OK, now) == PM_ERR_LOST);
	CHECK(pm_tls_map_error(BR_ERR_IO, PM_ERR_TIMEOUT, now) == PM_ERR_TIMEOUT);
	CHECK(pm_tls_map_error(BR_ERR_X509_NOT_TRUSTED, PM_OK, now) == PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(BR_ERR_X509_BAD_SERVER_NAME, PM_OK, now) == PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(BR_ERR_X509_EXPIRED, PM_OK, now) == PM_ERR_CERTDATE);
	CHECK(pm_tls_map_error(BR_ERR_X509_EXPIRED, PM_OK, past) == PM_ERR_CLOCK);
	CHECK(pm_tls_map_error(BR_ERR_X509_NOT_TRUSTED, PM_OK, past) == PM_ERR_CLOCK);
	CHECK(pm_tls_map_error(BR_ERR_BAD_HANDSHAKE, PM_OK, now) == PM_ERR_TLS);
	CHECK(pm_tls_map_error(BR_ERR_RECV_FATAL_ALERT + 40, PM_OK, now) == PM_ERR_TLS);

	CHECK(strcmp(pm_err_text(PM_ERR_BADCERT), "Bad certificate") == 0);
	CHECK(strcmp(pm_err_text(PM_ERR_CLOCK), "Clock wrong, set the date") == 0);
	CHECK(strcmp(pm_err_text(PM_ERR_LOST), "Connection lost") == 0);
	CHECK(strcmp(pm_err_text(PM_ERR_TIMEOUT), "Timed out") == 0);
}

static void
test_clock_before_build(void)
{
	static unsigned char buf[PM_TLS_BUFSIZE];
	pm_tls t;
	pm_rand r;
	static const unsigned char ent[4] = { 1, 2, 3, 4 };

	/* Fails before touching the network. */
	pm_host_fake_time = PM_BUILD_TIME - 3600UL;
	pm_rand_mix(&r, NULL, 0, ent, 4);
	pm_tls_init(&t, buf, sizeof buf);
	CHECK(pm_tls_open(&t, &r, "imap.gmail.com", 993, NULL, 1000)
		== PM_ERR_CLOCK);
	pm_host_fake_time = 0;
}

static void
test_trust_anchors(void)
{
	const br_x509_trust_anchor *ta;
	size_t num, i;
	int rsa, ec;

	ta = pm_trust_anchors(&num);
	CHECK(num == 5);
	rsa = ec = 0;
	for (i = 0; i < num; i ++) {
		CHECK(ta[i].dn.len > 0);
		CHECK(ta[i].flags == BR_X509_TA_CA);
		if (ta[i].pkey.key_type == BR_KEYTYPE_RSA) {
			CHECK(ta[i].pkey.key.rsa.nlen >= 256);
			rsa ++;
		} else if (ta[i].pkey.key_type == BR_KEYTYPE_EC) {
			CHECK(ta[i].pkey.key.ec.curve == BR_EC_secp384r1);
			CHECK(ta[i].pkey.key.ec.qlen == 97);
			ec ++;
		}
	}
	/* R1, R2 and GlobalSign are RSA; R3 and R4 are P-384. */
	CHECK(rsa == 3);
	CHECK(ec == 2);
}

int
main(void)
{
	setenv("PM_SEED_FILE", seed_file, 1);
	test_rand_mix();
	test_seed_round_trip();
	test_error_map();
	test_clock_before_build();
	test_trust_anchors();
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all core tests passed\n");
	return 0;
}
