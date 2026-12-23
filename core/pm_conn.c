#include <string.h>

#include "pm_conn.h"
#include "pm_plat.h"
#include "pm_prog.h"

void
pm_conn_cfg_default(pm_conn_cfg *cfg)
{
	memset(cfg, 0, sizeof *cfg);
	cfg->via = PM_VIA_HELPER;
	strcpy(cfg->helper_host, PM_HELPER_HOST);
	cfg->helper_port = PM_HELPER_PORT;
}

void
pm_conn_init(pm_conn *c, const pm_conn_cfg *cfg, pm_tls *tls,
	pm_rand *rnd)
{
	memset(c, 0, sizeof *c);
	c->cfg = *cfg;
	c->tls = tls;
	c->rnd = rnd;
	c->sock = -1;
}

void
pm_conn_set_session(pm_conn *c, void *sess)
{
	c->tls_sess = sess;
}

void
pm_conn_set_psk(pm_conn *c, pm_conn_psk *ps)
{
	c->ps = ps;
}

long
pm_helper_request(char *out, unsigned long max, const char *host,
	unsigned short port)
{
	unsigned long hlen, n;
	char digits[6];
	int nd;
	const char *p;

	hlen = strlen(host);
	if (hlen == 0) {
		return PM_ERR_PARAM;
	}
	/* A host name has no spaces or control characters. */
	for (p = host; *p != 0; p ++) {
		if ((unsigned char)*p <= ' ' || (unsigned char)*p >= 127) {
			return PM_ERR_PARAM;
		}
	}
	nd = 0;
	do {
		digits[nd ++] = (char)('0' + port % 10);
		port = (unsigned short)(port / 10);
	} while (port != 0);
	/* "TLS1 " host " " digits CR LF NUL */
	n = 5 + hlen + 1 + (unsigned long)nd + 2;
	if (n > PM_HELPER_LINE_MAX || n + 1 > max) {
		return PM_ERR_PARAM;
	}
	memcpy(out, "TLS1 ", 5);
	memcpy(out + 5, host, hlen);
	n = 5 + hlen;
	out[n ++] = ' ';
	while (nd > 0) {
		out[n ++] = digits[-- nd];
	}
	out[n ++] = '\r';
	out[n ++] = '\n';
	out[n] = 0;
	return (long)n;
}

static const struct {
	const char *code;
	int err;
} helper_codes[] = {
	{ "OFF",     PM_ERR_H_OFF },
	{ "BUSY",    PM_ERR_H_BUSY },
	{ "BADREQ",  PM_ERR_H_BADREQ },
	{ "DNS",     PM_ERR_H_DNS },
	{ "CONNECT", PM_ERR_H_CONNECT },
	{ "TIMEOUT", PM_ERR_H_TIMEOUT },
	{ "CLOCK",   PM_ERR_H_CLOCK },
	{ "CERT",    PM_ERR_H_CERT },
	{ "TLS",     PM_ERR_H_TLS },
	{ "NOWIFI",  PM_ERR_H_NOWIFI }
};

int
pm_helper_parse_reply(const char *line)
{
	unsigned long len, i;
	const char *code;

	if (strcmp(line, "OK") == 0) {
		return PM_OK;
	}
	if (memcmp(line, "ERR ", 4) != 0) {
		return PM_ERR_H_REPLY;
	}
	code = line + 4;
	for (len = 0; code[len] != 0 && code[len] != ' '; len ++) {
	}
	for (i = 0; i < sizeof helper_codes / sizeof helper_codes[0]; i ++) {
		if (strlen(helper_codes[i].code) == len
			&& memcmp(helper_codes[i].code, code, len) == 0)
		{
			return helper_codes[i].err;
		}
	}
	return PM_ERR_H_REPLY;
}

int
pm_helper_map_net(int err, int ok)
{
	if (!ok) {
		switch (err) {
		case PM_ERR_CLOSED:
		case PM_ERR_RESET:
		case PM_ERR_LOST:
		case PM_ERR_TIMEOUT:
			return PM_ERR_H_NOREPLY;
		default:
			return err;
		}
	}
	return err == PM_ERR_RESET ? PM_ERR_H_RESET : err;
}

/* Helper path: fill the read buffer, waiting up to wait_ms.
   Returns PM_OK or an error. */
static int
fill_wait(pm_conn *c, unsigned long wait_ms)
{
	long n;

	if (c->psk_on) {
		c->wait_ms = wait_ms;
		n = pm_psk_read(&c->ps->psk, c->rbuf, sizeof c->rbuf);
	} else {
		n = pm_plat_recv(c->sock, c->rbuf, sizeof c->rbuf, wait_ms);
	}
	if (n < 0) {
		return (int)n;
	}
	c->rpos = 0;
	c->rlen = (unsigned)n;
	return PM_OK;
}

/* Paired path: new tickets from the server into the store, if they're kept. */
static void
keep_tickets(pm_conn *c)
{
	pm_psk *t;

	t = &c->ps->psk;
	if (t->ntickets > 0) {
		if (c->cfg.pair.fs == PM_FS_DAILY || c->cfg.pair.fs == PM_FS_WEEKLY) {
			pm_pair_keep(&c->cfg.pair, t->tickets, t->ntickets, pm_plat_time());
		}
		pm_wipe(t->tickets, sizeof t->tickets);
		t->ntickets = 0;
	}
}

/* Paired path: keep the tickets, send close_notify if it's sound, wipe the secrets. */
static void
psk_drop(pm_conn *c)
{
	if (c->psk_on) {
		keep_tickets(c);
		c->wait_ms = c->timeout_ms;
		pm_psk_close(&c->ps->psk);
		c->psk_on = 0;
	}
}

static int
fail(pm_conn *c, int err)
{
	if (c->err == PM_OK) {
		c->err = err;
	}
	psk_drop(c);
	if (c->sock >= 0) {
		pm_plat_close(c->sock);
		c->sock = -1;
	}
	c->open = 0;
	return c->err;
}

static int
send_all(pm_conn *c, const void *buf, unsigned long len)
{
	const unsigned char *p;
	long n;

	p = (const unsigned char *)buf;
	while (len > 0) {
		n = pm_plat_send(c->sock, p, len, c->timeout_ms);
		if (n <= 0) {
			return n < 0 ? (int)n : PM_ERR_LOST;
		}
		p += n;
		len -= (unsigned long)n;
	}
	return PM_OK;
}

/* pm_psk's io on the helper socket. */
static long
psk_recv(void *ctx, void *buf, unsigned long len)
{
	pm_conn *c;
	long n;

	c = (pm_conn *)ctx;
	n = pm_plat_recv(c->sock, buf, len, c->wait_ms);
	if (n > 0) {
		c->got += (unsigned long)n;
	}
	return n;
}

static int
psk_send(void *ctx, const void *buf, unsigned long len)
{
	return send_all((pm_conn *)ctx, buf, len);
}

/* Reads the helper's reply line into line (CR LF dropped). */
static int
read_reply(pm_conn *c, char *line, unsigned long max)
{
	unsigned long n;
	int err;
	char ch;

	n = 0;
	for (;;) {
		if (c->rpos >= c->rlen) {
			err = fill_wait(c, c->timeout_ms > PM_HELPER_REPLY_MS
				? c->timeout_ms : PM_HELPER_REPLY_MS);
			if (err != PM_OK) {
				return pm_helper_map_net(err, 0);
			}
		}
		ch = (char)c->rbuf[c->rpos ++];
		if (ch == '\n') {
			break;
		}
		if (ch == '\r') {
			continue;
		}
		if (n + 1 >= max) {
			return PM_ERR_H_REPLY;
		}
		line[n ++] = ch;
	}
	line[n] = 0;
	return PM_OK;
}

static int
open_helper(pm_conn *c, const char *host, unsigned short port)
{
	char line[PM_HELPER_LINE_MAX + 1];
	unsigned long t0;
	long sock, n;
	int err;

	n = pm_helper_request(line, sizeof line, host, port);
	if (n < 0) {
		return (int)n;
	}
	c->err = PM_OK;
	c->rpos = c->rlen = 0;
	if (pm_prog(PM_PROG_CONNECT, 0, 0)) {
		return c->err = PM_ERR_CANCEL;
	}
	t0 = pm_plat_msec();
	sock = pm_plat_connect(c->cfg.helper_host, c->cfg.helper_port,
		c->timeout_ms);
	if (sock < 0) {
		c->err = sock == PM_ERR_NOMEM || sock == PM_ERR_CANCEL ? (int)sock
			: PM_ERR_H_REACH;
		return c->err;
	}
	c->sock = sock;
	c->connect_ms = pm_plat_msec() - t0;
	if (pm_prog(PM_PROG_SERVER, 0, 0)) {
		return fail(c, PM_ERR_CANCEL);
	}

	t0 = pm_plat_msec();
	err = send_all(c, line, (unsigned long)n);
	if (err != PM_OK) {
		return fail(c, pm_helper_map_net(err, 0));
	}
	err = read_reply(c, line, sizeof line);
	if (err == PM_OK) {
		err = pm_helper_parse_reply(line);
	}
	if (err != PM_OK) {
		return fail(c, err);
	}
	c->ready_ms = pm_plat_msec() - t0;
	c->open = 1;
	return PM_OK;
}

/*
 * Paired path: TCP to Pollen's PSK port, the TLS 1.3 PSK handshake,
 * then the TLS1 request inside it. A full handshake (both modes, an
 * X25519 share, no ticket) when forward secrecy is on and it's due or
 * there's no ticket; otherwise the newest ticket first in psk_ke. With
 * forward secrecy off, psk_ke with the paired key and no tickets.
 */
static int
open_psk(pm_conn *c, const char *host, unsigned short port)
{
	char line[PM_HELPER_LINE_MAX + 1];
	const pm_pair *p;
	pm_conn_psk *ps;
	pm_psk_io io;
	unsigned long t0, now;
	long sock, n;
	int err, full;

	ps = c->ps;
	p = &c->cfg.pair;
	if (ps == NULL || c->rnd == NULL) {
		return PM_ERR_PARAM;
	}
	if (!c->rnd->ready) {
		return PM_ERR_RANDOM;
	}
	n = pm_helper_request(line, sizeof line, host, port);
	if (n < 0) {
		return (int)n;
	}
	c->err = PM_OK;
	c->rpos = c->rlen = 0;
	c->got = 0;
	c->psk_full = c->psk_resumed = c->psk_offered = 0;
	io.recv = psk_recv;
	io.send = psk_send;
	io.ctx = c;
	pm_psk_init(&ps->psk, &io, c->rnd);
	err = pm_psk_set_key(&ps->psk, p->id, p->key);
	if (err != PM_OK) {
		pm_wipe(&ps->psk, sizeof ps->psk);
		return err;
	}
	pm_rand_refresh(c->rnd);

	now = pm_plat_time();
	full = 0;
	pm_wipe(&ps->offer, sizeof ps->offer);
	if (p->fs == PM_FS_OFF) {
		pm_psk_set_mode(&ps->psk, PM_PSK_KE);
	} else if (!pm_pair_due(p, now) && pm_pair_take(p, &ps->offer, now)) {
		/* The paired identity goes second, in psk_ke too. */
		pm_psk_set_mode(&ps->psk, PM_PSK_KE);
		pm_psk_set_ticket(&ps->psk, &ps->offer);
		c->psk_offered = 1;
	} else {
		/* mbedTLS resumes a psk_ke ticket in psk_ke even with DHE offered, so none goes. */
		pm_psk_set_mode(&ps->psk, PM_PSK_KE | PM_PSK_DHE);
		full = 1;
	}

	if (pm_prog(PM_PROG_CONNECT, 0, 0)) {
		pm_wipe(&ps->offer, sizeof ps->offer);
		pm_wipe(&ps->psk, sizeof ps->psk);   /* the pairing key */
		return c->err = PM_ERR_CANCEL;
	}
	t0 = pm_plat_msec();
	sock = pm_plat_connect(c->cfg.helper_host, c->cfg.helper_port,
		c->timeout_ms);
	if (sock < 0) {
		pm_wipe(&ps->offer, sizeof ps->offer);
		pm_wipe(&ps->psk, sizeof ps->psk);
		c->err = sock == PM_ERR_NOMEM || sock == PM_ERR_CANCEL ? (int)sock
			: PM_ERR_H_REACH;
		return c->err;
	}
	c->sock = sock;
	c->psk_on = 1;
	c->connect_ms = pm_plat_msec() - t0;
	if (pm_prog(PM_PROG_SECURE, (unsigned long)full, 0)) {
		pm_wipe(&ps->offer, sizeof ps->offer);
		return fail(c, PM_ERR_CANCEL);
	}

	t0 = pm_plat_msec();
	/* Pollen drops a handshake not done 30 s after the connect. */
	c->wait_ms = PM_PSK_HS_MS;
	err = pm_psk_handshake(&ps->psk);
	pm_wipe(&ps->offer, sizeof ps->offer);   /* one use */
	if (err != PM_OK) {
		if (err == PM_ERR_PAIR && ps->psk.alert >= 0) {
			/* A fatal alert from Pollen in the handshake: it refused the key. */
			pm_pair_wipe(p->store);
			return fail(c, PM_ERR_PAIR);
		}
		if (err == PM_ERR_PAIR) {
			err = PM_ERR_TLS;
		} else if ((err == PM_ERR_CLOSED || err == PM_ERR_RESET) && c->got == 0) {
			/* Pollen closes at once, with no alert, when its sessions are all in use. */
			err = PM_ERR_H_BUSY;
		} else {
			err = pm_helper_map_net(err, 0);
		}
		return fail(c, err);
	}
	c->hs_ms = pm_plat_msec() - t0;
	c->psk_resumed = ps->psk.used_ticket;
	c->psk_full = full && ps->psk.dhe && !ps->psk.used_ticket;
	if (c->psk_full) {
		/* Tickets from before this handshake would outlive its forward secrecy. */
		pm_pair_wipe(p->store);
	}

	c->wait_ms = c->timeout_ms;
	if (pm_prog(PM_PROG_SERVER, 0, 0)) {
		return fail(c, PM_ERR_CANCEL);
	}
	err = pm_psk_write(&ps->psk, line, (unsigned long)n);
	if (err == PM_OK) {
		err = pm_psk_flush(&ps->psk);
	}
	if (err != PM_OK) {
		return fail(c, pm_helper_map_net(err, 0));
	}
	err = read_reply(c, line, sizeof line);
	keep_tickets(c);
	if (err == PM_OK) {
		err = pm_helper_parse_reply(line);
	}
	if (err != PM_OK) {
		return fail(c, err);
	}
	c->ready_ms = pm_plat_msec() - t0;
	c->open = 1;
	return PM_OK;
}

int
pm_conn_open(pm_conn *c, const char *host, unsigned short port,
	unsigned long timeout_ms)
{
	int err;

	if (c->open) {
		return PM_ERR_PARAM;
	}
	c->timeout_ms = timeout_ms;
	c->connect_ms = 0;
	c->ready_ms = 0;
	c->hs_ms = 0;
	if (c->cfg.via == PM_VIA_HELPER) {
		if (c->cfg.pair.id[0] != 0) {
			return open_psk(c, host, port);
		}
		return open_helper(c, host, port);
	}
#ifdef PM_NO_DIRECT_TLS
	(void)err;
	return PM_ERR_PARAM;
#else
	if (c->tls == NULL || c->rnd == NULL) {
		return PM_ERR_PARAM;
	}
	if (pm_prog(PM_PROG_CONNECT, 1, 0)) {
		return PM_ERR_CANCEL;
	}
	err = pm_tls_open(c->tls, c->rnd, host, port, (pm_tls_session *)c->tls_sess,
		timeout_ms);
	c->connect_ms = c->tls->connect_ms;
	if (err == PM_OK) {
		c->ready_ms = c->tls->handshake_ms;
		c->tls_resumed = c->tls->resumed;
		c->open = 1;
	}
	return err;
#endif
}

long
pm_conn_read(pm_conn *c, void *buf, unsigned long len)
{
	unsigned long n;
	long r;
	int err;

	if (c->cfg.via == PM_VIA_DIRECT) {
#ifdef PM_NO_DIRECT_TLS
		return PM_ERR_PARAM;
#else
		return pm_tls_read(c->tls, buf, len);
#endif
	}
	if (!c->open) {
		return c->err != PM_OK ? c->err : PM_ERR_PARAM;
	}
	if (len == 0) {
		return 0;
	}
	if (c->rpos >= c->rlen) {
		if (len >= sizeof c->rbuf) {
			if (c->psk_on) {
				c->wait_ms = c->timeout_ms;
				r = pm_psk_read(&c->ps->psk, buf, len);
			} else {
				r = pm_plat_recv(c->sock, buf, len, c->timeout_ms);
			}
			if (r < 0) {
				return fail(c, pm_helper_map_net((int)r, 1));
			}
			return r;
		}
		err = fill_wait(c, c->timeout_ms);
		if (err != PM_OK) {
			return fail(c, pm_helper_map_net(err, 1));
		}
	}
	n = c->rlen - c->rpos;
	if (n > len) {
		n = len;
	}
	memcpy(buf, c->rbuf + c->rpos, n);
	c->rpos += (unsigned)n;
	return (long)n;
}

long
pm_conn_read_line(pm_conn *c, char *line, unsigned long max)
{
	unsigned long n;
	long r;
	char ch;

	n = 0;
	for (;;) {
		r = pm_conn_read(c, &ch, 1);
		if (r < 0) {
			return r;
		}
		if (ch == '\n') {
			break;
		}
		if (ch != '\r' && n + 1 < max) {
			line[n ++] = ch;
		}
	}
	line[n] = 0;
	return (long)n;
}

int
pm_conn_write(pm_conn *c, const void *buf, unsigned long len)
{
	int err;

	if (c->cfg.via == PM_VIA_DIRECT) {
#ifdef PM_NO_DIRECT_TLS
		return PM_ERR_PARAM;
#else
		return pm_tls_write(c->tls, buf, len);
#endif
	}
	if (!c->open) {
		return c->err != PM_OK ? c->err : PM_ERR_PARAM;
	}
	if (c->psk_on) {
		c->wait_ms = c->timeout_ms;
		err = pm_psk_write(&c->ps->psk, buf, len);
	} else {
		err = send_all(c, buf, len);
	}
	if (err != PM_OK) {
		return fail(c, pm_helper_map_net(err, 1));
	}
	return PM_OK;
}

int
pm_conn_flush(pm_conn *c)
{
	if (c->cfg.via == PM_VIA_DIRECT) {
#ifdef PM_NO_DIRECT_TLS
		return PM_ERR_PARAM;
#else
		return pm_tls_flush(c->tls);
#endif
	}
	if (!c->open) {
		return c->err != PM_OK ? c->err : PM_ERR_PARAM;
	}
	if (c->psk_on) {
		int err;

		c->wait_ms = c->timeout_ms;
		err = pm_psk_flush(&c->ps->psk);
		if (err != PM_OK) {
			return fail(c, pm_helper_map_net(err, 1));
		}
	}
	return PM_OK;
}

void
pm_conn_set_timeout(pm_conn *c, unsigned long ms)
{
	c->timeout_ms = ms;
	c->wait_ms = ms;
#ifndef PM_NO_DIRECT_TLS
	if (c->tls != NULL) {
		c->tls->timeout_ms = ms;
	}
#endif
}

void
pm_conn_close(pm_conn *c)
{
	if (c->cfg.via == PM_VIA_DIRECT) {
#ifndef PM_NO_DIRECT_TLS
		if (c->tls != NULL) {
			pm_tls_close(c->tls);
		}
#endif
	} else {
		psk_drop(c);
		if (c->sock >= 0) {
			pm_plat_close(c->sock);
			c->sock = -1;
		}
	}
	if (c->ps != NULL) {
		pm_wipe(c->ps, sizeof *c->ps);
	}
	c->open = 0;
}
