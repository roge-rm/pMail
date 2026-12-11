/*
 * tlsprobe: connect to an IMAP server over TLS, print the greeting,
 * suite, curve and handshake time, then reconnect to try session reuse.
 *
 * tlsprobe [host [port]] [--bufsize N] [--time SECONDS]
 * Defaults to imap.gmail.com 993. On port 443 it sends a HEAD request
 * and prints the status line instead of a greeting.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_tls.h"
#include "pm_plat.h"

extern unsigned long pm_host_fake_time;

static unsigned char iobuf[PM_TLS_BUFSIZE];
static pm_tls tls;
static pm_rand rnd;
static pm_tls_session sess;

/* Read one line (up to CRLF) into line. Returns its length or an error. */
static long
read_line(pm_tls *t, char *line, unsigned long max)
{
	unsigned long n;
	long r;
	char c;

	n = 0;
	for (;;) {
		r = pm_tls_read(t, &c, 1);
		if (r < 0) {
			return r;
		}
		if (c == '\n') {
			break;
		}
		if (c != '\r' && n + 1 < max) {
			line[n ++] = c;
		}
	}
	line[n] = 0;
	return (long)n;
}

static int
probe(const char *host, unsigned short port, int round)
{
	char line[256];
	long r;
	int err;

	printf("[%d] connecting to %s:%u\n", round, host, (unsigned)port);
	err = pm_tls_open(&tls, &rnd, host, port, &sess, 20000);
	if (err != PM_OK) {
		printf("[%d] failed: %s (%d, BearSSL error %d)\n", round,
			pm_err_text(err), err,
			br_ssl_engine_last_error(&tls.cc.eng));
		return err;
	}
	printf("[%d] connect %lu ms, handshake %lu ms\n", round,
		tls.connect_ms, tls.handshake_ms);
	printf("[%d] suite %s, curve %s\n", round,
		pm_tls_suite_name(pm_tls_suite(&tls)),
		tls.resumed ? "(none, resumed)" : pm_tls_curve_name(pm_tls_curve(&tls)));
	printf("[%d] session %s\n", round, tls.resumed ? "resumed" : "new");
	if (port == 443) {
		sprintf(line, "HEAD / HTTP/1.0\r\nHost: %.100s\r\n\r\n", host);
		pm_tls_write(&tls, line, strlen(line));
		pm_tls_flush(&tls);
	}
	r = read_line(&tls, line, sizeof line);
	if (r < 0) {
		printf("[%d] read failed: %s\n", round, pm_err_text((int)r));
		pm_tls_close(&tls);
		return (int)r;
	}
	printf("[%d] greeting: %s\n", round, line);
	if (port != 443) {
		pm_tls_write(&tls, "a1 LOGOUT\r\n", 11);
		pm_tls_flush(&tls);
	}
	pm_tls_close(&tls);
	return PM_OK;
}

int
main(int argc, char **argv)
{
	const char *host;
	unsigned short port;
	unsigned long bufsize;
	int i, npos, err;

	host = "imap.gmail.com";
	port = 993;
	bufsize = sizeof iobuf;
	npos = 0;
	for (i = 1; i < argc; i ++) {
		if (strcmp(argv[i], "--bufsize") == 0 && i + 1 < argc) {
			bufsize = strtoul(argv[++ i], NULL, 0);
			if (bufsize > sizeof iobuf) {
				bufsize = sizeof iobuf;
			}
		} else if (strcmp(argv[i], "--time") == 0 && i + 1 < argc) {
			pm_host_fake_time = strtoul(argv[++ i], NULL, 0);
		} else if (npos == 0) {
			host = argv[i];
			npos ++;
		} else {
			port = (unsigned short)atoi(argv[i]);
		}
	}

	printf("sizes: client context %u, x509 context %u, buffer %lu, pm_tls %u\n",
		(unsigned)sizeof(br_ssl_client_context),
		(unsigned)sizeof(br_x509_minimal_context), bufsize,
		(unsigned)sizeof(pm_tls));

	err = pm_rand_init(&rnd);
	if (err != PM_OK) {
		printf("random: %s\n", pm_err_text(err));
		return 1;
	}
	pm_tls_init(&tls, iobuf, bufsize);
	err = probe(host, port, 1);
	if (err != PM_OK) {
		return 1;
	}
	err = probe(host, port, 2);
	return err == PM_OK ? 0 : 1;
}
