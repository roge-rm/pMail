/*
 * imapcat: list the newest headers of an IMAP inbox, or print a message.
 *
 * imapcat [HOST [PORT] | --server HOST:PORT] [--via HOST:PORT | --plain]
 *         [-n N] [--top SEQ] [--open UID] [--cap BYTES] [--all] [--mailbox NAME]
 *
 * User and password come from PMAIL_USER and PMAIL_PASS in the
 * environment. Defaults to imap.gmail.com 993 with TLS here; --via goes
 * through a TLS helper (Pollen, tools/tls-helper.py or
 * tools/imap-fake.py), --plain talks plain IMAP to HOST PORT. Text is
 * Latin-1 inside and printed as UTF-8.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_imap.h"
#include "pm_plat.h"

#define TIMEOUT_MS 20000UL

static unsigned char iobuf[PM_TLS_BUFSIZE];
static pm_tls tls;
static pm_rand rnd;
static pm_conn conn;
static pm_imap im;
static pm_imap_hdr hdrs[100];
static pm_imap_msg msg;
static pm_imap_body body;
static char text[16384];

/* Plain TCP io for --plain. */
static long plain_sock = -1;

static long
plain_read(void *ctx, void *buf, unsigned long len)
{
	(void)ctx;
	return pm_plat_recv(plain_sock, buf, len, TIMEOUT_MS);
}

static int
plain_write(void *ctx, const void *buf, unsigned long len)
{
	const char *p;
	long r;

	(void)ctx;
	p = (const char *)buf;
	while (len > 0) {
		r = pm_plat_send(plain_sock, p, len, TIMEOUT_MS);
		if (r < 0) {
			return (int)r;
		}
		p += r;
		len -= (unsigned long)r;
	}
	return PM_OK;
}

static int
plain_flush(void *ctx)
{
	(void)ctx;
	return PM_OK;
}

/* Latin-1 to UTF-8 on stdout, at most width characters (0 for all). */
static void
put_latin1(const char *s, int width)
{
	int n;

	for (n = 0; *s != 0 && (width == 0 || n < width); s ++, n ++) {
		unsigned char c = (unsigned char)*s;

		if (c < 0x80) {
			putchar(c);
		} else {
			putchar(0xC0 | (c >> 6));
			putchar(0x80 | (c & 0x3F));
		}
	}
	for (; n < width; n ++) {
		putchar(' ');
	}
}

static int
fail(const char *what, int err)
{
	printf("%s: %s (%d)\n", what, pm_err_text(err), err);
	if (im.code[0] != 0 || im.text[0] != 0) {
		printf("server: %s%s%s%s\n", im.code[0] != 0 ? "[" : "", im.code,
			im.code[0] != 0 ? "] " : "", im.text);
	}
	if (im.alert[0] != 0) {
		printf("alert: %s\n", im.alert);
	}
	return 1;
}

static int
list(unsigned long top, int count)
{
	int err, i, n;

	err = pm_imap_headers(&im, top, hdrs, count, &n);
	if (err != PM_OK) {
		return fail("fetch", err);
	}
	for (i = 0; i < n; i ++) {
		printf("%c %6lu  %-11s  ", hdrs[i].flags & PM_IMAP_SEEN ? ' ' : '*',
			hdrs[i].uid, hdrs[i].date);
		put_latin1(hdrs[i].from, 24);
		printf("  ");
		put_latin1(hdrs[i].subject, 0);
		printf("  (%lu)\n", hdrs[i].size);
	}
	return 0;
}

static int
show(unsigned long uid, unsigned long cap, int all)
{
	pm_imap_part *p;
	unsigned long len;
	int err, i;

	err = pm_imap_structure(&im, uid, &msg);
	if (err != PM_OK) {
		return fail("structure", err);
	}
	for (i = 0; i < msg.nparts; i ++) {
		p = &msg.part[i];
		printf("part %-6s %s/%s, %lu bytes%s%s%s\n", p->section, p->type,
			p->subtype, p->size, p->attach ? ", attachment" : "",
			i == msg.text ? ", shown" : "", p->name[0] != 0 ? ": " : "");
		if (p->name[0] != 0) {
			printf("  ");
			put_latin1(p->name, 0);
			printf("\n");
		}
	}
	if (msg.dropped > 0) {
		printf("(%d more parts not kept)\n", msg.dropped);
	}
	if (msg.text < 0) {
		printf("no text part\n");
		return 0;
	}
	printf("----\n");
	pm_imap_body_init(&body, &msg, msg.text);
	do {
		err = pm_imap_body_fetch(&im, &body, cap, text, sizeof text, &len);
		if (err != PM_OK) {
			return fail("body", err);
		}
		put_latin1(text, 0);
	} while (body.more && all);
	printf("\n----\n");
	if (body.more) {
		printf("[%lu of %lu bytes read, --all for the rest]\n", body.offset,
			body.size);
	}
	return 0;
}

int
main(int argc, char **argv)
{
	const char *host, *via, *user, *pass, *mailbox, *colon;
	pm_conn_cfg cfg;
	pm_imap_io io;
	unsigned short port;
	unsigned long top, open_uid, cap, n;
	int i, npos, count, plain, all, err, rc;

	host = "imap.gmail.com";
	port = 993;
	via = NULL;
	mailbox = "INBOX";
	top = 0;
	open_uid = 0;
	cap = 4096;
	count = 20;
	plain = all = 0;
	npos = 0;
	for (i = 1; i < argc; i ++) {
		if (strcmp(argv[i], "--via") == 0 && i + 1 < argc) {
			via = argv[++ i];
		} else if (strcmp(argv[i], "--server") == 0 && i + 1 < argc) {
			host = argv[++ i];
			colon = strrchr(host, ':');
			if (colon != NULL) {
				static char hbuf[PM_TLS_HOST_MAX];

				n = (unsigned long)(colon - host);
				if (n >= sizeof hbuf) {
					n = sizeof hbuf - 1;
				}
				memcpy(hbuf, host, n);
				hbuf[n] = 0;
				port = (unsigned short)atoi(colon + 1);
				host = hbuf;
			}
			npos = 2;
		} else if (strcmp(argv[i], "--plain") == 0) {
			plain = 1;
		} else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
			count = atoi(argv[++ i]);
		} else if (strcmp(argv[i], "--top") == 0 && i + 1 < argc) {
			top = strtoul(argv[++ i], NULL, 0);
		} else if (strcmp(argv[i], "--open") == 0 && i + 1 < argc) {
			open_uid = strtoul(argv[++ i], NULL, 0);
		} else if (strcmp(argv[i], "--cap") == 0 && i + 1 < argc) {
			cap = strtoul(argv[++ i], NULL, 0);
		} else if (strcmp(argv[i], "--all") == 0) {
			all = 1;
		} else if (strcmp(argv[i], "--mailbox") == 0 && i + 1 < argc) {
			mailbox = argv[++ i];
		} else if (argv[i][0] != '-' && npos == 0) {
			host = argv[i];
			npos ++;
		} else if (argv[i][0] != '-' && npos == 1) {
			port = (unsigned short)atoi(argv[i]);
			npos ++;
		} else {
			printf("usage: imapcat [HOST [PORT] | --server HOST:PORT] [--via HOST:PORT | --plain]\n"
				"       [-n N] [--top SEQ] [--open UID] [--cap BYTES] [--all] [--mailbox NAME]\n"
				"PMAIL_USER and PMAIL_PASS come from the environment.\n");
			return 2;
		}
	}
	if (count < 1 || count > (int)(sizeof hdrs / sizeof hdrs[0])) {
		count = 20;
	}
	if (cap == 0) {
		cap = 4096;
	}
	user = getenv("PMAIL_USER");
	pass = getenv("PMAIL_PASS");
	if (user == NULL || pass == NULL) {
		printf("set PMAIL_USER and PMAIL_PASS\n");
		return 2;
	}

	if (plain) {
		plain_sock = pm_plat_connect(host, port, TIMEOUT_MS);
		if (plain_sock < 0) {
			return fail("connect", (int)plain_sock);
		}
		io.read = plain_read;
		io.write = plain_write;
		io.flush = plain_flush;
		io.ctx = NULL;
	} else {
		pm_conn_cfg_default(&cfg);
		if (via != NULL) {
			colon = strrchr(via, ':');
			n = colon != NULL ? (unsigned long)(colon - via) : strlen(via);
			if (n == 0 || n >= sizeof cfg.helper_host) {
				printf("bad --via %s\n", via);
				return 2;
			}
			memcpy(cfg.helper_host, via, n);
			cfg.helper_host[n] = 0;
			if (colon != NULL) {
				cfg.helper_port = (unsigned short)atoi(colon + 1);
			}
		} else {
			cfg.via = PM_VIA_DIRECT;
			err = pm_rand_init(&rnd);
			if (err != PM_OK) {
				return fail("random", err);
			}
			pm_tls_init(&tls, iobuf, sizeof iobuf);
		}
		pm_conn_init(&conn, &cfg, &tls, &rnd);
		err = pm_conn_open(&conn, host, port, TIMEOUT_MS);
		if (err != PM_OK) {
			return fail("connect", err);
		}
		pm_imap_io_conn(&io, &conn);
	}

	pm_imap_init(&im, &io);
	rc = 1;
	err = pm_imap_greeting(&im);
	if (err != PM_OK) {
		fail("greeting", err);
		goto out;
	}
	err = pm_imap_login(&im, user, pass);
	if (err != PM_OK) {
		fail("login", err);
		goto out;
	}
	if (im.alert[0] != 0) {
		printf("alert: %s\n", im.alert);
	}
	err = pm_imap_select(&im, mailbox);
	if (err != PM_OK) {
		fail("select", err);
		goto out;
	}
	printf("%s: %lu messages, uidvalidity %lu, uidnext %lu\n", mailbox,
		im.exists, im.uidvalidity, im.uidnext);
	rc = open_uid != 0 ? show(open_uid, cap, all) : list(top, count);
	pm_imap_logout(&im);
out:
	if (plain) {
		pm_plat_close(plain_sock);
	} else {
		pm_conn_close(&conn);
	}
	return rc;
}
