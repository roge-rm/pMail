#include <string.h>

#include "pm_psk.h"
#include "pm_plat.h"

/* Record content types */
#define CT_CCS    20
#define CT_ALERT  21
#define CT_HS     22
#define CT_APP    23

/* Handshake message types */
#define HS_CH     1
#define HS_SH     2
#define HS_NST    4
#define HS_EE     8
#define HS_FIN    20
#define HS_KU     24

/* Extensions */
#define EXT_GROUPS     10
#define EXT_RSL        28    /* record_size_limit */
#define EXT_PSK        41
#define EXT_VERSIONS   43
#define EXT_PSK_MODES  45
#define EXT_KEY_SHARE  51

/* Alerts */
#define AL_CLOSE        0
#define AL_UNEXPECTED   10
#define AL_BAD_MAC      20
#define AL_OVERFLOW     22
#define AL_HS_FAILURE   40
#define AL_ILLEGAL      47
#define AL_DECODE       50
#define AL_DECRYPT      51
#define AL_USER_CANCEL  90
#define AL_MISSING_EXT  109
#define AL_UNKNOWN_PSK  115

/* ServerHello.random of a HelloRetryRequest (RFC 8446 4.1.3) */
static const unsigned char hrr_random[32] = {
	0xcf, 0x21, 0xad, 0x74, 0xe5, 0x9a, 0x61, 0x11,
	0xbe, 0x1d, 0x8c, 0x02, 0x1e, 0x65, 0xb8, 0x91,
	0xc2, 0xa2, 0x11, 0x16, 0x7a, 0xbb, 0x8c, 0x5e,
	0x07, 0x9e, 0x09, 0xe2, 0xc8, 0xa8, 0x33, 0x9c
};

static const unsigned char zeros32[32] = { 0 };

static void
put16(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static void
put24(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 16);
	p[1] = (unsigned char)(v >> 8);
	p[2] = (unsigned char)v;
}

static void
put32(unsigned char *p, pm_u32 v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static unsigned long
get16(const unsigned char *p)
{
	return ((unsigned long)p[0] << 8) | p[1];
}

static unsigned long
get24(const unsigned char *p)
{
	return ((unsigned long)p[0] << 16) | ((unsigned long)p[1] << 8) | p[2];
}

static pm_u32
get32(const unsigned char *p)
{
	return ((pm_u32)p[0] << 24) | ((pm_u32)p[1] << 16) |
		((pm_u32)p[2] << 8) | p[3];
}

/* Hash of the transcript so far, leaving it running. */
static void
tr_hash(pm_psk *t, unsigned char out[32])
{
	pm_sha256 c;

	c = t->tr;
	pm_sha256_final(&c, out);
	pm_wipe(&c, sizeof c);
}

/* Everything secret except the caller's tickets. */
static void
wipe_secrets(pm_psk *t)
{
	pm_wipe(t->key, sizeof t->key);
	pm_wipe(&t->tr, sizeof t->tr);
	pm_wipe(t->secret, sizeof t->secret);
	pm_wipe(t->res_master, sizeof t->res_master);
	pm_wipe(t->x_priv, sizeof t->x_priv);
	pm_wipe(&t->rd, sizeof t->rd);
	pm_wipe(&t->wr, sizeof t->wr);
	pm_wipe(t->rbuf, sizeof t->rbuf);
	pm_wipe(t->hbuf, sizeof t->hbuf);
	pm_wipe(t->sbuf, sizeof t->sbuf);
	t->rpos = t->rlen = 0;
	t->hlen = 0;
	t->slen = 0;
}

static int
fail(pm_psk *t, int err, const char *why)
{
	if (t->err == PM_OK) {
		t->err = err;
		t->why = why;
	}
	t->open = 0;
	wipe_secrets(t);
	return t->err;
}

/* Traffic key and IV from a secret; the sequence starts again at 0. */
static int
set_keys(pm_psk_dir *d, const unsigned char secret[32])
{
	int rc;

	if (d->secret != secret) {
		memcpy(d->secret, secret, 32);
	}
	rc = pm_hkdf_expand_label(d->secret, "key", NULL, 0, d->key, 32);
	if (rc == PM_OK) {
		rc = pm_hkdf_expand_label(d->secret, "iv", NULL, 0, d->iv, 12);
	}
	d->seq_hi = 0;
	d->seq_lo = 0;
	d->on = 1;
	return rc;
}

/* Per-record nonce: the IV with the 64-bit sequence number XORed in at the end. */
static void
make_nonce(pm_psk_dir *d, unsigned char nonce[12])
{
	unsigned char s[8];
	int i;

	put32(s, d->seq_hi);
	put32(s + 4, d->seq_lo);
	memcpy(nonce, d->iv, 12);
	for (i = 0; i < 8; i ++) {
		nonce[4 + i] ^= s[i];
	}
	d->seq_lo ++;
	if (d->seq_lo == 0) {
		d->seq_hi ++;
	}
}

static int
io_send(pm_psk *t, const unsigned char *buf, unsigned long len)
{
	return t->io.send(t->io.ctx, buf, len);
}

static int
io_read_full(pm_psk *t, unsigned char *buf, unsigned long len)
{
	long n;

	while (len > 0) {
		n = t->io.recv(t->io.ctx, buf, len);
		if (n <= 0) {
			return n == 0 ? PM_ERR_CLOSED : (int)n;
		}
		buf += n;
		len -= (unsigned long)n;
	}
	return PM_OK;
}

/*
 * Encrypt the slen bytes at sbuf + 5 as one record of the given inner
 * type and send it.
 */
static int
seal_send(pm_psk *t, int type)
{
	unsigned char nonce[12];
	unsigned long n;
	int rc;

	n = t->slen;
	t->sbuf[5 + n] = (unsigned char)type;
	n ++;
	t->sbuf[0] = CT_APP;
	t->sbuf[1] = 3;
	t->sbuf[2] = 3;
	put16(t->sbuf + 3, n + 16);
	make_nonce(&t->wr, nonce);
	pm_aead_seal(t->wr.key, nonce, t->sbuf, 5, t->sbuf + 5, n,
		t->sbuf + 5 + n);
	t->slen = 0;
	rc = io_send(t, t->sbuf, 5 + n + 16);
	pm_wipe(t->sbuf, 5 + n + 16);
	return rc;
}

/* An alert, encrypted once keys are on; errors ignored. */
static void
send_alert(pm_psk *t, int level, int desc)
{
	unsigned char rec[7];

	if (t->wr.on) {
		t->sbuf[5] = (unsigned char)level;
		t->sbuf[6] = (unsigned char)desc;
		t->slen = 2;
		seal_send(t, CT_ALERT);
	} else {
		rec[0] = CT_ALERT;
		rec[1] = 3;
		rec[2] = 3;
		rec[3] = 0;
		rec[4] = 2;
		rec[5] = (unsigned char)level;
		rec[6] = (unsigned char)desc;
		io_send(t, rec, 7);
	}
}

/* Send a fatal alert and fail. */
static int
abort_hs(pm_psk *t, int desc, int err, const char *why)
{
	if (t->err == PM_OK) {
		send_alert(t, 2, desc);
	}
	return fail(t, err, why);
}

/* An alert from the server, in rbuf. */
static int
got_alert(pm_psk *t, unsigned long n)
{
	int desc;

	if (n != 2) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad alert");
	}
	desc = t->rbuf[6];
	t->alert = desc;
	t->rpos = t->rlen = 0;
	if (desc == AL_USER_CANCEL) {
		return PM_OK;
	}
	if (desc == AL_CLOSE) {
		if (t->open) {
			t->eof = 1;
			return PM_ERR_CLOSED;
		}
		return fail(t, PM_ERR_CLOSED, "close_notify in the handshake");
	}
	/*
	 * In the handshake these mean the server didn't take our key: mbedTLS
	 * sends decrypt_error for a wrong key and missing_extension for an
	 * unknown identity (it then has no other way to do the handshake).
	 */
	if (!t->open && (desc == AL_HS_FAILURE || desc == AL_ILLEGAL ||
			desc == AL_DECRYPT || desc == AL_UNKNOWN_PSK ||
			desc == AL_BAD_MAC || desc == AL_MISSING_EXT)) {
		return fail(t, PM_ERR_PAIR, "server refused the key");
	}
	return fail(t, PM_ERR_TLS, "alert from the server");
}

/*
 * Read one record into rbuf and decrypt it. On return rtype and
 * rbuf[rpos..rlen) are its content. A ChangeCipherSpec in the handshake
 * and user_canceled are skipped.
 */
static int
read_record(pm_psk *t)
{
	unsigned char nonce[12];
	unsigned long len, n;
	int rc, type;

	for (;;) {
		t->rpos = t->rlen = 0;
		rc = io_read_full(t, t->rbuf, 5);
		if (rc != PM_OK) {
			return fail(t, rc, "read failed");
		}
		type = t->rbuf[0];
		len = get16(t->rbuf + 3);
		if (t->rbuf[1] != 3 || len == 0) {
			return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad record header");
		}
		if (len > PM_PSK_RBUF - 5) {
			return abort_hs(t, AL_OVERFLOW, PM_ERR_TLS, "record too big");
		}
		rc = io_read_full(t, t->rbuf + 5, len);
		if (rc != PM_OK) {
			return fail(t, rc == PM_ERR_CLOSED ? PM_ERR_LOST : rc,
				"read failed");
		}
		if (type == CT_CCS) {
			if (t->open || len != 1 || t->rbuf[5] != 1) {
				return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
					"unexpected ChangeCipherSpec");
			}
			continue;
		}
		if (t->rd.on) {
			if (type != CT_APP || len < 17) {
				return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
					"plain record after keys");
			}
			n = len - 16;
			make_nonce(&t->rd, nonce);
			if (pm_aead_open(t->rd.key, nonce, t->rbuf, 5, t->rbuf + 5, n,
					t->rbuf + 5 + n) != PM_OK) {
				return abort_hs(t, AL_BAD_MAC, PM_ERR_TLS,
					"record failed to decrypt");
			}
			/* Padding is zeros after the real type byte. */
			while (n > 0 && t->rbuf[5 + n - 1] == 0) {
				n --;
			}
			if (n == 0) {
				return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
					"record with no type");
			}
			n --;
			type = t->rbuf[5 + n];
			if (n > PM_PSK_PLAIN_MAX) {
				return abort_hs(t, AL_OVERFLOW, PM_ERR_TLS, "record too big");
			}
		} else {
			n = len;
			if (type != CT_HS && type != CT_ALERT) {
				return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
					"unencrypted data");
			}
		}
		if (type == CT_ALERT) {
			rc = got_alert(t, n);
			if (rc != PM_OK) {
				return rc;
			}
			continue;
		}
		if (type != CT_HS && type != CT_APP) {
			return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
				"unknown record type");
		}
		if (type == CT_HS && n == 0) {
			return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
				"empty handshake record");
		}
		t->rtype = type;
		t->rpos = 5;
		t->rlen = 5 + n;
		return PM_OK;
	}
}

/*
 * The next whole handshake message, at hbuf with *mlen bytes including
 * its 4-byte header. Call hs_done after handling it.
 */
static int
next_hs(pm_psk *t, unsigned long *mlen)
{
	unsigned long need, n;
	int rc;

	for (;;) {
		if (t->hlen >= 4) {
			need = 4 + get24(t->hbuf + 1);
			if (need > PM_PSK_HS_MAX) {
				return abort_hs(t, AL_OVERFLOW, PM_ERR_TLS,
					"handshake message too big");
			}
			if (t->hlen >= need) {
				*mlen = need;
				return PM_OK;
			}
		}
		if (t->rpos < t->rlen) {
			if (t->rtype != CT_HS) {
				return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
					"data in the middle of a handshake message");
			}
			n = t->rlen - t->rpos;
			if (n > PM_PSK_HS_MAX - t->hlen) {
				n = PM_PSK_HS_MAX - t->hlen;
			}
			memcpy(t->hbuf + t->hlen, t->rbuf + t->rpos, n);
			t->hlen += (unsigned int)n;
			t->rpos += (unsigned int)n;
			continue;
		}
		rc = read_record(t);
		if (rc != PM_OK) {
			return rc;
		}
	}
}

static void
hs_done(pm_psk *t, unsigned long mlen)
{
	memmove(t->hbuf, t->hbuf + mlen, t->hlen - mlen);
	t->hlen -= (unsigned int)mlen;
}

/* Keys change only at a record boundary, so nothing may be left over. */
static int
at_boundary(pm_psk *t)
{
	return t->hlen == 0 && t->rpos >= t->rlen;
}

void
pm_psk_early_secret(const unsigned char *psk, unsigned long psklen,
	unsigned char out[32])
{
	pm_hkdf_extract(zeros32, 32, psk, psklen, out);
}

int
pm_psk_binder(const unsigned char early[32], const char *label,
	const unsigned char hash[32], unsigned char out[32])
{
	unsigned char empty[32], bk[32], fk[32];
	int rc;

	pm_sha256_hash("", 0, empty);
	rc = pm_derive_secret(early, label, empty, bk);
	if (rc == PM_OK) {
		rc = pm_hkdf_expand_label(bk, "finished", NULL, 0, fk, 32);
	}
	if (rc == PM_OK) {
		pm_hmac_sha256(fk, 32, hash, 32, out);
	}
	pm_wipe(bk, sizeof bk);
	pm_wipe(fk, sizeof fk);
	return rc;
}

void
pm_psk_init(pm_psk *t, const pm_psk_io *io, pm_rand *rnd)
{
	memset(t, 0, sizeof *t);
	t->io = *io;
	t->rnd = rnd;
	t->modes = PM_PSK_KE | PM_PSK_DHE;
	t->compat = 1;
	t->alert = -1;
}

int
pm_psk_set_key(pm_psk *t, const char *identity, const unsigned char key[16])
{
	unsigned long n;

	n = strlen(identity);
	if (n == 0 || n > PM_PSK_ID_MAX) {
		return PM_ERR_PARAM;
	}
	memcpy(t->id, identity, n);
	t->id_len = (unsigned int)n;
	memcpy(t->key, key, PM_PSK_KEY_LEN);
	return PM_OK;
}

void
pm_psk_set_ticket(pm_psk *t, const pm_psk_ticket *tk)
{
	t->offer = tk;
}

void
pm_psk_set_mode(pm_psk *t, int modes)
{
	t->modes = modes & (PM_PSK_KE | PM_PSK_DHE);
}

/* The ticket's age in ms, or 0 if it shouldn't be offered (empty or expired). */
static int
ticket_usable(const pm_psk_ticket *tk, pm_u32 *age_ms)
{
	unsigned long now, age;

	if (tk == NULL || tk->len == 0 || tk->len > PM_PSK_TICKET_MAX) {
		return 0;
	}
	now = pm_plat_time();
	age = now >= tk->received ? now - tk->received : 0;
	if (age >= tk->lifetime) {
		return 0;
	}
	*age_ms = (pm_u32)(age * 1000UL);
	return 1;
}

/* Build and send the ClientHello, and start the transcript with it. */
static int
send_client_hello(pm_psk *t)
{
	unsigned char *p, *m, *ext, *psk_ext;
	unsigned char hash[32], early[32], pub[32];
	unsigned long n, binders;
	pm_u32 age;
	int with_ticket, rc;

	with_ticket = ticket_usable(t->offer, &age);
	t->offered = with_ticket ? 2 : 1;

	m = t->sbuf + 5;
	p = m + 4;
	*p ++ = 3;
	*p ++ = 3;
	pm_rand_bytes(t->rnd, p, 32);
	p += 32;
	if (t->compat) {
		pm_rand_bytes(t->rnd, t->sid, 32);
		*p ++ = 32;
		memcpy(p, t->sid, 32);
		p += 32;
	} else {
		*p ++ = 0;
	}
	*p ++ = 0;      /* one suite: TLS_CHACHA20_POLY1305_SHA256 */
	*p ++ = 2;
	*p ++ = 0x13;
	*p ++ = 0x03;
	*p ++ = 1;      /* compression: null */
	*p ++ = 0;
	ext = p;
	p += 2;

	put16(p, EXT_VERSIONS);
	put16(p + 2, 3);
	p[4] = 2;
	p[5] = 3;
	p[6] = 4;
	p += 7;

	if (t->modes & PM_PSK_DHE) {
		pm_rand_bytes(t->rnd, t->x_priv, 32);
		rc = pm_x25519_base(pub, t->x_priv);
		if (rc != PM_OK) {
			return fail(t, rc, "X25519 failed");
		}
		put16(p, EXT_GROUPS);
		put16(p + 2, 4);
		put16(p + 4, 2);
		put16(p + 6, 0x001d);
		p += 8;
		put16(p, EXT_KEY_SHARE);
		put16(p + 2, 2 + 4 + 32);
		put16(p + 4, 4 + 32);
		put16(p + 6, 0x001d);
		put16(p + 8, 32);
		memcpy(p + 10, pub, 32);
		p += 42;
	}

	put16(p, EXT_PSK_MODES);
	n = (t->modes & PM_PSK_DHE ? 1 : 0) + (t->modes & PM_PSK_KE ? 1 : 0);
	put16(p + 2, 1 + n);
	p[4] = (unsigned char)n;
	p += 5;
	if (t->modes & PM_PSK_DHE) {
		*p ++ = 1;      /* psk_dhe_ke */
	}
	if (t->modes & PM_PSK_KE) {
		*p ++ = 0;      /* psk_ke */
	}

	/* Records up to PM_PSK_PLAIN_MAX, plus the inner type byte. */
	put16(p, EXT_RSL);
	put16(p + 2, 2);
	put16(p + 4, PM_PSK_PLAIN_MAX + 1);
	p += 6;

	/* pre_shared_key, last: identities, then binders. */
	psk_ext = p;
	put16(p, EXT_PSK);
	p += 4;
	n = 0;
	if (with_ticket) {
		n += 2 + t->offer->len + 4;
	}
	n += 2 + t->id_len + 4;
	put16(p, n);
	p += 2;
	if (with_ticket) {
		put16(p, t->offer->len);
		memcpy(p + 2, t->offer->data, t->offer->len);
		p += 2 + t->offer->len;
		put32(p, age + t->offer->age_add);
		p += 4;
	}
	put16(p, t->id_len);
	memcpy(p + 2, t->id, t->id_len);
	p += 2 + t->id_len;
	put32(p, 0);
	p += 4;
	binders = (unsigned long)t->offered * 33;
	put16(psk_ext + 2, (unsigned long)(p - psk_ext - 4) + 2 + binders);
	put16(ext, (unsigned long)(p - ext - 2) + 2 + binders);

	/* Header with the whole length, then hash up to the binders. */
	n = (unsigned long)(p - m) + 2 + binders;
	if (n > PM_PSK_SEND_MAX) {
		return fail(t, PM_ERR_PARAM, "ClientHello too big");
	}
	m[0] = HS_CH;
	put24(m + 1, n - 4);
	pm_sha256_hash(m, (unsigned long)(p - m), hash);
	put16(p, binders);
	p += 2;
	if (with_ticket) {
		pm_psk_early_secret(t->offer->psk, 32, early);
		*p = 32;
		rc = pm_psk_binder(early, "res binder", hash, p + 1);
		p += 33;
		if (rc != PM_OK) {
			return fail(t, rc, "binder failed");
		}
	}
	pm_psk_early_secret(t->key, PM_PSK_KEY_LEN, early);
	*p = 32;
	rc = pm_psk_binder(early, "ext binder", hash, p + 1);
	p += 33;
	pm_wipe(early, sizeof early);
	if (rc != PM_OK) {
		return fail(t, rc, "binder failed");
	}

	pm_sha256_init(&t->tr);
	pm_sha256_update(&t->tr, m, n);

	t->sbuf[0] = CT_HS;
	t->sbuf[1] = 3;
	t->sbuf[2] = 1;     /* legacy_record_version for the first record */
	put16(t->sbuf + 3, n);
	rc = io_send(t, t->sbuf, 5 + n);
	if (rc != PM_OK) {
		return fail(t, rc, "send failed");
	}
	return PM_OK;
}

/* ServerHello at hbuf: check it and pick up the PSK choice and key share. */
static int
got_server_hello(pm_psk *t, unsigned long mlen, unsigned char spub[32],
	int *sel)
{
	const unsigned char *b, *e;
	unsigned long n, type, len;
	int ver, psk, ks;

	if (t->hbuf[0] != HS_SH) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS, "expected ServerHello");
	}
	b = t->hbuf + 4;
	e = t->hbuf + mlen;
	if (e - b < 2 + 32 + 1) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "short ServerHello");
	}
	if (get16(b) != 0x0303) {
		return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "bad ServerHello version");
	}
	if (memcmp(b + 2, hrr_random, 32) == 0) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
			"server asked for HelloRetryRequest");
	}
	b += 34;
	n = *b ++;
	if (n != (t->compat ? 32UL : 0UL) || (unsigned long)(e - b) < n + 3 + 2 ||
			(n > 0 && memcmp(b, t->sid, n) != 0)) {
		return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "session id not echoed");
	}
	b += n;
	if (get16(b) != 0x1303 || b[2] != 0) {
		return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "server chose another suite");
	}
	b += 3;
	n = get16(b);
	b += 2;
	if ((unsigned long)(e - b) != n) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad ServerHello length");
	}
	ver = psk = ks = 0;
	while (b < e) {
		if (e - b < 4) {
			return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad extension");
		}
		type = get16(b);
		len = get16(b + 2);
		b += 4;
		if ((unsigned long)(e - b) < len) {
			return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad extension");
		}
		if (type == EXT_VERSIONS && !ver) {
			if (len != 2 || get16(b) != 0x0304) {
				return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS,
					"server isn't TLS 1.3");
			}
			ver = 1;
		} else if (type == EXT_PSK && !psk) {
			if (len != 2 || get16(b) >= (unsigned long)t->offered) {
				return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS,
					"bad PSK identity chosen");
			}
			*sel = (int)get16(b);
			psk = 1;
		} else if (type == EXT_KEY_SHARE && !ks) {
			if (!(t->modes & PM_PSK_DHE) || len != 36 ||
					get16(b) != 0x001d || get16(b + 2) != 32) {
				return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "bad key share");
			}
			memcpy(spub, b + 4, 32);
			ks = 1;
		} else {
			return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS,
				"unexpected extension in ServerHello");
		}
		b += len;
	}
	if (!ver) {
		return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "server isn't TLS 1.3");
	}
	if (!psk) {
		return abort_hs(t, AL_ILLEGAL, PM_ERR_PAIR, "server didn't take the key");
	}
	if (!ks && !(t->modes & PM_PSK_KE)) {
		return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "no key share");
	}
	t->dhe = ks;
	return PM_OK;
}

/* EncryptedExtensions: only checked for form. */
static int
got_ee(pm_psk *t, unsigned long mlen)
{
	const unsigned char *b, *e;
	unsigned long len;

	if (t->hbuf[0] != HS_EE) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
			"expected EncryptedExtensions");
	}
	b = t->hbuf + 4;
	e = t->hbuf + mlen;
	if (e - b < 2 || get16(b) != (unsigned long)(e - b - 2)) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad EncryptedExtensions");
	}
	b += 2;
	while (b < e) {
		if (e - b < 4) {
			return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad EncryptedExtensions");
		}
		len = get16(b + 2);
		b += 4;
		if ((unsigned long)(e - b) < len) {
			return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad EncryptedExtensions");
		}
		b += len;
	}
	return PM_OK;
}

/*
 * After the ServerHello: early and handshake secrets, handshake traffic
 * keys both ways.
 */
static int
hs_keys(pm_psk *t, const unsigned char spub[32], int sel)
{
	unsigned char empty[32], th[32], tmp[32], shared[32];
	int rc;

	t->used_ticket = t->offered == 2 && sel == 0;
	if (t->used_ticket) {
		pm_psk_early_secret(t->offer->psk, 32, t->secret);
	} else {
		pm_psk_early_secret(t->key, PM_PSK_KEY_LEN, t->secret);
	}
	pm_sha256_hash("", 0, empty);
	rc = pm_derive_secret(t->secret, "derived", empty, tmp);
	if (rc != PM_OK) {
		return fail(t, rc, "key schedule");
	}
	if (t->dhe) {
		rc = pm_x25519(shared, t->x_priv, spub);
		if (rc == PM_ERR_CANCEL) {
			pm_wipe(tmp, sizeof tmp);
			return fail(t, rc, "stopped");
		}
		if (rc != PM_OK) {
			pm_wipe(tmp, sizeof tmp);
			return abort_hs(t, AL_ILLEGAL, PM_ERR_TLS, "bad X25519 share");
		}
	} else {
		memset(shared, 0, sizeof shared);
	}
	pm_wipe(t->x_priv, sizeof t->x_priv);
	pm_hkdf_extract(tmp, 32, shared, 32, t->secret);
	pm_wipe(shared, sizeof shared);
	tr_hash(t, th);
	rc = pm_derive_secret(t->secret, "c hs traffic", th, tmp);
	if (rc == PM_OK) {
		rc = set_keys(&t->wr, tmp);
	}
	if (rc == PM_OK) {
		rc = pm_derive_secret(t->secret, "s hs traffic", th, tmp);
	}
	if (rc == PM_OK) {
		rc = set_keys(&t->rd, tmp);
	}
	pm_wipe(tmp, sizeof tmp);
	if (rc != PM_OK) {
		return fail(t, rc, "key schedule");
	}
	return PM_OK;
}

/* Server Finished at hbuf: check it against the transcript before it. */
static int
check_server_finished(pm_psk *t, unsigned long mlen)
{
	unsigned char th[32], fk[32], want[32];
	int rc, ok;

	if (t->hbuf[0] != HS_FIN) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
			"expected Finished (server wants a certificate?)");
	}
	if (mlen != 4 + 32) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad Finished length");
	}
	tr_hash(t, th);
	rc = pm_hkdf_expand_label(t->rd.secret, "finished", NULL, 0, fk, 32);
	pm_hmac_sha256(fk, 32, th, 32, want);
	ok = rc == PM_OK && pm_ct_equal(want, t->hbuf + 4, 32);
	pm_wipe(fk, sizeof fk);
	pm_wipe(want, sizeof want);
	if (!ok) {
		return abort_hs(t, AL_DECRYPT, PM_ERR_TLS, "server Finished wrong");
	}
	return PM_OK;
}

/*
 * After the server Finished: master secret, application keys, then
 * our Finished under the handshake key.
 */
static int
finish(pm_psk *t)
{
	unsigned char empty[32], th[32], tmp[32], c_ap[32];
	int rc;

	tr_hash(t, th);
	pm_sha256_hash("", 0, empty);
	rc = pm_derive_secret(t->secret, "derived", empty, tmp);
	if (rc != PM_OK) {
		return fail(t, rc, "key schedule");
	}
	pm_hkdf_extract(tmp, 32, zeros32, 32, t->secret);
	rc = pm_derive_secret(t->secret, "c ap traffic", th, c_ap);
	if (rc == PM_OK) {
		rc = pm_derive_secret(t->secret, "s ap traffic", th, tmp);
	}
	if (rc == PM_OK) {
		rc = set_keys(&t->rd, tmp);
	}
	if (rc != PM_OK) {
		pm_wipe(c_ap, sizeof c_ap);
		pm_wipe(tmp, sizeof tmp);
		return fail(t, rc, "key schedule");
	}

	if (t->compat) {
		static const unsigned char ccs[6] = { CT_CCS, 3, 3, 0, 1, 1 };

		rc = io_send(t, ccs, 6);
		if (rc != PM_OK) {
			pm_wipe(c_ap, sizeof c_ap);
			pm_wipe(tmp, sizeof tmp);
			return fail(t, rc, "send failed");
		}
	}

	/* Client Finished: HMAC over the transcript up to the server Finished. */
	rc = pm_hkdf_expand_label(t->wr.secret, "finished", NULL, 0, tmp, 32);
	t->sbuf[5] = HS_FIN;
	put24(t->sbuf + 6, 32);
	pm_hmac_sha256(tmp, 32, th, 32, t->sbuf + 9);
	pm_sha256_update(&t->tr, t->sbuf + 5, 36);
	t->slen = 36;
	if (rc == PM_OK) {
		rc = seal_send(t, CT_HS);
	}
	if (rc == PM_OK) {
		tr_hash(t, th);
		rc = pm_derive_secret(t->secret, "res master", th, t->res_master);
	}
	if (rc == PM_OK) {
		rc = set_keys(&t->wr, c_ap);
	}
	pm_wipe(c_ap, sizeof c_ap);
	pm_wipe(tmp, sizeof tmp);
	pm_wipe(t->secret, sizeof t->secret);
	pm_wipe(&t->tr, sizeof t->tr);
	if (rc != PM_OK) {
		return fail(t, rc, "send failed");
	}
	return PM_OK;
}

int
pm_psk_handshake(pm_psk *t)
{
	unsigned char spub[32];
	unsigned long mlen;
	int rc, sel;

	if (t->err != PM_OK) {
		return t->err;
	}
	if (t->open || t->id_len == 0 || t->modes == 0) {
		return PM_ERR_PARAM;
	}
	if (t->rnd == NULL || !t->rnd->ready) {
		return fail(t, PM_ERR_RANDOM, "no random seed");
	}
	t->used_ticket = 0;
	t->dhe = 0;
	t->eof = 0;
	t->ntickets = 0;
	t->tickets_seen = 0;

	rc = send_client_hello(t);
	if (rc != PM_OK) {
		return rc;
	}

	/* ServerHello */
	rc = next_hs(t, &mlen);
	if (rc != PM_OK) {
		return rc;
	}
	sel = 0;
	rc = got_server_hello(t, mlen, spub, &sel);
	if (rc != PM_OK) {
		return rc;
	}
	pm_sha256_update(&t->tr, t->hbuf, mlen);
	hs_done(t, mlen);
	if (!at_boundary(t)) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
			"ServerHello not at the end of a record");
	}
	rc = hs_keys(t, spub, sel);
	if (rc != PM_OK) {
		return rc;
	}

	/* EncryptedExtensions */
	rc = next_hs(t, &mlen);
	if (rc != PM_OK) {
		return rc;
	}
	rc = got_ee(t, mlen);
	if (rc != PM_OK) {
		return rc;
	}
	pm_sha256_update(&t->tr, t->hbuf, mlen);
	hs_done(t, mlen);

	/* Finished */
	rc = next_hs(t, &mlen);
	if (rc != PM_OK) {
		return rc;
	}
	rc = check_server_finished(t, mlen);
	if (rc != PM_OK) {
		return rc;
	}
	pm_sha256_update(&t->tr, t->hbuf, mlen);
	hs_done(t, mlen);
	if (!at_boundary(t)) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
			"Finished not at the end of a record");
	}

	rc = finish(t);
	if (rc != PM_OK) {
		return rc;
	}
	t->open = 1;
	return PM_OK;
}

/* A NewSessionTicket at hbuf: keep it, the newest PM_PSK_TICKETS of them. */
static int
got_ticket(pm_psk *t, unsigned long mlen)
{
	const unsigned char *b, *e, *nonce;
	unsigned long nlen, tlen;
	pm_psk_ticket *tk;
	pm_u32 lifetime;
	int rc;

	b = t->hbuf + 4;
	e = t->hbuf + mlen;
	if (e - b < 4 + 4 + 1) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad NewSessionTicket");
	}
	lifetime = get32(b);
	nlen = b[8];
	nonce = b + 9;
	b += 9 + nlen;
	if (e - b < 2) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad NewSessionTicket");
	}
	tlen = get16(b);
	if (tlen == 0 || (unsigned long)(e - b) < 2 + tlen + 2 ||
			get16(b + 2 + tlen) != (unsigned long)(e - b - 2 - tlen - 2)) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad NewSessionTicket");
	}
	t->tickets_seen ++;
	/* One we can't keep is dropped; the connection goes on. */
	if (lifetime == 0 || tlen > PM_PSK_TICKET_MAX || nlen > 64) {
		return PM_OK;
	}
	if (t->ntickets == PM_PSK_TICKETS) {
		memmove(&t->tickets[0], &t->tickets[1],
			(PM_PSK_TICKETS - 1) * sizeof t->tickets[0]);
		t->ntickets --;
	}
	tk = &t->tickets[t->ntickets];
	rc = pm_hkdf_expand_label(t->res_master, "resumption", nonce, nlen,
		tk->psk, 32);
	if (rc != PM_OK) {
		pm_wipe(tk, sizeof *tk);
		return PM_OK;
	}
	tk->lifetime = lifetime > 604800UL ? 604800UL : lifetime;
	tk->age_add = get32(t->hbuf + 8);
	tk->received = pm_plat_time();
	tk->len = (unsigned int)tlen;
	memcpy(tk->data, b + 2, tlen);
	t->ntickets ++;
	return PM_OK;
}

/* KeyUpdate at hbuf: new read key, and ours too if asked. */
static int
got_key_update(pm_psk *t, unsigned long mlen)
{
	unsigned char next[32];
	int req, rc;

	if (mlen != 5 || t->hbuf[4] > 1) {
		return abort_hs(t, AL_DECODE, PM_ERR_TLS, "bad KeyUpdate");
	}
	req = t->hbuf[4];
	hs_done(t, mlen);
	if (!at_boundary(t)) {
		return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
			"KeyUpdate not at the end of a record");
	}
	rc = pm_hkdf_expand_label(t->rd.secret, "traffic upd", NULL, 0, next, 32);
	if (rc == PM_OK) {
		rc = set_keys(&t->rd, next);
	}
	if (rc == PM_OK && req) {
		rc = pm_psk_flush(t);
		if (rc == PM_OK) {
			t->sbuf[5] = HS_KU;
			put24(t->sbuf + 6, 1);
			t->sbuf[9] = 0;     /* update_not_requested */
			t->slen = 4 + 1;
			rc = seal_send(t, CT_HS);
		}
		if (rc == PM_OK) {
			rc = pm_hkdf_expand_label(t->wr.secret, "traffic upd", NULL, 0,
				next, 32);
		}
		if (rc == PM_OK) {
			rc = set_keys(&t->wr, next);
		}
	}
	pm_wipe(next, sizeof next);
	if (rc != PM_OK) {
		return fail(t, rc, "KeyUpdate failed");
	}
	return PM_OK;
}

/* Handshake messages after the handshake. */
static int
post_handshake(pm_psk *t)
{
	unsigned long mlen;
	int rc;

	while (t->hlen > 0 || (t->rtype == CT_HS && t->rpos < t->rlen)) {
		rc = next_hs(t, &mlen);
		if (rc != PM_OK) {
			return rc;
		}
		if (t->hbuf[0] == HS_NST) {
			rc = got_ticket(t, mlen);
			if (rc != PM_OK) {
				return rc;
			}
			hs_done(t, mlen);
		} else if (t->hbuf[0] == HS_KU) {
			rc = got_key_update(t, mlen);
			if (rc != PM_OK) {
				return rc;
			}
		} else {
			return abort_hs(t, AL_UNEXPECTED, PM_ERR_TLS,
				"unexpected handshake message");
		}
	}
	return PM_OK;
}

long
pm_psk_read(pm_psk *t, void *buf, unsigned long len)
{
	unsigned long n;
	int rc;

	if (t->err != PM_OK) {
		return t->err;
	}
	if (t->eof) {
		return PM_ERR_CLOSED;
	}
	if (!t->open || len == 0) {
		return PM_ERR_PARAM;
	}
	for (;;) {
		if (t->rtype == CT_APP && t->rpos < t->rlen && t->hlen == 0) {
			n = t->rlen - t->rpos;
			if (n > len) {
				n = len;
			}
			memcpy(buf, t->rbuf + t->rpos, n);
			t->rpos += (unsigned int)n;
			return (long)n;
		}
		if (t->hlen > 0 || (t->rtype == CT_HS && t->rpos < t->rlen)) {
			rc = post_handshake(t);
		} else {
			rc = read_record(t);
		}
		if (rc != PM_OK) {
			return rc;
		}
	}
}

int
pm_psk_write(pm_psk *t, const void *buf, unsigned long len)
{
	const unsigned char *p;
	unsigned long n;
	int rc;

	if (t->err != PM_OK) {
		return t->err;
	}
	if (!t->open) {
		return PM_ERR_PARAM;
	}
	p = (const unsigned char *)buf;
	while (len > 0) {
		n = PM_PSK_SEND_MAX - t->slen;
		if (n > len) {
			n = len;
		}
		memcpy(t->sbuf + 5 + t->slen, p, n);
		t->slen += (unsigned int)n;
		p += n;
		len -= n;
		if (t->slen == PM_PSK_SEND_MAX) {
			rc = seal_send(t, CT_APP);
			if (rc != PM_OK) {
				return fail(t, rc, "send failed");
			}
		}
	}
	return PM_OK;
}

int
pm_psk_flush(pm_psk *t)
{
	int rc;

	if (t->err != PM_OK) {
		return t->err;
	}
	if (!t->open) {
		return PM_ERR_PARAM;
	}
	if (t->slen == 0) {
		return PM_OK;
	}
	rc = seal_send(t, CT_APP);
	if (rc != PM_OK) {
		return fail(t, rc, "send failed");
	}
	return PM_OK;
}

void
pm_psk_close(pm_psk *t)
{
	if (t->open && t->err == PM_OK) {
		if (pm_psk_flush(t) == PM_OK) {
			send_alert(t, 1, AL_CLOSE);
		}
	}
	t->open = 0;
	wipe_secrets(t);
}
