/*
 * Tests for core/pm_psk against host/pskserver (mbedTLS set up as
 * Pollen's port 4444), started here on a free loopback port in --echo
 * mode. Then a KeyUpdate played by the test itself, and the key
 * schedule and binder on the RFC 8448 resumption trace. Then pm_conn's
 * paired path (forward secrecy modes, tickets kept in a store, the TLS1
 * request inside) and the ticket store itself.
 *
 * Usage: test_psk PATH-TO-PSKSERVER [LOG]
 */
#ifndef PM_CE  /* no server process or sockets on Windows CE yet */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#include "pm_psk.h"
#include "pm_pair.h"
#include "pm_conn.h"
#include "pm_plat.h"
#include "pm_prog.h"

extern unsigned long pm_host_fake_time;

static int failures;
static unsigned short port;
#ifndef PM_CE
static pid_t server_pid;
#endif
static pm_rand rnd;

/* Two paired devices on the server; KEY3 isn't paired anywhere. */
#define KEY1 "JBSWY3DPEHPK3PXPJBSWY3DPEA"
#define KEY2 "kzxw 6ytb oi2x i3tq mfzw k4zv mq"
#define KEY3 "MFRGGZDFMZTWQ2LKNNWG23TPOA"

static unsigned char key1[16], key2[16], key3[16];

#define CHECK(cond) check((cond), #cond, __LINE__)

static void
check(int ok, const char *what, int line)
{
	if (!ok) {
		printf("FAIL line %d: %s\n", line, what);
		failures ++;
	}
}

static unsigned long
unhex(unsigned char *out, const char *hex)
{
	unsigned long n;
	unsigned int v;

	n = 0;
	while (hex[0] != 0) {
		if (hex[0] == ' ' || hex[0] == '\n') {
			hex ++;
			continue;
		}
		sscanf(hex, "%2x", &v);
		out[n ++] = (unsigned char)v;
		hex += 2;
	}
	return n;
}

#ifndef PM_CE
static void
start_server(const char *path, const char *log)
{
	int fds[2], fd;
	char line[128];
	FILE *f;
	unsigned int p;

	if (pipe(fds) != 0) {
		exit(1);
	}
	server_pid = fork();
	if (server_pid == 0) {
		setpgid(0, 0);
		dup2(fds[1], 1);
		close(fds[0]);
		fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			dup2(fd, 2);
		}
		execl(path, path, "--port", "0", "--echo",
			"--pair", "dana-1:" KEY1, "--pair", "dana-2:" KEY2, (char *)NULL);
		_exit(127);
	}
	close(fds[1]);
	f = fdopen(fds[0], "r");
	if (f == NULL || fgets(line, sizeof line, f) == NULL ||
			sscanf(line, "listening on 127.0.0.1:%u", &p) != 1) {
		printf("FAIL: pskserver didn't start (%s)\n", path);
		exit(1);
	}
	port = (unsigned short)p;
}

static void
stop_server(void)
{
	if (server_pid > 0) {
		kill(-server_pid, SIGTERM);
		kill(server_pid, SIGTERM);
		waitpid(server_pid, NULL, 0);
	}
}

/* io over a pm_plat socket */
static long
sock_recv(void *ctx, void *buf, unsigned long len)
{
	return pm_plat_recv(*(long *)ctx, buf, len, 10000);
}

static int
sock_send(void *ctx, const void *buf, unsigned long len)
{
	const unsigned char *p = buf;
	long n;

	while (len > 0) {
		n = pm_plat_send(*(long *)ctx, p, len, 10000);
		if (n <= 0) {
			return n == 0 ? PM_ERR_LOST : (int)n;
		}
		p += n;
		len -= (unsigned long)n;
	}
	return PM_OK;
}

static long sock;

/* Connect and shake hands. Returns the handshake's result. */
static int
connect_psk(pm_psk *t, const char *id, const unsigned char *key, int modes,
	const pm_psk_ticket *tk)
{
	pm_psk_io io;

	sock = pm_plat_connect("127.0.0.1", port, 5000);
	if (sock < 0) {
		printf("FAIL: connect to pskserver: %ld\n", sock);
		failures ++;
		return (int)sock;
	}
	io.recv = sock_recv;
	io.send = sock_send;
	io.ctx = &sock;
	pm_psk_init(t, &io, &rnd);
	pm_psk_set_key(t, id, key);
	pm_psk_set_mode(t, modes);
	pm_psk_set_ticket(t, tk);
	return pm_psk_handshake(t);
}

static void
disconnect(pm_psk *t)
{
	pm_psk_close(t);
	if (sock >= 0) {
		pm_plat_close(sock);
		sock = -1;
	}
}

/* Read exactly len bytes. */
static int
read_n(pm_psk *t, unsigned char *buf, unsigned long len)
{
	long n;

	while (len > 0) {
		n = pm_psk_read(t, buf, len);
		if (n <= 0) {
			return (int)n;
		}
		buf += n;
		len -= (unsigned long)n;
	}
	return PM_OK;
}

/* Send the TLS1 request and expect OK. */
static int
request(pm_psk *t, const char *line)
{
	unsigned char ok[4];
	int rc;

	rc = pm_psk_write(t, line, strlen(line));
	if (rc == PM_OK) {
		rc = pm_psk_flush(t);
	}
	if (rc == PM_OK) {
		rc = read_n(t, ok, 4);
	}
	if (rc == PM_OK && memcmp(ok, "OK\r\n", 4) != 0) {
		rc = PM_ERR_PROTO;
	}
	return rc;
}

/* Echo len bytes of a pattern and check they come back. */
static int
echo(pm_psk *t, unsigned long len)
{
	static unsigned char out[20000], in[20000];
	unsigned long i;
	int rc;

	for (i = 0; i < len; i ++) {
		out[i] = (unsigned char)(i * 13 + 5);
	}
	rc = pm_psk_write(t, out, len);
	if (rc == PM_OK) {
		rc = pm_psk_flush(t);
	}
	if (rc == PM_OK) {
		rc = read_n(t, in, len);
	}
	return rc == PM_OK && memcmp(in, out, len) == 0;
}

static int
all_zero(const void *p, unsigned long n)
{
	const unsigned char *b = p;

	while (n -- > 0) {
		if (*b ++ != 0) {
			return 0;
		}
	}
	return 1;
}

static pm_psk t;   /* big, so not on the stack */
static pm_psk_ticket tk_ke[2], tk_dhe[2], tk_both[2], tk_res[2];

/* psk_ke with the paired key, data both ways, tickets, wiped at close. */
static void
test_psk_ke(void)
{
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, NULL) == PM_OK);
	CHECK(t.dhe == 0);
	CHECK(t.used_ticket == 0);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(echo(&t, 5));
	CHECK(echo(&t, 2500));
	CHECK(echo(&t, 17000));
	CHECK(t.tickets_seen == 2);
	CHECK(t.ntickets == 2);
	CHECK(t.tickets[0].len > 0 && t.tickets[0].lifetime == 604800);
	CHECK(memcmp(t.tickets[0].psk, t.tickets[1].psk, 32) != 0);
	memcpy(tk_ke, t.tickets, sizeof tk_ke);
	disconnect(&t);
	CHECK(all_zero(t.key, sizeof t.key));
	CHECK(all_zero(&t.rd, sizeof t.rd) && all_zero(&t.wr, sizeof t.wr));
	CHECK(all_zero(t.res_master, sizeof t.res_master));
	CHECK(all_zero(t.rbuf, sizeof t.rbuf));
	printf("psk_ke handshake, echo, %d tickets\n", t.ntickets);
}

static void
test_psk_dhe(void)
{
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_DHE, NULL) == PM_OK);
	CHECK(t.dhe == 1);
	CHECK(t.used_ticket == 0);
	CHECK(request(&t, "TLS1 imap.gmail.com 993\r\n") == PM_OK);
	CHECK(echo(&t, 3000));
	CHECK(t.ntickets == 2);
	memcpy(tk_dhe, t.tickets, sizeof tk_dhe);
	disconnect(&t);

	/* Both offered: the server takes DHE. Second paired device too. */
	CHECK(connect_psk(&t, "dana-2", key2, PM_PSK_KE | PM_PSK_DHE, NULL) == PM_OK);
	CHECK(t.dhe == 1);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(echo(&t, 100));
	CHECK(t.ntickets == 2);
	disconnect(&t);
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE | PM_PSK_DHE, NULL) == PM_OK);
	CHECK(t.dhe == 1);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(t.ntickets == 2);
	memcpy(tk_both, t.tickets, sizeof tk_both);
	disconnect(&t);
	printf("psk_dhe_ke handshakes\n");
}

static void
test_resume(void)
{
	pm_psk_ticket bad;
	int r;

	/* psk_ke with a ticket from a handshake that offered both modes. */
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, &tk_both[0]) == PM_OK);
	CHECK(t.used_ticket == 1);
	CHECK(t.dhe == 0);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(echo(&t, 2100));
	/* Tickets after a resumption: mbedTLS 3.6 sends one. */
	CHECK(t.ntickets == 1);
	printf("psk_ke resumption: ticket taken %d, %d tickets after it\n",
		t.used_ticket, t.ntickets);
	memcpy(tk_res, t.tickets, sizeof tk_res);
	disconnect(&t);

	/* A ticket from a resumed connection resumes too. */
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, &tk_res[0]) == PM_OK);
	CHECK(t.used_ticket == 1);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(echo(&t, 10));
	CHECK(t.ntickets == 1);
	disconnect(&t);

	/* psk_ke tickets resume with psk_ke. */
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, &tk_ke[0]) == PM_OK);
	CHECK(t.used_ticket == 1 && t.dhe == 0);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	disconnect(&t);

	/* psk_dhe_ke resumption. */
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_DHE, &tk_dhe[0]) == PM_OK);
	CHECK(t.used_ticket == 1);
	CHECK(t.dhe == 1);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(echo(&t, 10));
	CHECK(t.ntickets == 1);
	disconnect(&t);
	printf("psk_dhe_ke resumption: ticket taken %d, dhe %d\n", t.used_ticket, t.dhe);

	/*
	 * mbedTLS keeps the modes offered when the ticket was made: one from
	 * a DHE-only handshake isn't taken in psk_ke, the paired key is.
	 */
	r = connect_psk(&t, "dana-1", key1, PM_PSK_KE, &tk_dhe[1]);
	CHECK(r == PM_OK);
	printf("psk_ke resumption with a ticket from a DHE-only handshake: "
		"ticket taken %d\n", t.used_ticket);
	CHECK(t.used_ticket == 0);
	disconnect(&t);

	/*
	 * And one from a psk_ke-only handshake is taken in psk_ke even when
	 * DHE is offered too, so a due DHE handshake mustn't offer a ticket.
	 */
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE | PM_PSK_DHE, &tk_ke[0]) == PM_OK);
	printf("both modes offered with a psk_ke ticket: ticket taken %d, dhe %d\n",
		t.used_ticket, t.dhe);
	CHECK(t.used_ticket == 1 && t.dhe == 0);
	disconnect(&t);

	/* A damaged ticket falls back to the paired key. */
	bad = tk_ke[1];
	bad.data[bad.len / 2] ^= 0x40;
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, &bad) == PM_OK);
	CHECK(t.used_ticket == 0);
	CHECK(t.offered == 2);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	CHECK(echo(&t, 10));
	disconnect(&t);

	/* An expired ticket isn't offered. */
	pm_host_fake_time = tk_ke[1].received + 604800UL;
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, &tk_ke[1]) == PM_OK);
	CHECK(t.offered == 1 && t.used_ticket == 0);
	disconnect(&t);
	/* Nor is a ticket used with a far wrong age taken by the server. */
	pm_host_fake_time = tk_ke[1].received + 600UL;
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, &tk_ke[1]) == PM_OK);
	CHECK(t.offered == 2 && t.used_ticket == 0);
	disconnect(&t);
	pm_host_fake_time = 0;
	printf("bad, expired and mis-aged tickets fall back to the paired key\n");
}

static void
test_refused(void)
{
	int r;

	r = connect_psk(&t, "dana-1", key3, PM_PSK_KE, NULL);
	CHECK(r == PM_ERR_PAIR);
	printf("wrong key: %d alert %d (%s)\n", r, t.alert, t.why ? t.why : "");
	CHECK(all_zero(t.key, sizeof t.key));
	disconnect(&t);

	r = connect_psk(&t, "dana-9", key1, PM_PSK_DHE, NULL);
	CHECK(r == PM_ERR_PAIR);
	printf("wrong identity: %d alert %d (%s)\n", r, t.alert, t.why ? t.why : "");
	disconnect(&t);

	/* A wrong key behind a good ticket: the ticket is enough. */
	r = connect_psk(&t, "dana-1", key3, PM_PSK_KE, &tk_ke[1]);
	CHECK(r == PM_OK && t.used_ticket == 1);
	disconnect(&t);
	CHECK(strcmp(pm_err_text(PM_ERR_PAIR),
		"Pollen doesn't know this Palm, pair it again") == 0);
}

static void
test_close_and_flood(void)
{
	static unsigned char buf[100000];
	unsigned long i;
	int rc;

	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, NULL) == PM_OK);
	CHECK(request(&t, "TLS1 close 1\r\n") == PM_OK);
	CHECK(pm_psk_read(&t, buf, 10) == PM_ERR_CLOSED);
	CHECK(t.eof == 1 && t.alert == 0);
	CHECK(pm_psk_read(&t, buf, 10) == PM_ERR_CLOSED);
	disconnect(&t);

	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, NULL) == PM_OK);
	CHECK(request(&t, "TLS1 flood 100000\r\n") == PM_OK);
	rc = read_n(&t, buf, sizeof buf);
	CHECK(rc == PM_OK);
	for (i = 0; i < sizeof buf; i ++) {
		if (buf[i] != (unsigned char)(i * 7 + (i >> 8))) {
			break;
		}
	}
	CHECK(i == sizeof buf);
	CHECK(pm_psk_read(&t, buf, 10) == PM_ERR_CLOSED);
	disconnect(&t);

	/* No session id and no ChangeCipherSpec from us. */
	sock = pm_plat_connect("127.0.0.1", port, 5000);
	{
		pm_psk_io io;

		io.recv = sock_recv;
		io.send = sock_send;
		io.ctx = &sock;
		pm_psk_init(&t, &io, &rnd);
		pm_psk_set_key(&t, "dana-1", key1);
		t.compat = 0;
		CHECK(pm_psk_handshake(&t) == PM_OK);
		CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
		CHECK(echo(&t, 50));
	}
	disconnect(&t);
	printf("close_notify, 100000 bytes in 2000-byte records, no compat mode\n");
}

/*
 * KeyUpdate, with the test as the server: after a real handshake the
 * stream is swapped for memory, using copies of the client's keys.
 */
static unsigned char fake_in[8192], fake_out[4096];
static unsigned long fake_in_len, fake_in_pos, fake_out_len;

static long
fake_recv(void *ctx, void *buf, unsigned long len)
{
	(void)ctx;
	if (fake_in_pos >= fake_in_len) {
		return PM_ERR_CLOSED;
	}
	if (len > fake_in_len - fake_in_pos) {
		len = fake_in_len - fake_in_pos;
	}
	memcpy(buf, fake_in + fake_in_pos, len);
	fake_in_pos += len;
	return (long)len;
}

static int
fake_send(void *ctx, const void *buf, unsigned long len)
{
	(void)ctx;
	memcpy(fake_out + fake_out_len, buf, len);
	fake_out_len += len;
	return PM_OK;
}

static void
dir_nonce(pm_psk_dir *d, unsigned char nonce[12])
{
	int i;

	memcpy(nonce, d->iv, 12);
	for (i = 0; i < 4; i ++) {
		nonce[4 + i] ^= (unsigned char)(d->seq_hi >> (24 - 8 * i));
		nonce[8 + i] ^= (unsigned char)(d->seq_lo >> (24 - 8 * i));
	}
	d->seq_lo ++;
}

static void
dir_update(pm_psk_dir *d)
{
	unsigned char next[32];

	pm_hkdf_expand_label(d->secret, "traffic upd", NULL, 0, next, 32);
	memcpy(d->secret, next, 32);
	pm_hkdf_expand_label(d->secret, "key", NULL, 0, d->key, 32);
	pm_hkdf_expand_label(d->secret, "iv", NULL, 0, d->iv, 12);
	d->seq_hi = d->seq_lo = 0;
}

/* Append a record as the server would send it. */
static void
fake_record(pm_psk_dir *d, int type, const void *data, unsigned long len)
{
	unsigned char *r = fake_in + fake_in_len, nonce[12];

	r[0] = 23;
	r[1] = 3;
	r[2] = 3;
	r[3] = (unsigned char)((len + 1 + 16) >> 8);
	r[4] = (unsigned char)(len + 1 + 16);
	memcpy(r + 5, data, len);
	r[5 + len] = (unsigned char)type;
	dir_nonce(d, nonce);
	pm_aead_seal(d->key, nonce, r, 5, r + 5, len + 1, r + 5 + len + 1);
	fake_in_len += 5 + len + 1 + 16;
}

/* Open the client's record at fake_out + *pos; returns its inner length with the type. */
static long
fake_open(pm_psk_dir *d, unsigned long *pos, unsigned char *out)
{
	unsigned char *r = fake_out + *pos, nonce[12];
	unsigned long len;

	if (*pos + 5 > fake_out_len) {
		return -1;
	}
	len = ((unsigned long)r[3] << 8) | r[4];
	dir_nonce(d, nonce);
	memcpy(out, r + 5, len - 16);
	if (pm_aead_open(d->key, nonce, r, 5, out, len - 16, r + 5 + len - 16) != PM_OK) {
		return -1;
	}
	*pos += 5 + len;
	return (long)(len - 16);
}

static void
test_key_update(void)
{
	static const unsigned char ku_req[5] = { 24, 0, 0, 1, 1 };
	static const unsigned char ku_not[5] = { 24, 0, 0, 1, 0 };
	pm_psk_dir srv_w, srv_r;
	pm_psk_io io;
	unsigned char buf[64];
	unsigned long pos;
	long n;

	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, NULL) == PM_OK);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	srv_w = t.rd;
	srv_r = t.wr;
	io.recv = fake_recv;
	io.send = fake_send;
	io.ctx = NULL;
	t.io = io;
	pm_plat_close(sock);
	sock = -1;

	/* KeyUpdate asking for ours, then data under the new key. */
	fake_record(&srv_w, 22, ku_req, 5);
	dir_update(&srv_w);
	fake_record(&srv_w, 23, "after", 5);
	/* Then one not asking, and more data. */
	fake_record(&srv_w, 22, ku_not, 5);
	dir_update(&srv_w);
	fake_record(&srv_w, 23, "again", 5);

	n = pm_psk_read(&t, buf, sizeof buf);
	CHECK(n == 5 && memcmp(buf, "after", 5) == 0);
	n = pm_psk_read(&t, buf, sizeof buf);
	CHECK(n == 5 && memcmp(buf, "again", 5) == 0);

	/* Our answer went under the old key, one KeyUpdate only. */
	pos = 0;
	n = fake_open(&srv_r, &pos, buf);
	CHECK(n == 6 && memcmp(buf, ku_not, 5) == 0 && buf[5] == 22);
	CHECK(pos == fake_out_len);
	dir_update(&srv_r);
	CHECK(pm_psk_write(&t, "x", 1) == PM_OK && pm_psk_flush(&t) == PM_OK);
	n = fake_open(&srv_r, &pos, buf);
	CHECK(n == 2 && buf[0] == 'x' && buf[1] == 23);
	disconnect(&t);
	/* close_notify under the new key too. */
	n = fake_open(&srv_r, &pos, buf);
	CHECK(n == 3 && buf[0] == 1 && buf[1] == 0 && buf[2] == 21);
	printf("KeyUpdate both ways\n");

	/* A record over 2048 bytes of plaintext is refused. */
	CHECK(connect_psk(&t, "dana-1", key1, PM_PSK_KE, NULL) == PM_OK);
	CHECK(request(&t, "TLS1 echo 1\r\n") == PM_OK);
	srv_w = t.rd;
	t.io = io;
	pm_plat_close(sock);
	sock = -1;
	fake_in_len = fake_in_pos = fake_out_len = 0;
	{
		static unsigned char big[PM_PSK_PLAIN_MAX + 1];

		memset(big, 'b', sizeof big);
		fake_record(&srv_w, 23, big, PM_PSK_PLAIN_MAX);
		fake_record(&srv_w, 23, big, PM_PSK_PLAIN_MAX + 1);
		n = pm_psk_read(&t, big, sizeof big);
		CHECK(n == PM_PSK_PLAIN_MAX);
		n = pm_psk_read(&t, big, sizeof big);
		CHECK(n == PM_ERR_TLS);
	}
	disconnect(&t);
	printf("records over %d bytes refused\n", PM_PSK_PLAIN_MAX);
}

#endif

/*
 * RFC 8448 sections 3 and 4: the ticket PSK from the resumption master
 * secret and nonce 00 00, its early secret, and the resumption binder
 * over the truncated ClientHello.
 */
static void
test_rfc8448(void)
{
	static const char ch_hex[] =
		"010001fc03031bc3ceb6bbe39cff938355b5a50adb6db21b7a6af649d7b4bc41"
		"9d7876487d95000006130113031302010001cd0000000b000900000673657276"
		"6572ff01000100000a00140012001d0017001800190100010101020103010400"
		"3300260024001d0020e4ffb68ac05f8d96c99da26698346c6be16482badddafe"
		"051a66b4f18d668f0b002a0000002b0003020304000d0020001e040305030603"
		"020308040805080604010501060102010402050206020202002d00020101001c"
		"0002400100150057000000000000000000000000000000000000000000000000"
		"0000000000000000000000000000000000000000000000000000000000000000"
		"0000000000000000000000000000000000000000000000000000000000000000"
		"2900dd00b800b22c035d829359ee5ff7af4ec900000000262a6494dc486d2c8a"
		"34cb33fa90bf1b0070ad3c498883c9367c09a2be785abc55cd226097a3a98211"
		"7283f82a03a143efd3ff5dd36d64e861be7fd61d2827db279cce145077d454a3"
		"664d4e6da4d29ee03725a6a4dafcd0fc67d2aea70529513e3da2677fa5906c5b"
		"3f7d8f92f228bda40dda721470f9fbf297b5aea617646fac5c03272e970727c6"
		"21a79141ef5f7de6505e5bfbc388e93343694093934ae4d357fad6aacb";
	unsigned char res[32], psk[32], early[32], want[32], ch[512], hash[32];
	unsigned char binder[32], nonce[2] = { 0, 0 };
	unsigned long n;

	unhex(res, "7df235f2031d2a051287d02b0241b0bfdaf86cc856231f2d5aba46c434ec196c");
	CHECK(pm_hkdf_expand_label(res, "resumption", nonce, 2, psk, 32) == PM_OK);
	unhex(want, "4ecd0eb6ec3b4d87f5d6028f922ca4c5851a277fd41311c9e62d2c9492e1c4f3");
	CHECK(memcmp(psk, want, 32) == 0);
	pm_psk_early_secret(psk, 32, early);
	unhex(want, "9b2188e9b2fc6d64d71dc329900e20bb41915000f678aa839cbb797cb7d8332c");
	CHECK(memcmp(early, want, 32) == 0);
	n = unhex(ch, ch_hex);
	pm_sha256_hash(ch, n, hash);
	unhex(want, "63224b2e4573f2d3454ca84b9d009a04f6be9e05711a8396473aefa01e924a14");
	CHECK(memcmp(hash, want, 32) == 0);
	CHECK(pm_psk_binder(early, "res binder", hash, binder) == PM_OK);
	unhex(want, "3add4fb2d8fdf822a0ca3cf7678ef5e88dae990141c5924d57bb6fa31b9e5f9d");
	CHECK(memcmp(binder, want, 32) == 0);
	printf("RFC 8448 ticket PSK, early secret and binder\n");
}

/* The ticket store on its own, with made-up tickets. */
static void
test_pair_store(void)
{
	static pm_psk_ticket tk[5], got;
	pm_pair p, q;
	unsigned long now;
	int i;

	memset(&p, 0, sizeof p);
	strcpy(p.id, "dana-1");
	memcpy(p.key, key1, 16);
	p.fs = PM_FS_WEEKLY;
	strcpy(p.store, "test-pair-unit");
	pm_pair_wipe(p.store);
	now = 2000000000UL;

	CHECK(pm_pair_id_ok("dana-1"));
	CHECK(pm_pair_id_ok("abcdefghij012345"));
	CHECK(!pm_pair_id_ok("abcdefghij0123456"));
	CHECK(!pm_pair_id_ok(""));
	CHECK(!pm_pair_id_ok("Dana-1"));
	CHECK(!pm_pair_id_ok("dana 1"));

	/* Due: never done, daily, weekly, every connection, a clock gone back. */
	p.last_dhe = 0;
	CHECK(pm_pair_due(&p, now));
	p.last_dhe = now - 6 * 86400UL;
	CHECK(!pm_pair_due(&p, now));
	p.last_dhe = now - 7 * 86400UL;
	CHECK(pm_pair_due(&p, now));
	p.fs = PM_FS_DAILY;
	p.last_dhe = now - 86399UL;
	CHECK(!pm_pair_due(&p, now));
	p.last_dhe = now - 86400UL;
	CHECK(pm_pair_due(&p, now));
	p.fs = PM_FS_EVERY;
	p.last_dhe = now;
	CHECK(pm_pair_due(&p, now));
	p.fs = PM_FS_WEEKLY;
	p.last_dhe = now + 3600;
	CHECK(pm_pair_due(&p, now));

	for (i = 0; i < 5; i ++) {
		memset(&tk[i], 0, sizeof tk[i]);
		memset(tk[i].psk, i + 1, 32);
		tk[i].lifetime = 604800UL;
		tk[i].age_add = 1000 + i;
		tk[i].received = now - 100 + i;
		tk[i].len = 200 + i;
		memset(tk[i].data, 0x40 + i, tk[i].len);
	}
	CHECK(pm_pair_count(&p, now) == 0);
	CHECK(pm_pair_take(&p, &got, now) == 0);
	CHECK(pm_pair_keep(&p, tk, 2, now) == PM_OK);
	CHECK(pm_pair_count(&p, now) == 2);
	/* 2 kept: the oldest go. */
	CHECK(pm_pair_keep(&p, tk + 2, 3, now) == PM_OK);
	CHECK(pm_pair_count(&p, now) == 2);
	/* The newest comes out first, whole, and only once. */
	CHECK(pm_pair_take(&p, &got, now) == 1);
	CHECK(got.len == 204 && got.age_add == 1004 && got.received == now - 96);
	CHECK(memcmp(got.psk, tk[4].psk, 32) == 0 && memcmp(got.data, tk[4].data, 204) == 0);
	CHECK(pm_pair_count(&p, now) == 1);
	CHECK(pm_pair_take(&p, &got, now) == 1 && got.len == 203);
	CHECK(pm_pair_take(&p, &got, now) == 0 && got.len == 0);

	/* Past the lifetime, or 7 days old, they're dropped. */
	tk[0].lifetime = 3600;
	tk[0].received = now - 3600;
	tk[1].received = now - 604800UL;
	tk[2].received = now - 604799UL;
	CHECK(pm_pair_keep(&p, tk, 3, now) == PM_OK);
	CHECK(pm_pair_count(&p, now) == 1);
	CHECK(pm_pair_count(&p, now + 1) == 0);

	/* Another key or identity doesn't see them. */
	tk[0].lifetime = 604800UL;
	tk[0].received = now;
	CHECK(pm_pair_keep(&p, tk, 1, now) == PM_OK);
	CHECK(pm_pair_count(&p, now) == 2);
	q = p;
	q.key[0] ^= 1;
	CHECK(pm_pair_count(&q, now) == 0);
	q = p;
	strcpy(q.id, "dana-2");
	CHECK(pm_pair_take(&q, &got, now) == 0);
	/* That dropped them for the old one too. */
	CHECK(pm_pair_count(&p, now) == 0);
	CHECK(pm_pair_keep(&p, tk, 1, now) == PM_OK);
	pm_pair_wipe(p.store);
	CHECK(pm_pair_count(&p, now) == 0);
	printf("ticket store: 2 kept, newest first, expiry, key check, wipe\n");
}

#ifndef PM_CE
static pm_conn conn;
static pm_conn_psk cps;

static void
conn_cfg(pm_conn_cfg *cfg, const char *id, const unsigned char *key, int fs,
	unsigned long last_dhe)
{
	pm_conn_cfg_default(cfg);
	strcpy(cfg->helper_host, "127.0.0.1");
	cfg->helper_port = port;
	strcpy(cfg->pair.id, id);
	memcpy(cfg->pair.key, key, 16);
	cfg->pair.fs = fs;
	cfg->pair.last_dhe = last_dhe;
	strcpy(cfg->pair.store, "test-pair-conn");
}

/* Open through pm_conn with a pairing; the request is "TLS1 host 1". */
static int
open_paired(const char *id, const unsigned char *key, int fs,
	unsigned long last_dhe, const char *host)
{
	pm_conn_cfg cfg;

	conn_cfg(&cfg, id, key, fs, last_dhe);
	memset(&cps, 0x5a, sizeof cps);   /* the caller's memory needn't be clean */
	pm_conn_init(&conn, &cfg, NULL, &rnd);
	pm_conn_set_psk(&conn, &cps);
	return pm_conn_open(&conn, host, 1, 5000);
}

/* Echo through an open pm_conn. */
static int
conn_echo(unsigned long len)
{
	static unsigned char out[5000], in[5000];
	unsigned long i, got;
	long n;

	for (i = 0; i < len; i ++) {
		out[i] = (unsigned char)(i * 11 + 3);
	}
	if (pm_conn_write(&conn, out, len) != PM_OK || pm_conn_flush(&conn) != PM_OK) {
		return 0;
	}
	for (got = 0; got < len; got += (unsigned long)n) {
		n = pm_conn_read(&conn, in + got, len - got);
		if (n <= 0) {
			return 0;
		}
	}
	return memcmp(in, out, len) == 0;
}

static int
tickets(const unsigned char *key)
{
	pm_conn_cfg cfg;

	conn_cfg(&cfg, "dana-1", key, PM_FS_WEEKLY, 0);
	return pm_pair_count(&cfg.pair, pm_plat_time());
}

/* pm_conn's paired path against pskserver. */
static void
test_conn_paired(void)
{
	pm_conn_cfg cfg;
	unsigned long now, last;
	int rc;

	conn_cfg(&cfg, "dana-1", key1, PM_FS_WEEKLY, 0);
	pm_pair_wipe(cfg.pair.store);
	now = pm_plat_time();

	/* Off: psk_ke with the paired key, no tickets kept. */
	rc = open_paired("dana-1", key1, PM_FS_OFF, 0, "echo");
	CHECK(rc == PM_OK);
	CHECK(conn.psk_offered == 0 && conn.psk_full == 0 && cps.psk.dhe == 0);
	CHECK(conn_echo(3000));
	pm_conn_close(&conn);
	CHECK(all_zero(&cps, sizeof cps));
	CHECK(tickets(key1) == 0);
	printf("paired, forward secrecy off: psk_ke, no tickets kept\n");

	/* Weekly, first connect: a full handshake and 2 tickets kept. */
	rc = open_paired("dana-1", key1, PM_FS_WEEKLY, 0, "echo");
	CHECK(rc == PM_OK);
	CHECK(conn.psk_offered == 0 && conn.psk_full == 1 && cps.psk.dhe == 1);
	CHECK(cps.psk.modes == (PM_PSK_KE | PM_PSK_DHE));
	CHECK(conn_echo(100));
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 2);
	last = now;
	printf("weekly, first connect: DHE (%lu ms), %d tickets kept\n",
		conn.ready_ms, tickets(key1));

	/* Weekly, second connect: a ticket in psk_ke, and one back for it. */
	rc = open_paired("dana-1", key1, PM_FS_WEEKLY, last, "echo");
	CHECK(rc == PM_OK);
	CHECK(conn.psk_offered == 1 && conn.psk_resumed == 1);
	CHECK(conn.psk_full == 0 && cps.psk.dhe == 0 && cps.psk.modes == PM_PSK_KE);
	CHECK(all_zero(&cps.offer, sizeof cps.offer));
	CHECK(conn_echo(2500));
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 2);
	printf("weekly, second connect: ticket taken in psk_ke, %d tickets kept\n",
		tickets(key1));

	/* The last full handshake 8 days ago: DHE again, no ticket offered. */
	rc = open_paired("dana-1", key1, PM_FS_WEEKLY, now - 8 * 86400UL, "echo");
	CHECK(rc == PM_OK);
	CHECK(conn.psk_offered == 0 && conn.psk_full == 1 && cps.psk.dhe == 1);
	CHECK(conn_echo(10));
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 2);
	printf("weekly, 8 days on: DHE, no ticket offered, %d tickets kept\n",
		tickets(key1));

	/* Daily, 2 days on: DHE too. */
	rc = open_paired("dana-1", key1, PM_FS_DAILY, now - 2 * 86400UL, "echo");
	CHECK(rc == PM_OK && conn.psk_offered == 0 && conn.psk_full == 1);
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 2);

	/* A ticket the server refuses: the paired key in psk_ke, not a full handshake. */
	{
		static pm_psk_ticket tk;

		/* Tickets were saved after now was read; a tick later they'd look future-dated. */
		now = pm_plat_time();
		conn_cfg(&cfg, "dana-1", key1, PM_FS_WEEKLY, last);
		CHECK(pm_pair_take(&cfg.pair, &tk, now) == 1);
		CHECK(pm_pair_take(&cfg.pair, &tk, now) == 1);
		tk.data[tk.len / 2] ^= 0x40;
		CHECK(pm_pair_keep(&cfg.pair, &tk, 1, now) == PM_OK);
		rc = open_paired("dana-1", key1, PM_FS_WEEKLY, last, "echo");
		CHECK(rc == PM_OK);
		CHECK(conn.psk_offered == 1 && conn.psk_resumed == 0);
		CHECK(conn.psk_full == 0 && cps.psk.dhe == 0);
		CHECK(conn_echo(10));
		pm_conn_close(&conn);
		/* Not a resumption, so the server sends 2. */
		CHECK(tickets(key1) == 2);
		printf("refused ticket: paired key in psk_ke, %d tickets kept\n", tickets(key1));
	}

	/* Every connection: DHE each time, tickets neither offered nor kept. */
	rc = open_paired("dana-1", key1, PM_FS_EVERY, now, "echo");
	CHECK(rc == PM_OK && conn.psk_offered == 0 && conn.psk_full == 1);
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 0);
	rc = open_paired("dana-1", key1, PM_FS_EVERY, now, "echo");
	CHECK(rc == PM_OK && conn.psk_offered == 0 && conn.psk_full == 1);
	CHECK(conn_echo(10));
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 0);
	printf("every connection: DHE each time, no tickets\n");

	/* ERR inside the link, and the tickets that came before it are kept. */
	rc = open_paired("dana-1", key1, PM_FS_WEEKLY, 0, "err");
	CHECK(rc == PM_ERR_H_DNS);
	CHECK(conn.open == 0 && conn.sock < 0);
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 2);
	printf("ERR DNS inside: %s, %d tickets kept\n", pm_err_text(rc), tickets(key1));

	/* A wrong key: PM_ERR_PAIR and the tickets wiped. */
	rc = open_paired("dana-1", key3, PM_FS_WEEKLY, now, "echo");
	CHECK(rc == PM_ERR_PAIR);
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 0);
	CHECK(open_paired("dana-1", key1, PM_FS_WEEKLY, 0, "echo") == PM_OK);
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 2);
	rc = open_paired("dana-1", key3, PM_FS_OFF, 0, "echo");
	CHECK(rc == PM_ERR_PAIR);
	pm_conn_close(&conn);
	CHECK(tickets(key1) == 0);
	/* An unknown identity too. */
	rc = open_paired("dana-9", key1, PM_FS_OFF, 0, "echo");
	CHECK(rc == PM_ERR_PAIR);
	pm_conn_close(&conn);
	printf("wrong key: %s, tickets wiped\n", pm_err_text(rc));

	/* The plain path is unchanged with no pairing. */
	pm_conn_cfg_default(&cfg);
	CHECK(cfg.pair.id[0] == 0 && cfg.helper_port == PM_HELPER_PORT);
	pm_pair_wipe(cfg.pair.store);
}

static int
stop_at(int what, unsigned long n, unsigned long total)
{
	(void)n;
	(void)total;
	return what == PM_PROG_CONNECT;
}

/* The pairing key doesn't stay behind a connect stopped or failed. */
static void
test_conn_wipe(void)
{
	unsigned short saved;
	int rc;

	pm_prog_fn = stop_at;
	rc = open_paired("dana-1", key1, PM_FS_OFF, 0, "echo");
	pm_prog_fn = NULL;
	CHECK(rc == PM_ERR_CANCEL);
	CHECK(all_zero(&cps.psk, sizeof cps.psk));
	pm_conn_close(&conn);
	saved = port;
	port = 1;   /* nothing listens */
	rc = open_paired("dana-1", key1, PM_FS_OFF, 0, "echo");
	port = saved;
	CHECK(rc == PM_ERR_H_REACH);
	CHECK(all_zero(&cps.psk, sizeof cps.psk));
	pm_conn_close(&conn);
}

/* A helper that takes the ClientHello and closes without a word. */
static void
test_conn_closed(void)
{
	struct sockaddr_in a;
	socklen_t alen;
	pid_t pid;
	char buf[512];
	int ls, fd, rc;
	unsigned short saved;

	ls = socket(AF_INET, SOCK_STREAM, 0);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (ls < 0 || bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 4) != 0) {
		printf("FAIL: listen\n");
		failures ++;
		return;
	}
	alen = sizeof a;
	getsockname(ls, (struct sockaddr *)&a, &alen);
	pid = fork();
	if (pid == 0) {
		fd = accept(ls, NULL, NULL);
		if (fd >= 0) {
			(void)read(fd, buf, sizeof buf);
			close(fd);
		}
		/* Then one that answers with junk and closes. */
		fd = accept(ls, NULL, NULL);
		if (fd >= 0) {
			(void)read(fd, buf, sizeof buf);
			(void)write(fd, "\x16\x03\x03\x00\x02", 5);
			close(fd);
		}
		/* Then a handshake_failure alert, which says nothing about the key. */
		fd = accept(ls, NULL, NULL);
		if (fd >= 0) {
			(void)read(fd, buf, sizeof buf);
			(void)write(fd, "\x15\x03\x03\x00\x02\x02\x28", 7);
			(void)read(fd, buf, sizeof buf);
			close(fd);
		}
		_exit(0);
	}
	close(ls);
	saved = port;
	port = ntohs(a.sin_port);
	rc = open_paired("dana-1", key1, PM_FS_OFF, 0, "echo");
	CHECK(rc == PM_ERR_H_BUSY);
	pm_conn_close(&conn);
	printf("closed after the ClientHello with nothing back: %s\n", pm_err_text(rc));
	rc = open_paired("dana-1", key1, PM_FS_OFF, 0, "echo");
	CHECK(rc != PM_ERR_PAIR && rc != PM_OK);
	pm_conn_close(&conn);
	printf("closed after some bytes: %s\n", pm_err_text(rc));
	rc = open_paired("dana-1", key1, PM_FS_OFF, 0, "echo");
	CHECK(rc == PM_ERR_TLS);
	pm_conn_close(&conn);
	printf("handshake_failure: %s\n", pm_err_text(rc));
	port = saved;
	waitpid(pid, NULL, 0);
}

#endif

int
main(int argc, char **argv)
{
	unsigned char seed[32];

#ifndef PM_CE
	if (argc < 2) {
		printf("usage: test_psk PSKSERVER [LOG]\n");
		return 2;
	}
#else
	(void)argc;
	(void)argv;
#endif
	memset(seed, 7, sizeof seed);
	pm_rand_mix(&rnd, seed, sizeof seed, (const unsigned char *)"test", 4);
	CHECK(pm_b32_key(KEY1, strlen(KEY1), key1) == PM_OK);
	CHECK(pm_b32_key(KEY2, strlen(KEY2), key2) == PM_OK);
	CHECK(pm_b32_key(KEY3, strlen(KEY3), key3) == PM_OK);

#ifndef PM_CE
	start_server(argv[1], argc > 2 ? argv[2] : "/dev/null");
	test_psk_ke();
	test_psk_dhe();
	test_resume();
	test_refused();
	test_close_and_flood();
	test_key_update();
#endif
	test_pair_store();
#ifndef PM_CE
	test_conn_paired();
	test_conn_closed();
	test_conn_wipe();
	stop_server();
#endif
	test_rfc8448();

	printf("pm_psk state %lu bytes, pm_conn_psk %lu, pm_conn %lu\n",
		(unsigned long)sizeof(pm_psk), (unsigned long)sizeof(pm_conn_psk),
		(unsigned long)sizeof(pm_conn));
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all PSK tests passed\n");
	return 0;
}
