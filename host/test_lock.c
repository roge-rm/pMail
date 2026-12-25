/*
 * Tests for core/pm_lock: PBKDF2-HMAC-SHA256 vectors and random inputs
 * against a loop over mbedTLS's HMAC, the lock record, and sealed secrets.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_cache.h"
#include "pm_folders.h"
#include "pm_lock.h"
#include "pm_pair.h"
#include "pm_plat.h"
#include "pm_prog.h"
#include "mbedtls/md.h"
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

static int
is_hex(const unsigned char *p, unsigned long n, const char *hex)
{
	char buf[1024];
	unsigned long i;

	for (i = 0; i < n; i ++) {
		sprintf(buf + 2 * i, "%02x", p[i]);
	}
	return strcmp(buf, hex) == 0;
}

/* PBKDF2 the plain way (RFC 8018) with mbedTLS's HMAC. */
static void
ref_pbkdf2(const unsigned char *pw, size_t pwlen, const unsigned char *salt,
	size_t saltlen, unsigned long iter, unsigned char *out, size_t outlen)
{
	const mbedtls_md_info_t *md;
	unsigned char *s, u[32], t[32], t2[32], ctr[4];
	size_t done, n, i;
	unsigned long j;
	unsigned int idx;

	md = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
	s = malloc(saltlen + 4);
	done = 0;
	for (idx = 1; done < outlen; idx ++) {
		memcpy(s, salt, saltlen);
		ctr[0] = (unsigned char)(idx >> 24);
		ctr[1] = (unsigned char)(idx >> 16);
		ctr[2] = (unsigned char)(idx >> 8);
		ctr[3] = (unsigned char)idx;
		memcpy(s + saltlen, ctr, 4);
		mbedtls_md_hmac(md, pw, pwlen, s, saltlen + 4, u);
		memcpy(t, u, 32);
		for (j = 1; j < iter; j ++) {
			memcpy(t2, u, 32);
			mbedtls_md_hmac(md, pw, pwlen, t2, 32, u);
			for (i = 0; i < 32; i ++) {
				t[i] ^= u[i];
			}
		}
		n = outlen - done < 32 ? outlen - done : 32;
		memcpy(out + done, t, n);
		done += n;
	}
	free(s);
}

static void
test_pbkdf2(void)
{
	unsigned char o[64], r[64];
	unsigned char pw[150], salt[40];
	unsigned long i, iter, pl, sl, ol;
	int round;

	CHECK(pm_pbkdf2_sha256("password", 8, "salt", 4, 1, o, 32) == PM_OK);
	CHECK(is_hex(o, 32, "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"));
	CHECK(pm_pbkdf2_sha256("password", 8, "salt", 4, 2, o, 32) == PM_OK);
	CHECK(is_hex(o, 32, "ae4d0c95af6b46d32d0adff928f06dd02a303f8ef3c251dfd6e2d85a95474c43"));
	CHECK(pm_pbkdf2_sha256("password", 8, "salt", 4, 4096, o, 32) == PM_OK);
	CHECK(is_hex(o, 32, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"));
	CHECK(pm_pbkdf2_sha256("passwordPASSWORDpassword", 24,
		"saltSALTsaltSALTsaltSALTsaltSALTsalt", 36, 4096, o, 40) == PM_OK);
	CHECK(is_hex(o, 40, "348c89dbcbd32b2f32d814b8116e84cf2b17347ebc1800181c4e2a1fb8dd53e1c635518c7dac47e9"));
	/* RFC 7914 section 11 */
	CHECK(pm_pbkdf2_sha256("passwd", 6, "salt", 4, 1, o, 64) == PM_OK);
	CHECK(is_hex(o, 64, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783"));
	CHECK(pm_pbkdf2_sha256("Password", 8, "NaCl", 4, 80000, o, 64) == PM_OK);
	CHECK(is_hex(o, 64, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d"));
	CHECK(pm_pbkdf2_sha256("p", 1, "s", 1, 0, o, 32) == PM_ERR_PARAM);

	/* Random passphrases (past 64 bytes too), salts, counts and lengths. */
	for (round = 0; round < 60; round ++) {
		pl = (unsigned long)(rand() % 140);
		sl = (unsigned long)(rand() % 40);
		iter = 1 + (unsigned long)(rand() % 300);
		ol = 1 + (unsigned long)(rand() % 64);
		for (i = 0; i < pl; i ++) {
			pw[i] = (unsigned char)rand();
		}
		for (i = 0; i < sl; i ++) {
			salt[i] = (unsigned char)rand();
		}
		CHECK(pm_pbkdf2_sha256(pw, pl, salt, sl, iter, o, ol) == PM_OK);
		ref_pbkdf2(pw, pl, salt, sl, iter, r, ol);
		CHECK(memcmp(o, r, ol) == 0);
	}
}

static int stop_after;
static int calls;

static int
stopper(int what, unsigned long n, unsigned long total)
{
	(void)what; (void)n; (void)total;
	calls ++;
	return stop_after != 0 && calls >= stop_after;
}

static void
test_cancel(void)
{
	unsigned char o[32];

	pm_prog_fn = stopper;
	stop_after = 2;
	calls = 0;
	CHECK(pm_pbkdf2_sha256("a", 1, "b", 1, 1000, o, 32) == PM_ERR_CANCEL);
	CHECK(calls == 2);
	CHECK(is_hex(o, 32, "0000000000000000000000000000000000000000000000000000000000000000"));
	pm_prog_fn = NULL;
}

static void
test_lock(void)
{
	pm_rand rnd;
	pm_lock rec, rec2;
	pm_lock_key k1, k2;
	unsigned char ser[PM_LOCK_REC_LEN], ser2[PM_LOCK_REC_LEN];
	unsigned char seed[32], sealed[PM_LOCK_OVERHEAD + 300], back[300], sec[300];
	unsigned long n, i, outlen;
	unsigned char bad[PM_LOCK_OVERHEAD + 300];
	pm_rand cold;

	memset(seed, 7, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(&cold, 0, sizeof cold);

	CHECK(pm_lock_create(&rec, &cold, 100, "hunter2", 7, &k1) == PM_ERR_RANDOM);
	CHECK(pm_lock_create(&rec, &rnd, 0, "hunter2", 7, &k1) == PM_ERR_PARAM);
	CHECK(pm_lock_create(&rec, &rnd, PM_LOCK_ITER_MAX + 1, "hunter2", 7, &k1) == PM_ERR_PARAM);
	CHECK(pm_lock_create(&rec, &rnd, 100, "", 0, &k1) == PM_ERR_PARAM);
	CHECK(pm_lock_create(&rec, &rnd, 100, "hunter2", 7, &k1) == PM_OK);
	CHECK(rec.version == PM_LOCK_VERSION && rec.iter == 100);

	CHECK(pm_lock_unlock(&rec, "hunter2", 7, &k2) == PM_OK);
	CHECK(memcmp(k1.key, k2.key, 32) == 0);
	CHECK(pm_lock_unlock(&rec, "hunter3", 7, &k2) == PM_ERR_PASSPHRASE);
	CHECK(pm_lock_unlock(&rec, "hunter", 6, &k2) == PM_ERR_PASSPHRASE);
	CHECK(pm_lock_unlock(&rec, "Hunter2", 7, &k2) == PM_ERR_PASSPHRASE);
	/* A failed unlock leaves no key behind. */
	for (i = 0; i < 32; i ++) {
		CHECK(k2.key[i] == 0);
	}

	/* The check value isn't the sealing key. */
	CHECK(memcmp(rec.check, k1.key, PM_LOCK_CHECK_LEN) != 0);

	/* A second lock for the same passphrase has another salt and key. */
	CHECK(pm_lock_create(&rec2, &rnd, 100, "hunter2", 7, &k2) == PM_OK);
	CHECK(memcmp(rec.salt, rec2.salt, 16) != 0);
	CHECK(memcmp(k1.key, k2.key, 32) != 0);
	CHECK(memcmp(rec.check, rec2.check, 16) != 0);

	/* Record bytes: the count is big-endian. */
	pm_lock_write(&rec, ser);
	CHECK(ser[0] == 1 && ser[17] == 0 && ser[18] == 0 && ser[19] == 0 && ser[20] == 100);
	CHECK(memcmp(ser + 1, rec.salt, 16) == 0 && memcmp(ser + 21, rec.check, 16) == 0);
	memset(&rec2, 0, sizeof rec2);
	CHECK(pm_lock_read(&rec2, ser, PM_LOCK_REC_LEN) == PM_OK);
	pm_lock_write(&rec2, ser2);
	CHECK(memcmp(ser, ser2, PM_LOCK_REC_LEN) == 0);
	CHECK(pm_lock_unlock(&rec2, "hunter2", 7, &k2) == PM_OK);
	CHECK(memcmp(k1.key, k2.key, 32) == 0);
	CHECK(pm_lock_read(&rec2, ser, PM_LOCK_REC_LEN - 1) == PM_ERR_CORRUPT);
	CHECK(pm_lock_read(&rec2, ser, PM_LOCK_REC_LEN + 1) == PM_ERR_CORRUPT);
	ser2[0] = 2;
	CHECK(pm_lock_read(&rec2, ser2, PM_LOCK_REC_LEN) == PM_ERR_CORRUPT);
	memcpy(ser2, ser, sizeof ser);
	memset(ser2 + 17, 0, 4);
	CHECK(pm_lock_read(&rec2, ser2, PM_LOCK_REC_LEN) == PM_ERR_CORRUPT);
	/* A changed count or salt gives another key, so the check fails. */
	memcpy(ser2, ser, sizeof ser);
	ser2[20] = 101;
	CHECK(pm_lock_read(&rec2, ser2, PM_LOCK_REC_LEN) == PM_OK);
	CHECK(pm_lock_unlock(&rec2, "hunter2", 7, &k2) == PM_ERR_PASSPHRASE);
	memcpy(ser2, ser, sizeof ser);
	ser2[5] ^= 1;
	CHECK(pm_lock_read(&rec2, ser2, PM_LOCK_REC_LEN) == PM_OK);
	CHECK(pm_lock_unlock(&rec2, "hunter2", 7, &k2) == PM_ERR_PASSPHRASE);
	memcpy(ser2, ser, sizeof ser);
	ser2[30] ^= 1;
	CHECK(pm_lock_read(&rec2, ser2, PM_LOCK_REC_LEN) == PM_OK);
	CHECK(pm_lock_unlock(&rec2, "hunter2", 7, &k2) == PM_ERR_PASSPHRASE);

	/* Seal and open, several sizes. */
	for (n = 0; n <= 300; n += (n < 40 ? 1 : 37)) {
		for (i = 0; i < n; i ++) {
			sec[i] = (unsigned char)rand();
		}
		CHECK(pm_lock_seal(&k1, 3, 77, &rnd, sec, n, sealed) == PM_OK);
		CHECK(n == 0 || memcmp(sealed + 12, sec, n) != 0);
		outlen = 999;
		CHECK(pm_lock_open(&k1, 3, 77, sealed, n + PM_LOCK_OVERHEAD, back, &outlen) == PM_OK);
		CHECK(outlen == n && memcmp(back, sec, n) == 0);
	}
	/* Two seals of the same secret differ (new nonce). */
	CHECK(pm_lock_seal(&k1, 3, 77, &rnd, "abc", 3, sealed) == PM_OK);
	CHECK(pm_lock_seal(&k1, 3, 77, &rnd, "abc", 3, bad) == PM_OK);
	CHECK(memcmp(sealed, bad, 12) != 0 && memcmp(sealed, bad, 3 + PM_LOCK_OVERHEAD) != 0);
	/* In place: the secret may already sit at out + 12. */
	memcpy(sealed + 12, "abcdef", 6);
	CHECK(pm_lock_seal(&k1, 3, 77, &rnd, sealed + 12, 6, sealed) == PM_OK);
	CHECK(pm_lock_open(&k1, 3, 77, sealed, 6 + PM_LOCK_OVERHEAD, back, &outlen) == PM_OK);
	CHECK(outlen == 6 && memcmp(back, "abcdef", 6) == 0);
	CHECK(pm_lock_seal(&k1, 3, 77, &rnd, sec, PM_LOCK_MAX_PLAIN + 1, sealed) == PM_ERR_PARAM);
	CHECK(pm_lock_seal(&k1, 3, 77, &cold, sec, 4, sealed) == PM_ERR_RANDOM);

	/* Changes to the nonce, ciphertext, tag, kind, id, key and length are refused. */
	for (i = 0; i < 20; i ++) {
		sec[i] = (unsigned char)i;
	}
	CHECK(pm_lock_seal(&k1, 3, 77, &rnd, sec, 20, sealed) == PM_OK);
	n = 20 + PM_LOCK_OVERHEAD;
	for (i = 0; i < n; i ++) {
		memcpy(bad, sealed, n);
		bad[i] ^= 0x01;
		memset(back, 0x55, sizeof back);
		CHECK(pm_lock_open(&k1, 3, 77, bad, n, back, &outlen) == PM_ERR_CORRUPT);
		CHECK(back[0] != sec[0] || back[1] != sec[1] || back[5] != sec[5]);
	}
	CHECK(pm_lock_open(&k1, 4, 77, sealed, n, back, &outlen) == PM_ERR_CORRUPT);
	CHECK(pm_lock_open(&k1, 3, 78, sealed, n, back, &outlen) == PM_ERR_CORRUPT);
	CHECK(pm_lock_open(&k1, 3, 77 + 256, sealed, n, back, &outlen) == PM_ERR_CORRUPT);
	CHECK(pm_lock_unlock(&rec2, "hunter2", 7, &k2) == PM_ERR_PASSPHRASE);
	k2 = k1;
	k2.key[0] ^= 1;
	CHECK(pm_lock_open(&k2, 3, 77, sealed, n, back, &outlen) == PM_ERR_CORRUPT);
	CHECK(pm_lock_open(&k1, 3, 77, sealed, n - 1, back, &outlen) == PM_ERR_CORRUPT);
	CHECK(pm_lock_open(&k1, 3, 77, sealed, PM_LOCK_OVERHEAD - 1, back, &outlen) == PM_ERR_CORRUPT);
	CHECK(pm_lock_open(&k1, 3, 77, sealed, n, back, &outlen) == PM_OK);

	/* Another lock's key doesn't open it. */
	CHECK(pm_lock_create(&rec2, &rnd, 10, "hunter2", 7, &k2) == PM_OK);
	CHECK(pm_lock_open(&k2, 3, 77, sealed, n, back, &outlen) == PM_ERR_CORRUPT);

	pm_lock_key_wipe(&k1);
	for (i = 0; i < 32; i ++) {
		CHECK(k1.key[i] == 0);
	}
}

/* A ticket store sealed with a lock key, opened, resealed and back to plain. */
static void
test_pair_sealed(void)
{
	static pm_psk_ticket tk[2], got;
	static unsigned char raw[PM_PAIR_SEALED_REC + 100];
	pm_pair plain, sealed, other;
	pm_lock_key k1, k2, cold;
	pm_rand rnd;
	unsigned char seed[32];
	unsigned long now, len, i;
	long h;
	int found;

	memset(seed, 9, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(k1.key, 0x11, 32);
	memset(k2.key, 0x22, 32);
	memset(&cold, 0, sizeof cold);
	memset(&plain, 0, sizeof plain);
	strcpy(plain.id, "dana-1");
	memset(plain.key, 0x5a, 16);
	plain.fs = PM_FS_WEEKLY;
	strcpy(plain.store, "test-lock-pair");
	pm_pair_wipe(plain.store);
	sealed = plain;
	sealed.seal = &k1;
	sealed.rnd = &rnd;
	other = sealed;
	other.seal = &k2;
	now = 2000000000UL;
	for (i = 0; i < 2; i ++) {
		memset(&tk[i], 0, sizeof tk[i]);
		memset(tk[i].psk, (int)(0x30 + i), 32);
		tk[i].lifetime = 86400;
		tk[i].received = now - 10 + i;
		tk[i].len = 200;
		memset(tk[i].data, 0xc7, 200);
	}
	CHECK(pm_pair_keep(&plain, tk, 2, now) == PM_OK);
	CHECK(pm_pair_count(&sealed, now) == 2);   /* plain loads with a key */
	CHECK(pm_pair_reseal(&plain, &sealed, now) == PM_OK);
	CHECK(pm_pair_count(&sealed, now) == 2);
	CHECK(pm_pair_count(&plain, now) == 0);
	CHECK(pm_pair_count(&other, now) == 0);

	/* No ticket bytes in the clear. */
	h = pm_plat_store_open(plain.store);
	CHECK(h >= 0);
	CHECK(pm_plat_store_get(h, 0, raw, sizeof raw, &len) == PM_OK);
	CHECK(len == PM_PAIR_SEALED_REC && memcmp(raw, "pMT2", 4) == 0);
	found = 0;
	for (i = 16; i + 8 <= len; i ++) {
		if (memcmp(raw + i, "\xc7\xc7\xc7\xc7\xc7\xc7\xc7\xc7", 8) == 0) {
			found = 1;
		}
	}
	CHECK(!found);
	pm_plat_store_close(h);

	CHECK(pm_pair_take(&sealed, &got, now) == 1 && got.received == now - 9);
	CHECK(pm_pair_count(&sealed, now) == 1);
	CHECK(pm_pair_reseal(&sealed, &other, now) == PM_OK);
	CHECK(pm_pair_count(&other, now) == 1 && pm_pair_count(&sealed, now) == 0);
	CHECK(pm_pair_reseal(&other, &plain, now) == PM_OK);
	CHECK(pm_pair_count(&plain, now) == 1);

	/* A wiped key writes nothing. */
	sealed.seal = &cold;
	CHECK(pm_pair_keep(&sealed, tk, 1, now) == PM_ERR_PARAM);
	CHECK(pm_pair_count(&plain, now) == 1);
	pm_pair_wipe(plain.store);
	printf("sealed ticket store\n");
}

/* Sealed records: in place, in pieces, and the keys tried in turn. */
static void
test_rec_seal(void)
{
	static unsigned char buf[40000], ref[40000], tag[16], aad[5];
	pm_lock_key k1, k2, cold;
	pm_lock_ctx ctx;
	pm_lock_stream st;
	pm_rand rnd;
	unsigned char seed[32];
	unsigned long len, off, n, i;
	int t, which;

	memset(seed, 3, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(k1.key, 0x31, 32);
	memset(k2.key, 0x32, 32);
	memset(&cold, 0, sizeof cold);
	memset(&ctx, 0, sizeof ctx);
	ctx.seal = &k1;
	ctx.open[0] = &k1;
	ctx.rnd = &rnd;
	for (t = 0; t < 60; t ++) {
		len = t < 20 ? (unsigned long)t * 7 : (unsigned long)(rand() % 32500);
		for (i = 0; i < len; i ++) {
			ref[i] = (unsigned char)rand();
		}
		/* In pieces of random sizes, against pm_aead_seal with the same nonce. */
		CHECK(pm_lock_stream_start(&st, &ctx, PM_LOCK_KIND_BODY, (pm_u32)t, buf) == PM_OK);
		CHECK(buf[0] == PM_LOCK_MARK);
		memcpy(buf + PM_LOCK_REC_HEAD, ref, len);
		for (off = 0; off < len; off += n) {
			n = (unsigned long)(rand() % 300);
			if (n > len - off) {
				n = len - off;
			}
			pm_lock_stream_data(&st, buf + PM_LOCK_REC_HEAD + off, n);
		}
		pm_lock_stream_end(&st, buf + PM_LOCK_REC_HEAD + len);
		aad[0] = PM_LOCK_KIND_BODY;
		aad[1] = aad[2] = aad[3] = 0;
		aad[4] = (unsigned char)t;
		memcpy(ref + 20000, ref, len > 20000 ? 0 : len);
		if (len <= 20000) {
			pm_aead_seal(k1.key, buf + 1, aad, 5, ref + 20000, len, tag);
			CHECK(memcmp(ref + 20000, buf + PM_LOCK_REC_HEAD, len) == 0);
			CHECK(memcmp(tag, buf + PM_LOCK_REC_HEAD + len, 16) == 0);
		}
		CHECK(len < 8 || memcmp(buf + PM_LOCK_REC_HEAD, ref, len) != 0);
		which = 9;
		CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_BODY, (pm_u32)t, buf,
			len + PM_LOCK_REC_OVERHEAD, &which) == PM_OK && which == 0);
		CHECK(memcmp(buf + PM_LOCK_REC_HEAD, ref, len) == 0);
	}

	/* One go, then what doesn't open. */
	memcpy(buf + PM_LOCK_REC_HEAD, "Dear Dan", 8);
	CHECK(pm_lock_rec_seal(&ctx, PM_LOCK_KIND_HDR, 12, buf, 8) == PM_OK);
	memcpy(ref, buf, 8 + PM_LOCK_REC_OVERHEAD);
	CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_HDR, 13, buf, 37, NULL) == PM_ERR_CORRUPT);
	CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_BODY, 12, buf, 37, NULL) == PM_ERR_CORRUPT);
	CHECK(memcmp(ref, buf, 37) == 0);
	for (i = 1; i < 37; i ++) {
		buf[i] ^= 0x10;
		CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_HDR, 12, buf, 37, NULL) == PM_ERR_CORRUPT);
		buf[i] ^= 0x10;
	}
	CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_HDR, 12, buf, 36, NULL) == PM_ERR_CORRUPT);
	/* The second key opens it, a wiped one is locked. */
	ctx.open[0] = &k2;
	ctx.open[1] = &k1;
	CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_HDR, 12, buf, 37, &which) == PM_OK && which == 1);
	CHECK(memcmp(buf + PM_LOCK_REC_HEAD, "Dear Dan", 8) == 0);
	memcpy(buf, ref, 37);
	ctx.open[0] = &cold;
	ctx.open[1] = NULL;
	CHECK(pm_lock_rec_open(&ctx, PM_LOCK_KIND_HDR, 12, buf, 37, NULL) == PM_ERR_LOCKED);
	ctx.seal = &cold;
	CHECK(pm_lock_rec_seal(&ctx, PM_LOCK_KIND_HDR, 12, buf, 8) == PM_ERR_LOCKED);
	printf("sealed records\n");
}

/* 1 if any record of the store holds the text. */
static int
store_has(const char *store, const char *text)
{
	static unsigned char raw[PM_STORE_REC_MAX];
	unsigned long len, i, n, tl;
	long h, k, cnt;
	int found;

	found = 0;
	tl = strlen(text);
	h = pm_plat_store_open(store);
	cnt = pm_plat_store_count(h);
	for (k = 0; k < cnt; k ++) {
		if (pm_plat_store_get(h, (unsigned long)k, raw, sizeof raw, &len) != PM_OK) {
			continue;
		}
		n = len < sizeof raw ? len : sizeof raw;
		for (i = 0; i + tl <= n; i ++) {
			if (memcmp(raw + i, text, tl) == 0) {
				found = 1;
			}
		}
	}
	pm_plat_store_close(h);
	return found;
}

static void
mk_hdr(pm_imap_hdr *h, unsigned long uid)
{
	memset(h, 0, sizeof *h);
	h->uid = uid;
	h->size = 1000 + uid;
	h->when = 1796832902UL + uid;
	sprintf(h->from, "Sender %lu", uid);
	sprintf(h->subject, "Secret plans %lu", uid);
	strcpy(h->date, "13 Dec 2026");
}

static int
put_body(pm_cache *c, unsigned long uid, const char *text, unsigned long len)
{
	pm_imap_msg m;
	pm_imap_body b;

	memset(&m, 0, sizeof m);
	m.uid = uid;
	m.text = 0;
	m.nparts = 1;
	strcpy(m.part[0].section, "1");
	strcpy(m.part[0].type, "text");
	strcpy(m.part[0].subtype, "plain");
	memset(&b, 0, sizeof b);
	b.uid = uid;
	strcpy(b.section, "1");
	b.size = len;
	b.offset = len;
	pm_textdec_init(&b.dec, PM_TE_QP, PM_CS_UTF8, 0);
	return pm_cache_body_put(c, &m, &b, text, len);
}

/* Every header and body reads back as written. */
static int
cache_reads(pm_cache *c, int nh, const char *big)
{
	static char buf[PM_CACHE_BODY_BUF];
	pm_imap_msg m;
	pm_imap_body b;
	pm_imap_hdr h;
	unsigned long len;
	int i, restart, ok;
	char want[40];

	ok = pm_cache_folder(c, "INBOX") == PM_OK && pm_cache_count(c) == nh;
	for (i = 0; ok && i < nh; i ++) {
		sprintf(want, "Secret plans %d", nh - i);
		ok = pm_cache_hdr(c, i, &h) == PM_OK && strcmp(h.subject, want) == 0;
	}
	ok = ok && pm_cache_body_get(c, 1, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 21 && strcmp(buf, "Meet at the old mill.") == 0;
	ok = ok && pm_cache_body_get(c, 2, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 4096 && memcmp(buf, big, 4096) == 0;
	ok = ok && pm_cache_folder(c, "Work/Hush") == PM_OK && pm_cache_count(c) == 1;
	return ok;
}

static void
test_cache_sealed(void)
{
	static unsigned char conv[PM_CACHE_CONV_BUF];
	static char big[30000], buf[PM_CACHE_BODY_BUF];
	const char *store = "test-lock-cache";
	pm_lock_key k1, k2;
	pm_cache c;
	pm_imap_hdr h[30];
	pm_imap_msg m;
	pm_imap_body b;
	pm_folders f;
	pm_rand rnd;
	unsigned char seed[32];
	unsigned long len;
	char cur[PM_IMAP_BOX];
	int i, restart;

	memset(seed, 5, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(k1.key, 0x41, 32);
	memset(k2.key, 0x42, 32);
	for (i = 0; i < (int)sizeof big; i ++) {
		big[i] = (char)('a' + i % 23);
	}
	memcpy(big, "The vault code is 1234", 22);
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	pm_lock_stores.seal = &k1;
	pm_lock_stores.open[0] = &k1;
	pm_lock_stores.rnd = &rnd;

	/* Written sealed: nothing readable in the store. */
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(pm_cache_clear(&c) == PM_OK);
	CHECK(pm_cache_folder(&c, "Work/Hush") == PM_OK);
	mk_hdr(&h[0], 50);
	CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 30; i ++) {
		mk_hdr(&h[i], 30UL - (unsigned long)i);
	}
	CHECK(pm_cache_hdr_add(&c, h, 30) == PM_OK);
	CHECK(put_body(&c, 1, "Meet at the old mill.", 21) == PM_OK);
	CHECK(put_body(&c, 2, big, 4096) == PM_OK);
	CHECK(put_body(&c, 3, big, sizeof big) == PM_OK);
	CHECK(pm_cache_body_get(&c, 3, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK);
	CHECK(len > 29000 && memcmp(buf, big, len) == 0);
	CHECK(pm_cache_hdr_flags(&c, 5, PM_IMAP_SEEN) == PM_OK);
	pm_cache_close(&c);
	CHECK(!store_has(store, "Secret plans"));
	CHECK(!store_has(store, "old mill"));
	CHECK(!store_has(store, "vault code"));
	CHECK(!store_has(store, "Work/Hush"));
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(cache_reads(&c, 30, big));
	pm_cache_close(&c);

	/* Locked: open says so and leaves the store alone. */
	memset(&pm_lock_stores.open, 0, sizeof pm_lock_stores.open);
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_ERR_LOCKED);
	pm_lock_stores.open[0] = &k1;

	/* Half converted to plain, then the rest: all of it reads either way. */
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	pm_lock_stores.seal = NULL;
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_hdr_flags(&c, 7, PM_IMAP_SEEN) == PM_OK);
	CHECK(put_body(&c, 4, "plain one", 9) == PM_OK);
	CHECK(cache_reads(&c, 30, big));
	CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
	pm_cache_close(&c);
	CHECK(store_has(store, "Secret plans 30"));
	CHECK(store_has(store, "old mill"));
	CHECK(store_has(store, "Work/Hush"));
	memset(&pm_lock_stores.open, 0, sizeof pm_lock_stores.open);
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(cache_reads(&c, 30, big));
	pm_cache_close(&c);

	/* Sealed again with k1, then changed to k2 with k1 still there to open. */
	pm_lock_stores.seal = &k1;
	pm_lock_stores.open[0] = &k1;
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
	pm_cache_close(&c);
	CHECK(!store_has(store, "Secret plans") && !store_has(store, "old mill")
		&& !store_has(store, "vault code") && !store_has(store, "plain one"));
	pm_lock_stores.seal = &k2;
	pm_lock_stores.open[0] = &k2;
	pm_lock_stores.open[1] = &k1;
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(cache_reads(&c, 30, big));
	CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
	pm_cache_close(&c);
	pm_lock_stores.open[1] = NULL;
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(cache_reads(&c, 30, big));
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_body_get(&c, 3, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK);
	CHECK(pm_cache_body_get(&c, 4, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 9);
	/* A wiped key writes nothing. */
	{
		pm_lock_key cold;

		memset(&cold, 0, sizeof cold);
		CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
		CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
		pm_lock_stores.seal = &cold;
		mk_hdr(&h[0], 99);
		CHECK(pm_cache_hdr_add(&c, h, 1) == PM_ERR_LOCKED);
		CHECK(put_body(&c, 5, "Leak?", 5) == PM_ERR_LOCKED);
		pm_cache_close(&c);
		CHECK(!store_has(store, "Secret plans 99") && !store_has(store, "Leak?"));
		pm_lock_stores.seal = &k2;
	}

	/* The label list. */
	pm_folders_init(&f);
	strcpy(f.b[1].name, "Work/Hush");
	f.n = 2;
	f.delim = '/';
	CHECK(pm_folders_save(&f, "test-lock-folders") == PM_OK);
	CHECK(pm_folders_save_cur("Work/Hush", "test-lock-folders") == PM_OK);
	CHECK(!store_has("test-lock-folders", "Hush"));
	pm_folders_init(&f);
	CHECK(pm_folders_load(&f, cur, "test-lock-folders") == PM_OK);
	CHECK(f.n == 2 && pm_folders_find(&f, "Work/Hush") >= 0 && strcmp(cur, "Work/Hush") == 0);
	pm_lock_stores.seal = NULL;
	CHECK(pm_folders_save(&f, "test-lock-folders") == PM_OK);
	CHECK(store_has("test-lock-folders", "Hush"));
	pm_folders_init(&f);
	CHECK(pm_folders_load(&f, cur, "test-lock-folders") == PM_OK);
	CHECK(f.n == 2 && strcmp(cur, "Work/Hush") == 0);
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	printf("sealed cache\n");
}


/*
 * A body kept with a bigger buffer than this launch's (the lowres build's
 * shrinks with the free heap): it opens cut, and a lock change keeps it.
 */
static void
test_cache_shrink(void)
{
	static unsigned char conv[6032];
	static char big[20000], buf[PM_CACHE_BODY_BUF];
	const char *store = "test-lock-shrink";
	unsigned long keep = pm_cache_body_buf, len;
	pm_lock_key k1, k2;
	pm_cache c;
	pm_imap_hdr h[1];
	pm_imap_msg m;
	pm_imap_body b;
	pm_rand rnd;
	unsigned char seed[32];
	int i, restart, pass;

	memset(seed, 7, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(k1.key, 0x41, 32);
	memset(k2.key, 0x42, 32);
	for (i = 0; i < (int)sizeof big; i ++) {
		big[i] = (char)('a' + i % 23);
	}
	memcpy(big, "The vault code is 1234", 22);
	for (pass = 0; pass < 2; pass ++) {
		memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
		pm_lock_stores.seal = pass ? NULL : &k1;
		pm_lock_stores.open[0] = &k1;
		pm_lock_stores.rnd = &rnd;
		pm_cache_body_buf = keep;
		CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
		CHECK(pm_cache_clear(&c) == PM_OK);
		CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
		mk_hdr(&h[0], 1);
		CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK);
		CHECK(put_body(&c, 1, big, sizeof big) == PM_OK);
		pm_cache_close(&c);

		/* Opened with a smaller buffer: the start of the text, more to load. */
		pm_cache_body_buf = 6000;
		CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
		CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
		CHECK(pm_cache_body_get(&c, 1, &m, &b, buf, 6000, &len, &restart) == PM_OK);
		CHECK(len > 5000 && len < 6000 && memcmp(buf, big, len) == 0 && buf[len] == 0);
		CHECK(b.more && restart && b.offset == 0);

		/* A lock change with the small buffer keeps it, whole. */
		pm_lock_stores.seal = pass ? &k1 : &k2;
		pm_lock_stores.open[0] = pm_lock_stores.seal;
		pm_lock_stores.open[1] = &k1;
		CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
		pm_cache_close(&c);
		CHECK(!store_has(store, "vault code"));
		pm_lock_stores.open[1] = NULL;
		CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
		CHECK(pm_cache_folder(&c, "INBOX") == PM_OK && pm_cache_body_count(&c) == 1);
		CHECK(pm_cache_body_get(&c, 1, &m, &b, buf, 6000, &len, &restart) == PM_OK);
		CHECK(len > 5000 && memcmp(buf, big, len) == 0 && b.more);
		pm_cache_body_buf = keep;
		CHECK(pm_cache_body_get(&c, 1, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK);
		CHECK(len == sizeof big && memcmp(buf, big, len) == 0 && !b.more);

		/* To plain with the small buffer, then a changed byte in the sealed one. */
		pm_cache_body_buf = 6000;
		pm_lock_stores.seal = NULL;
		CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
		pm_cache_close(&c);
		CHECK(store_has(store, "vault code"));
		pm_lock_stores.seal = &k2;
		pm_lock_stores.open[0] = &k2;
		CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
		CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
		CHECK(!store_has(store, "vault code"));
		CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
		{
			static unsigned char raw[PM_STORE_REC_MAX];
			unsigned long rec = c.dir.body[0].rec;

			CHECK(pm_plat_store_get(c.store, rec, raw, sizeof raw, &len) == PM_OK);
			raw[len / 2] ^= 1;
			CHECK(pm_plat_store_put(c.store, rec, raw, len, NULL, 0) == PM_OK);
		}
		CHECK(pm_cache_body_get(&c, 1, &m, &b, buf, 6000, &len, &restart) == PM_ERR_CORRUPT);
		pm_cache_close(&c);
	}
	pm_cache_body_buf = keep;
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	printf("cache read with a smaller buffer\n");
}

/* Strict: a plain record where a sealed one belongs reads as missing. */
/* A header convert can't open is fetched again: it and the newer ones go, highuid below it. */
static void
test_convert_refetch(void)
{
	static unsigned char conv[PM_CACHE_CONV_BUF], raw[2048];
	const char *store = "test-lock-convert";
	pm_lock_key k1;
	pm_cache c;
	pm_imap_hdr h[5], g;
	pm_rand rnd;
	unsigned char seed[32];
	unsigned long len, rec;
	int i;

	memset(seed, 6, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(k1.key, 0x41, 32);
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	pm_lock_stores.seal = &k1;
	pm_lock_stores.open[0] = &k1;
	pm_lock_stores.rnd = &rnd;
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(pm_cache_clear(&c) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 5; i ++) {
		mk_hdr(&h[i], 50UL - 10UL * (unsigned long)i);
	}
	CHECK(pm_cache_hdr_add(&c, h, 5) == PM_OK);
	rec = c.dir.hdr[2].rec;   /* UID 30 */
	CHECK(pm_plat_store_get(c.store, rec, raw, sizeof raw, &len) == PM_OK);
	raw[len - 1] ^= 1;
	CHECK(pm_plat_store_put(c.store, rec, raw, len, NULL, 0) == PM_OK);
	CHECK(pm_cache_convert(&c, conv, sizeof conv) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 2 && pm_cache_highuid(&c) == 29);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 20);
	pm_cache_close(&c);
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	printf("convert refetch\n");
}

static void
test_cache_strict(void)
{
	static char buf[PM_CACHE_BODY_BUF];
	const char *store = "test-lock-strict";
	pm_lock_key k1;
	pm_cache c;
	pm_imap_hdr h[3], g;
	pm_imap_msg m;
	pm_imap_body b;
	pm_folders f;
	pm_rand rnd;
	unsigned char seed[32];
	unsigned long len;
	char cur[PM_IMAP_BOX];
	int i, restart;

	memset(seed, 6, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	memset(k1.key, 0x43, 32);
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	pm_lock_stores.open[0] = &k1;
	pm_lock_stores.rnd = &rnd;

	/* Written plain, then read under strict: the meta record clears the store. */
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(pm_cache_clear(&c) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 3; i ++) {
		mk_hdr(&h[i], 3UL - (unsigned long)i);
	}
	CHECK(pm_cache_hdr_add(&c, h, 3) == PM_OK);
	pm_cache_close(&c);
	pm_lock_stores.seal = &k1;
	pm_lock_stores.strict = 1;
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(c.meta.nfolders == 0);
	pm_cache_close(&c);
	CHECK(!store_has(store, "Secret plans"));

	/* Sealed meta, a plain body and header among sealed ones. */
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_hdr_add(&c, h + 1, 2) == PM_OK);
	CHECK(put_body(&c, 1, "Sealed text", 11) == PM_OK);
	pm_lock_stores.seal = NULL;
	CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK);
	CHECK(put_body(&c, 2, "Plain text", 10) == PM_OK);
	pm_lock_stores.seal = &k1;
	CHECK(store_has(store, "Plain text") && store_has(store, "Secret plans 3"));
	CHECK(pm_cache_body_get(&c, 1, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 11);
	CHECK(pm_cache_body_get(&c, 2, &m, &b, buf, sizeof buf, &len, &restart) == PM_ERR_NOENT);
	CHECK(!pm_cache_has_body(&c, 2) && pm_cache_has_body(&c, 1));
	CHECK(pm_cache_hdr(&c, 1, &g) == PM_OK && g.uid == 2);
	/* The plain header empties the folder, so the next sync fetches it again. */
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_ERR_NOENT);
	CHECK(pm_cache_count(&c) == 0 && pm_cache_body_count(&c) == 0
		&& pm_cache_highuid(&c) == 0);
	pm_cache_close(&c);

	/* Without strict the same plain records read. */
	pm_lock_stores.strict = 0;
	pm_lock_stores.seal = NULL;
	CHECK(pm_cache_open(&c, store, 1000000UL, 30000UL) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 3);
	pm_cache_close(&c);

	/* A plain label list reads as none. */
	pm_folders_init(&f);
	strcpy(f.b[1].name, "Work/Plain");
	f.n = 2;
	CHECK(pm_folders_save(&f, "test-lock-strict-f") == PM_OK);
	CHECK(pm_folders_save_cur("Work/Plain", "test-lock-strict-f") == PM_OK);
	pm_lock_stores.strict = 1;
	CHECK(pm_folders_load(&f, cur, "test-lock-strict-f") == PM_OK);
	CHECK(f.n == 1 && strcmp(cur, "INBOX") == 0);
	pm_lock_stores.strict = 0;
	CHECK(pm_folders_load(&f, cur, "test-lock-strict-f") == PM_OK);
	CHECK(f.n == 2 && strcmp(cur, "Work/Plain") == 0);
	memset(&pm_lock_stores, 0, sizeof pm_lock_stores);
	printf("strict cache\n");
}

/* The lock record's settings MAC: the right key, a wrong one, a flipped flag. */
static void
test_rec_mac(void)
{
	pm_rand rnd;
	pm_lock rec;
	pm_lock_key k1, k2, k3, cold;
	unsigned char seed[32], buf[PM_LOCK_REC_LEN + 2 + 60 + PM_LOCK_MAC_LEN];
	unsigned char mac[PM_LOCK_MAC_LEN];
	unsigned long len, i;

	memset(seed, 9, sizeof seed);
	pm_rand_mix(&rnd, seed, 32, NULL, 0);
	CHECK(pm_lock_create(&rec, &rnd, 50, "hunter2", 7, &k1) == PM_OK);
	CHECK(pm_lock_unlock(&rec, "hunter2", 7, &k3) == PM_OK);
	CHECK(memcmp(k1.mac, k3.mac, 32) == 0);
	/* Its own subkey: not the sealing key, not the check value. */
	CHECK(memcmp(k1.mac, k1.key, 32) != 0);
	CHECK(memcmp(k1.mac, rec.check, PM_LOCK_CHECK_LEN) != 0);

	/* The record as palm/lock.c lays it out: lock, flags, idle minutes, old key, MAC. */
	pm_lock_write(&rec, buf);
	buf[PM_LOCK_REC_LEN] = 2 | 8;
	buf[PM_LOCK_REC_LEN + 1] = 5;
	for (i = 0; i < 60; i ++) {
		buf[PM_LOCK_REC_LEN + 2 + i] = (unsigned char)(i * 13);
	}
	for (len = PM_LOCK_REC_LEN + 2; len <= PM_LOCK_REC_LEN + 2 + 60; len += 60) {
		pm_lock_mac(&k1, buf, len, buf + len);
		CHECK(pm_lock_mac_ok(&k1, buf, len, buf + len));
		CHECK(pm_lock_mac_ok(&k3, buf, len, buf + len));

		/* Another passphrase's key. */
		CHECK(pm_lock_create(&rec, &rnd, 50, "hunter3", 7, &k2) == PM_OK);
		CHECK(!pm_lock_mac_ok(&k2, buf, len, buf + len));

		/* Each flag, the idle minutes, the salt, the count and the old key flipped. */
		for (i = 0; i < 4; i ++) {
			buf[PM_LOCK_REC_LEN] ^= (unsigned char)(1 << i);
			CHECK(!pm_lock_mac_ok(&k1, buf, len, buf + len));
			buf[PM_LOCK_REC_LEN] ^= (unsigned char)(1 << i);
		}
		buf[PM_LOCK_REC_LEN + 1] = 0;
		CHECK(!pm_lock_mac_ok(&k1, buf, len, buf + len));
		buf[PM_LOCK_REC_LEN + 1] = 5;
		buf[3] ^= 1;
		CHECK(!pm_lock_mac_ok(&k1, buf, len, buf + len));
		buf[3] ^= 1;
		buf[20] ^= 1;
		CHECK(!pm_lock_mac_ok(&k1, buf, len, buf + len));
		buf[20] ^= 1;
		buf[len - 1] ^= 0x80;
		CHECK(!pm_lock_mac_ok(&k1, buf, len, buf + len));
		buf[len - 1] ^= 0x80;
		/* A MAC cut short or flipped. */
		buf[len + PM_LOCK_MAC_LEN - 1] ^= 1;
		CHECK(!pm_lock_mac_ok(&k1, buf, len, buf + len));
		buf[len + PM_LOCK_MAC_LEN - 1] ^= 1;
		CHECK(pm_lock_mac_ok(&k1, buf, len, buf + len));
	}

	/* A key with no MAC key (an old key opened from its sealed copy, a wiped one) never passes. */
	cold = k1;
	memset(cold.mac, 0, sizeof cold.mac);
	pm_lock_mac(&cold, buf, PM_LOCK_REC_LEN + 2, mac);
	CHECK(!pm_lock_mac_ok(&cold, buf, PM_LOCK_REC_LEN + 2, mac));
	pm_lock_key_wipe(&k1);
	CHECK(!pm_lock_key_ok(&k1));
	for (i = 0; i < 32; i ++) {
		CHECK(k1.mac[i] == 0);
	}
	pm_lock_key_wipe(&k2);
	pm_lock_key_wipe(&k3);
	printf("record mac\n");
}

int
main(void)
{
	static unsigned char pool[65536];

	srand(4242);
	mbedtls_memory_buffer_alloc_init(pool, sizeof pool);
	test_pbkdf2();
	test_cancel();
	test_lock();
	test_rec_mac();
	test_pair_sealed();
	test_rec_seal();
	test_cache_sealed();
	test_cache_strict();
	test_cache_shrink();
	test_convert_refetch();
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all lock tests passed\n");
	return 0;
}
