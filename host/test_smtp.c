/*
 * Offline tests for pm_smtp. Sessions are replayed from transcripts in
 * host/testdata (S: server line, C: the line the client must send, a C:
 * line ending in * matches up to the *), served in small pieces and then
 * whole. Failures never print an AUTH line, as it holds the password.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_plat.h"
#include "pm_rand.h"
#include "pm_smtp.h"

static int failures;

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_STR(a, b) check_str((a), (b), __LINE__)

static void
check(int ok, const char *what, int line)
{
	if (!ok) {
		printf("FAIL line %d: %s\n", line, what);
		failures ++;
	}
}

static void
check_str(const char *got, const char *want, int line)
{
	if (strcmp(got, want) != 0) {
		printf("FAIL line %d: got \"%s\", want \"%s\"\n", line, got, want);
		failures ++;
	}
}

/* Fake server */

#define FAKE_OUT   (64 * 1024)
#define MAX_ITEMS  128

typedef struct {
	int client;              /* 1: a line the client sends, 0: server bytes */
	char *data;
	unsigned long len;
} item;

typedef struct {
	unsigned char out[FAKE_OUT];
	unsigned long olen, opos;
	char line[2048];
	unsigned long llen;
	item items[MAX_ITEMS];
	int nitems, pos;
	int chunk, turn;
	int closed;
	unsigned long written;   /* bytes the client wrote */
} fake;

static fake fk;

static void
queue(fake *f, const void *p, unsigned long n)
{
	if (f->opos == f->olen) {
		f->opos = f->olen = 0;
	}
	if (f->olen + n > sizeof f->out) {
		printf("fake server: queue full\n");
		exit(2);
	}
	memcpy(f->out + f->olen, p, n);
	f->olen += n;
}

static void
script_run(fake *f)
{
	while (f->pos < f->nitems && !f->items[f->pos].client) {
		queue(f, f->items[f->pos].data, f->items[f->pos].len);
		f->pos ++;
	}
	if (f->pos >= f->nitems) {
		f->closed = 1;
	}
}

static const char *
shown(const char *line)
{
	return strncmp(line, "AUTH ", 5) == 0 ? "AUTH (hidden)" : line;
}

static void
script_line(fake *f, const char *line)
{
	const char *want;
	unsigned long n;
	int ok;

	/* Lines with encoded words stay within 76 (a long Message-ID can't fold). */
	if (strlen(line) > 76 && strstr(line, "=?") != NULL) {
		printf("FAIL client line over 76: \"%s\"\n", line);
		failures ++;
	}
	ok = 0;
	if (f->pos < f->nitems && f->items[f->pos].client) {
		want = f->items[f->pos].data;
		n = strlen(want);
		if (n > 0 && want[n - 1] == '*') {
			ok = strncmp(line, want, n - 1) == 0;
		} else {
			ok = strcmp(line, want) == 0;
		}
	}
	if (!ok) {
		printf("FAIL client sent \"%s\", want \"%s\"\n", shown(line),
			f->pos < f->nitems && f->items[f->pos].client
			? shown(f->items[f->pos].data) : "(nothing)");
		failures ++;
		f->closed = 1;
		f->pos = f->nitems;
		return;
	}
	f->pos ++;
	script_run(f);
}

static long
fake_read(void *ctx, void *buf, unsigned long len)
{
	fake *f;
	unsigned long n;

	f = (fake *)ctx;
	if (f->opos >= f->olen) {
		return f->closed ? PM_ERR_CLOSED : PM_ERR_TIMEOUT;
	}
	n = f->olen - f->opos;
	if (f->chunk > 0) {
		f->turn = f->turn % f->chunk + 1;
		if (n > (unsigned long)f->turn) {
			n = (unsigned long)f->turn;
		}
	}
	if (n > len) {
		n = len;
	}
	memcpy(buf, f->out + f->opos, n);
	f->opos += n;
	return (long)n;
}

static int
fake_write(void *ctx, const void *buf, unsigned long len)
{
	fake *f;
	const char *p;
	unsigned long i;

	f = (fake *)ctx;
	p = (const char *)buf;
	f->written += len;
	for (i = 0; i < len; i ++) {
		if (p[i] == '\n') {
			if (f->llen == 0 || f->line[f->llen - 1] != '\r') {
				printf("FAIL bare LF from the client\n");
				failures ++;
			} else {
				f->llen --;
			}
			f->line[f->llen] = 0;
			f->llen = 0;
			script_line(f, f->line);
		} else if (f->llen + 1 < sizeof f->line) {
			f->line[f->llen ++] = p[i];
		} else {
			printf("FAIL client line too long\n");
			failures ++;
			f->llen = 0;
		}
	}
	return PM_OK;
}

static int
fake_flush(void *ctx)
{
	(void)ctx;
	return PM_OK;
}

static void
add_item(fake *f, int client, const char *data, unsigned long len)
{
	item *it;

	if (f->nitems >= MAX_ITEMS) {
		printf("fake server: too many items\n");
		exit(2);
	}
	it = &f->items[f->nitems ++];
	it->client = client;
	it->data = malloc(len + 1);
	memcpy(it->data, data, len);
	it->data[len] = 0;
	it->len = len;
}

static int
fake_load(fake *f, const char *name, int chunk)
{
	char path[256], line[2048], *s;
	unsigned long n;
	int i;
	FILE *fp;

	for (i = 0; i < f->nitems; i ++) {
		free(f->items[i].data);
	}
	memset(f, 0, sizeof *f);
	f->chunk = chunk;
	sprintf(path, "host/testdata/%s", name);
	fp = fopen(path, "r");
	if (fp == NULL) {
		printf("FAIL can't open %s\n", path);
		failures ++;
		return 0;
	}
	while (fgets(line, sizeof line, fp) != NULL) {
		n = strlen(line);
		while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
			line[-- n] = 0;
		}
		if (line[0] == '#' || line[0] == 0) {
			continue;
		}
		if (strncmp(line, "C: ", 3) == 0 || strcmp(line, "C:") == 0) {
			s = line[2] != 0 ? line + 3 : line + 2;
			add_item(f, 1, s, strlen(s));
		} else if (strncmp(line, "S: ", 3) == 0) {
			s = line + 3;
			n = strlen(s);
			memcpy(s + n, "\r\n", 3);
			add_item(f, 0, s, n + 2);
		}
	}
	fclose(fp);
	script_run(f);
	return 1;
}

static void
fake_smtp(pm_smtp *sm, fake *f)
{
	pm_imap_io io;

	io.read = fake_read;
	io.write = fake_write;
	io.flush = fake_flush;
	io.ctx = f;
	pm_smtp_init(sm, &io);
}

static void
check_done(fake *f, int line)
{
	if (f->pos != f->nitems || f->opos != f->olen) {
		printf("FAIL line %d: transcript not finished (item %d of %d, %lu bytes left)\n",
			line, f->pos, f->nitems, f->olen - f->opos);
		failures ++;
	}
}

#define USER "test.user@example.com"
#define PASS "abcd efgh ijkl mnop"

static pm_rand rnd;

static void
msg_init(pm_smtp_msg *m)
{
	memset(m, 0, sizeof *m);
	m->from = USER;
	m->rnd = &rnd;
}

/* "<8 hex>.<16 hex>@example.com>" */
static int
msgid_ok(const char *id)
{
	int i;

	if (id[0] != '<' || id[9] != '.' || id[26] != '@') {
		return 0;
	}
	for (i = 1; i < 26; i ++) {
		if (i != 9 && strchr("0123456789abcdef", id[i]) == NULL) {
			return 0;
		}
	}
	return strcmp(id + 27, "example.com>") == 0;
}

/* Greeting, login and the send, as a caller would. */
static int
run_send(pm_smtp *sm, const pm_smtp_msg *m)
{
	int err;

	err = pm_smtp_greeting(sm);
	if (err == PM_OK) {
		err = pm_smtp_login(sm, USER, PASS);
	}
	if (err == PM_OK) {
		err = pm_smtp_send(sm, m);
	}
	return err;
}

static void
test_send(int chunk)
{
	static pm_smtp sm;
	pm_smtp_msg m;
	char body[] = "Hi Alex,\n\nHere is a long line of text that goes past "
		"seventy-six characters, so it has to be broken with a soft line "
		"break.\nPrice: 5 = 5 \nBye";

	if (!fake_load(&fk, "smtp-send.txt", chunk)) {
		return;
	}
	fake_smtp(&sm, &fk);
	msg_init(&m);
	m.from_name = "Test User";
	m.to = " Alex Martin <alex@example.com>; carol@example.net";
	m.cc = "\"Lee, Dana\" <dana@example.com>,";
	m.subject = "Lunch on Friday";
	m.body = body;
	m.body_len = strlen(body);
	m.when = 1797090895UL;
	m.tz = -300;
	CHECK(run_send(&sm, &m) == PM_OK);
	CHECK_STR(sm.text, "OK 1797090895 a1-20020a.0 - gsmtp");
	CHECK_STR(sm.code, "2.0.0");
	CHECK(sm.caps & PM_SMTP_AUTHPLAIN);
	CHECK(sm.caps & PM_SMTP_8BITMIME);
	CHECK(sm.caps & PM_SMTP_PIPELINING);
	CHECK(msgid_ok(sm.msgid));
	CHECK(pm_smtp_quit(&sm) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_auth_no(int chunk)
{
	static pm_smtp sm;

	if (!fake_load(&fk, "smtp-auth-no.txt", chunk)) {
		return;
	}
	fake_smtp(&sm, &fk);
	CHECK(pm_smtp_greeting(&sm) == PM_OK);
	CHECK(pm_smtp_login(&sm, USER, PASS) == PM_ERR_LOGIN);
	CHECK(sm.reply == 535);
	CHECK_STR(sm.code, "5.7.8");
	CHECK_STR(sm.text, "Username and Password not accepted. For more information, "
		"go to https://support.google.com/mail/?p=BadCredentials x1-2.");
	CHECK(strstr(sm.text, "mnop") == NULL);
	CHECK(pm_smtp_quit(&sm) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_rcpt_no(int chunk)
{
	static pm_smtp sm;
	pm_smtp_msg m;

	if (!fake_load(&fk, "smtp-rcpt-no.txt", chunk)) {
		return;
	}
	fake_smtp(&sm, &fk);
	msg_init(&m);
	m.to = "alex@example.com, Nobody <nobody@example.invalid>, last@example.com";
	m.subject = "Hi";
	m.body = "x\n";
	m.body_len = 2;
	CHECK(run_send(&sm, &m) == PM_ERR_RCPT);
	CHECK_STR(sm.bad, "nobody@example.invalid");
	CHECK_STR(sm.code, "5.1.1");
	CHECK_STR(sm.text, "The email account that you tried to reach does not exist. "
		"Please try double-checking the recipient's email address");
	CHECK(pm_smtp_quit(&sm) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_dots(int chunk)
{
	static pm_smtp sm;
	pm_smtp_msg m;
	char body[200];

	if (!fake_load(&fk, "smtp-dots.txt", chunk)) {
		return;
	}
	strcpy(body, ".hidden\n.\n..two\n");
	memset(body + strlen(body), 'x', 75);
	strcpy(body + 16 + 75, ".tail\nend.\n");
	fake_smtp(&sm, &fk);
	msg_init(&m);
	m.to = "alex@example.com";
	m.subject = "Dots";
	m.body = body;
	m.body_len = strlen(body);
	m.when = 1835481599UL;
	CHECK(run_send(&sm, &m) == PM_OK);
	CHECK(pm_smtp_quit(&sm) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_latin1(int chunk)
{
	static pm_smtp sm;
	pm_smtp_msg m;
	const char *body = "Bonjour Ren\xe9" "e,\n\xc7" "a co\xfbte 5 $, d'accord?\t\n\xa9 2026";

	if (!fake_load(&fk, "smtp-latin1.txt", chunk)) {
		return;
	}
	fake_smtp(&sm, &fk);
	msg_init(&m);
	m.to = "Ren\xe9" "e Tremblay <renee@example.org>";
	m.subject = "Re: Caf\xe9 f\xfcr Ren\xe9" "e, the long version of a subject "
		"with \xe9 that needs more than one encoded word";
	m.body = body;
	m.body_len = strlen(body);
	m.when = 1798747200UL;
	m.tz = 330;
	CHECK(run_send(&sm, &m) == PM_OK);
	CHECK(pm_smtp_quit(&sm) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_reply(int chunk)
{
	static pm_smtp sm;
	pm_smtp_msg m;
	const char *body = "Sounds good.\n\n> Lunch on Friday?\n";

	if (!fake_load(&fk, "smtp-reply.txt", chunk)) {
		return;
	}
	fake_smtp(&sm, &fk);
	msg_init(&m);
	m.from_name = "Test User";
	m.to = "alex@example.com";
	m.subject = "Re: Lunch on Friday";
	m.in_reply_to = "<CAB1x2y3z4w5v6u7t8s9r0q1p2o3n4m5l6k7j8i9h0g1f2e3d4c5b6a7@mail.gmail.com>";
	m.references = "<a1b2c3@example.com>\n <CAB1x2y3z4w5v6u7t8s9r0q1p2o3n4m5l6k7j8i9h0g1f2e3d4c5b6a7@mail.gmail.com>\t<z9@example.org> ";
	m.body = body;
	m.body_len = strlen(body);
	m.when = 1797090895UL;
	CHECK(run_send(&sm, &m) == PM_OK);
	CHECK(pm_smtp_quit(&sm) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_noauth_busy(int chunk)
{
	static pm_smtp sm;
	pm_smtp_msg m;

	if (fake_load(&fk, "smtp-noauth.txt", chunk)) {
		fake_smtp(&sm, &fk);
		CHECK(pm_smtp_greeting(&sm) == PM_OK);
		CHECK(pm_smtp_login(&sm, USER, PASS) == PM_ERR_NOAUTH);
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "smtp-busy.txt", chunk)) {
		fake_smtp(&sm, &fk);
		msg_init(&m);
		m.to = "alex@example.com";
		m.subject = "Hi";
		CHECK(run_send(&sm, &m) == PM_ERR_SMTP_TEMP);
		CHECK_STR(sm.text, "Try again later, closing connection.");
		check_done(&fk, __LINE__);
	}
}

/* Bad addresses are caught before anything is sent. */
static void
test_send_checks(void)
{
	static pm_smtp sm;
	pm_smtp_msg m;

	memset(&fk, 0, sizeof fk);
	fake_smtp(&sm, &fk);
	msg_init(&m);
	m.to = "alex@example.com, bob";
	CHECK(pm_smtp_send(&sm, &m) == PM_ERR_NOAT);
	CHECK_STR(sm.bad, "bob");
	m.to = "alex@example.com";
	m.cc = "Carol <carol@>";
	CHECK(pm_smtp_send(&sm, &m) == PM_ERR_ADDR);
	CHECK_STR(sm.bad, "carol@");
	m.to = " , ;";
	m.cc = NULL;
	CHECK(pm_smtp_send(&sm, &m) == PM_ERR_NORCPT);
	m.to = "alex@example.com";
	m.from = "nobody";
	CHECK(pm_smtp_send(&sm, &m) == PM_ERR_NOAT);
	CHECK(fk.written == 0);
}

static void
test_addr(void)
{
	pm_smtp_addr a;
	const char *p;
	char bad[PM_SMTP_ADDR];
	int n;

	p = "Alex Martin <alex@example.com>, carol@example.net; "
		"\"Lee, Dana\" <dana@example.com> ,, \"Sam \\\"O\\\" Neil\"<sam@example.org>;";
	CHECK(pm_smtp_addr_next(&p, &a) == 1);
	CHECK_STR(a.name, "Alex Martin");
	CHECK_STR(a.addr, "alex@example.com");
	CHECK(pm_smtp_addr_next(&p, &a) == 1);
	CHECK_STR(a.name, "");
	CHECK_STR(a.addr, "carol@example.net");
	CHECK(pm_smtp_addr_next(&p, &a) == 1);
	CHECK_STR(a.name, "Lee, Dana");
	CHECK_STR(a.addr, "dana@example.com");
	CHECK(pm_smtp_addr_next(&p, &a) == 1);
	CHECK_STR(a.name, "Sam \"O\" Neil");
	CHECK_STR(a.addr, "sam@example.org");
	CHECK(pm_smtp_addr_next(&p, &a) == 0);
	CHECK(pm_smtp_addr_next(&p, &a) == 0);

	/* <a@b> with no name, spaces inside the brackets */
	p = "< bob@example.com >";
	CHECK(pm_smtp_addr_next(&p, &a) == 1);
	CHECK_STR(a.addr, "bob@example.com");
	CHECK_STR(a.name, "");

	CHECK(pm_smtp_addr_check("a@b.c, d@e.f;g@h.i", &n, bad) == PM_OK && n == 3);
	CHECK(pm_smtp_addr_check("", &n, bad) == PM_OK && n == 0);
	CHECK(pm_smtp_addr_check(NULL, &n, bad) == PM_OK && n == 0);
	CHECK(pm_smtp_addr_check("a@b.c, John Smith", &n, bad) == PM_ERR_NOAT);
	CHECK_STR(bad, "John Smith");
	CHECK(pm_smtp_addr_check("Bob <bob>", &n, bad) == PM_ERR_NOAT);
	CHECK_STR(bad, "bob");
	CHECK(pm_smtp_addr_check("a@b.c d@e.f", &n, bad) == PM_ERR_ADDR);
	CHECK(pm_smtp_addr_check("@example.com", &n, bad) == PM_ERR_ADDR);
	CHECK(pm_smtp_addr_check("a@@example.com", &n, bad) == PM_ERR_ADDR);
	CHECK(pm_smtp_addr_check("Bob <bob@example.com", &n, bad) == PM_ERR_ADDR);
	CHECK(pm_smtp_addr_check("caf\xe9@example.com", &n, bad) == PM_ERR_ADDR);
}

int
main(void)
{
	static const unsigned char seed[32] = { 1, 2, 3, 4 };
	int chunk;

	pm_rand_mix(&rnd, seed, sizeof seed, NULL, 0);
	test_addr();
	test_send_checks();
	for (chunk = 0; chunk <= 7; chunk += 7) {
		test_send(chunk);
		test_auth_no(chunk);
		test_rcpt_no(chunk);
		test_dots(chunk);
		test_latin1(chunk);
		test_reply(chunk);
		test_noauth_busy(chunk);
	}
	printf("sizes: pm_smtp %u, pm_smtp_msg %u\n", (unsigned)sizeof(pm_smtp),
		(unsigned)sizeof(pm_smtp_msg));
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all smtp tests passed\n");
	return 0;
}
