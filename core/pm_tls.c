#include <stdarg.h>
#include <string.h>
#include <time.h>

#include "pm_tls.h"
#include "pm_plat.h"
#include "pm_prog.h"
#include "trust_anchors.h"
#include "mbedtls/memory_buffer_alloc.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/error.h"
#include "psa/crypto.h"

/* Returned by the socket callbacks; the pm_plat error is in net_err. */
#define PM_TLS_EIO  (-0x004C)

/* Group numbers (IANA) for the names. */
#define GROUP_P256    0x0017
#define GROUP_P384    0x0018
#define GROUP_X25519  0x001D

static const uint16_t groups[] = {
	MBEDTLS_SSL_IANA_TLS_GROUP_X25519,
	MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1,
	MBEDTLS_SSL_IANA_TLS_GROUP_NONE
};

/* What Gmail's chains are signed with, and what its servers sign with. */
/*
 * The CE build leaves ECDSA out, so Gmail sends its RSA chain: verifying
 * its ECDSA signature takes 2.7 s on the 360LX, RSA-2048 0.5 s, and
 * Gmail drops a handshake that takes over about 10 s.
 */
static const uint16_t sig_algs[] = {
#ifndef PM_CE
	MBEDTLS_TLS1_3_SIG_ECDSA_SECP256R1_SHA256,
	MBEDTLS_TLS1_3_SIG_ECDSA_SECP384R1_SHA384,
#endif
	MBEDTLS_TLS1_3_SIG_RSA_PSS_RSAE_SHA256,
	MBEDTLS_TLS1_3_SIG_RSA_PSS_RSAE_SHA384,
	MBEDTLS_TLS1_3_SIG_RSA_PKCS1_SHA256,
	MBEDTLS_TLS1_3_SIG_RSA_PKCS1_SHA384,
	MBEDTLS_TLS1_3_SIG_NONE
};

/* The pm_rand of the open connection, for PSA's random numbers. */
static pm_rand *cur_rand;

/*
 * Platform calls for mbedTLS (see pm_mbedtls_config.h): the clock from
 * pm_plat, and no allocation outside a pm_tls pool.
 */
int64_t
pm_mbedtls_time(int64_t *t)
{
	int64_t now;

	now = pm_plat_time();
	if (t != NULL) {
		*t = now;
	}
	return now;
}

mbedtls_ms_time_t
mbedtls_ms_time(void)
{
	return (mbedtls_ms_time_t)pm_plat_time() * 1000;
}

void *
pm_mbedtls_no_calloc(size_t n, size_t size)
{
	(void)n;
	(void)size;
	return NULL;
}

void
pm_mbedtls_no_free(void *p)
{
	(void)p;
}

/* UTC date and time from seconds since 1970 (days to civil date). */
struct tm *
mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *tm_buf)
{
	unsigned long secs, days, era, doe, yoe, doy, mp;
	long y;
	unsigned d, m;

	secs = (unsigned long)*tt;    /* from pm_plat_time, so it fits */
	days = secs / 86400UL;
	secs %= 86400UL;
	memset(tm_buf, 0, sizeof *tm_buf);
	tm_buf->tm_hour = (int)(secs / 3600UL);
	tm_buf->tm_min = (int)(secs / 60UL % 60UL);
	tm_buf->tm_sec = (int)(secs % 60UL);

	/* Shift to 0000-03-01, then 400-year eras of 146097 days. */
	days += 719468UL;
	era = days / 146097UL;
	doe = days - era * 146097UL;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = (long)(yoe + era * 400UL);
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d = (unsigned)(doy - (153 * mp + 2) / 5 + 1);
	m = (unsigned)(mp < 10 ? mp + 3 : mp - 9);
	if (m <= 2) {
		y ++;
	}
	tm_buf->tm_year = (int)(y - 1900);
	tm_buf->tm_mon = (int)m - 1;
	tm_buf->tm_mday = (int)d;
	return tm_buf;
}

/* Append to a snprintf buffer, counting what didn't fit as well. */
static void
put(char *s, size_t n, size_t *pos, char c)
{
	if (*pos + 1 < n) {
		s[*pos] = c;
	}
	(*pos) ++;
}

/*
 * The snprintf mbedTLS uses for names and numbers in certificates:
 * %s, %c, %d, %u, %X, with a 0 flag and a width.
 */
int
pm_mbedtls_snprintf(char *s, size_t n, const char *fmt, ...)
{
	va_list ap;
	size_t pos;
	char num[12];
	const char *p;

	va_start(ap, fmt);
	pos = 0;
	for (p = fmt; *p != 0; p ++) {
		int zero, width, len;
		unsigned long v;
		const char *str;

		if (*p != '%') {
			put(s, n, &pos, *p);
			continue;
		}
		p ++;
		zero = 0;
		width = 0;
		if (*p == '0') {
			zero = 1;
			p ++;
		}
		while (*p >= '0' && *p <= '9') {
			width = width * 10 + (*p - '0');
			p ++;
		}
		len = 0;
		str = num;
		switch (*p) {
		case 's':
			str = va_arg(ap, const char *);
			len = (int)strlen(str);
			break;
		case 'c':
			num[0] = (char)va_arg(ap, int);
			len = 1;
			break;
		case 'd':
		case 'u':
		case 'X':
			if (*p == 'd') {
				int iv = va_arg(ap, int);

				if (iv < 0) {
					put(s, n, &pos, '-');
					iv = -iv;
				}
				v = (unsigned long)iv;
			} else {
				v = (unsigned long)va_arg(ap, unsigned);
			}
			do {
				unsigned dig;

				dig = (unsigned)(*p == 'X' ? v % 16 : v % 10);
				num[sizeof num - 1 - len] = (char)(dig < 10 ? '0' + dig : 'A' + dig - 10);
				len ++;
				v = *p == 'X' ? v / 16 : v / 10;
			} while (v != 0);
			str = num + sizeof num - len;
			break;
		case '%':
			num[0] = '%';
			len = 1;
			break;
		default:
			va_end(ap);
			return -1;
		}
		while (width > len) {
			put(s, n, &pos, zero ? '0' : ' ');
			width --;
		}
		while (len -- > 0) {
			put(s, n, &pos, *str ++);
		}
	}
	va_end(ap);
	if (n > 0) {
		s[pos < n ? pos : n - 1] = 0;
	}
	return (int)pos;
}

/* PSA's random numbers come from the open connection's pm_rand. */
psa_status_t
mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *ctx,
	uint8_t *output, size_t output_size, size_t *output_length)
{
	(void)ctx;
	if (cur_rand == NULL || !cur_rand->ready) {
		return PSA_ERROR_INSUFFICIENT_ENTROPY;
	}
	pm_rand_bytes(cur_rand, output, (unsigned long)output_size);
	*output_length = output_size;
	return PSA_SUCCESS;
}

/*
 * An mbedTLS error that comes down to a failed allocation. Errors are
 * a high-level code plus a low-level one (0x0002 to 0x007F) added.
 */
static int
is_nomem(int ret)
{
	unsigned long e, high, low;

	if (ret == PSA_ERROR_INSUFFICIENT_MEMORY) {
		return 1;
	}
	if (ret >= 0) {
		return 0;
	}
	e = (unsigned long)-(long)ret;
	high = e & 0xFF80UL;
	low = e & 0x007FUL;
	return high == (unsigned long)-MBEDTLS_ERR_SSL_ALLOC_FAILED
		|| high == (unsigned long)-MBEDTLS_ERR_X509_ALLOC_FAILED
		|| high == (unsigned long)-MBEDTLS_ERR_PK_ALLOC_FAILED
		|| high == (unsigned long)-MBEDTLS_ERR_ECP_ALLOC_FAILED
		|| high == (unsigned long)-MBEDTLS_ERR_CIPHER_ALLOC_FAILED
		|| high == (unsigned long)-MBEDTLS_ERR_MD_ALLOC_FAILED
		|| low == (unsigned long)-MBEDTLS_ERR_ASN1_ALLOC_FAILED
		|| low == (unsigned long)-MBEDTLS_ERR_MPI_ALLOC_FAILED;
}

int
pm_tls_load_anchors(mbedtls_x509_crt *chain)
{
	const pm_trust_anchor *ta;
	unsigned long num, i;
	int ret;

	ta = pm_trust_anchors(&num);
	for (i = 0; i < num; i ++) {
		/* The DER stays in the arrays; only the parsed fields are allocated. */
		ret = mbedtls_x509_crt_parse_der_nocopy(chain, ta[i].der,
			(size_t)ta[i].len);
		if (ret != 0) {
			return is_nomem(ret) ? PM_ERR_NOMEM : PM_ERR_TLS;
		}
	}
	return PM_OK;
}

void
pm_tls_init(pm_tls *t, unsigned char *buf, unsigned long buf_len)
{
	memset(t, 0, sizeof *t);
	t->buf = buf;
	t->buf_len = buf_len;
	t->sock = -1;
}

int
pm_tls_map_error(int tls_err, unsigned long vflags, int net_err,
	unsigned long now)
{
	if (tls_err == 0) {
		return net_err;
	}
	if (tls_err == PM_TLS_EIO) {
		return net_err != PM_OK ? net_err : PM_ERR_LOST;
	}
	if (tls_err == MBEDTLS_ERR_SSL_CONN_EOF) {
		return PM_ERR_CLOSED;
	}
	if (tls_err == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
		return PM_ERR_CLOSED;
	}
	if (tls_err == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED
		|| tls_err == MBEDTLS_ERR_SSL_BAD_CERTIFICATE)
	{
		/* A not-yet-valid certificate with nothing else wrong is the clock's doing. */
		if (now < PM_BUILD_TIME
			|| vflags == MBEDTLS_X509_BADCERT_FUTURE)
		{
			return PM_ERR_CLOCK;
		}
		if ((vflags & MBEDTLS_X509_BADCERT_EXPIRED) != 0
			&& (vflags & ~(unsigned long)MBEDTLS_X509_BADCERT_EXPIRED) == 0)
		{
			return PM_ERR_CERTDATE;
		}
		return PM_ERR_BADCERT;
	}
	if (is_nomem(tls_err)) {
		return PM_ERR_NOMEM;
	}
	return PM_ERR_TLS;
}

/*
 * Pick the key exchange group out of the server's plain handshake:
 * key_share in a TLS 1.3 ServerHello, the named curve in a TLS 1.2
 * ServerKeyExchange. Fed every byte received until the first record
 * that isn't a plain handshake one.
 */
static void
sniff_msg(pm_tls *t, unsigned type, const unsigned char *p, unsigned len)
{
	unsigned i, ext_end;

	if (type == 12 && len >= 3 && p[0] == 3) {
		t->group = (p[1] << 8) | p[2];
		return;
	}
	if (type != 2) {
		return;
	}
	/* version, random, session ID, suite, compression */
	i = 2 + 32;
	if (i >= len) {
		return;
	}
	i += 1 + p[i];
	i += 2 + 1;
	if (i + 2 > len) {
		return;
	}
	ext_end = i + 2 + ((p[i] << 8) | p[i + 1]);
	i += 2;
	while (i + 4 <= len && i + 4 <= ext_end) {
		unsigned et, el;

		et = (p[i] << 8) | p[i + 1];
		el = (p[i + 2] << 8) | p[i + 3];
		i += 4;
		if (et == 51 && el >= 2 && i + 2 <= len) {
			t->group = (p[i] << 8) | p[i + 1];
		}
		i += el;
	}
}

static void
sniff(pm_tls *t, const unsigned char *p, unsigned long n)
{
	pm_tls_sniff *s;

	s = &t->sniff;
	while (n > 0 && !s->done) {
		unsigned char b;

		b = *p ++;
		n --;
		if (s->hdr_got < 5) {
			s->hdr[s->hdr_got ++] = b;
			if (s->hdr_got == 5) {
				if (s->hdr[0] != 22) {
					s->done = 1;
				}
				s->rec_left = ((unsigned long)s->hdr[3] << 8) | s->hdr[4];
				if (s->rec_left == 0) {
					s->hdr_got = 0;
				}
			}
			continue;
		}
		if (-- s->rec_left == 0) {
			s->hdr_got = 0;
		}
		if (s->mhdr_got < 4) {
			s->mhdr[s->mhdr_got ++] = b;
			if (s->mhdr_got == 4) {
				s->msg_left = ((unsigned long)s->mhdr[1] << 16)
					| ((unsigned long)s->mhdr[2] << 8) | s->mhdr[3];
				s->cap_len = 0;
				if (s->msg_left == 0) {
					s->mhdr_got = 0;
				}
			}
			continue;
		}
		if (s->cap_len < sizeof s->cap) {
			s->cap[s->cap_len ++] = b;
		}
		if (-- s->msg_left == 0) {
			sniff_msg(t, s->mhdr[0], s->cap, s->cap_len);
			s->mhdr_got = 0;
		}
	}
}

static int
send_cb(void *ctx, const unsigned char *buf, size_t len)
{
	pm_tls *t;
	long n;

	t = (pm_tls *)ctx;
	n = pm_plat_send(t->sock, buf, (unsigned long)len, t->timeout_ms);
	if (n <= 0) {
		t->net_err = n < 0 ? (int)n : PM_ERR_LOST;
		return PM_TLS_EIO;
	}
	return (int)n;
}

static int
recv_cb(void *ctx, unsigned char *buf, size_t len)
{
	pm_tls *t;
	long n;

	t = (pm_tls *)ctx;
	n = pm_plat_recv(t->sock, buf, (unsigned long)len, t->timeout_ms);
	if (n == PM_ERR_CLOSED) {
		t->net_err = PM_ERR_CLOSED;
		return 0;
	}
	if (n <= 0) {
		t->net_err = n < 0 ? (int)n : PM_ERR_CLOSED;
		return PM_TLS_EIO;
	}
	if (!t->sniff.done) {
		sniff(t, buf, (unsigned long)n);
	}
	return (int)n;
}

/* Called for each certificate of the server's chain. */
static int
verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
	(void)crt;
	(void)depth;
	(void)flags;
	((pm_tls *)ctx)->certs_seen = 1;
	return 0;
}

/*
 * Free mbedTLS's state and wipe the pool (it held the session keys)
 * and the write queue (it can hold a login line).
 */
static void
release(pm_tls *t)
{
	mbedtls_platform_zeroize(t->out, sizeof t->out);
	t->out_len = 0;
	if (t->sock >= 0) {
		pm_plat_close(t->sock);
		t->sock = -1;
	}
	t->open = 0;
	if (!t->live) {
		return;
	}
	mbedtls_ssl_free(&t->ssl);
	mbedtls_ssl_config_free(&t->conf);
	mbedtls_x509_crt_free(&t->ca);
	mbedtls_psa_crypto_free();
#ifdef PM_TLS_MEMSTATS
	{
		size_t used, blocks;

		mbedtls_memory_buffer_alloc_max_get(&used, &blocks);
		t->heap_peak = (unsigned long)used;
	}
#endif
	mbedtls_memory_buffer_alloc_free();
	mbedtls_platform_zeroize(t->buf, (size_t)t->buf_len);
	cur_rand = NULL;
	t->live = 0;
}


/* Note the error once, then close and free everything. */
static int
fail(pm_tls *t, int tls_err)
{
	if (t->err == PM_OK) {
		t->tls_err = tls_err;
		if (t->live) {
			t->vflags = mbedtls_ssl_get_verify_result(&t->ssl);
		}
		t->err = pm_tls_map_error(tls_err, t->vflags, t->net_err,
			pm_plat_time());
		if (t->err == PM_OK) {
			t->err = PM_ERR_CLOSED;
		}
	}
	release(t);
	return t->err;
}

/* Forget a saved session and wipe its keys. */
static void
drop_session(pm_tls_session *ps)
{
	mbedtls_platform_zeroize(ps->data, sizeof ps->data);
	ps->len = 0;
	ps->valid = 0;
}

/*
 * Keep the session from the last handshake or ticket for the next
 * connect. sess->host was set to this connection's host by offer_session.
 */
static void
save_session(pm_tls *t)
{
	mbedtls_ssl_session s;
	size_t len;

	if (t->sess == NULL) {
		return;
	}
	drop_session(t->sess);
	mbedtls_ssl_session_init(&s);
	if (mbedtls_ssl_get_session(&t->ssl, &s) == 0
		&& mbedtls_ssl_session_save(&s, t->sess->data,
			sizeof t->sess->data, &len) == 0)
	{
		t->sess->len = (unsigned long)len;
		t->sess->valid = 1;
	}
	mbedtls_ssl_session_free(&s);
}

/*
 * Offer the saved session if it's for this host. One for another host
 * is dropped, so the record only ever holds a session for its host.
 */
static void
offer_session(pm_tls *t, const char *host)
{
	pm_tls_session *ps;
	mbedtls_ssl_session s;

	ps = t->sess;
	if (ps == NULL) {
		return;
	}
	if (strcmp(ps->host, host) != 0) {
		drop_session(ps);
		strcpy(ps->host, host);
		return;
	}
	if (!ps->valid) {
		return;
	}
	mbedtls_ssl_session_init(&s);
	if (mbedtls_ssl_session_load(&s, ps->data, (size_t)ps->len) == 0
		&& mbedtls_ssl_set_session(&t->ssl, &s) == 0)
	{
		t->offered = 1;
	} else {
		drop_session(ps);
	}
	mbedtls_ssl_session_free(&s);
}

/* Set up mbedTLS in the pool for a connection to host. */
static int
setup(pm_tls *t, pm_rand *r, const char *host)
{
	mbedtls_ssl_config *conf;
	int ret;

	mbedtls_memory_buffer_alloc_init(t->buf, (size_t)t->buf_len);
	cur_rand = r;
	t->live = 1;
	mbedtls_ssl_init(&t->ssl);
	mbedtls_ssl_config_init(&t->conf);
	mbedtls_x509_crt_init(&t->ca);

	if (psa_crypto_init() != PSA_SUCCESS) {
		return MBEDTLS_ERR_SSL_ALLOC_FAILED;
	}
	ret = pm_tls_load_anchors(&t->ca);
	if (ret != PM_OK) {
		return ret == PM_ERR_NOMEM ? MBEDTLS_ERR_X509_ALLOC_FAILED
			: MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}

	conf = &t->conf;
	ret = mbedtls_ssl_config_defaults(conf, MBEDTLS_SSL_IS_CLIENT,
		MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
	if (ret != 0) {
		return ret;
	}
	mbedtls_ssl_conf_min_tls_version(conf, MBEDTLS_SSL_VERSION_TLS1_2);
	mbedtls_ssl_conf_max_tls_version(conf, t->tls12_only
		? MBEDTLS_SSL_VERSION_TLS1_2 : MBEDTLS_SSL_VERSION_TLS1_3);
	mbedtls_ssl_conf_authmode(conf, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_ca_chain(conf, &t->ca, NULL);
	mbedtls_ssl_conf_rng(conf, pm_rand_fill, r);
	mbedtls_ssl_conf_verify(conf, verify_cb, t);
	mbedtls_ssl_conf_groups(conf, groups);
	mbedtls_ssl_conf_sig_algs(conf, sig_algs);
	mbedtls_ssl_conf_session_tickets(conf, MBEDTLS_SSL_SESSION_TICKETS_ENABLED);
	mbedtls_ssl_conf_tls13_enable_signal_new_session_tickets(conf,
		MBEDTLS_SSL_TLS1_3_SIGNAL_NEW_SESSION_TICKETS_ENABLED);

	ret = mbedtls_ssl_setup(&t->ssl, conf);
	if (ret != 0) {
		return ret;
	}
	ret = mbedtls_ssl_set_hostname(&t->ssl, host);
	if (ret != 0) {
		return ret;
	}
	offer_session(t, host);
	mbedtls_ssl_set_bio(&t->ssl, t, send_cb, recv_cb, NULL);
	return 0;
}

/* Reset the per-connection state. */
static void
reset(pm_tls *t)
{
	t->err = PM_OK;
	t->net_err = PM_OK;
	t->tls_err = 0;
	t->vflags = 0;
	t->offered = 0;
	t->certs_seen = 0;
	t->resumed = 0;
	t->group = 0;
	t->tickets = 0;
	t->heap_peak = 0;
	memset(&t->sniff, 0, sizeof t->sniff);
}

/* Set up, connect and handshake. Returns 0 or an mbedTLS error. */
static int
attempt(pm_tls *t, pm_rand *r, const char *host, unsigned short port)
{
	unsigned long t0;
	long sock;
	int ret;

	ret = setup(t, r, host);
	if (ret != 0) {
		return ret;
	}
	t0 = pm_plat_msec();
	sock = pm_plat_connect(host, port, t->timeout_ms);
	if (sock < 0) {
		t->net_err = (int)sock;
		return PM_TLS_EIO;
	}
	t->sock = sock;
	t->open = 1;
	t->connect_ms = pm_plat_msec() - t0;
	if (pm_prog(PM_PROG_SECURE, 2, 0)) {
		t->net_err = PM_ERR_CANCEL;
		return PM_TLS_EIO;
	}

	t0 = pm_plat_msec();
	ret = mbedtls_ssl_handshake(&t->ssl);
	t->handshake_ms = pm_plat_msec() - t0;
	return ret;
}

int
pm_tls_open(pm_tls *t, pm_rand *r, const char *host,
	unsigned short port, pm_tls_session *sess, unsigned long timeout_ms)
{
	int err, ret;

	if (t->buf == NULL || t->open || strlen(host) >= PM_TLS_HOST_MAX) {
		return PM_ERR_PARAM;
	}
	release(t);
	reset(t);
	t->timeout_ms = timeout_ms;
	t->sess = sess;

	/* With the clock before the build date no certificate can pass. */
	if (pm_plat_time() < PM_BUILD_TIME) {
		return PM_ERR_CLOCK;
	}
	err = pm_rand_refresh(r);
	if (err != PM_OK) {
		return err;
	}

	ret = attempt(t, r, host, port);
	if (ret != 0 && t->offered && t->net_err != PM_ERR_CANCEL) {
		/*
		 * A handshake that failed with a saved session drops it. Unless
		 * the network or the certificate was the problem, try once more
		 * without it.
		 */
		drop_session(sess);
		if (ret != PM_TLS_EIO && ret != MBEDTLS_ERR_X509_CERT_VERIFY_FAILED
			&& ret != MBEDTLS_ERR_SSL_BAD_CERTIFICATE)
		{
			release(t);
			reset(t);
			ret = attempt(t, r, host, port);
		}
	}
	if (ret != 0) {
		return fail(t, ret);
	}
	t->resumed = t->offered && !t->certs_seen;

	if (sess != NULL && mbedtls_ssl_get_version_number(&t->ssl)
		== MBEDTLS_SSL_VERSION_TLS1_2)
	{
		/* TLS 1.2 tickets come in the handshake. */
		save_session(t);
	}
	return PM_OK;
}

long
pm_tls_read(pm_tls *t, void *buf, unsigned long len)
{
	int ret;

	if (!t->open) {
		return t->err != PM_OK ? t->err : PM_ERR_PARAM;
	}
	if (len == 0) {
		return 0;
	}
	if (len > 0x7FFFUL) {
		len = 0x7FFFUL;
	}
	for (;;) {
		ret = mbedtls_ssl_read(&t->ssl, (unsigned char *)buf, (size_t)len);
		if (ret > 0) {
			return (long)ret;
		}
		if (ret == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
			t->tickets ++;
			save_session(t);
			continue;
		}
		/* The socket blocks, so this only follows a record with no data in it. */
		if (ret == MBEDTLS_ERR_SSL_WANT_READ || ret == MBEDTLS_ERR_SSL_WANT_WRITE) {
			continue;
		}
		if (ret == 0) {
			ret = MBEDTLS_ERR_SSL_CONN_EOF;
		}
		return fail(t, ret);
	}
}

/* Send the queued bytes as records. */
static int
send_out(pm_tls *t)
{
	unsigned long done;
	int ret;

	done = 0;
	while (done < t->out_len) {
		ret = mbedtls_ssl_write(&t->ssl, t->out + done,
			(size_t)(t->out_len - done));
		if (ret <= 0) {
			t->out_len = 0;
			return fail(t, ret);
		}
		done += (unsigned long)ret;
	}
	t->out_len = 0;
	return PM_OK;
}

int
pm_tls_write(pm_tls *t, const void *buf, unsigned long len)
{
	const unsigned char *p;
	unsigned long n;
	int err;

	if (!t->open) {
		return t->err != PM_OK ? t->err : PM_ERR_PARAM;
	}
	p = (const unsigned char *)buf;
	while (len > 0) {
		if (t->out_len == sizeof t->out) {
			err = send_out(t);
			if (err != PM_OK) {
				return err;
			}
		}
		n = sizeof t->out - t->out_len;
		if (n > len) {
			n = len;
		}
		memcpy(t->out + t->out_len, p, n);
		t->out_len += n;
		p += n;
		len -= n;
	}
	return PM_OK;
}

int
pm_tls_flush(pm_tls *t)
{
	if (!t->open) {
		return t->err != PM_OK ? t->err : PM_ERR_PARAM;
	}
	return send_out(t);
}

void
pm_tls_close(pm_tls *t)
{
	if (t->open) {
		/* Send our close_notify; don't wait for the server's. */
		mbedtls_ssl_close_notify(&t->ssl);
	}
	release(t);
}

const char *
pm_tls_version(pm_tls *t)
{
	switch (t->live ? mbedtls_ssl_get_version_number(&t->ssl) : 0) {
	case MBEDTLS_SSL_VERSION_TLS1_3: return "TLS 1.3";
	case MBEDTLS_SSL_VERSION_TLS1_2: return "TLS 1.2";
	default:                         return "unknown";
	}
}

unsigned
pm_tls_suite(pm_tls *t)
{
	return t->live ? (unsigned)mbedtls_ssl_get_ciphersuite_id_from_ssl(&t->ssl)
		: 0;
}

int
pm_tls_curve(pm_tls *t)
{
	return t->group;
}

const char *
pm_tls_suite_name(unsigned suite)
{
	const char *n;

	n = mbedtls_ssl_get_ciphersuite_name((int)suite);
	return n != NULL ? n : "unknown";
}

const char *
pm_tls_curve_name(int curve)
{
	switch (curve) {
	case GROUP_X25519: return "X25519";
	case GROUP_P256:   return "P-256";
	case GROUP_P384:   return "P-384";
	case 0:            return "none";
	default:           return "unknown";
	}
}
