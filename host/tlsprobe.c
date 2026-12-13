/*
 * tlsprobe: connect to an IMAP server over TLS, print the greeting,
 * version, suite, group and handshake time, then reconnect to try
 * session reuse with the ticket from the first connection.
 *
 * tlsprobe [host [port]] [--bufsize N] [--time SECONDS] [--via HOST:PORT]
 *          [--tls12]
 * --bufsize sets mbedTLS's pool, --tls12 offers TLS 1.2 only.
 * Defaults to imap.gmail.com 993. On port 443 it sends a HEAD request
 * and prints the status line instead of a greeting. --via goes through
 * a TLS helper (Pollen or tools/tls-helper.py) instead, once.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_tls.h"
#include "pm_conn.h"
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

/* Through the helper: connect, request, OK, greeting. */
static int
probe_via(const char *helper, const char *host, unsigned short port)
{
	pm_conn_cfg cfg;
	pm_conn c;
	char line[256];
	const char *colon;
	unsigned long n;
	long r;
	int err;

	pm_conn_cfg_default(&cfg);
	colon = strrchr(helper, ':');
	n = colon != NULL ? (unsigned long)(colon - helper) : strlen(helper);
	if (n == 0 || n >= sizeof cfg.helper_host) {
		printf("bad --via %s\n", helper);
		return PM_ERR_PARAM;
	}
	memcpy(cfg.helper_host, helper, n);
	cfg.helper_host[n] = 0;
	if (colon != NULL) {
		cfg.helper_port = (unsigned short)atoi(colon + 1);
	}
	pm_conn_init(&c, &cfg, NULL, NULL);
	printf("connecting to %s:%u via %s:%u\n", host, (unsigned)port,
		cfg.helper_host, (unsigned)cfg.helper_port);
	err = pm_conn_open(&c, host, port, 20000);
	if (err != PM_OK) {
		printf("failed: %s (%d)\n", pm_err_text(err), err);
		return err;
	}
	printf("connect %lu ms, OK %lu ms later\n", c.connect_ms, c.ready_ms);
	if (port == 443) {
		sprintf(line, "HEAD / HTTP/1.0\r\nHost: %.100s\r\n\r\n", host);
		pm_conn_write(&c, line, strlen(line));
	}
	r = pm_conn_read_line(&c, line, sizeof line);
	if (r < 0) {
		printf("read failed: %s (%d)\n", pm_err_text((int)r), (int)r);
		pm_conn_close(&c);
		return (int)r;
	}
	printf("greeting: %s\n", line);
	if (port != 443) {
		pm_conn_write(&c, "a1 LOGOUT\r\n", 11);
	}
	pm_conn_close(&c);
	return PM_OK;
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
		printf("[%d] failed: %s (%d, mbedTLS error -0x%04X, cert flags 0x%lX)\n",
			round, pm_err_text(err), err, (unsigned)-tls.tls_err, tls.vflags);
		return err;
	}
	printf("[%d] connect %lu ms, handshake %lu ms\n", round,
		tls.connect_ms, tls.handshake_ms);
	printf("[%d] %s, suite %s, group %s\n", round, pm_tls_version(&tls),
		pm_tls_suite_name(pm_tls_suite(&tls)),
		pm_tls_curve_name(pm_tls_curve(&tls)));
	printf("[%d] session %s\n", round, tls.resumed ? "resumed" : "new");
	if (port == 443) {
		sprintf(line, "HEAD / HTTP/1.0\r\nHost: %.100s\r\n\r\n", host);
		pm_tls_write(&tls, line, strlen(line));
		pm_tls_flush(&tls);
	}
	r = read_line(&tls, line, sizeof line);
	if (r < 0) {
		printf("[%d] read failed: %s (mbedTLS error -0x%04X)\n", round,
			pm_err_text((int)r), (unsigned)-tls.tls_err);
		pm_tls_close(&tls);
		return (int)r;
	}
	printf("[%d] greeting: %s\n", round, line);
	if (port != 443) {
		pm_tls_write(&tls, "a1 LOGOUT\r\n", 11);
		pm_tls_flush(&tls);
	}
	pm_tls_close(&tls);
	printf("[%d] tickets %d, saved session %lu bytes, pool peak %lu bytes\n",
		round, tls.tickets, sess.valid ? sess.len : 0UL, tls.heap_peak);
	return PM_OK;
}

int
main(int argc, char **argv)
{
	const char *host, *via;
	unsigned short port;
	unsigned long bufsize;
	int i, npos, err, tls12;

	host = "imap.gmail.com";
	port = 993;
	bufsize = sizeof iobuf;
	npos = 0;
	via = NULL;
	tls12 = 0;
	for (i = 1; i < argc; i ++) {
		if (strcmp(argv[i], "--bufsize") == 0 && i + 1 < argc) {
			bufsize = strtoul(argv[++ i], NULL, 0);
			if (bufsize > sizeof iobuf) {
				bufsize = sizeof iobuf;
			}
		} else if (strcmp(argv[i], "--time") == 0 && i + 1 < argc) {
			pm_host_fake_time = strtoul(argv[++ i], NULL, 0);
		} else if (strcmp(argv[i], "--tls12") == 0) {
			tls12 = 1;
		} else if (strcmp(argv[i], "--via") == 0 && i + 1 < argc) {
			via = argv[++ i];
		} else if (npos == 0) {
			host = argv[i];
			npos ++;
		} else {
			port = (unsigned short)atoi(argv[i]);
		}
	}

	if (via != NULL) {
		return probe_via(via, host, port) == PM_OK ? 0 : 1;
	}
	printf("sizes: ssl context %u, ssl config %u, pool %lu, pm_tls %u\n",
		(unsigned)sizeof(mbedtls_ssl_context),
		(unsigned)sizeof(mbedtls_ssl_config), bufsize,
		(unsigned)sizeof(pm_tls));

	err = pm_rand_init(&rnd);
	if (err != PM_OK) {
		printf("random: %s\n", pm_err_text(err));
		return 1;
	}
	pm_tls_init(&tls, iobuf, bufsize);
	tls.tls12_only = tls12;
	err = probe(host, port, 1);
	if (err != PM_OK) {
		return 1;
	}
	err = probe(host, port, 2);
	return err == PM_OK ? 0 : 1;
}
