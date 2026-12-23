/*
 * Tests for core/pm_crypto: RFC vectors, then random inputs against
 * mbedTLS's own results.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_crypto.h"
#include "pm_prog.h"
#include "pm_rand.h"
#include "mbedtls/sha256.h"
#include "mbedtls/md.h"
#include "mbedtls/hkdf.h"
#include "mbedtls/chachapoly.h"
#include "mbedtls/ecp.h"
#include "mbedtls/memory_buffer_alloc.h"

static int failures;

#define CHECK(cond) check((cond), #cond, __LINE__)

static void
check(int ok, const char *what, int line)
{
	if (!ok) {
		printf("FAIL line %d: %s\n", line, what);
		failures ++;
	}
}

/* Hex text to bytes; returns the length. */
static unsigned long
unhex(unsigned char *out, const char *hex)
{
	unsigned long n;
	unsigned int v;

	n = 0;
	while (hex[0] != 0) {
		sscanf(hex, "%2x", &v);
		out[n ++] = (unsigned char)v;
		hex += 2;
	}
	return n;
}

/* 1 if the bytes are the hex text. */
static int
is_hex(const unsigned char *p, unsigned long len, const char *hex)
{
	unsigned char want[2048];

	return unhex(want, hex) == len && memcmp(want, p, len) == 0;
}

static void
fill_random(unsigned char *p, unsigned long len)
{
	while (len -- > 0) {
		*p ++ = (unsigned char)(rand() >> 7);
	}
}

static void
test_sha256(void)
{
	static const char two[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
	unsigned char d[32], buf[1000], m[32];
	pm_sha256 c;
	unsigned long i, n, l;

	pm_sha256_hash("", 0, d);
	CHECK(is_hex(d, 32, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
	pm_sha256_hash("abc", 3, d);
	CHECK(is_hex(d, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
	pm_sha256_hash(two, strlen(two), d);
	CHECK(is_hex(d, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
	memset(buf, 'a', sizeof buf);
	pm_sha256_init(&c);
	for (i = 0; i < 1000; i ++) {
		pm_sha256_update(&c, buf, 1000);
	}
	pm_sha256_final(&c, d);
	CHECK(is_hex(d, 32, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

	/* Every length around the block edges, and split updates, against mbedTLS. */
	for (n = 0; n < 300; n ++) {
		fill_random(buf, n);
		pm_sha256_hash(buf, n, d);
		mbedtls_sha256(buf, n, m, 0);
		CHECK(memcmp(d, m, 32) == 0);
		l = n / 3;
		pm_sha256_init(&c);
		pm_sha256_update(&c, buf, l);
		pm_sha256_update(&c, buf + l, n - l);
		pm_sha256_final(&c, d);
		CHECK(memcmp(d, m, 32) == 0);
	}
}

static void
test_hmac_hkdf(void)
{
	unsigned char key[200], msg[300], d[32], m[32], okm[100], okm2[100];
	unsigned char salt[100], info[100], prk[32], prk2[32];
	unsigned long i, kl, ml;
	const mbedtls_md_info_t *md;

	md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);

	memset(key, 0x0b, 20);
	pm_hmac_sha256(key, 20, "Hi There", 8, d);
	CHECK(is_hex(d, 32, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
	pm_hmac_sha256("Jefe", 4, "what do ya want for nothing?", 28, d);
	CHECK(is_hex(d, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
	/* RFC 4231 case 6: a key longer than the block. */
	memset(key, 0xaa, 131);
	pm_hmac_sha256(key, 131, "Test Using Larger Than Block-Size Key - Hash Key First", 54, d);
	CHECK(is_hex(d, 32, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));

	for (i = 0; i < 100; i ++) {
		kl = (unsigned long)(rand() % 150);
		ml = (unsigned long)(rand() % 250);
		fill_random(key, kl);
		fill_random(msg, ml);
		pm_hmac_sha256(key, kl, msg, ml, d);
		mbedtls_md_hmac(md, key, kl, msg, ml, m);
		CHECK(memcmp(d, m, 32) == 0);
	}

	/* RFC 5869 case 1 */
	memset(key, 0x0b, 22);
	unhex(salt, "000102030405060708090a0b0c");
	unhex(info, "f0f1f2f3f4f5f6f7f8f9");
	pm_hkdf_extract(salt, 13, key, 22, prk);
	CHECK(is_hex(prk, 32, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5"));
	CHECK(pm_hkdf_expand(prk, 32, info, 10, okm, 42) == PM_OK);
	CHECK(is_hex(okm, 42, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"));
	/* case 2 */
	{
		unsigned char ikm[80], s2[80], i2[80], o2[82];
		for (i = 0; i < 80; i ++) {
			ikm[i] = (unsigned char)i;
			s2[i] = (unsigned char)(0x60 + i);
			i2[i] = (unsigned char)(0xb0 + i);
		}
		pm_hkdf_extract(s2, 80, ikm, 80, prk);
		CHECK(is_hex(prk, 32, "06a6b88c5853361a06104c9ceb35b45cef760014904671014a193f40c15fc244"));
		CHECK(pm_hkdf_expand(prk, 32, i2, 80, o2, 82) == PM_OK);
		CHECK(is_hex(o2, 82, "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c59045a99cac7827271cb41c65e590e09da3275600c2f09b8367793a9aca3db71cc30c58179ec3e87c14c01d5c1f3434f1d87"));
	}
	/* case 3: no salt, no info */
	pm_hkdf_extract(NULL, 0, key, 22, prk);
	CHECK(is_hex(prk, 32, "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04"));
	CHECK(pm_hkdf_expand(prk, 32, NULL, 0, okm, 42) == PM_OK);
	CHECK(is_hex(okm, 42, "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8"));
	CHECK(pm_hkdf_expand(prk, 32, NULL, 0, okm, 255 * 32 + 1) == PM_ERR_PARAM);

	for (i = 0; i < 50; i ++) {
		kl = (unsigned long)(rand() % 100);
		ml = (unsigned long)(rand() % 100);
		fill_random(key, 40);
		fill_random(salt, kl);
		fill_random(info, ml);
		pm_hkdf_extract(salt, kl, key, 40, prk);
		mbedtls_hkdf_extract(md, salt, kl, key, 40, prk2);
		CHECK(memcmp(prk, prk2, 32) == 0);
		pm_hkdf_expand(prk, 32, info, ml, okm, 100);
		mbedtls_hkdf_expand(md, prk, 32, info, ml, okm2, 100);
		CHECK(memcmp(okm, okm2, 100) == 0);
	}
}

/* RFC 8448 simple 1-RTT: early secret, then Derive-Secret(., "derived", ""). */
static void
test_labels(void)
{
	unsigned char zeros[32], early[32], empty[32], d[32], full[8 + 6 + 7 + 1 + 32 + 32];
	unsigned char viahkdf[32];
	const char *label = "derived";
	unsigned long n;

	memset(zeros, 0, sizeof zeros);
	pm_hkdf_extract(NULL, 0, zeros, 32, early);
	CHECK(is_hex(early, 32, "33ad0a1c607ec03b09e6cd9893680ce210adf300aa1f2660e1b22e10f170f92a"));
	pm_sha256_hash("", 0, empty);
	CHECK(pm_derive_secret(early, "derived", empty, d) == PM_OK);
	CHECK(is_hex(d, 32, "6f2615a108c702c5678f54fc9dbab69716c076189c48250cebeac3576c3611ba"));

	/* The same through plain expand with a hand-built HkdfLabel. */
	n = 0;
	full[n ++] = 0; full[n ++] = 32;
	full[n ++] = (unsigned char)(6 + strlen(label));
	memcpy(full + n, "tls13 ", 6); n += 6;
	memcpy(full + n, label, strlen(label)); n += strlen(label);
	full[n ++] = 32;
	memcpy(full + n, empty, 32); n += 32;
	CHECK(pm_hkdf_expand(early, 32, full, n, viahkdf, 32) == PM_OK);
	CHECK(memcmp(viahkdf, d, 32) == 0);

	/* A short output, as for an IV, and the limits. */
	CHECK(pm_hkdf_expand_label(early, "iv", (const unsigned char *)"", 0, d, 12) == PM_OK);
	CHECK(pm_hkdf_expand_label(early, "iv", zeros, 65, d, 12) == PM_ERR_PARAM);
}

static void
test_chacha_poly(void)
{
	static const char ladies[] = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
	unsigned char key[32], nonce[12], out[64], pk[32], tag[16], msg[200], aad[20];
	unsigned char buf[2100], buf2[2100], t2[16];
	unsigned long i, len, al;
	mbedtls_chachapoly_context cp;

	unhex(key, "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
	unhex(nonce, "000000090000004a00000000");
	pm_chacha20_block(key, 1, nonce, out);
	CHECK(is_hex(out, 64, "10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4ed2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e"));

	unhex(pk, "85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b");
	{
		pm_poly1305 p;
		pm_poly1305_init(&p, pk);
		pm_poly1305_update(&p, "Cryptographic Forum ", 20);
		pm_poly1305_update(&p, "Research Group", 14);
		pm_poly1305_final(&p, tag);
		CHECK(is_hex(tag, 16, "a8061dc1305136c6c22b8baf0c0127a9"));
	}
	/* r = 1, s = 0 and 32 bytes of 0xff: h ends in [2^130-5, 2^130), so the
	   final reduction has to subtract p. */
	memset(pk, 0, 32);
	pk[0] = 1;
	{
		pm_poly1305 p;
		unsigned char ff[32];
		memset(ff, 0xff, sizeof ff);
		pm_poly1305_init(&p, pk);
		pm_poly1305_update(&p, ff, sizeof ff);
		pm_poly1305_final(&p, tag);
		CHECK(is_hex(tag, 16, "03000000000000000000000000000000"));
	}

	unhex(key, "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f");
	unhex(nonce, "070000004041424344454647");
	unhex(aad, "50515253c0c1c2c3c4c5c6c7");
	len = strlen(ladies);
	memcpy(msg, ladies, len);
	pm_aead_seal(key, nonce, aad, 12, msg, len, tag);
	CHECK(is_hex(tag, 16, "1ae10b594f09e26a7e902ecbd0600691"));
	CHECK(is_hex(msg, 16, "d31a8d34648e60db7b86afbc53ef7ec2"));
	CHECK(pm_aead_open(key, nonce, aad, 12, msg, len, tag) == PM_OK);
	CHECK(memcmp(msg, ladies, len) == 0);
	/* A bad tag, bad data or bad aad is refused and the data is left alone. */
	pm_aead_seal(key, nonce, aad, 12, msg, len, tag);
	memcpy(buf, msg, len);
	tag[15] ^= 1;
	CHECK(pm_aead_open(key, nonce, aad, 12, msg, len, tag) == PM_ERR_TLS);
	CHECK(memcmp(msg, buf, len) == 0);
	tag[15] ^= 1;
	msg[5] ^= 0x80;
	CHECK(pm_aead_open(key, nonce, aad, 12, msg, len, tag) == PM_ERR_TLS);
	msg[5] ^= 0x80;
	aad[0] ^= 1;
	CHECK(pm_aead_open(key, nonce, aad, 12, msg, len, tag) == PM_ERR_TLS);
	aad[0] ^= 1;
	CHECK(pm_aead_open(key, nonce, aad, 12, msg, len, tag) == PM_OK);

	/* Random sizes, both ways, against mbedTLS. */
	mbedtls_chachapoly_init(&cp);
	for (i = 0; i < 200; i ++) {
		len = (unsigned long)(rand() % 2049);
		al = (unsigned long)(rand() % 20);
		fill_random(key, 32);
		fill_random(nonce, 12);
		fill_random(aad, al);
		fill_random(buf, len);
		memcpy(buf2, buf, len);
		pm_aead_seal(key, nonce, aad, al, buf, len, tag);
		mbedtls_chachapoly_setkey(&cp, key);
		CHECK(mbedtls_chachapoly_encrypt_and_tag(&cp, len, nonce, aad, al, buf2, buf2, t2) == 0);
		CHECK(memcmp(buf, buf2, len) == 0);
		CHECK(memcmp(tag, t2, 16) == 0);
		CHECK(mbedtls_chachapoly_auth_decrypt(&cp, len, nonce, aad, al, tag, buf, buf2) == 0);
		CHECK(pm_aead_open(key, nonce, aad, al, buf, len, tag) == PM_OK);
		CHECK(memcmp(buf, buf2, len) == 0);
	}
	mbedtls_chachapoly_free(&cp);
}

/* RFC 7748 6.1 and 5.2, the iterated ones, and mbedTLS on random scalars. */
static int prog_calls, prog_stop_at;

/* A pm_prog_fn that counts its calls and stops at the prog_stop_at'th (never if 0). */
static int
prog_count(int what, unsigned long n, unsigned long total)
{
	(void)n;
	(void)total;
	if (what == PM_PROG_ALIVE) {
		prog_calls ++;
	}
	return prog_stop_at != 0 && prog_calls >= prog_stop_at;
}

static void
test_x25519(void)
{
	unsigned char a[32], b[32], k[32], u[32], r[32], t[32];
	unsigned long i, n;
	mbedtls_ecp_group grp;
	mbedtls_ecp_point P, R;
	mbedtls_mpi m;
	size_t olen;
	pm_rand rnd;

	unhex(a, "a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
	unhex(u, "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
	CHECK(pm_x25519(r, a, u) == PM_OK);
	CHECK(is_hex(r, 32, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"));
	unhex(a, "4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d");
	unhex(u, "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493");
	CHECK(pm_x25519(r, a, u) == PM_OK);
	CHECK(is_hex(r, 32, "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957"));

	unhex(a, "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
	unhex(b, "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
	CHECK(pm_x25519_base(r, a) == PM_OK);
	CHECK(is_hex(r, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a"));
	CHECK(pm_x25519_base(u, b) == PM_OK);
	CHECK(is_hex(u, 32, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"));
	CHECK(pm_x25519(t, a, u) == PM_OK);
	CHECK(is_hex(t, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"));
	CHECK(pm_x25519(t, b, r) == PM_OK);
	CHECK(is_hex(t, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742"));

	/* Iterated: k = u = 9, then k, u = X25519(k, u), k. */
	memset(k, 0, 32);
	k[0] = 9;
	memcpy(u, k, 32);
#ifdef PM_CE
	/* 1000 rounds take about 9 minutes on the 360LX, so CE stops at the first. */
	n = 1;
#else
	n = 1000;
#endif
	for (i = 1; i <= n; i ++) {
		pm_x25519(r, k, u);
		memcpy(u, k, 32);
		memcpy(k, r, 32);
		if (i == 1) {
			CHECK(is_hex(k, 32, "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079"));
		}
	}
	if (n == 1000) {
		CHECK(is_hex(k, 32, "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51"));
	}

	/* A point of small order gives zero and is refused. */
	memset(u, 0, 32);
	CHECK(pm_x25519(r, a, u) == PM_ERR_TLS);

	/* pm_prog is asked every 4 bits, and stopping gives PM_ERR_CANCEL. */
	prog_calls = 0;
	prog_stop_at = 0;
	pm_prog_fn = prog_count;
	u[0] = 9;
	CHECK(pm_x25519(r, a, u) == PM_OK);
	CHECK(prog_calls == 64);
	prog_calls = 0;
	prog_stop_at = 3;
	CHECK(pm_x25519(r, a, u) == PM_ERR_CANCEL);
	CHECK(prog_calls == 3);
	CHECK(is_hex(r, 32, "0000000000000000000000000000000000000000000000000000000000000000"));
	pm_prog_fn = NULL;

	pm_rand_mix(&rnd, a, 32, NULL, 0);
	mbedtls_ecp_group_init(&grp);
	mbedtls_ecp_point_init(&P);
	mbedtls_ecp_point_init(&R);
	mbedtls_mpi_init(&m);
	CHECK(mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) == 0);
	for (i = 0; i < 40; i ++) {
		fill_random(a, 32);
		fill_random(u, 32);
		u[31] &= 127;
		CHECK(pm_x25519(r, a, u) == PM_OK);
		memcpy(k, a, 32);
		k[0] &= 248;
		k[31] &= 127;
		k[31] |= 64;
		mbedtls_mpi_read_binary_le(&m, k, 32);
		CHECK(mbedtls_ecp_point_read_binary(&grp, &P, u, 32) == 0);
		CHECK(mbedtls_ecp_mul(&grp, &R, &m, &P, pm_rand_fill, &rnd) == 0);
		CHECK(mbedtls_ecp_point_write_binary(&grp, &R, MBEDTLS_ECP_PF_UNCOMPRESSED, &olen, t, 32) == 0);
		CHECK(memcmp(t, r, 32) == 0);
	}
	mbedtls_ecp_group_free(&grp);
	mbedtls_ecp_point_free(&P);
	mbedtls_ecp_point_free(&R);
	mbedtls_mpi_free(&m);
}

/* Base32 text for 16 bytes, to test the decoder with. */
static void
b32_encode(char *out, const unsigned char *k)
{
	static const char al[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
	unsigned int i, bit, v;

	for (i = 0; i < 26; i ++) {
		v = 0;
		for (bit = 0; bit < 5; bit ++) {
			unsigned int pos = i * 5 + bit;
			v <<= 1;
			if (pos < 128) {
				v |= (k[pos >> 3] >> (7 - (pos & 7))) & 1;
			}
		}
		out[i] = al[v];
	}
	out[26] = 0;
}

static void
test_b32(void)
{
	unsigned char k[16], out[16];
	char t[64], u[64];
	int i, j;

	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAAA", 26, out) == PM_OK);
	for (i = 0; i < 16; i ++) {
		CHECK(out[i] == 0);
	}
	CHECK(pm_b32_key("77777777777777777777777774", 26, out) == PM_OK);
	CHECK(out[0] == 0xff && out[15] == 0xff);
	/* The last character holds 3 bits of key and 2 bits that must be 0. */
	CHECK(pm_b32_key("77777777777777777777777775", 26, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAAB", 26, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAAE", 26, out) == PM_OK);

	for (i = 0; i < 200; i ++) {
		fill_random(k, 16);
		b32_encode(t, k);
		CHECK(pm_b32_key(t, 26, out) == PM_OK);
		CHECK(memcmp(out, k, 16) == 0);
		/* lower case, groups of 4 and 5 with spaces and dashes, edges */
		for (j = 0; j < 26; j ++) {
			u[j] = (char)(t[j] >= 'A' && t[j] <= 'Z' && (j & 1) ? t[j] + 32 : t[j]);
		}
		u[26] = 0;
		CHECK(pm_b32_key(u, 26, out) == PM_OK && memcmp(out, k, 16) == 0);
		sprintf(u, " %.4s-%.4s %.5s-%.5s %.4s %.4s ", t, t + 4, t + 8, t + 13, t + 18, t + 22);
		CHECK(pm_b32_key(u, strlen(u), out) == PM_OK && memcmp(out, k, 16) == 0);
	}
	/* Wrong length, other characters, padding. */
	CHECK(pm_b32_key("", 0, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAA", 25, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAAAA", 27, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAA1", 26, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAA0", 26, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAA=", 26, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAA_", 26, out) == PM_ERR_PARAM);
	CHECK(pm_b32_key("AAAAAAAAAAAAAAAAAAAAAAAAAA\n", 27, out) == PM_ERR_PARAM);
	/* An error leaves nothing decoded behind. */
	memset(k, 0, sizeof k);
	memset(out, 0xaa, sizeof out);
	CHECK(pm_b32_key("77777777777777777777_", 21, out) == PM_ERR_PARAM);
	CHECK(memcmp(out, k, 16) == 0);
	memset(out, 0xaa, sizeof out);
	CHECK(pm_b32_key("77777777777777777777777775", 26, out) == PM_ERR_PARAM);
	CHECK(memcmp(out, k, 16) == 0);
}

static void
test_wipe_equal(void)
{
	unsigned char a[8], b[8];

	memset(a, 7, 8);
	memcpy(b, a, 8);
	CHECK(pm_ct_equal(a, b, 8) == 1);
	b[7] ^= 1;
	CHECK(pm_ct_equal(a, b, 8) == 0);
	b[0] ^= 0x80;
	CHECK(pm_ct_equal(a, b, 7) == 0);
	CHECK(pm_ct_equal(a, b, 0) == 1);
	pm_wipe(a, 8);
	CHECK(a[0] == 0 && a[7] == 0);
}

int
main(void)
{
	static unsigned char pool[65536];

	srand(12345);
	mbedtls_memory_buffer_alloc_init(pool, sizeof pool);
	test_sha256();
	test_hmac_hkdf();
	test_labels();
	test_chacha_poly();
	test_x25519();
	test_b32();
	test_wipe_equal();
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all crypto tests passed\n");
	return 0;
}
