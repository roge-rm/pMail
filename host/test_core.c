/*
 * Offline tests for core/: random seed mixing, error mapping, trust
 * anchors, and the TLS helper's request, reply and errors.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unistd.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "pm_tls.h"
#include "pm_conn.h"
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
		PM_ERR_RANDOM, PM_ERR_NOMEM, PM_ERR_RESET, PM_ERR_H_OFF, PM_ERR_H_BUSY,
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

int
main(void)
{
	setenv("PM_SEED_FILE", seed_file, 1);
	test_rand_mix();
	test_seed_round_trip();
	test_error_map();
	test_error_texts();
	test_clock_before_build();
	test_trust_anchors();
	signal(SIGPIPE, SIG_IGN);
	test_helper_request();
	test_helper_reply();
	test_helper_session();
	test_helper_unreachable();
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all core tests passed\n");
	return 0;
}
