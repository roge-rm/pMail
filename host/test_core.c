/*
 * Offline tests for core/: random seed mixing and the DRBG, error
 * mapping, the clock check, trust anchors, mbedTLS's platform calls,
 * and the TLS helper's request, reply and errors.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef PM_CE  /* no fake servers on Windows CE yet */
#include <unistd.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/select.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#include "pm_tls.h"
#include "pm_conn.h"
#include "pm_plat.h"
#include "trust_anchors.h"
#include "pm_wire.h"
#include "mbedtls/memory_buffer_alloc.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/ssl.h"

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
	unsigned char s1[PM_SEED_LEN], s2[PM_SEED_LEN], s3[PM_SEED_LEN];
	pm_rand r2;
	unsigned char x[16], y[16];

	remove(seed_file);
	CHECK(load_seed(s1) == 0);

	/* First run: no seed, entropy only; a seed gets saved. */
	CHECK(pm_rand_init(&r) == PM_OK);
	CHECK(load_seed(s1) == PM_SEED_LEN);

	/* Each connect (pm_rand_refresh) replaces the seed. */
	CHECK(pm_rand_refresh(&r) == PM_OK);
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

	/* A pm_rand that was never seeded refuses. */
	memset(&r2, 0, sizeof r2);
	CHECK(pm_rand_refresh(&r2) == PM_ERR_RANDOM);

	remove(seed_file);
}

/* The DRBG behind pm_rand: long reads, mbedTLS's f_rng, and stirring. */
static void
test_rand_drbg(void)
{
	static const unsigned char seed[4] = { 1, 2, 3, 4 };
	static unsigned char a[3000], b[3000];
	pm_rand r1, r2;
	unsigned char x[16], y[16];
	unsigned i, zeros;

	/* More than one 1024-byte DRBG request, the same either way. */
	CHECK(pm_rand_mix(&r1, seed, 4, NULL, 0) == PM_OK);
	CHECK(pm_rand_mix(&r2, seed, 4, NULL, 0) == PM_OK);
	pm_rand_bytes(&r1, a, sizeof a);
	CHECK(pm_rand_fill(&r2, b, sizeof b) == 0);
	CHECK(memcmp(a, b, sizeof a) == 0);
	zeros = 0;
	for (i = 0; i < sizeof a; i ++) {
		zeros += a[i] == 0;
	}
	CHECK(zeros < 40);   /* about 12 expected */

	/* Stirring in platform entropy moves one stream away from the other. */
	pm_rand_stir(&r1);
	pm_rand_bytes(&r1, x, sizeof x);
	pm_rand_bytes(&r2, y, sizeof y);
	CHECK(memcmp(x, y, sizeof x) != 0);
}

static void
test_error_map(void)
{
	unsigned long now, past;

	now = PM_BUILD_TIME + 86400UL;
	past = PM_BUILD_TIME - 86400UL;

	CHECK(pm_tls_map_error(0, 0, PM_OK, now) == PM_OK);
	CHECK(pm_tls_map_error(0, 0, PM_ERR_TIMEOUT, now) == PM_ERR_TIMEOUT);
	CHECK(pm_tls_map_error(-0x004C, 0, PM_OK, now) == PM_ERR_LOST);
	CHECK(pm_tls_map_error(-0x004C, 0, PM_ERR_TIMEOUT, now) == PM_ERR_TIMEOUT);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_SSL_CONN_EOF, 0, PM_OK, now) == PM_ERR_CLOSED);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY, 0, PM_OK, now)
		== PM_ERR_CLOSED);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_NOT_TRUSTED, PM_OK, now) == PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_CN_MISMATCH, PM_OK, now) == PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_SSL_BAD_CERTIFICATE, 0, PM_OK, now)
		== PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_EXPIRED, PM_OK, now) == PM_ERR_CERTDATE);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_NOT_TRUSTED,
		PM_OK, now) == PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_FUTURE, PM_OK, now) == PM_ERR_CLOCK);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_FUTURE | MBEDTLS_X509_BADCERT_NOT_TRUSTED, PM_OK, now)
		== PM_ERR_BADCERT);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_EXPIRED, PM_OK, past) == PM_ERR_CLOCK);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
		MBEDTLS_X509_BADCERT_NOT_TRUSTED, PM_OK, past) == PM_ERR_CLOCK);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_SSL_ALLOC_FAILED, 0, PM_OK, now) == PM_ERR_NOMEM);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_MPI_ALLOC_FAILED, 0, PM_OK, now) == PM_ERR_NOMEM);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_X509_INVALID_FORMAT + MBEDTLS_ERR_ASN1_ALLOC_FAILED,
		0, PM_OK, now) == PM_ERR_NOMEM);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_SSL_HANDSHAKE_FAILURE, 0, PM_OK, now)
		== PM_ERR_TLS);
	CHECK(pm_tls_map_error(MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE, 0, PM_OK, now)
		== PM_ERR_TLS);

	CHECK(strcmp(pm_err_text(PM_ERR_CLOCK),
		"The Palm's clock is wrong, set the date in Prefs") == 0);
	CHECK(strcmp(pm_err_text(PM_ERR_LOST), "Connection lost, try again") == 0);
}

/* Every code has its own message, short enough for the header row after "Sync: ". */
static void
test_error_texts(void)
{
	static const int codes[] = {
		PM_ERR_PARAM, PM_ERR_DNS, PM_ERR_CONNECT, PM_ERR_LOST, PM_ERR_TIMEOUT,
		PM_ERR_CLOSED, PM_ERR_BADCERT, PM_ERR_CERTDATE, PM_ERR_CLOCK, PM_ERR_TLS,
		PM_ERR_RANDOM, PM_ERR_NOMEM, PM_ERR_RESET, PM_ERR_PAIR, PM_ERR_H_OFF, PM_ERR_H_BUSY,
		PM_ERR_H_BADREQ, PM_ERR_H_DNS, PM_ERR_H_CONNECT, PM_ERR_H_TIMEOUT,
		PM_ERR_H_CLOCK, PM_ERR_H_CERT, PM_ERR_H_TLS, PM_ERR_H_NOWIFI, PM_ERR_H_REPLY,
		PM_ERR_H_REACH, PM_ERR_H_NOREPLY, PM_ERR_H_RESET, PM_ERR_LOGIN,
		PM_ERR_IMAP_NO, PM_ERR_IMAP_BAD, PM_ERR_NOMAILBOX, PM_ERR_PROTO,
		PM_ERR_IMAP_BYE, PM_ERR_NOAUTH, PM_ERR_GONE, PM_ERR_CANCEL, PM_ERR_STORE,
		PM_ERR_NOENT, PM_ERR_CORRUPT, PM_ERR_SMTP_NO, PM_ERR_SMTP_TEMP,
		PM_ERR_RCPT, PM_ERR_NOAT, PM_ERR_ADDR, PM_ERR_NORCPT
	};
	unsigned i, j;

	for (i = 0; i < sizeof codes / sizeof codes[0]; i ++) {
		const char *t = pm_err_text(codes[i]);

		if (strlen(t) >= PM_ERR_TEXT_MAX || strcmp(t, pm_err_text(-999)) == 0) {
			printf("FAIL error %d: \"%s\"\n", codes[i], t);
			failures ++;
		}
		for (j = 0; j < i; j ++) {
			if (strcmp(t, pm_err_text(codes[j])) == 0) {
				printf("FAIL errors %d and %d share \"%s\"\n", codes[j], codes[i], t);
				failures ++;
			}
		}
	}
}

static void
test_clock_before_build(void)
{
	static unsigned char buf[PM_TLS_BUFSIZE];
	static pm_tls t;
	pm_rand r;
	static const unsigned char ent[4] = { 1, 2, 3, 4 };
	unsigned long i;
	int clean;

	/* Fails before touching the network or the pool. */
	pm_host_fake_time = PM_BUILD_TIME - 3600UL;
	pm_rand_mix(&r, NULL, 0, ent, 4);
	memset(buf, 0x5A, sizeof buf);
	pm_tls_init(&t, buf, sizeof buf);
	CHECK(pm_tls_open(&t, &r, "imap.gmail.com", 993, NULL, 1000)
		== PM_ERR_CLOCK);
	CHECK(!t.open && !t.live && t.sock < 0);
	clean = 1;
	for (i = 0; i < sizeof buf; i ++) {
		clean &= buf[i] == 0x5A;
	}
	CHECK(clean);
	pm_host_fake_time = 0;

	/* A pm_rand never seeded stops it too, after the clock check. */
	memset(&r, 0, sizeof r);
	pm_tls_init(&t, buf, sizeof buf);
	CHECK(pm_tls_open(&t, &r, "imap.gmail.com", 993, NULL, 1000)
		== PM_ERR_RANDOM);
}

/* mbedTLS's calendar from pm_plat's seconds. */
static void
test_gmtime(void)
{
	static const struct { unsigned long t; int y, mo, d, h, mi, s; } cases[] = {
		{ 0L,          70, 0, 1, 0, 0, 0 },
		{ 951782400L, 100, 1, 29, 0, 0, 0 },     /* 2000-02-29 */
		{ 1796083200L, 126, 11, 1, 0, 0, 0 },    /* 2026-12-01 */
		{ 1798761599L, 126, 11, 31, 23, 59, 59 },
		{ 2147483647UL, 138, 0, 19, 3, 14, 7 },
		{ 2147483648UL, 138, 0, 19, 3, 14, 8 },  /* past a signed 32 bits */
		{ 4294967295UL, 206, 1, 7, 6, 28, 15 }
	};
	struct tm tm;
	unsigned i;

	for (i = 0; i < sizeof cases / sizeof cases[0]; i ++) {
		mbedtls_time_t tt = cases[i].t;

		CHECK(mbedtls_platform_gmtime_r(&tt, &tm) == &tm);
		CHECK(tm.tm_year == cases[i].y && tm.tm_mon == cases[i].mo
			&& tm.tm_mday == cases[i].d && tm.tm_hour == cases[i].h
			&& tm.tm_min == cases[i].mi && tm.tm_sec == cases[i].s);
	}
}

/* The few formats mbedTLS asks of its snprintf. */
static void
test_snprintf(void)
{
	char b[16];

	CHECK(pm_mbedtls_snprintf(b, sizeof b, "%c.%u", '2', 5u) == 3
		&& strcmp(b, "2.5") == 0);
	CHECK(pm_mbedtls_snprintf(b, sizeof b, "%02X%s", 0xAu, ":") == 3
		&& strcmp(b, "0A:") == 0);
	CHECK(pm_mbedtls_snprintf(b, sizeof b, "%s=", "CN") == 3
		&& strcmp(b, "CN=") == 0);
	CHECK(pm_mbedtls_snprintf(b, 4, "%s", "abcdef") == 6
		&& strcmp(b, "abc") == 0);
	CHECK(pm_mbedtls_snprintf(b, sizeof b, "%d", -42) == 3
		&& strcmp(b, "-42") == 0);
}

#ifdef PM_CE
#define ANCHORS 3
#else
#define ANCHORS 5
#endif

/* The built-in roots parse with mbedTLS, in a pool of their own. */
static void
test_trust_anchors(void)
{
	static unsigned char pool[16384];
	const pm_trust_anchor *ta;
	const mbedtls_x509_crt *c;
	mbedtls_x509_crt chain;
	unsigned long num;
	int rsa, ec, n;

	ta = pm_trust_anchors(&num);
	CHECK(num == ANCHORS);
	CHECK(strcmp(ta[0].name, "GTS Root R1") == 0);

	mbedtls_memory_buffer_alloc_init(pool, sizeof pool);
	mbedtls_x509_crt_init(&chain);
	CHECK(pm_tls_load_anchors(&chain) == PM_OK);
	rsa = ec = n = 0;
	for (c = &chain; c != NULL && c->raw.len > 0; c = c->next) {
		n ++;
		CHECK(c->MBEDTLS_PRIVATE(ca_istrue));
		if (mbedtls_pk_get_type(&c->pk) == MBEDTLS_PK_RSA) {
			CHECK(mbedtls_pk_get_bitlen(&c->pk) >= 2048);
			rsa ++;
		} else if (mbedtls_pk_get_type(&c->pk) == MBEDTLS_PK_ECKEY) {
			CHECK(mbedtls_pk_get_bitlen(&c->pk) == 384);
			ec ++;
		}
	}
	CHECK(n == ANCHORS);
	/* R1, R2 and GlobalSign are RSA; R3 and R4 are P-384, left out on CE. */
	CHECK(rsa == 3);
	CHECK(ec == ANCHORS - 3);
	mbedtls_x509_crt_free(&chain);
	mbedtls_memory_buffer_alloc_free();

	/* Too small a pool fails cleanly as no memory. */
	mbedtls_memory_buffer_alloc_init(pool, 3000);
	mbedtls_x509_crt_init(&chain);
	CHECK(pm_tls_load_anchors(&chain) == PM_ERR_NOMEM);
	mbedtls_x509_crt_free(&chain);
	mbedtls_memory_buffer_alloc_free();
}

static void
test_helper_request(void)
{
	char out[PM_HELPER_LINE_MAX + 8], host[400];

	CHECK(pm_helper_request(out, sizeof out, "imap.gmail.com", 993) == 25);
	CHECK(strcmp(out, "TLS1 imap.gmail.com 993\r\n") == 0);
	CHECK(pm_helper_request(out, sizeof out, "a", 0) == 10);
	CHECK(strcmp(out, "TLS1 a 0\r\n") == 0);
	CHECK(pm_helper_request(out, sizeof out, "smtp.gmail.com", 65535) > 0);
	CHECK(strcmp(out, "TLS1 smtp.gmail.com 65535\r\n") == 0);
	CHECK(pm_helper_request(out, sizeof out, "", 993) == PM_ERR_PARAM);
	CHECK(pm_helper_request(out, sizeof out, "a b", 993) == PM_ERR_PARAM);
	CHECK(pm_helper_request(out, sizeof out, "a\r\n", 993) == PM_ERR_PARAM);
	CHECK(pm_helper_request(out, 10, "imap.gmail.com", 993) == PM_ERR_PARAM);

	/* 300 bytes at most, CR LF included. */
	memset(host, 'a', sizeof host);
	host[300 - 5 - 1 - 3 - 2] = 0;
	CHECK(pm_helper_request(out, sizeof out, host, 993) == 300);
	host[300 - 5 - 1 - 3 - 2] = 'a';
	host[300 - 5 - 1 - 3 - 1] = 0;
	CHECK(pm_helper_request(out, sizeof out, host, 993) == PM_ERR_PARAM);
}

static void
test_helper_reply(void)
{
	CHECK(pm_helper_parse_reply("OK") == PM_OK);
	CHECK(pm_helper_parse_reply("OK ") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("ERR") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("ERR ") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("ERR OFF TLS offload is off") == PM_ERR_H_OFF);
	CHECK(pm_helper_parse_reply("ERR BUSY 3 sessions") == PM_ERR_H_BUSY);
	CHECK(pm_helper_parse_reply("ERR BADREQ bad") == PM_ERR_H_BADREQ);
	CHECK(pm_helper_parse_reply("ERR DNS x") == PM_ERR_H_DNS);
	CHECK(pm_helper_parse_reply("ERR CONNECT x") == PM_ERR_H_CONNECT);
	CHECK(pm_helper_parse_reply("ERR TIMEOUT x") == PM_ERR_H_TIMEOUT);
	CHECK(pm_helper_parse_reply("ERR CLOCK x") == PM_ERR_H_CLOCK);
	CHECK(pm_helper_parse_reply("ERR CERT x") == PM_ERR_H_CERT);
	CHECK(pm_helper_parse_reply("ERR TLS x") == PM_ERR_H_TLS);
	CHECK(pm_helper_parse_reply("ERR NOWIFI") == PM_ERR_H_NOWIFI);
	CHECK(pm_helper_parse_reply("ERR CERTX x") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("ERR CER x") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("ERR WHAT x") == PM_ERR_H_REPLY);
	CHECK(pm_helper_parse_reply("* OK Gimap ready") == PM_ERR_H_REPLY);

	CHECK(pm_helper_map_net(PM_ERR_RESET, 0) == PM_ERR_H_NOREPLY);
	CHECK(pm_helper_map_net(PM_ERR_CLOSED, 0) == PM_ERR_H_NOREPLY);
	CHECK(pm_helper_map_net(PM_ERR_TIMEOUT, 0) == PM_ERR_H_NOREPLY);
	CHECK(pm_helper_map_net(PM_ERR_NOMEM, 0) == PM_ERR_NOMEM);
	CHECK(pm_helper_map_net(PM_ERR_RESET, 1) == PM_ERR_H_RESET);
	CHECK(pm_helper_map_net(PM_ERR_CLOSED, 1) == PM_ERR_CLOSED);
	CHECK(pm_helper_map_net(PM_ERR_TIMEOUT, 1) == PM_ERR_TIMEOUT);

	CHECK(strcmp(pm_err_text(PM_ERR_H_OFF),
		"Pollen's TLS offload is off. Turn it on in Pollen's settings") == 0);
}

#ifndef PM_CE
/*
 * A one-shot stand-in helper in a child process: reads the request,
 * checks it, sends reply, then FIN, or RST when rst is set.
 */
static pid_t
fake_helper(unsigned short *port, const char *reply, int rst)
{
	struct sockaddr_in a;
	socklen_t alen;
	struct linger lg;
	char req[64];
	int ls, s, n, got;
	pid_t pid;

	ls = socket(AF_INET, SOCK_STREAM, 0);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(ls, (struct sockaddr *)&a, sizeof a);
	listen(ls, 1);
	alen = sizeof a;
	getsockname(ls, (struct sockaddr *)&a, &alen);
	*port = ntohs(a.sin_port);
	pid = fork();
	if (pid != 0) {
		close(ls);
		return pid;
	}
	s = accept(ls, NULL, NULL);
	got = 0;
	while (got < (int)sizeof req - 1) {
		n = (int)read(s, req + got, sizeof req - 1 - got);
		if (n <= 0) {
			break;
		}
		got += n;
		if (req[got - 1] == '\n') {
			break;
		}
	}
	req[got] = 0;
	if (strcmp(req, "TLS1 imap.gmail.com 993\r\n") != 0) {
		_exit(2);
	}
	n = write(s, reply, strlen(reply));
	(void)n;
	if (rst) {
		usleep(100000);
		lg.l_onoff = 1;
		lg.l_linger = 0;
		setsockopt(s, SOL_SOCKET, SO_LINGER, &lg, sizeof lg);
	}
	close(s);
	_exit(0);
}

static int
helper_run(const char *reply, int rst, char *line, unsigned long max,
	int *read_err)
{
	pm_conn_cfg cfg;
	pm_conn c;
	unsigned short port;
	pid_t pid;
	int err, st;

	pid = fake_helper(&port, reply, rst);
	pm_conn_cfg_default(&cfg);
	strcpy(cfg.helper_host, "127.0.0.1");
	cfg.helper_port = port;
	pm_conn_init(&c, &cfg, NULL, NULL);
	err = pm_conn_open(&c, "imap.gmail.com", 993, 5000);
	*read_err = PM_OK;
	line[0] = 0;
	if (err == PM_OK) {
		long r = pm_conn_read_line(&c, line, max);
		if (r >= 0) {
			r = pm_conn_read_line(&c, line + strlen(line), max - strlen(line));
		}
		*read_err = r < 0 ? (int)r : PM_OK;
		pm_conn_close(&c);
	}
	waitpid(pid, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
	return err;
}

static void
test_helper_session(void)
{
	char line[128];
	int rerr;

	/* OK, a greeting in the same segment, then FIN. */
	CHECK(helper_run("OK\r\n* OK ready\r\n", 0, line, sizeof line, &rerr) == PM_OK);
	CHECK(strcmp(line, "* OK ready") == 0);
	CHECK(rerr == PM_ERR_CLOSED);

	/* OK, a greeting, then RST. */
	CHECK(helper_run("OK\r\n* OK ready\r\n", 1, line, sizeof line, &rerr) == PM_OK);
	CHECK(rerr == PM_ERR_H_RESET);

	CHECK(helper_run("ERR CERT certificate verify failed\r\n", 0, line,
		sizeof line, &rerr) == PM_ERR_H_CERT);
	CHECK(helper_run("ERR OFF\r\n", 0, line, sizeof line, &rerr)
		== PM_ERR_H_OFF);
	CHECK(helper_run("", 0, line, sizeof line, &rerr) == PM_ERR_H_NOREPLY);
	CHECK(helper_run("", 1, line, sizeof line, &rerr) == PM_ERR_H_NOREPLY);
	CHECK(helper_run("HELLO\r\n", 0, line, sizeof line, &rerr)
		== PM_ERR_H_REPLY);
}

static void
test_helper_unreachable(void)
{
	pm_conn_cfg cfg;
	pm_conn c;
	struct sockaddr_in a;
	socklen_t alen;
	int ls;

	/* A port nothing listens on: bound, closed, then used. */
	ls = socket(AF_INET, SOCK_STREAM, 0);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(ls, (struct sockaddr *)&a, sizeof a);
	alen = sizeof a;
	getsockname(ls, (struct sockaddr *)&a, &alen);
	close(ls);

	pm_conn_cfg_default(&cfg);
	strcpy(cfg.helper_host, "127.0.0.1");
	cfg.helper_port = ntohs(a.sin_port);
	pm_conn_init(&c, &cfg, NULL, NULL);
	CHECK(pm_conn_open(&c, "imap.gmail.com", 993, 2000) == PM_ERR_H_REACH);
}

/*
 * A stand-in TLS server in a child process: for up to two connections,
 * reads the ClientHello and answers with a fatal handshake_failure
 * alert. Exits with the number of connections it took.
 */
static pid_t
fake_tls_server(unsigned short *port)
{
	static const unsigned char alert[7] = { 21, 3, 3, 0, 2, 2, 40 };
	struct sockaddr_in a;
	socklen_t alen;
	unsigned char req[512];
	struct timeval tv;
	fd_set fds;
	int ls, s, n, count;
	pid_t pid;

	ls = socket(AF_INET, SOCK_STREAM, 0);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bind(ls, (struct sockaddr *)&a, sizeof a);
	listen(ls, 2);
	alen = sizeof a;
	getsockname(ls, (struct sockaddr *)&a, &alen);
	*port = ntohs(a.sin_port);
	pid = fork();
	if (pid != 0) {
		close(ls);
		return pid;
	}
	for (count = 0; count < 2; count ++) {
		FD_ZERO(&fds);
		FD_SET(ls, &fds);
		tv.tv_sec = count == 0 ? 5 : 1;
		tv.tv_usec = 0;
		if (select(ls + 1, &fds, NULL, NULL, &tv) <= 0) {
			break;
		}
		s = accept(ls, NULL, NULL);
		n = (int)read(s, req, sizeof req);
		n = (int)write(s, alert, sizeof alert);
		(void)n;
		usleep(50000);
		close(s);
	}
	_exit(count);
}

/* Runs one pm_tls_open against the stand-in; returns its connections. */
static int
session_run(pm_tls_session *ps, int *err)
{
	static unsigned char buf[PM_TLS_BUFSIZE];
	static pm_tls t;
	static const unsigned char ent[4] = { 5, 6, 7, 8 };
	pm_rand r;
	unsigned short port;
	pid_t pid;
	int st;

	pm_rand_mix(&r, NULL, 0, ent, 4);
	pid = fake_tls_server(&port);
	pm_tls_init(&t, buf, sizeof buf);
	*err = pm_tls_open(&t, &r, "127.0.0.1", port, ps, 5000);
	pm_tls_close(&t);
	CHECK(!t.live && t.out_len == 0);
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* What happens to a saved session when a connect fails. */
static void
test_session_drop(void)
{
	static pm_tls_session ps;
	mbedtls_ssl_session s;
	size_t len;
	unsigned i;
	int err, clean;

	/* A session for another host is dropped and the host changed. */
	memset(&ps, 0, sizeof ps);
	strcpy(ps.host, "imap.gmail.com");
	memset(ps.data, 0xA5, 300);
	ps.len = 300;
	ps.valid = 1;
	CHECK(session_run(&ps, &err) == 1);
	CHECK(err == PM_ERR_TLS);
	CHECK(!ps.valid && ps.len == 0 && strcmp(ps.host, "127.0.0.1") == 0);
	clean = 1;
	for (i = 0; i < sizeof ps.data; i ++) {
		clean &= ps.data[i] == 0;
	}
	CHECK(clean);

	/* One that won't load is dropped and not offered. */
	memset(ps.data, 0xA5, 300);
	ps.len = 300;
	ps.valid = 1;
	CHECK(session_run(&ps, &err) == 1);
	CHECK(!ps.valid && ps.len == 0);

	/* One offered to a server that then fails: dropped, tried once more. */
	mbedtls_ssl_session_init(&s);
	s.MBEDTLS_PRIVATE(tls_version) = MBEDTLS_SSL_VERSION_TLS1_3;
	s.MBEDTLS_PRIVATE(endpoint) = MBEDTLS_SSL_IS_CLIENT;
	s.MBEDTLS_PRIVATE(ciphersuite) = MBEDTLS_TLS1_3_AES_128_GCM_SHA256;
	CHECK(mbedtls_ssl_session_save(&s, ps.data, sizeof ps.data, &len) == 0);
	mbedtls_ssl_session_free(&s);
	ps.len = (unsigned long)len;
	ps.valid = 1;
	CHECK(session_run(&ps, &err) == 2);
	CHECK(err == PM_ERR_TLS);
	CHECK(!ps.valid && ps.len == 0 && ps.data[0] == 0);
}

#endif

/* An account across the ARM boundary: every field back as it went, the name and signature too. */
static void
test_wire_acct(void)
{
	static pm_eng_acct a, b;
	static unsigned char buf[PM_WIRE_MAX];
	pm_wire w;
	unsigned long n;

	memset(&a, 0, sizeof a);
	strcpy(a.address, "sam@example.com");
	strcpy(a.password, "secret");
	strcpy(a.imap_host, "imap.example.com");
	strcpy(a.pair_id, "dana-1");
	a.pair_key[0] = 0x5a;
	strcpy(a.name, "Sam Example");
	memset(a.sig, 's', PM_SIG_MAX);
	a.sig[0] = '\n';
	strcpy(a.cache, "pMail Cache 12345678");
	a.via = 1;
	a.imap_port = 993;
	a.cache_budget = 307200UL;
	pm_wire_start(&w, buf, sizeof buf, 1);
	pm_wire_acct(&w, &a);
	CHECK(!w.over);
	n = w.len;
	memset(&b, 0xee, sizeof b);
	pm_wire_start(&w, buf, n, 0);
	pm_wire_acct(&w, &b);
	CHECK(!w.over && w.len == n);
	CHECK(memcmp(&a, &b, sizeof a) == 0);
	CHECK(strcmp(b.name, "Sam Example") == 0 && strlen(b.sig) == PM_SIG_MAX);
}

int
main(void)
{
	setenv("PM_SEED_FILE", seed_file, 1);
	test_rand_mix();
	test_seed_round_trip();
	test_rand_drbg();
	test_error_map();
	test_error_texts();
	test_clock_before_build();
	test_trust_anchors();
	test_gmtime();
	test_snprintf();
	test_wire_acct();
	test_helper_request();
	test_helper_reply();
#ifndef PM_CE
	signal(SIGPIPE, SIG_IGN);
	test_helper_session();
	test_helper_unreachable();
	test_session_drop();
#endif
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all core tests passed\n");
	return 0;
}
