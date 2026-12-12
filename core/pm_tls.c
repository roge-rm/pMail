#include <string.h>

#include "pm_tls.h"
#include "pm_plat.h"
#include "trust_anchors.h"

/* Days from 0000-01-01 to 1970-01-01, for BearSSL's X.509 clock. */
#define DAYS_TO_1970  719528UL

/*
 * PM_TLS_RSA_ONLY leaves out the ECDSA suites, so a server with both
 * kinds of certificate sends its RSA chain. On a 68000 an RSA check
 * (e = 65537) is far cheaper than an ECDSA one.
 */
static const uint16_t suites[] = {
#ifndef PM_TLS_RSA_ONLY
	BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
#endif
	BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
#ifndef PM_TLS_RSA_ONLY
	BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
#endif
	BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256
};

void
pm_tls_init(pm_tls *t, unsigned char *buf, unsigned long buf_len)
{
	memset(t, 0, sizeof *t);
	t->buf = buf;
	t->buf_len = buf_len;
	t->sock = -1;
}

/*
 * Configure the engine with only the pieces we use, so the linker
 * leaves the rest of BearSSL out. i15/m15 big-number code and the
 * plain 32-bit symmetric code, the same on host and Palm.
 */
static void
setup(pm_tls *t)
{
	br_ssl_client_context *cc;
	br_ssl_engine_context *eng;
	br_x509_minimal_context *xc;
	const br_x509_trust_anchor *tas;
	const br_ec_impl *ec;
	size_t num;
	unsigned long now;

	cc = &t->cc;
	eng = &cc->eng;
	xc = &t->xc;

	br_ssl_client_zero(cc);
	br_ssl_engine_set_versions(eng, BR_TLS12, BR_TLS12);
	br_ssl_engine_set_suites(eng, suites, sizeof suites / sizeof suites[0]);

	tas = pm_trust_anchors(&num);
	br_x509_minimal_init(xc, &br_sha256_vtable, tas, num);
	now = pm_plat_time();
	br_x509_minimal_set_time(xc, (uint32_t)(now / 86400UL + DAYS_TO_1970),
		(uint32_t)(now % 86400UL));

	/* Google's chain needs SHA-256 and SHA-384 (GTS Root R4 signs with it). */
	br_ssl_engine_set_hash(eng, br_sha256_ID, &br_sha256_vtable);
	br_ssl_engine_set_hash(eng, br_sha384_ID, &br_sha384_vtable);
	br_x509_minimal_set_hash(xc, br_sha256_ID, &br_sha256_vtable);
	br_x509_minimal_set_hash(xc, br_sha384_ID, &br_sha384_vtable);

	/* m15 for X25519 and P-256, i15 for P-384 and P-521. */
	ec = t->ec != NULL ? t->ec : &br_ec_all_m15;
	br_ssl_engine_set_ec(eng, ec);
	br_ssl_engine_set_ecdsa(eng, &br_ecdsa_i15_vrfy_asn1);
	br_ssl_engine_set_rsavrfy(eng, &br_rsa_i15_pkcs1_vrfy);
	br_x509_minimal_set_rsa(xc, &br_rsa_i15_pkcs1_vrfy);
	br_x509_minimal_set_ecdsa(xc, ec, &br_ecdsa_i15_vrfy_asn1);
	br_ssl_engine_set_x509(eng, &xc->vtable);

	br_ssl_engine_set_prf_sha256(eng, &br_tls12_sha256_prf);

	br_ssl_engine_set_chacha20(eng, &br_chacha20_ct_run);
	br_ssl_engine_set_poly1305(eng, &br_poly1305_ctmul32_run);
	br_ssl_engine_set_chapol(eng, &br_sslrec_in_chapol_vtable,
		&br_sslrec_out_chapol_vtable);

	br_ssl_engine_set_aes_ctr(eng, &br_aes_ct_ctr_vtable);
	br_ssl_engine_set_ghash(eng, &br_ghash_ctmul32);
	br_ssl_engine_set_gcm(eng, &br_sslrec_in_gcm_vtable,
		&br_sslrec_out_gcm_vtable);

	br_ssl_engine_set_buffer(eng, t->buf, (size_t)t->buf_len, 1);
}

int
pm_tls_map_error(int br_err, int net_err, unsigned long now)
{
	if (br_err == BR_ERR_OK) {
		return net_err;
	}
	if (br_err == BR_ERR_IO) {
		return net_err != PM_OK ? net_err : PM_ERR_LOST;
	}
	if (br_err >= BR_ERR_X509_OK && br_err < 64) {
		if (now < PM_BUILD_TIME || br_err == BR_ERR_X509_TIME_UNKNOWN) {
			return PM_ERR_CLOCK;
		}
		if (br_err == BR_ERR_X509_EXPIRED) {
			return PM_ERR_CERTDATE;
		}
		return PM_ERR_BADCERT;
	}
	if (br_err == BR_ERR_RECV_FATAL_ALERT) {
		/* close_notify from the peer */
		return PM_ERR_CLOSED;
	}
	return PM_ERR_TLS;
}

/*
 * Note the error once and close the socket. A socket error leaves the
 * engine as it is; the sticky t->err stops further use until the next
 * pm_tls_open sets it up again.
 */
static int
fail(pm_tls *t)
{
	if (t->err == PM_OK) {
		t->err = pm_tls_map_error(
			br_ssl_engine_last_error(&t->cc.eng), t->net_err,
			pm_plat_time());
		if (t->err == PM_OK) {
			t->err = PM_ERR_CLOSED;
		}
	}
	if (t->sock >= 0) {
		pm_plat_close(t->sock);
		t->sock = -1;
	}
	t->open = 0;
	return t->err;
}

/*
 * Drive the engine until one of the target states is reached, moving
 * records to and from the socket. Same logic as BearSSL's br_sslio.
 */
static int
run_until(pm_tls *t, unsigned target)
{
	br_ssl_engine_context *eng;

	eng = &t->cc.eng;
	for (;;) {
		unsigned state;
		unsigned char *buf;
		size_t len;
		long n;

		if (t->err != PM_OK) {
			return t->err;
		}
		state = br_ssl_engine_current_state(eng);
		if (state & BR_SSL_CLOSED) {
			return fail(t);
		}
		if (state & BR_SSL_SENDREC) {
			buf = br_ssl_engine_sendrec_buf(eng, &len);
			n = pm_plat_send(t->sock, buf, (unsigned long)len,
				t->timeout_ms);
			if (n <= 0) {
				t->net_err = n < 0 ? (int)n : PM_ERR_LOST;
				return fail(t);
			}
			br_ssl_engine_sendrec_ack(eng, (size_t)n);
			continue;
		}
		if (state & target) {
			return PM_OK;
		}
		if (state & BR_SSL_RECVAPP) {
			/* Data waiting while the caller wants to write. */
			return PM_ERR_PARAM;
		}
		if (state & BR_SSL_RECVREC) {
			buf = br_ssl_engine_recvrec_buf(eng, &len);
			n = pm_plat_recv(t->sock, buf, (unsigned long)len,
				t->timeout_ms);
			if (n <= 0) {
				t->net_err = n < 0 ? (int)n : PM_ERR_CLOSED;
				return fail(t);
			}
			br_ssl_engine_recvrec_ack(eng, (size_t)n);
			continue;
		}
		br_ssl_engine_flush(eng, 0);
	}
}

int
pm_tls_open(pm_tls *t, pm_rand *r, const char *host,
	unsigned short port, pm_tls_session *sess, unsigned long timeout_ms)
{
	br_ssl_engine_context *eng;
	unsigned char offered_id[32];
	unsigned offered_len;
	unsigned long t0;
	long sock;
	int err;

	if (t->buf == NULL || t->open || strlen(host) >= PM_TLS_HOST_MAX) {
		return PM_ERR_PARAM;
	}
	t->err = PM_OK;
	t->net_err = PM_OK;
	t->resumed = 0;
	t->timeout_ms = timeout_ms;

	/* With the clock before the build date no certificate can pass. */
	if (pm_plat_time() < PM_BUILD_TIME) {
		return PM_ERR_CLOCK;
	}

	eng = &t->cc.eng;
	setup(t);
	err = pm_rand_inject(r, eng);
	if (err != PM_OK) {
		return err;
	}

	offered_len = 0;
	if (sess != NULL && sess->valid && strcmp(sess->host, host) == 0) {
		br_ssl_engine_set_session_parameters(eng, &sess->params);
		offered_len = sess->params.session_id_len;
		memcpy(offered_id, sess->params.session_id, offered_len);
	}
	if (!br_ssl_client_reset(&t->cc, host, offered_len > 0)) {
		t->err = PM_ERR_TLS;
		return t->err;
	}

	t0 = pm_plat_msec();
	sock = pm_plat_connect(host, port, timeout_ms);
	if (sock < 0) {
		t->err = (int)sock;
		return t->err;
	}
	t->sock = sock;
	t->open = 1;
	t->connect_ms = pm_plat_msec() - t0;

	t0 = pm_plat_msec();
	err = run_until(t, BR_SSL_SENDAPP | BR_SSL_RECVAPP);
	if (err != PM_OK) {
		return err;
	}
	t->handshake_ms = pm_plat_msec() - t0;

	/* A server resuming a session echoes the ID we offered. */
	if (offered_len > 0 && eng->session.session_id_len == offered_len
		&& memcmp(eng->session.session_id, offered_id, offered_len) == 0)
	{
		t->resumed = 1;
	}
	if (sess != NULL) {
		br_ssl_engine_get_session_parameters(eng, &sess->params);
		strcpy(sess->host, host);
		sess->valid = sess->params.session_id_len > 0;
	}
	return PM_OK;
}

long
pm_tls_read(pm_tls *t, void *buf, unsigned long len)
{
	unsigned char *app;
	size_t alen;
	int err;

	if (!t->open) {
		return t->err != PM_OK ? t->err : PM_ERR_PARAM;
	}
	if (len == 0) {
		return 0;
	}
	err = run_until(t, BR_SSL_RECVAPP);
	if (err != PM_OK) {
		return err;
	}
	app = br_ssl_engine_recvapp_buf(&t->cc.eng, &alen);
	if (alen > len) {
		alen = (size_t)len;
	}
	memcpy(buf, app, alen);
	br_ssl_engine_recvapp_ack(&t->cc.eng, alen);
	return (long)alen;
}

int
pm_tls_write(pm_tls *t, const void *buf, unsigned long len)
{
	const unsigned char *p;
	unsigned char *app;
	size_t alen;
	int err;

	if (!t->open) {
		return t->err != PM_OK ? t->err : PM_ERR_PARAM;
	}
	p = (const unsigned char *)buf;
	while (len > 0) {
		err = run_until(t, BR_SSL_SENDAPP);
		if (err != PM_OK) {
			return err;
		}
		app = br_ssl_engine_sendapp_buf(&t->cc.eng, &alen);
		if (alen > len) {
			alen = (size_t)len;
		}
		memcpy(app, p, alen);
		br_ssl_engine_sendapp_ack(&t->cc.eng, alen);
		p += alen;
		len -= alen;
	}
	return PM_OK;
}

int
pm_tls_flush(pm_tls *t)
{
	if (!t->open) {
		return t->err != PM_OK ? t->err : PM_ERR_PARAM;
	}
	br_ssl_engine_flush(&t->cc.eng, 0);
	return run_until(t, BR_SSL_SENDAPP | BR_SSL_RECVAPP);
}

void
pm_tls_close(pm_tls *t)
{
	br_ssl_engine_context *eng;
	unsigned char *buf;
	size_t len;
	long n;

	if (!t->open) {
		return;
	}
	eng = &t->cc.eng;
	br_ssl_engine_close(eng);
	/* Send our close_notify; don't wait for the server's. */
	while (br_ssl_engine_current_state(eng) & BR_SSL_SENDREC) {
		buf = br_ssl_engine_sendrec_buf(eng, &len);
		n = pm_plat_send(t->sock, buf, (unsigned long)len, t->timeout_ms);
		if (n <= 0) {
			break;
		}
		br_ssl_engine_sendrec_ack(eng, (size_t)n);
	}
	pm_plat_close(t->sock);
	t->sock = -1;
	t->open = 0;
}

unsigned
pm_tls_suite(const pm_tls *t)
{
	return t->cc.eng.session.cipher_suite;
}

int
pm_tls_curve(pm_tls *t)
{
	return br_ssl_engine_get_ecdhe_curve(&t->cc.eng);
}

const char *
pm_tls_suite_name(unsigned suite)
{
	switch (suite) {
	case BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256:
		return "ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256";
	case BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256:
		return "ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256";
	case BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256:
		return "ECDHE_ECDSA_WITH_AES_128_GCM_SHA256";
	case BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256:
		return "ECDHE_RSA_WITH_AES_128_GCM_SHA256";
	default:
		return "unknown";
	}
}

const char *
pm_tls_curve_name(int curve)
{
	switch (curve) {
	case BR_EC_curve25519: return "X25519";
	case BR_EC_secp256r1:  return "P-256";
	case BR_EC_secp384r1:  return "P-384";
	case BR_EC_secp521r1:  return "P-521";
	default:               return "unknown";
	}
}
