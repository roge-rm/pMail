/*
 * Crypto timings on the device, to choose between BearSSL's
 * implementations: symmetric code in ms per KB, EC in ms per operation.
 */
#include <PalmOS.h>
#include "bench.h"
#include "bearssl.h"

#define DATA_LEN  1024

static unsigned char data[DATA_LEN];
static const unsigned char key[32] = {
	1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
	17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32
};
static const unsigned char scalar[48] = {
	0x3a, 0x51, 0x9c, 0x02, 0x7e, 0x44, 0xd1, 0x18, 0x6b, 0x90, 0x2f, 0xc3,
	0x55, 0x0d, 0xe8, 0x71, 0x4a, 0x9e, 0x13, 0xb6, 0x27, 0xf0, 0x85, 0x3c,
	0x61, 0xdd, 0x0a, 0x97, 0x4e, 0x23, 0xb8, 0x16, 0x7c, 0x40, 0xa9, 0x5e,
	0x12, 0xe3, 0x88, 0x31, 0x6f, 0xc4, 0x09, 0x9a, 0x2d, 0x77, 0xb0, 0x45
};

static void (*bench_say)(const char *);

static UInt32
ms_of(UInt32 ticks)
{
	UInt32 tps;

	tps = SysTicksPerSecond();
	return (ticks / tps) * 1000 + (ticks % tps) * 1000 / tps;
}

/* Reports ms per KB from total ticks over n runs of DATA_LEN bytes. */
static void
report_kb(const char *name, UInt32 ticks, UInt32 n)
{
	char s[64];
	UInt32 ms10;

	ms10 = ms_of(ticks) * 10 / n;
	StrPrintF(s, "%s: %lu.%lu ms/KB", name, (unsigned long)(ms10 / 10),
		(unsigned long)(ms10 % 10));
	bench_say(s);
}

static void
report_op(const char *name, UInt32 ticks, UInt32 n)
{
	char s[64];

	StrPrintF(s, "%s: %lu ms", name, (unsigned long)(ms_of(ticks) / n));
	bench_say(s);
}

/* Runs fn until at least a second has gone by. */
#define TIME_LOOP(ticks, n, body) do { \
	UInt32 t0_ = TimGetTicks(); \
	(n) = 0; \
	do { body; (n) ++; (ticks) = TimGetTicks() - t0_; } \
	while ((ticks) < SysTicksPerSecond()); \
} while (0)

static uint32_t
no_chacha(const void *k, const void *iv, uint32_t cc, void *d, size_t len)
{
	(void)k;
	(void)iv;
	(void)d;
	(void)len;
	return cc;
}

static void
bench_poly(const char *name, br_poly1305_run run)
{
	unsigned char tag[16];
	UInt32 ticks, n;

	TIME_LOOP(ticks, n, run(key, key, data, DATA_LEN, key, 13, tag,
		no_chacha, 1));
	report_kb(name, ticks, n);
}

static void
bench_ghash(const char *name, br_ghash gh)
{
	unsigned char y[16];
	UInt32 ticks, n;

	MemSet(y, sizeof y, 0);
	TIME_LOOP(ticks, n, gh(y, key, data, DATA_LEN));
	report_kb(name, ticks, n);
}

static void
bench_aes(const char *name, const br_block_ctr_class *vt)
{
	union {
		br_aes_ct_ctr_keys ct;
		br_aes_small_ctr_keys small;
	} kc;
	UInt32 ticks, n;

	vt->init(&kc.ct.vtable, key, 16);
	TIME_LOOP(ticks, n, vt->run(&kc.ct.vtable, key, 1, data, DATA_LEN));
	report_kb(name, ticks, n);
}

static void
bench_hash(const char *name, const br_hash_class *vt)
{
	br_hash_compat_context hc;
	unsigned char out[64];
	UInt32 ticks, n;

	TIME_LOOP(ticks, n, {
		vt->init(&hc.vtable);
		vt->update(&hc.vtable, data, DATA_LEN);
		vt->out(&hc.vtable, out);
	});
	report_kb(name, ticks, n);
}

/* One muladd as in an ECDSA verify: x*A + y*G. */
static void
bench_muladd(const char *name, const br_ec_impl *ec, int curve, size_t slen)
{
	unsigned char A[133];
	size_t alen;
	UInt32 t0, ticks;

	alen = ec->mulgen(A, scalar, slen, curve);
	t0 = TimGetTicks();
	ec->muladd(A, NULL, alen, scalar, slen, key, slen, curve);
	ticks = TimGetTicks() - t0;
	report_op(name, ticks, 1);
}

static void
bench_x25519(void)
{
	unsigned char G[32];
	size_t len;
	UInt32 t0, ticks;

	len = br_ec_c25519_m15.mulgen(G, scalar, 32, BR_EC_curve25519);
	t0 = TimGetTicks();
	br_ec_c25519_m15.mul(G, len, key, 32, BR_EC_curve25519);
	ticks = TimGetTicks() - t0;
	report_op("X25519 m15 mul", ticks, 1);
}

/*
 * One RSA public operation (e = 65537) as in a signature check. The
 * modulus is all ones, which is odd and as costly as a real one.
 */
static void
bench_rsa(const char *name, size_t bytes)
{
	unsigned char *n, *x;
	static const unsigned char e[3] = { 0x01, 0x00, 0x01 };
	br_rsa_public_key pk;
	UInt32 t0, ticks;

	n = (unsigned char *)MemPtrNew((UInt32)bytes * 2);
	if (n == NULL) {
		bench_say("RSA: no memory");
		return;
	}
	x = n + bytes;
	MemSet(n, (Int32)bytes, 0xFF);
	MemSet(x, (Int32)bytes, 0x5A);
	pk.n = n;
	pk.nlen = bytes;
	pk.e = (unsigned char *)e;
	pk.elen = sizeof e;
	t0 = TimGetTicks();
	br_rsa_i15_public(x, bytes, &pk);
	ticks = TimGetTicks() - t0;
	report_op(name, ticks, 1);
	MemPtrFree(n);
}

void
pm_palm_bench(void (*out)(const char *))
{
	UInt32 ticks, n;

	bench_say = out;
	MemSet(data, sizeof data, 0x5a);
	bench_say("Benchmarks (1 KB blocks)");
	TIME_LOOP(ticks, n, br_chacha20_ct_run(key, key, 1, data, DATA_LEN));
	report_kb("ChaCha20 ct", ticks, n);
	bench_poly("Poly1305 ctmul32", br_poly1305_ctmul32_run);
	bench_poly("Poly1305 ctmul", br_poly1305_ctmul_run);
	bench_poly("Poly1305 i15", br_poly1305_i15_run);
	bench_ghash("GHASH ctmul32", br_ghash_ctmul32);
	bench_ghash("GHASH ctmul", br_ghash_ctmul);
	bench_aes("AES-128 ct CTR", &br_aes_ct_ctr_vtable);
	bench_aes("AES-128 small CTR", &br_aes_small_ctr_vtable);
	bench_hash("SHA-256", &br_sha256_vtable);
	bench_hash("SHA-384", &br_sha384_vtable);
	bench_rsa("RSA-2048 i15 public", 256);
	bench_rsa("RSA-4096 i15 public", 512);
	bench_x25519();
	bench_muladd("P-256 m15 muladd", &br_ec_p256_m15, BR_EC_secp256r1, 32);
	bench_muladd("P-256 i15 muladd", &br_ec_prime_i15, BR_EC_secp256r1, 32);
	bench_muladd("P-384 i15 muladd", &br_ec_prime_i15, BR_EC_secp384r1, 48);
	bench_say("Benchmarks done");
}
