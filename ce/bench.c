/*
 * Timings for on-device TLS on Windows CE, run by pmtests.exe as "bench".
 * Each line is "bench: WHAT N ms" (or KB/s), with the time for one go.
 * X25519 (core's and mbedTLS's), a P-256 point multiply (an ECDHE key) and
 * ECDSA sign and verify, the signature checks on the built-in roots (RSA-4096
 * and ECDSA P-384), and SHA-256, ChaCha20-Poly1305 and AES-128-GCM speed.
 */
#include <stdio.h>
#include <string.h>

#include "pm_crypto.h"
#include "pm_plat.h"
#include "pm_rand.h"
#include "pm_tls.h"
#include "mbedtls/memory_buffer_alloc.h"
#include "mbedtls/ecp.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"

static unsigned char pool[96 * 1024];
static unsigned char data[16384];
static pm_rand rnd;
static int failures;

static void
fail(const char *what, int ret)
{
	printf("bench: FAIL %s (%d)\n", what, ret);
	failures++;
}

/* ms for n goes of what ran from t0, as "N ms" or "N.N ms". */
static void
report(const char *what, unsigned long t0, unsigned long n)
{
	unsigned long t = pm_plat_msec() - t0;

	if (t / n >= 100) {
		printf("bench: %s %lu ms\n", what, t / n);
	} else {
		printf("bench: %s %lu.%lu ms\n", what, t / n, (t * 10 / n) % 10);
	}
}

/* KB/s for bytes done since t0. */
static void
speed(const char *what, unsigned long t0, unsigned long bytes)
{
	unsigned long t = pm_plat_msec() - t0;

	printf("bench: %s %lu KB/s\n", what, t == 0 ? 0 : bytes / t * 1000 / 1024);
}

static void
x25519(void)
{
	unsigned char k[32], u[32], r[32];
	mbedtls_ecp_group grp;
	mbedtls_ecp_point P, R;
	mbedtls_mpi m;
	unsigned long t0;
	int i, ret;

	pm_rand_bytes(&rnd, k, 32);
	memset(u, 0, 32);
	u[0] = 9;
	t0 = pm_plat_msec();
	for (i = 0; i < 4; i++) {
		pm_x25519(r, k, u);
	}
	report("x25519 core", t0, 4);

	mbedtls_ecp_group_init(&grp);
	mbedtls_ecp_point_init(&P);
	mbedtls_ecp_point_init(&R);
	mbedtls_mpi_init(&m);
	ret = mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519);
	k[0] &= 248;
	k[31] &= 127;
	k[31] |= 64;
	if (ret == 0) {
		ret = mbedtls_mpi_read_binary_le(&m, k, 32);
	}
	if (ret == 0) {
		ret = mbedtls_ecp_point_read_binary(&grp, &P, u, 32);
	}
	t0 = pm_plat_msec();
	for (i = 0; ret == 0 && i < 2; i++) {
		ret = mbedtls_ecp_mul(&grp, &R, &m, &P, pm_rand_fill, &rnd);
	}
	if (ret != 0) {
		fail("x25519 mbedtls", ret);
	} else {
		report("x25519 mbedtls", t0, 2);
	}
	mbedtls_ecp_group_free(&grp);
	mbedtls_ecp_point_free(&P);
	mbedtls_ecp_point_free(&R);
	mbedtls_mpi_free(&m);
}

static void
p256(void)
{
	mbedtls_ecdsa_context key;
	mbedtls_mpi r, s;
	unsigned char hash[32];
	unsigned long t0;
	int ret;

	mbedtls_ecdsa_init(&key);
	mbedtls_mpi_init(&r);
	mbedtls_mpi_init(&s);
	pm_rand_bytes(&rnd, hash, sizeof hash);
	t0 = pm_plat_msec();
	ret = mbedtls_ecdsa_genkey(&key, MBEDTLS_ECP_DP_SECP256R1, pm_rand_fill, &rnd);
	if (ret != 0) {
		fail("p256 key", ret);
		goto out;
	}
	report("p256 key (ECDHE share)", t0, 1);
	t0 = pm_plat_msec();
	ret = mbedtls_ecdsa_sign(&key.MBEDTLS_PRIVATE(grp), &r, &s, &key.MBEDTLS_PRIVATE(d),
		hash, sizeof hash, pm_rand_fill, &rnd);
	if (ret != 0) {
		fail("p256 sign", ret);
		goto out;
	}
	report("ecdsa p256 sign", t0, 1);
	t0 = pm_plat_msec();
	ret = mbedtls_ecdsa_verify(&key.MBEDTLS_PRIVATE(grp), hash, sizeof hash,
		&key.MBEDTLS_PRIVATE(Q), &r, &s);
	if (ret != 0) {
		fail("p256 verify", ret);
		goto out;
	}
	report("ecdsa p256 verify", t0, 1);
out:
	mbedtls_ecdsa_free(&key);
	mbedtls_mpi_free(&r);
	mbedtls_mpi_free(&s);
}

/* Known answers for the 64-bit helpers (ce/rt.c) and the hashes the roots use. */
static int
hex_is(const unsigned char *b, size_t n, const char *hex)
{
	char h[3];
	size_t i;

	for (i = 0; i < n; i++) {
		sprintf(h, "%02x", b[i]);
		if (h[0] != hex[2 * i] || h[1] != hex[2 * i + 1]) {
			return 0;
		}
	}
	return hex[2 * n] == 0;
}

static void
kats(void)
{
	static const struct {
		mbedtls_md_type_t type;
		const char *name, *hex;
	} hashes[] = {
		{ MBEDTLS_MD_SHA256, "sha256",
		  "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
		{ MBEDTLS_MD_SHA384, "sha384",
		  "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
		  "8086072ba1e7cc2358baeca134c825a7" },
		{ MBEDTLS_MD_SHA512, "sha512",
		  "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
		  "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f" },
	};
	volatile uint64_t vx = 0x0123456789abcdefULL, vy = 0xfedcba9876543210ULL;
	uint64_t x = vx, y = vy;
	unsigned char out[64];
	unsigned i;

	if (x >> 8 != 0x123456789abcdULL) fail("u64 >>", 0);
	if (x << 8 != 0x23456789abcdef00ULL) fail("u64 <<", 0);
	if (((x >> 14) | (x << 50)) != 0x37bc048d159e26afULL) fail("u64 rotr 14", 0);
	if (((y >> 41) | (y << 23)) != 0x4c3b2a19087f6e5dULL) fail("u64 rotr 41", 0);
	if (x * y != 0x2236d88fe5618cf0ULL) fail("u64 *", 0);
	if (y / 7 != 0x2468acf13579be02ULL || y % 7 != 2) fail("u64 / %", 0);
	if (x + y + 5 != 4) fail("u64 +", 0);
	for (i = 0; i < sizeof hashes / sizeof hashes[0]; i++) {
		if (mbedtls_md(mbedtls_md_info_from_type(hashes[i].type),
			(const unsigned char *)"abc", 3, out) != 0
			|| !hex_is(out, mbedtls_md_get_size(mbedtls_md_info_from_type(hashes[i].type)),
				hashes[i].hex))
		{
			fail(hashes[i].name, 0);
		}
	}
	printf("bench: known answers done\n");
}

/* Each root's signature on itself, as a chain check does for the one above it. */
static void
roots(void)
{
	mbedtls_x509_crt chain, *c;
	const mbedtls_md_info_t *md;
	unsigned char hash[64];
	char what[64];
	unsigned long t0;
	int ret, n = 0;

	mbedtls_x509_crt_init(&chain);
	t0 = pm_plat_msec();
	ret = pm_tls_load_anchors(&chain);
	if (ret != PM_OK) {
		fail("roots load", ret);
		mbedtls_x509_crt_free(&chain);
		return;
	}
	report("roots parse", t0, 1);
	for (c = &chain; c != NULL && c->raw.len > 0; c = c->next) {
		md = mbedtls_md_info_from_type(c->MBEDTLS_PRIVATE(sig_md));
		if (md == NULL || mbedtls_md(md, c->tbs.p, c->tbs.len, hash) != 0) {
			fail("root hash", n);
			continue;
		}
		sprintf(what, "root %d %s-%lu verify", n,
			mbedtls_pk_get_type(&c->pk) == MBEDTLS_PK_RSA ? "rsa" : "ecdsa",
			(unsigned long)mbedtls_pk_get_bitlen(&c->pk));
		t0 = pm_plat_msec();
		ret = mbedtls_pk_verify(&c->pk, c->MBEDTLS_PRIVATE(sig_md), hash, 0,
			c->MBEDTLS_PRIVATE(sig).p, c->MBEDTLS_PRIVATE(sig).len);
		if (ret != 0) {
			fail(what, ret);
		} else {
			report(what, t0, 1);
		}
		n++;
	}
	mbedtls_x509_crt_free(&chain);
}

static void
symmetric(void)
{
	unsigned char key[32], nonce[12], tag[16], out[32];
	mbedtls_gcm_context gcm;
	unsigned long t0, done;
	int ret;

	memset(key, 1, sizeof key);
	memset(nonce, 2, sizeof nonce);

	t0 = pm_plat_msec();
	for (done = 0; done < 4 * sizeof data || pm_plat_msec() - t0 < 1000; done += sizeof data) {
		pm_sha256_hash(data, sizeof data, out);
	}
	speed("sha256 core", t0, done);
	t0 = pm_plat_msec();
	for (done = 0; done < 4 * sizeof data || pm_plat_msec() - t0 < 1000; done += sizeof data) {
		mbedtls_sha256(data, sizeof data, out, 0);
	}
	speed("sha256 mbedtls", t0, done);
	t0 = pm_plat_msec();
	for (done = 0; done < 4 * sizeof data || pm_plat_msec() - t0 < 1000; done += sizeof data) {
		pm_aead_seal(key, nonce, NULL, 0, data, sizeof data, tag);
	}
	speed("chacha20-poly1305 core", t0, done);

	mbedtls_gcm_init(&gcm);
	ret = mbedtls_gcm_setkey(&gcm, MBEDTLS_CIPHER_ID_AES, key, 128);
	t0 = pm_plat_msec();
	for (done = 0; ret == 0 && (done < 4 * sizeof data || pm_plat_msec() - t0 < 1000);
		done += sizeof data)
	{
		ret = mbedtls_gcm_crypt_and_tag(&gcm, MBEDTLS_GCM_ENCRYPT, sizeof data, nonce,
			sizeof nonce, NULL, 0, data, data, sizeof tag, tag);
	}
	if (ret != 0) {
		fail("aes-128-gcm", ret);
	} else {
		speed("aes-128-gcm mbedtls", t0, done);
	}
	mbedtls_gcm_free(&gcm);
}

int
main(void)
{
	unsigned char seed[32];
	unsigned long t0;
	int ret;

	mbedtls_memory_buffer_alloc_init(pool, sizeof pool);
	t0 = pm_plat_msec();
	ret = pm_rand_init(&rnd);
	if (ret != PM_OK) {
		/* no seed store: run on a fixed seed, as the timings don't care */
		memset(seed, 3, sizeof seed);
		pm_rand_mix(&rnd, seed, sizeof seed, NULL, 0);
	} else {
		report("rand init", t0, 1);
	}
	kats();
	x25519();
	p256();
	roots();
	symmetric();
	mbedtls_memory_buffer_alloc_free();
	return failures != 0;
}
