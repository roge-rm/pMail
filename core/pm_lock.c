/* App lock: PBKDF2-HMAC-SHA256, the lock record, and sealing secrets. */
#include <string.h>

#include "pm_lock.h"
#include "pm_prog.h"

/* Labels for the subkeys, so none of them says anything of the others. */
static const char label_check[] = "pMail lock check 1";
static const char label_seal[] = "pMail lock seal 1";
static const char label_mac[] = "pMail lock record mac 1";

static void
put32(unsigned char *p, pm_u32 v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static pm_u32
get32(const unsigned char *p)
{
	return ((pm_u32)p[0] << 24) | ((pm_u32)p[1] << 16)
		| ((pm_u32)p[2] << 8) | (pm_u32)p[3];
}

int
pm_pbkdf2_sha256(const void *pass, unsigned long passlen, const void *salt,
	unsigned long saltlen, unsigned long iter, unsigned char *out,
	unsigned long outlen)
{
	pm_u32 ist[8], ost[8], st[8];
	unsigned char k[64], blk[64], u[32], t[32], ctr[4];
	pm_hmac h;
	pm_sha256 s;
	unsigned long done, n, i, j;
	pm_u32 idx;
	int r;

	if (iter == 0) {
		return PM_ERR_PARAM;
	}
	/* The inner and outer pad states, once. */
	memset(k, 0, sizeof k);
	if (passlen > 64) {
		pm_sha256_hash(pass, passlen, k);
	} else {
		memcpy(k, pass, passlen);
	}
	for (i = 0; i < 64; i ++) {
		k[i] ^= 0x36;
	}
	pm_sha256_init(&s);
	memcpy(ist, s.h, sizeof ist);
	pm_sha256_block(ist, k);
	for (i = 0; i < 64; i ++) {
		k[i] ^= 0x36 ^ 0x5c;
	}
	memcpy(ost, s.h, sizeof ost);
	pm_sha256_block(ost, k);

	/* What follows a 32-byte hash in the second block: padding and 768 bits. */
	memset(blk, 0, sizeof blk);
	blk[32] = 0x80;
	blk[62] = 0x03;

	r = PM_OK;
	done = 0;
	idx = 1;
	while (done < outlen && r == PM_OK) {
		put32(ctr, idx);
		pm_hmac_init(&h, pass, passlen);
		pm_hmac_update(&h, salt, saltlen);
		pm_hmac_update(&h, ctr, 4);
		pm_hmac_final(&h, u);
		memcpy(t, u, 32);
		for (j = 1; j < iter; j ++) {
			memcpy(blk, u, 32);
			memcpy(st, ist, sizeof st);
			pm_sha256_block(st, blk);
			for (i = 0; i < 8; i ++) {
				put32(blk + 4 * i, st[i]);
			}
			memcpy(st, ost, sizeof st);
			pm_sha256_block(st, blk);
			for (i = 0; i < 8; i ++) {
				put32(u + 4 * i, st[i]);
			}
			for (i = 0; i < 32; i ++) {
				t[i] ^= u[i];
			}
			if ((j & 31) == 0
				&& pm_prog(PM_PROG_COUNT, j, iter) != 0) {
				r = PM_ERR_CANCEL;
				break;
			}
		}
		if (r == PM_OK) {
			n = outlen - done < 32 ? outlen - done : 32;
			memcpy(out + done, t, n);
			done += n;
			idx ++;
		}
	}
	if (r != PM_OK) {
		pm_wipe(out, outlen);
	}
	pm_wipe(k, sizeof k);
	pm_wipe(blk, sizeof blk);
	pm_wipe(u, sizeof u);
	pm_wipe(t, sizeof t);
	pm_wipe(st, sizeof st);
	pm_wipe(ist, sizeof ist);
	pm_wipe(ost, sizeof ost);
	pm_wipe(&h, sizeof h);
	pm_wipe(&s, sizeof s);
	return r;
}

/* The check value and the sealing key from the passphrase and record. */
static int
derive(const pm_lock *rec, const char *pass, unsigned long passlen,
	unsigned char check[PM_LOCK_CHECK_LEN], pm_lock_key *key)
{
	unsigned char master[32], c[32];
	int r;

	r = pm_pbkdf2_sha256(pass, passlen, rec->salt, PM_LOCK_SALT_LEN,
		rec->iter, master, 32);
	if (r != PM_OK) {
		return r;
	}
	pm_hmac_sha256(master, 32, label_check, sizeof label_check - 1, c);
	memcpy(check, c, PM_LOCK_CHECK_LEN);
	pm_hmac_sha256(master, 32, label_seal, sizeof label_seal - 1, key->key);
	pm_hmac_sha256(master, 32, label_mac, sizeof label_mac - 1, key->mac);
	pm_wipe(master, sizeof master);
	pm_wipe(c, sizeof c);
	return PM_OK;
}

int
pm_lock_create(pm_lock *rec, pm_rand *rnd, unsigned long iter,
	const char *pass, unsigned long passlen, pm_lock_key *key)
{
	int r;

	if (iter == 0 || iter > PM_LOCK_ITER_MAX || passlen == 0) {
		return PM_ERR_PARAM;
	}
	if (!rnd->ready) {
		return PM_ERR_RANDOM;
	}
	rec->version = PM_LOCK_VERSION;
	rec->iter = (pm_u32)iter;
	pm_rand_bytes(rnd, rec->salt, PM_LOCK_SALT_LEN);
	r = derive(rec, pass, passlen, rec->check, key);
	if (r != PM_OK) {
		pm_wipe(rec, sizeof *rec);
	}
	return r;
}

int
pm_lock_unlock(const pm_lock *rec, const char *pass, unsigned long passlen,
	pm_lock_key *key)
{
	unsigned char check[PM_LOCK_CHECK_LEN];
	int r;

	if (rec->version != PM_LOCK_VERSION || rec->iter == 0
		|| rec->iter > PM_LOCK_ITER_MAX) {
		return PM_ERR_PARAM;
	}
	r = derive(rec, pass, passlen, check, key);
	if (r != PM_OK) {
		return r;
	}
	if (!pm_ct_equal(check, rec->check, PM_LOCK_CHECK_LEN)) {
		pm_lock_key_wipe(key);
		r = PM_ERR_PASSPHRASE;
	}
	pm_wipe(check, sizeof check);
	return r;
}

void
pm_lock_write(const pm_lock *rec, unsigned char out[PM_LOCK_REC_LEN])
{
	out[0] = rec->version;
	memcpy(out + 1, rec->salt, PM_LOCK_SALT_LEN);
	put32(out + 17, rec->iter);
	memcpy(out + 21, rec->check, PM_LOCK_CHECK_LEN);
}

int
pm_lock_read(pm_lock *rec, const unsigned char *in, unsigned long len)
{
	pm_u32 iter;

	if (len != PM_LOCK_REC_LEN || in[0] != PM_LOCK_VERSION) {
		return PM_ERR_CORRUPT;
	}
	iter = get32(in + 17);
	if (iter == 0 || iter > PM_LOCK_ITER_MAX) {
		return PM_ERR_CORRUPT;
	}
	rec->version = in[0];
	memcpy(rec->salt, in + 1, PM_LOCK_SALT_LEN);
	rec->iter = iter;
	memcpy(rec->check, in + 21, PM_LOCK_CHECK_LEN);
	return PM_OK;
}

void
pm_lock_key_wipe(pm_lock_key *key)
{
	pm_wipe(key, sizeof *key);
}

void
pm_lock_mac(const pm_lock_key *key, const unsigned char *data,
	unsigned long len, unsigned char mac[PM_LOCK_MAC_LEN])
{
	unsigned char full[32];

	pm_hmac_sha256(key->mac, 32, data, len, full);
	memcpy(mac, full, PM_LOCK_MAC_LEN);
	pm_wipe(full, sizeof full);
}

int
pm_lock_mac_ok(const pm_lock_key *key, const unsigned char *data,
	unsigned long len, const unsigned char *mac)
{
	unsigned char want[PM_LOCK_MAC_LEN], any;
	int i, ok;

	any = 0;
	for (i = 0; i < 32; i ++) {
		any |= key->mac[i];
	}
	if (any == 0) {
		return 0;
	}
	pm_lock_mac(key, data, len, want);
	ok = pm_ct_equal(want, mac, PM_LOCK_MAC_LEN);
	pm_wipe(want, sizeof want);
	return ok;
}

int
pm_lock_key_ok(const pm_lock_key *key)
{
	unsigned char any;
	int i;

	any = 0;
	for (i = 0; i < 32; i ++) {
		any |= key->key[i];
	}
	return any != 0;
}

static void
make_aad(unsigned char aad[5], unsigned char kind, pm_u32 id)
{
	aad[0] = kind;
	put32(aad + 1, id);
}

int
pm_lock_seal(const pm_lock_key *key, unsigned char kind, pm_u32 id,
	pm_rand *rnd, const void *plain, unsigned long len, unsigned char *out)
{
	unsigned char aad[5];

	if (len > PM_LOCK_MAX_PLAIN) {
		return PM_ERR_PARAM;
	}
	if (!rnd->ready) {
		return PM_ERR_RANDOM;
	}
	make_aad(aad, kind, id);
	pm_rand_bytes(rnd, out, 12);
	memmove(out + 12, plain, len);
	pm_aead_seal(key->key, out, aad, 5, out + 12, len, out + 12 + len);
	return PM_OK;
}

int
pm_lock_open(const pm_lock_key *key, unsigned char kind, pm_u32 id,
	const unsigned char *in, unsigned long inlen, unsigned char *out,
	unsigned long *outlen)
{
	unsigned char aad[5];
	unsigned long len;

	if (inlen < PM_LOCK_OVERHEAD
		|| inlen - PM_LOCK_OVERHEAD > PM_LOCK_MAX_PLAIN) {
		return PM_ERR_CORRUPT;
	}
	len = inlen - PM_LOCK_OVERHEAD;
	make_aad(aad, kind, id);
	/* pm_aead_open works in place, so check on a copy to leave out alone on failure. */
	memmove(out, in + 12, len);
	if (pm_aead_open(key->key, in, aad, 5, out, len, in + 12 + len) != PM_OK) {
		pm_wipe(out, len);
		return PM_ERR_CORRUPT;
	}
	*outlen = len;
	return PM_OK;
}

/* Sealed records in stores */

pm_lock_ctx pm_lock_stores;

int
pm_lock_rec_sealed(const unsigned char *rec, unsigned long len)
{
	return len >= PM_LOCK_REC_OVERHEAD && rec[0] == PM_LOCK_MARK;
}

static void
put_le32(unsigned char *p, pm_u32 v)
{
	p[0] = (unsigned char)v;
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)(v >> 16);
	p[3] = (unsigned char)(v >> 24);
}

int
pm_lock_stream_start(pm_lock_stream *s, const pm_lock_ctx *ctx,
	unsigned char kind, pm_u32 id, unsigned char head[PM_LOCK_REC_HEAD])
{
	static const unsigned char zeros[11] = { 0 };
	unsigned char aad[5];

	if (ctx->seal == NULL || !pm_lock_key_ok(ctx->seal)) {
		return PM_ERR_LOCKED;
	}
	if (ctx->rnd == NULL || !ctx->rnd->ready) {
		return PM_ERR_RANDOM;
	}
	memcpy(s->key, ctx->seal->key, 32);
	pm_rand_bytes(ctx->rnd, s->nonce, 12);
	head[0] = PM_LOCK_MARK;
	memcpy(head + 1, s->nonce, 12);
	/* As pm_aead_seal: the Poly1305 key from block 0, the text from block 1. */
	pm_chacha20_block(s->key, 0, s->nonce, s->ks);
	pm_poly1305_init(&s->mac, s->ks);
	make_aad(aad, kind, id);
	pm_poly1305_update(&s->mac, aad, 5);
	pm_poly1305_update(&s->mac, zeros, 11);
	s->ctr = 1;
	s->used = 64;
	s->len = 0;
	return PM_OK;
}

void
pm_lock_stream_data(pm_lock_stream *s, unsigned char *data, unsigned long len)
{
	unsigned long i, n;

	for (i = 0; i < len; ) {
		/* Whole blocks straight from pm_chacha20_xor, the rest from ks. */
		if (s->used == 64 && len - i >= 64) {
			n = (len - i) & ~63UL;
			pm_chacha20_xor(s->key, s->ctr, s->nonce, data + i, data + i, n);
			s->ctr += (pm_u32)(n >> 6);
			i += n;
			continue;
		}
		if (s->used == 64) {
			pm_chacha20_block(s->key, s->ctr ++, s->nonce, s->ks);
			s->used = 0;
		}
		data[i ++] ^= s->ks[s->used ++];
	}
	pm_poly1305_update(&s->mac, data, len);
	s->len += len;
}

void
pm_lock_stream_end(pm_lock_stream *s, unsigned char tag[16])
{
	static const unsigned char zeros[16] = { 0 };
	unsigned char lens[16];

	pm_poly1305_update(&s->mac, zeros, (16 - (s->len & 15)) & 15);
	memset(lens, 0, sizeof lens);
	put_le32(lens, 5);
	put_le32(lens + 8, (pm_u32)s->len);
	pm_poly1305_update(&s->mac, lens, 16);
	pm_poly1305_final(&s->mac, tag);
	pm_wipe(s, sizeof *s);
}

int
pm_lock_rec_seal(const pm_lock_ctx *ctx, unsigned char kind, pm_u32 id,
	unsigned char *buf, unsigned long len)
{
	pm_lock_stream s;
	int err;

	err = pm_lock_stream_start(&s, ctx, kind, id, buf);
	if (err != PM_OK) {
		return err;
	}
	pm_lock_stream_data(&s, buf + PM_LOCK_REC_HEAD, len);
	pm_lock_stream_end(&s, buf + PM_LOCK_REC_HEAD + len);
	return PM_OK;
}

int
pm_lock_rec_open(const pm_lock_ctx *ctx, unsigned char kind, pm_u32 id,
	unsigned char *buf, unsigned long len, int *which)
{
	unsigned char aad[5];
	unsigned long n;
	int i, tried;

	if (!pm_lock_rec_sealed(buf, len)) {
		return PM_ERR_CORRUPT;
	}
	n = len - PM_LOCK_REC_OVERHEAD;
	make_aad(aad, kind, id);
	tried = 0;
	for (i = 0; i < 2; i ++) {
		if (ctx->open[i] == NULL || !pm_lock_key_ok(ctx->open[i])) {
			continue;
		}
		tried = 1;
		if (pm_aead_open(ctx->open[i]->key, buf + 1, aad, 5,
			buf + PM_LOCK_REC_HEAD, n, buf + PM_LOCK_REC_HEAD + n) == PM_OK)
		{
			if (which != NULL) {
				*which = i;
			}
			return PM_OK;
		}
	}
	return tried ? PM_ERR_CORRUPT : PM_ERR_LOCKED;
}

#ifdef PM_CACHE_PART

int
pm_lock_rec_check(const pm_lock_ctx *ctx, unsigned char kind, pm_u32 id,
	pm_lock_reader rd, void *arg, unsigned long len, int *which)
{
	static const unsigned char zeros[16] = { 0 };
	unsigned char head[PM_LOCK_REC_HEAD], piece[256], tag[16], lens[16], aad[5];
	pm_poly1305 mac;
	unsigned long off, n, clen;
	int i, tried, err;
	unsigned char d;

	if (len < PM_LOCK_REC_OVERHEAD || rd(arg, 0, head, sizeof head) != PM_OK
		|| head[0] != PM_LOCK_MARK)
	{
		return PM_ERR_CORRUPT;
	}
	clen = len - PM_LOCK_REC_OVERHEAD;
	make_aad(aad, kind, id);
	tried = 0;
	err = PM_ERR_CORRUPT;
	for (i = 0; i < 2 && err != PM_OK; i ++) {
		if (ctx->open[i] == NULL || !pm_lock_key_ok(ctx->open[i])) {
			continue;
		}
		tried = 1;
		/* As pm_aead_open: the Poly1305 key from block 0, over the ciphertext. */
		pm_chacha20_block(ctx->open[i]->key, 0, head + 1, piece);
		pm_poly1305_init(&mac, piece);
		pm_poly1305_update(&mac, aad, 5);
		pm_poly1305_update(&mac, zeros, 11);
		for (off = 0; off < clen; off += n) {
			n = clen - off < sizeof piece ? clen - off : sizeof piece;
			if (rd(arg, PM_LOCK_REC_HEAD + off, piece, n) != PM_OK) {
				pm_wipe(&mac, sizeof mac);
				return PM_ERR_CORRUPT;
			}
			pm_poly1305_update(&mac, piece, n);
		}
		pm_poly1305_update(&mac, zeros, (16 - (clen & 15)) & 15);
		memset(lens, 0, sizeof lens);
		put_le32(lens, 5);
		put_le32(lens + 8, (pm_u32)clen);
		pm_poly1305_update(&mac, lens, 16);
		pm_poly1305_final(&mac, lens);
		if (rd(arg, len - 16, tag, 16) != PM_OK) {
			return PM_ERR_CORRUPT;
		}
		d = 0;
		for (n = 0; n < 16; n ++) {
			d |= (unsigned char)(lens[n] ^ tag[n]);
		}
		if (d == 0) {
			err = PM_OK;
			if (which != NULL) {
				*which = i;
			}
		}
	}
	pm_wipe(piece, sizeof piece);
	pm_wipe(&mac, sizeof mac);
	return tried ? err : PM_ERR_LOCKED;
}

void
pm_lock_rec_xor(const pm_lock_ctx *ctx, int which, const unsigned char nonce[12],
	unsigned long off, unsigned char *data, unsigned long n)
{
	pm_chacha20_xor(ctx->open[which]->key, (pm_u32)(1 + off / 64), nonce, data, data, n);
}

#endif
