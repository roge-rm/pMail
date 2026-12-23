/*
 * Offline tests for pm_mime, pm_imap and pm_cache. IMAP sessions are replayed from
 * transcripts in host/testdata (S: server line, C: the line the client
 * must send, "| " lines make up a literal for an S line ending in {*}),
 * served in small pieces and then whole. Body tests that need the server
 * to answer what was asked use a server written in C here.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pm_cache.h"
#include "pm_folders.h"
#include "pm_plat.h"
#include "pm_imap.h"
#include "pm_prog.h"
#include "pm_mime.h"
#include "pm_queue.h"
#include "pm_reply.h"
#include "pm_sig.h"
#include "pm_sess.h"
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

#define FAKE_OUT   (256 * 1024)
#define MAX_ITEMS  256

typedef struct {
	int client;              /* 1: a line the client sends, 0: server bytes */
	char *data;
	unsigned long len;
} item;

typedef struct fake fake;
struct fake {
	unsigned char out[FAKE_OUT];
	unsigned long olen, opos;
	char line[1024];
	unsigned long llen;
	item items[MAX_ITEMS];
	int nitems, pos;
	int chunk, turn;
	int closed;
	void (*on_line)(fake *f, const char *line);
	const char *body;        /* for the body server */
	unsigned long body_len;
	int fetches;
};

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
queue_s(fake *f, const char *s)
{
	queue(f, s, strlen(s));
}

/* Queue the server items up to the next client line. */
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

static void
script_line(fake *f, const char *line)
{
	if (f->pos >= f->nitems || !f->items[f->pos].client
		|| strcmp(f->items[f->pos].data, line) != 0) {
		printf("FAIL client sent \"%s\", want \"%s\"\n", line,
			f->pos < f->nitems ? f->items[f->pos].data : "(nothing)");
		failures ++;
		f->closed = 1;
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
		/* 1 to chunk bytes, varying, to cut tokens at odd places. */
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
	for (i = 0; i < len; i ++) {
		if (p[i] == '\n') {
			if (f->llen > 0 && f->line[f->llen - 1] == '\r') {
				f->llen --;
			}
			f->line[f->llen] = 0;
			f->llen = 0;
			f->on_line(f, f->line);
		} else if (f->llen + 1 < sizeof f->line) {
			f->line[f->llen ++] = p[i];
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
fake_reset(fake *f, int chunk)
{
	int i;

	for (i = 0; i < f->nitems; i ++) {
		free(f->items[i].data);
	}
	memset(f, 0, sizeof *f);
	f->chunk = chunk;
	f->on_line = script_line;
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

/* Load a transcript and start it. */
static int
fake_load(fake *f, const char *name, int chunk)
{
	char path[256], line[2048], lit[8192], *s;
	unsigned long n, litlen;
	int inlit;
	FILE *fp;

	fake_reset(f, chunk);
	sprintf(path, "host/testdata/%s", name);
	fp = fopen(path, "r");
	if (fp == NULL) {
		printf("FAIL can't open %s\n", path);
		failures ++;
		return 0;
	}
	inlit = 0;
	litlen = 0;
	while (fgets(line, sizeof line, fp) != NULL) {
		n = strlen(line);
		while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
			line[-- n] = 0;
		}
		if (line[0] == '|') {
			s = line[1] == ' ' ? line + 2 : line + 1;
			n = strlen(s);
			memcpy(lit + litlen, s, n);
			litlen += n;
			lit[litlen ++] = '\r';
			lit[litlen ++] = '\n';
			continue;
		}
		if (inlit) {
			char head[32];

			sprintf(head, "{%lu}\r\n", litlen);
			add_item(f, 0, head, strlen(head));
			add_item(f, 0, lit, litlen);
			inlit = 0;
			litlen = 0;
		}
		if (line[0] == '#' || line[0] == 0) {
			continue;
		}
		if (strncmp(line, "C: ", 3) == 0) {
			add_item(f, 1, line + 3, strlen(line + 3));
		} else if (strncmp(line, "S: ", 3) == 0 || strcmp(line, "S:") == 0) {
			s = line[2] != 0 ? line + 3 : line + 2;
			n = strlen(s);
			if (n >= 3 && strcmp(s + n - 3, "{*}") == 0) {
				add_item(f, 0, s, n - 3);
				inlit = 1;
			} else {
				memcpy(line + 3 + n, "\r\n", 3);
				add_item(f, 0, s, n + 2);
			}
		}
	}
	fclose(fp);
	script_run(f);
	return 1;
}

static void
fake_imap(pm_imap *im, fake *f)
{
	pm_imap_io io;

	io.read = fake_read;
	io.write = fake_write;
	io.flush = fake_flush;
	io.ctx = f;
	pm_imap_init(im, &io);
}

/* Every client line was sent and every server byte read. */
static void
check_done(fake *f, int line)
{
	if (f->pos != f->nitems || f->opos != f->olen) {
		printf("FAIL line %d: transcript not finished (item %d of %d, %lu bytes left)\n",
			line, f->pos, f->nitems, f->olen - f->opos);
		failures ++;
	}
}

/* MIME units */

static void
test_mime_words(void)
{
	char in[256], out[256];

	pm_mime_header("=?UTF-8?Q?Caf=C3=A9_ouvert?=", out, sizeof out);
	CHECK_STR(out, "Caf\xe9 ouvert");
	/* Adjacent words join, the folding space goes. */
	pm_mime_header("=?UTF-8?B?UmU6IHBpY25pYyDigJMgc2F0dXJkYXk/?=\r\n =?UTF-8?B?IOKAnHNvb27igJ0=?=",
		out, sizeof out);
	CHECK_STR(out, "Re: picnic - saturday? \"soon\"");
	/* A UTF-8 character split over two words. */
	pm_mime_header("=?utf-8?q?caf=C3?= =?utf-8?q?=A9?=", out, sizeof out);
	CHECK_STR(out, "caf\xe9");
	/* Words and plain text keep their spaces. */
	pm_mime_header("Hello =?iso-8859-1?q?J=F6rg?= and friends", out, sizeof out);
	CHECK_STR(out, "Hello J\xf6rg and friends");
	/* Raw UTF-8, windows-1252 and broken words. */
	pm_mime_header("Na\xc3\xafve \x93quoted\x94 =?bogus", out, sizeof out);
	CHECK_STR(out, "Na\xefve \"quoted\" =?bogus");
	pm_mime_header("=?UTF-8?Q?=F0=9F=98=80_smile?=", out, sizeof out);
	CHECK_STR(out, "? smile");
	pm_mime_header("  lots   of\t space  ", out, sizeof out);
	CHECK_STR(out, "lots of space");
	pm_mime_header("=?ISO-8859-15?Q?=A4uro?= =?windows-1252?Q?=85?=", out, sizeof out);
	CHECK_STR(out, "EURuro...");
	/* Cut to fit. */
	pm_mime_header("abcdefghij", out, 5);
	CHECK_STR(out, "abcd");

	/* Address lists: a decoded name with a comma gets quotes, whole addresses only. */
	strcpy(in, "=?ISO-8859-1?Q?M=FCller=2C_Hans?= <h@x.de>, \"Martin, Alex\" <a@x.com>,"
		" =?UTF-8?Q?Ann_=22A=22_Lee?= <ann@x.com>, plain@x.com, (c, d) Bo <b@x.com>");
	pm_mime_addrs(in, out, sizeof out);
	CHECK_STR(out, "\"M\xfcller, Hans\" <h@x.de>, \"Martin, Alex\" <a@x.com>,"
		" \"Ann A Lee\" <ann@x.com>, plain@x.com, (c, d) Bo <b@x.com>");
	CHECK(strncmp(in, "=?ISO-8859-1?Q?M=FCller=2C", 26) == 0);
	pm_mime_addrs(in, out, 40);
	CHECK_STR(out, "\"M\xfcller, Hans\" <h@x.de>");
	strcpy(in, "=?ISO-8859-1?Q?Lee=3B_Ann?= <ann@x.com>");
	pm_mime_addrs(in, out, sizeof out);
	CHECK_STR(out, "\"Lee; Ann\" <ann@x.com>");
}

static void
test_mime_from(void)
{
	char out[40];

	pm_mime_from("\"Example News\" <news@example.com>", out, sizeof out);
	CHECK_STR(out, "Example News");
	pm_mime_from("=?ISO-8859-1?Q?Ren=E9e_Tremblay?= <renee@example.org>", out, sizeof out);
	CHECK_STR(out, "Ren\xe9" "e Tremblay");
	pm_mime_from("bob@example.net", out, sizeof out);
	CHECK_STR(out, "bob@example.net");
	pm_mime_from("<only@example.net>", out, sizeof out);
	CHECK_STR(out, "only@example.net");
	pm_mime_from("carol@example.net (Carol C.)", out, sizeof out);
	CHECK_STR(out, "Carol C.");
	pm_mime_from("\"Doe, Jane \\\"JD\\\"\" <jane@example.com>, other@example.com", out, sizeof out);
	CHECK_STR(out, "Doe, Jane \"JD\"");
	pm_mime_from("first@example.com, second@example.com", out, sizeof out);
	CHECK_STR(out, "first@example.com");
}

static void
test_mime_date(void)
{
	pm_date d;
	char out[16];

	CHECK(pm_mime_date("Wed, 9 Dec 2026 08:15:02 -0800", &d));
	CHECK(d.year == 2026 && d.mon == 12 && d.day == 9 && d.hour == 8);
	CHECK(d.tz == -480);
	CHECK(d.when == 1796832902UL);
	pm_mime_date_short(&d, out);
	CHECK_STR(out, "9 Dec 2026");
	CHECK(pm_mime_date("Thu, 10 Dec 2026 23:59:00 +0000 (UTC)", &d));
	CHECK(d.when == 1796947140UL);
	pm_mime_date_short(&d, out);
	CHECK_STR(out, "10 Dec 2026");
	CHECK(pm_mime_date("11 Dec 26 07:00 EST", &d));
	CHECK(d.year == 2026 && d.tz == -300);
	CHECK(pm_mime_date("Mon, 1 Jan 2001 00:00:00 PDT", &d) && d.tz == -420);
	CHECK(pm_mime_date("1 Mar 2027 12:00:00 CET", &d) && d.tz == 0);
	CHECK(pm_mime_date("1 January 1970 00:00:01 GMT", &d) && d.when == 1);
	CHECK(!pm_mime_date("yesterday", &d));
	CHECK(!pm_mime_date("", &d));
}

static void
test_mime_qp_b64(void)
{
	static const char qp[] = "caf=C3=A9 =\r\nsoft=3Dx =ZZ end=";
	static const char qp_want[] = "caf\xc3\xa9 soft=x =ZZ end";
	unsigned char out[64];
	char enc[64];
	unsigned long n;

	n = pm_mime_qp(qp, strlen(qp), out, sizeof out);
	CHECK(n == strlen(qp_want) && memcmp(out, qp_want, n) == 0);
	n = pm_mime_qp("a= \r\nb", 6, out, sizeof out);
	CHECK(n == 2 && memcmp(out, "ab", 2) == 0);
	n = pm_mime_qp("a=\t\nb", 5, out, sizeof out);
	CHECK(n == 2 && memcmp(out, "ab", 2) == 0);
	/* Not at the line's end: kept. A run of spaces becomes one. */
	n = pm_mime_qp("x = 5", 5, out, sizeof out);
	CHECK(n == 5 && memcmp(out, "x = 5", 5) == 0);
	n = pm_mime_qp("x =  =41", 8, out, sizeof out);
	CHECK(n == 5 && memcmp(out, "x = A", 5) == 0);
	n = pm_mime_b64("SGVs\r\nbG8h", 10, out, sizeof out);
	CHECK(n == 6 && memcmp(out, "Hello!", 6) == 0);
	n = pm_mime_b64("SGk=", 4, out, sizeof out);
	CHECK(n == 2 && memcmp(out, "Hi", 2) == 0);
	n = pm_mime_b64("SGVsbG8", 7, out, sizeof out);
	CHECK(n == 3);
	n = pm_mime_b64_encode((const unsigned char *)"\0u\0p", 4, enc, sizeof enc);
	CHECK(n == 8);
	CHECK_STR(enc, "AHUAcA==");
	CHECK(pm_mime_b64_encode((const unsigned char *)"abcd", 4, enc, 8) == 0);
}

static void
decode(int te, int cs, int html, const char *in, char *out)
{
	pm_textdec d;
	unsigned long i, n;

	pm_textdec_init(&d, te, cs, html);
	n = 0;
	for (i = 0; in[i] != 0; i ++) {
		n += (unsigned long)pm_textdec_byte(&d, (unsigned char)in[i], out + n);
	}
	n += (unsigned long)pm_textdec_end(&d, out + n);
	out[n] = 0;
}

static void
test_mime_text(void)
{
	char out[512];

	decode(PM_TE_QP, PM_CS_UTF8, 0,
		"Hi Ren=C3=A9e,\r\n\r\nThe =E2=80=9Cnew=E2=80=9D caf=C3=A9 =E2=80=94 there=E2=\r\n=80=A6\r\n", out);
	CHECK_STR(out, "Hi Ren\xe9" "e,\n\nThe \"new\" caf\xe9 - there...\n");
	decode(PM_TE_NONE, PM_CS_CP1252, 0, "tab\there \x80 \x92ok\x92\r\n", out);
	CHECK_STR(out, "tab here EUR 'ok'\n");
	decode(PM_TE_NONE, PM_CS_LATIN9, 0, "\xa4 \xbd \xe9", out);
	CHECK_STR(out, "EUR oe \xe9");
	decode(PM_TE_NONE, PM_CS_ASCII, 0, "a\xe9z", out);
	CHECK_STR(out, "a\xe9z");
	decode(PM_TE_NONE, PM_CS_UNKNOWN, 0, "a\xe9z", out);
	CHECK_STR(out, "a?z");
	/* Truncated UTF-8 at the end and a bad byte inside. */
	decode(PM_TE_NONE, PM_CS_UTF8, 0, "x\xc3y\xe2\x80", out);
	CHECK_STR(out, "x\xc3y\xe2" "EUR");
}

static void
test_mime_html(void)
{
	char out[512];

	decode(PM_TE_NONE, PM_CS_UTF8, 1,
		"<html><head><style>p{color:red}</style><title>T</title></head><body>"
		"<p>Hello&nbsp;there &amp; welcome!</p><ul><li>One</li><li>Two &rarr; three</li></ul>"
		"<script>var a=1<2;</script><div>Caf&eacute; &#8220;ok&#8221; &#x263A;</div>"
		"<br><br><br>End</body></html>", out);
	CHECK_STR(out, "Hello there & welcome!\n\n* One\n* Two -> three\n\nCaf\xe9 \"ok\" ?\n\nEnd");
	decode(PM_TE_NONE, PM_CS_UTF8, 1,
		"<!-- a > b -- c -->AT&T &bogus; &lt;tag&gt; <a href=\"x>y\">link</a>"
		"<table><tr><td>a</td><td>b</td></tr></table>&ETH;&yuml;&#150;&", out);
	CHECK_STR(out, "AT&T &bogus; <tag> link\n\na b\n\n\xd0\xff-&");
	decode(PM_TE_NONE, PM_CS_UTF8, 1, "<pre>a\n  b</pre>c   d<br/>e", out);
	CHECK_STR(out, "a\n  b\n\nc d\ne");
}

static void
test_hdrscan(void)
{
	pm_hdrscan s;
	const char *h = "Subject: one\r\n two\r\nX-Other: no\r\nfrom: a@b\r\nSubject: again\r\n\r\n";

	pm_hdrscan_init(&s);
	while (*h != 0) {
		pm_hdrscan_byte(&s, (unsigned char)*h ++);
	}
	pm_hdrscan_end(&s);
	CHECK_STR(s.subj, " one two");
	CHECK_STR(s.from, " a@b");
	CHECK_STR(s.date, "");
}

static void
test_quote(void)
{
	char out[32];

	CHECK(pm_imap_quote("a\"b\\c", out, sizeof out));
	CHECK_STR(out, "\"a\\\"b\\\\c\"");
	CHECK(!pm_imap_quote("p\xc3\xa4ss", out, sizeof out));
	CHECK(!pm_imap_quote("a\r\nb", out, sizeof out));
	CHECK(!pm_imap_quote("much too long for this buffer here", out, sizeof out));
}

/* Sessions from transcripts, each served in pieces and whole. */

static unsigned long prog_n, prog_total;

/* Keeps the last count pm_prog was given. */
static int
prog_keep(int what, unsigned long n, unsigned long total)
{
	if (what == PM_PROG_COUNT) {
		prog_n = n;
		prog_total = total;
	}
	return 0;
}

static void
test_gmail_list(int chunk)
{
	pm_imap im;
	pm_imap_hdr h[5];
	int n;

	if (!fake_load(&fk, "gmail-list.txt", chunk)) {
		return;
	}
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_OK);
	CHECK(pm_imap_login(&im, "test.user@example.com", "abcd efgh ijkl mnop") == PM_OK);
	CHECK(im.caps & PM_CAP_GMAIL);
	CHECK(im.caps & PM_CAP_UIDPLUS);
	CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
	CHECK(im.exists == 57 && im.uidvalidity == 3 && im.uidnext == 4130);
	prog_n = prog_total = 0;
	pm_prog_fn = prog_keep;
	CHECK(pm_imap_headers(&im, 0, h, 3, &n) == PM_OK);
	pm_prog_fn = NULL;
	CHECK(prog_n == 3 && prog_total == 3);
	CHECK(n == 3);
	if (n == 3) {
		CHECK(h[0].uid == 4129 && h[0].seq == 57 && h[0].size == 812);
		CHECK(h[0].flags == (PM_IMAP_SEEN | PM_IMAP_FLAGGED));
		CHECK_STR(h[0].from, "bob@example.net");
		CHECK_STR(h[0].subject, "a very long subject line that goes on and on past the eighty characters the lis");
		CHECK_STR(h[0].date, "11 Dec 2026");
		CHECK(h[1].uid == 4125 && h[1].flags == 0 && h[1].size == 20480);
		CHECK_STR(h[1].from, "Ren\xe9" "e Tremblay");
		CHECK_STR(h[1].subject, "Re: picnic - saturday? \"soon\"");
		CHECK(h[1].when == 1796947140UL);
		CHECK(h[2].uid == 4120 && h[2].flags == PM_IMAP_SEEN);
		CHECK_STR(h[2].from, "Example News");
		CHECK_STR(h[2].subject, "Caf\xe9 menu - this week");
		CHECK_STR(h[2].date, "9 Dec 2026");
	}
	CHECK(pm_imap_logout(&im) == PM_OK);
	check_done(&fk, __LINE__);
}

static void
test_list_flags(int chunk)
{
	pm_imap im;
	pm_imap_hdr h[2];
	int n;

	if (!fake_load(&fk, "list-flags.txt", chunk)) {
		return;
	}
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_OK);
	CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
	CHECK(pm_imap_headers(&im, 0, h, 2, &n) == PM_OK);
	CHECK(n == 2);
	CHECK(h[1].uid == 4120 && h[1].flags == PM_IMAP_SEEN);
	CHECK_STR(h[1].from, "first@example.com");
	CHECK_STR(h[1].subject, "First");
	CHECK_STR(h[0].from, "second@example.com");
	CHECK_STR(h[0].subject, "Second");
	check_done(&fk, __LINE__);
}

static void
test_body_quoted_long(int chunk)
{
	pm_imap im;
	pm_imap_msg m;
	pm_imap_body b;
	char out[1024];
	unsigned long len;

	if (!fake_load(&fk, "body-quoted-long.txt", chunk)) {
		return;
	}
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_OK);
	memset(&m, 0, sizeof m);
	m.uid = 77;
	m.nparts = 1;
	strcpy(m.part[0].section, "1");
	strcpy(m.part[0].type, "text");
	strcpy(m.part[0].subtype, "plain");
	m.part[0].enc = PM_TE_NONE;
	m.part[0].cs = PM_CS_UTF8;
	pm_imap_body_init(&b, &m, 0);
	CHECK(pm_imap_body_fetch(&im, &b, 4096, out, sizeof out, &len) == PM_ERR_PROTO);
}

/* A quoted string of the longest length kept whole, and one literal too long to count. */
static void
test_imap_limits(int chunk)
{
	pm_imap im;
	pm_imap_msg m;
	pm_imap_body b;
	static char line[4096], want[128], out[1024];
	unsigned long len;
	int i, k, d;

	memset(&m, 0, sizeof m);
	m.uid = 77;
	m.nparts = 1;
	strcpy(m.part[0].section, "1");
	strcpy(m.part[0].type, "text");
	strcpy(m.part[0].subtype, "plain");
	m.part[0].enc = PM_TE_NONE;
	m.part[0].cs = PM_CS_UTF8;

	memset(want, 'q', 127);
	want[127] = 0;
	fake_reset(&fk, chunk);
	add_item(&fk, 0, "* OK ready\r\n", 12);
	add_item(&fk, 1, "a1 UID FETCH 77 BODY.PEEK[1]<0.4096>", 36);
	sprintf(line, "* 9 FETCH (UID 77 BODY[1]<0> \"%s\")\r\na1 OK done\r\n", want);
	add_item(&fk, 0, line, strlen(line));
	script_run(&fk);
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_OK);
	pm_imap_body_init(&b, &m, 0);
	CHECK(pm_imap_body_fetch(&im, &b, 4096, out, sizeof out, &len) == PM_OK);
	CHECK(len == 127 && memcmp(out, want, 127) == 0);

	fake_reset(&fk, chunk);
	add_item(&fk, 0, "* OK ready\r\n", 12);
	add_item(&fk, 1, "a1 UID FETCH 77 BODY.PEEK[1]<0.4096>", 36);
	sprintf(line, "* 9 FETCH (UID 77 BODY[1]<0> {4294967300}\r\nabcd)\r\na1 OK done\r\n");
	add_item(&fk, 0, line, strlen(line));
	script_run(&fk);
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_OK);
	pm_imap_body_init(&b, &m, 0);
	CHECK(pm_imap_body_fetch(&im, &b, 4096, out, sizeof out, &len) == PM_ERR_PROTO);

	/*
	 * A part whose section number is too long is dropped, not fetched as
	 * "1". Ten parts at each of six levels, all but the last of each too
	 * deep to be kept or counted.
	 */
	{
		static char deep[8192];
		char *p = deep;

		p += sprintf(p, "* 9 FETCH (UID 77 BODYSTRUCTURE ");
		for (d = 0; d < 7; d ++) {
			*p ++ = '(';
			for (i = 0; d < 6 && i < 9; i ++) {
				for (k = d; k < 8; k ++) {
					*p ++ = '(';
				}
				p += sprintf(p, "NIL");
				for (k = d; k < 8; k ++) {
					*p ++ = ')';
				}
			}
		}
		p += sprintf(p, "\"TEXT\" \"PLAIN\" NIL NIL NIL \"7BIT\" 5 1");
		for (d = 0; d < 6; d ++) {
			p += sprintf(p, ") \"MIXED\"");
		}
		p += sprintf(p, "))\r\na1 OK done\r\n");
		fake_reset(&fk, chunk);
		add_item(&fk, 0, "* OK ready\r\n", 12);
		add_item(&fk, 1, "a1 UID FETCH 77 (BODYSTRUCTURE BODY.PEEK[HEADER.FIELDS "
			"(MESSAGE-ID REFERENCES FROM REPLY-TO TO CC DATE SUBJECT)])",
			strlen("a1 UID FETCH 77 (BODYSTRUCTURE BODY.PEEK[HEADER.FIELDS "
			"(MESSAGE-ID REFERENCES FROM REPLY-TO TO CC DATE SUBJECT)])"));
		add_item(&fk, 0, deep, strlen(deep));
		script_run(&fk);
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_structure(&im, 77, &m) == PM_OK);
		CHECK(m.nparts == 0 && m.dropped == 1 && m.text < 0);
	}
}

static void
test_logins(int chunk)
{
	pm_imap im;

	if (fake_load(&fk, "login-no.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_login(&im, "test.user@example.com", "wrong pass") == PM_ERR_LOGIN);
		CHECK_STR(im.code, "AUTHENTICATIONFAILED");
		CHECK_STR(im.text, "Invalid credentials (Failure)");
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "login-alert.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(im.caps & PM_CAP_SASLIR);
		CHECK(pm_imap_login(&im, "test.user@example.com", "account password") == PM_ERR_LOGIN);
		CHECK(strncmp(im.alert, "Application-specific password required", 38) == 0);
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "login-plain.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(im.caps & PM_CAP_LOGINDIS);
		CHECK(pm_imap_login(&im, "test.user@example.com", "abcd efgh ijkl mnop") == PM_OK);
		CHECK(im.caps == (PM_CAP_KNOWN | PM_CAP_IMAP4REV1));
		CHECK(pm_imap_select(&im, "Archive") == PM_ERR_NOMAILBOX);
		CHECK_STR(im.code, "NONEXISTENT");
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "login-saslir.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_login(&im, "test.user@example.com", "p\xc3\xa4ssw\xc3\xb6rd") == PM_OK);
		check_done(&fk, __LINE__);
	}
}

static void
test_greeting_bye(void)
{
	pm_imap im;

	fake_reset(&fk, 0);
	add_item(&fk, 0, "* BYE [UNAVAILABLE] Too many connections\r\n",
		strlen("* BYE [UNAVAILABLE] Too many connections\r\n"));
	script_run(&fk);
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_ERR_IMAP_BYE);
	CHECK_STR(im.text, "Too many connections");

	/* LOGINDISABLED and no AUTH=PLAIN: nothing to log in with. */
	fake_reset(&fk, 0);
	queue_s(&fk, "* OK [CAPABILITY IMAP4rev1 LOGINDISABLED STARTTLS] hi\r\n");
	fk.closed = 1;
	fake_imap(&im, &fk);
	CHECK(pm_imap_greeting(&im) == PM_OK);
	CHECK(pm_imap_login(&im, "u", "p") == PM_ERR_NOAUTH);
}

static void
read_body(pm_imap *im, const pm_imap_msg *m, char *out, unsigned long max)
{
	pm_imap_body b;
	unsigned long len;

	pm_imap_body_init(&b, m, m->text);
	CHECK(pm_imap_body_fetch(im, &b, 4096, out, max, &len) == PM_OK);
	CHECK(!b.more);
	CHECK(len == strlen(out));
}

static void
test_bodies(int chunk)
{
	pm_imap im;
	pm_imap_msg m;
	char out[1024];

	if (fake_load(&fk, "body-alt.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_structure(&im, 4125, &m) == PM_OK);
		CHECK(m.nparts == 2 && m.text == 0 && !m.text_html);
		CHECK_STR(m.part[0].section, "1");
		CHECK_STR(m.part[1].section, "2");
		CHECK_STR(m.part[1].subtype, "html");
		CHECK(m.part[0].enc == PM_TE_QP && m.part[0].cs == PM_CS_UTF8);
		CHECK(m.part[0].size == 116 && m.part[1].size == 1893);
		CHECK(m.env.have);
		CHECK_STR(m.env.msgid, "<CAF=abc123+x@mail.gmail.com>");
		/* 15 IDs of 35 bytes: the newest 11 fit in 400. */
		CHECK(strncmp(m.env.refs, "<ref05.", 7) == 0);
		CHECK(strlen(m.env.refs) == 11 * 35 + 10);
		CHECK(strcmp(m.env.refs + strlen(m.env.refs) - 35,
			"<ref15.abcdefghij@mail.example.com>") == 0);
		CHECK_STR(m.env.from, "Ren\xe9" "e Tremblay <renee@example.org>");
		CHECK_STR(m.env.replyto, "Lists <list@example.org>");
		CHECK_STR(m.env.to, "\"Martin, Alex\" <alex@example.com>, test.user@example.com, "
			"Dana Lee <dana@example.com>");
		CHECK_STR(m.env.cc, "Test User <TEST.USER@example.com>, carol@example.net, "
			"alex@example.com");
		CHECK_STR(m.env.date, "Wed, 9 Dec 2026 10:15:00 -0500");
		CHECK_STR(m.env.subject, "Caf\xe9 plans");
		read_body(&im, &m, out, sizeof out);
		CHECK_STR(out, "Hi Ren\xe9" "e,\n\nThe \"new\" caf\xe9 opens Friday - see you there...\n");
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "body-mixed.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_structure(&im, 4200, &m) == PM_OK);
		CHECK(m.nparts == 6 && m.dropped == 0);
		CHECK(m.text == 0);
		CHECK_STR(m.part[0].section, "1.1");
		CHECK_STR(m.part[1].section, "1.2");
		CHECK_STR(m.part[2].section, "2");
		CHECK_STR(m.part[2].name, "Report Q4.pdf");
		CHECK(m.part[2].attach && m.part[2].size == 48212);
		CHECK(m.part[2].enc == PM_TE_BASE64);
		CHECK_STR(m.part[3].type, "image");
		CHECK_STR(m.part[3].name, "photo \"1\".png");
		CHECK(m.part[3].attach);
		CHECK_STR(m.part[4].name, "r\xe9sum\xe9.txt");
		CHECK(m.part[4].attach);
		CHECK_STR(m.part[5].section, "5");
		CHECK_STR(m.part[5].subtype, "rfc822");
		CHECK(m.part[5].attach && m.part[5].size == 2100);
		/* A Message-ID too long to keep is dropped; a long To keeps whole addresses. */
		CHECK(m.env.have && m.env.msgid[0] == 0 && m.env.refs[0] == 0);
		CHECK_STR(m.env.subject, "Report");
		CHECK_STR(m.env.from, "Support <support@example.net>");
		CHECK(strlen(m.env.to) < PM_ENV_LIST && strlen(m.env.to) > 200);
		CHECK(strncmp(m.env.to, "\"Person 01\" <person01@example.com>, ", 35) == 0);
		CHECK(m.env.to[strlen(m.env.to) - 1] == '>');
		read_body(&im, &m, out, sizeof out);
		CHECK_STR(out, "Price: 5 \xa3 \xe9t\xe9\n");
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "body-html.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_structure(&im, 4300, &m) == PM_OK);
		CHECK(m.nparts == 1 && m.text == 0 && m.text_html);
		CHECK(!m.env.have);
		CHECK_STR(m.part[0].section, "1");
		read_body(&im, &m, out, sizeof out);
		CHECK_STR(out, "Hello there & welcome!\n\n* One\n* Two -> three\n\nCaf\xe9 \"ok\" ?\n\nEnd");
		CHECK(pm_imap_structure(&im, 9999, &m) == PM_ERR_GONE);
		check_done(&fk, __LINE__);
	}
}

/* A server that answers BODY.PEEK[1]<off.cap> from f->body. */
static void
body_line(fake *f, const char *line)
{
	const char *p;
	char head[96];
	unsigned long off, cap, n;

	p = strstr(line, "BODY.PEEK[1]<");
	if (p == NULL || sscanf(p, "BODY.PEEK[1]<%lu.%lu>", &off, &cap) != 2) {
		printf("FAIL body server got \"%s\"\n", line);
		failures ++;
		f->closed = 1;
		return;
	}
	f->fetches ++;
	n = off < f->body_len ? f->body_len - off : 0;
	if (n > cap) {
		n = cap;
	}
	sprintf(head, "* 9 FETCH (UID 77 BODY[1]<%lu> {%lu}\r\n", off, n);
	queue_s(f, head);
	queue(f, f->body + off, n);
	queue_s(f, ")\r\n");
	sprintf(head, "%.*s OK done\r\n", (int)(strchr(line, ' ') - line), line);
	queue_s(f, head);
}

/* Read the whole part in steps of cap, with an out buffer of max. */
static int
body_steps(const char *body, int te, unsigned long cap, unsigned long max,
	char *all, int chunk)
{
	pm_imap im;
	pm_imap_msg m;
	pm_imap_body b;
	char out[2048];
	unsigned long len, total;

	fake_reset(&fk, chunk);
	fk.on_line = body_line;
	fk.body = body;
	fk.body_len = strlen(body);
	fake_imap(&im, &fk);
	memset(&m, 0, sizeof m);
	m.uid = 77;
	m.nparts = 1;
	strcpy(m.part[0].section, "1");
	strcpy(m.part[0].type, "text");
	strcpy(m.part[0].subtype, "plain");
	m.part[0].size = fk.body_len;
	m.part[0].enc = (unsigned char)te;
	m.part[0].cs = PM_CS_UTF8;
	pm_imap_body_init(&b, &m, 0);
	total = 0;
	do {
		if (pm_imap_body_fetch(&im, &b, cap, out, max, &len) != PM_OK) {
			CHECK(0);
			break;
		}
		memcpy(all + total, out, len);
		total += len;
	} while (b.more && fk.fetches < 200);
	all[total] = 0;
	CHECK(b.offset == fk.body_len);
	return fk.fetches;
}

static void
test_body_cap(int chunk)
{
	static const char qp[] =
		"Line one caf=C3=A9 =E2=80=9Cquoted=E2=80=9D and a soft=\r\n"
		"break, then =E2=80=94 more text past the cap.\r\n"
		"Second paragraph with an ellipsis=E2=80=A6 and done.\r\n";
	char want[512], got[2048], big[3000];
	int fetches, i;

	decode(PM_TE_QP, PM_CS_UTF8, 0, qp, want);
	/* Caps that cut "=C3=A9" and UTF-8 sequences in the middle. */
	fetches = body_steps(qp, PM_TE_QP, 7, 1024, got, chunk);
	CHECK_STR(got, want);
	CHECK(fetches == (int)((sizeof qp - 1 + 6) / 7));
	fetches = body_steps(qp, PM_TE_QP, 100, 1024, got, chunk);
	CHECK_STR(got, want);
	CHECK(fetches == 2);
	/* The out buffer fills before the cap: the next fetch picks up there. */
	fetches = body_steps(qp, PM_TE_QP, 4096, PM_TEXTDEC_OUT + 1 + 20, got, chunk);
	CHECK_STR(got, want);
	CHECK(fetches > 2);

	/* A body exactly the cap: one more fetch finds nothing left. */
	for (i = 0; i < 100; i ++) {
		big[i] = (char)('a' + i % 26);
	}
	big[100] = 0;
	fetches = body_steps(big, PM_TE_NONE, 100, 1024, got, chunk);
	CHECK_STR(got, big);
	CHECK(fetches == 1);
}


/* Cache */

#define STORE_DIR "build/host/teststore"

static void
store_wipe(void)
{
	if (system("rm -rf " STORE_DIR) != 0) {
		printf("FAIL can't clear " STORE_DIR "\n");
		failures ++;
	}
	setenv("PM_STORE_DIR", STORE_DIR, 1);
}

static void
mk_hdr(pm_imap_hdr *h, unsigned long uid, unsigned flags)
{
	memset(h, 0, sizeof *h);
	h->uid = uid;
	h->flags = (unsigned char)flags;
	h->size = 1000 + uid;
	h->when = 1796832902UL + uid;
	sprintf(h->from, "Sender %lu", uid);
	sprintf(h->subject, "Subject number %lu", uid);
	strcpy(h->date, "9 Dec 2026");
}

/* A text message with an attachment; the decoder is fresh. */
static void
mk_body(pm_imap_msg *m, pm_imap_body *b, unsigned long uid, unsigned long offset,
	int more)
{
	memset(m, 0, sizeof *m);
	m->uid = uid;
	m->nparts = 2;
	m->text = 0;
	strcpy(m->part[0].section, "1");
	strcpy(m->part[0].type, "text");
	strcpy(m->part[0].subtype, "plain");
	strcpy(m->part[1].section, "2");
	strcpy(m->part[1].type, "application");
	strcpy(m->part[1].subtype, "pdf");
	strcpy(m->part[1].name, "Report.pdf");
	m->part[1].size = 48212;
	m->part[1].enc = PM_TE_BASE64;
	m->part[1].attach = 1;
	memset(b, 0, sizeof *b);
	b->uid = uid;
	strcpy(b->section, "1");
	b->size = 9000;
	b->offset = offset;
	b->more = more;
	pm_textdec_init(&b->dec, PM_TE_QP, PM_CS_UTF8, 0);
}

static int
put_body(pm_cache *c, unsigned long uid, unsigned long len, int more)
{
	pm_imap_msg m;
	pm_imap_body b;
	static char text[8000];

	mk_body(&m, &b, uid, len, more);
	memset(text, 'x', sizeof text);
	return pm_cache_body_put(c, &m, &b, text, len);
}

static void
test_cache_headers(void)
{
	pm_cache c;
	pm_imap_hdr h[60], g;
	int i;

	store_wipe();
	CHECK(pm_cache_open(&c, "t1", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 0 && pm_cache_highuid(&c) == 0);
	CHECK(pm_cache_check_validity(&c, 7) == 1);
	CHECK(pm_cache_check_validity(&c, 7) == 0);
	for (i = 0; i < 5; i ++) {
		mk_hdr(&h[i], 500 - (unsigned long)i, i % 2 ? PM_IMAP_SEEN : 0);
	}
	CHECK(pm_cache_hdr_add(&c, h, 5) == PM_OK);
	pm_cache_close(&c);

	/* Reloaded from the store. */
	CHECK(pm_cache_open(&c, "t1", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 5 && pm_cache_highuid(&c) == 500);
	CHECK(pm_cache_uidvalidity(&c) == 7);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 500 && g.flags == 0);
	CHECK_STR(g.from, "Sender 500");
	CHECK_STR(g.subject, "Subject number 500");
	CHECK_STR(g.date, "9 Dec 2026");
	CHECK(g.size == 1500 && g.when == 1796832902UL + 500);
	CHECK(pm_cache_hdr(&c, 3, &g) == PM_OK && g.uid == 497 && g.flags == PM_IMAP_SEEN);
	CHECK(pm_cache_hdr(&c, 5, &g) == PM_ERR_NOENT);
	/* Older UIDs are skipped. */
	CHECK(pm_cache_hdr_add(&c, h, 5) == PM_OK);
	CHECK(pm_cache_count(&c) == 5);
	/* Other folders keep their own lists. */
	CHECK(pm_cache_folder(&c, "Sent") == PM_OK);
	CHECK(pm_cache_count(&c) == 0);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 5);

	/* The newest 200 stay. */
	for (i = 0; i < 5; i ++) {
		int j;

		for (j = 0; j < 60; j ++) {
			mk_hdr(&h[j], 1000 + 60UL * (unsigned long)i + (59 - (unsigned long)j), 0);
		}
		CHECK(pm_cache_hdr_add(&c, h, 60) == PM_OK);
	}
	CHECK(pm_cache_count(&c) == PM_CACHE_HDRS);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 1299);
	CHECK(pm_cache_hdr(&c, 199, &g) == PM_OK && g.uid == 1100);
	pm_cache_close(&c);
}

/* A directory record with counts past its arrays is cleared, not trusted. */
static void
test_cache_corrupt(void)
{
	pm_cache c;
	pm_cache_meta meta;
	static pm_cache_dir dir;
	pm_imap_hdr h[3];
	unsigned long len;
	long st;
	int i;

	store_wipe();
	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 3; i ++) {
		mk_hdr(&h[i], 30UL - (unsigned long)i, 0);
	}
	CHECK(pm_cache_hdr_add(&c, h, 3) == PM_OK);
	pm_cache_close(&c);

	st = pm_plat_store_open("t4");
	CHECK(st >= 0);
	CHECK(pm_plat_store_get(st, 0, &meta, sizeof meta, &len) == PM_OK);
	CHECK(pm_plat_store_get(st, meta.dir[0], &dir, sizeof dir, &len) == PM_OK);
	dir.nh = 5000;
	CHECK(pm_plat_store_put(st, meta.dir[0], &dir, sizeof dir, NULL, 0) == PM_OK);
	pm_plat_store_close(st);

	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 0 && pm_cache_body_count(&c) == 0);
	pm_cache_close(&c);

	/* The same for the meta record. */
	st = pm_plat_store_open("t4");
	CHECK(pm_plat_store_get(st, 0, &meta, sizeof meta, &len) == PM_OK);
	meta.nfolders = 99;
	CHECK(pm_plat_store_put(st, 0, &meta, sizeof meta, NULL, 0) == PM_OK);
	pm_plat_store_close(st);
	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 0);
	pm_cache_close(&c);
}

static void fill_folder(pm_cache *c, unsigned long uid0, int n);
extern long pm_plat_fail_after;

/* A new body that can't be written leaves the old one, and replacing one leaks nothing. */
static void
test_cache_replace(void)
{
	pm_cache c;
	pm_imap_msg m;
	pm_imap_body b;
	static char buf[PM_CACHE_BODY_BUF];
	unsigned long used, used2, budget, len;
	int restart;

	store_wipe();
	CHECK(pm_cache_open(&c, "t10", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "Other") == PM_OK);
	fill_folder(&c, 100, 20);
	for (len = 100; len > 94; len --) {
		CHECK(put_body(&c, len, 4000, 0) == PM_OK);   /* for the full store to take first */
	}
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	fill_folder(&c, 50, 3);
	CHECK(put_body(&c, 50, 1000, 0) == PM_OK);

	pm_plat_fail_after = 0;
	CHECK(put_body(&c, 50, 2000, 0) == PM_ERR_STORE);
	pm_plat_fail_after = -1;
	CHECK(pm_cache_body_get(&c, 50, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 1000);

	CHECK(put_body(&c, 50, 2000, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 50, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 2000);
	CHECK(pm_cache_body_count(&c) == 1);

	/* A budget with no room for two copies: nothing else is dropped for it. */
	CHECK(put_body(&c, 50, 2000, 0) == PM_OK);
	pm_cache_usage(&c, &used, &budget);
	CHECK(pm_cache_set_budget(&c, used + 16) == PM_OK);
	CHECK(put_body(&c, 50, 2000, 0) == PM_OK);
	pm_cache_usage(&c, &used2, &budget);
	CHECK(used2 == used);
	CHECK(pm_cache_count(&c) == 3 && pm_cache_body_count(&c) == 1);
	CHECK(pm_cache_folder(&c, "Other") == PM_OK && pm_cache_count(&c) == 20);
	pm_cache_close(&c);
}

/* A small body reader (a 2 MB Palm): bodies are cut to fit it and say there's more. */
static void
test_cache_small_buf(void)
{
	pm_cache c;
	pm_imap_msg m;
	pm_imap_body b;
	static char buf[4000];
	unsigned long len;
	int restart;

	store_wipe();
	pm_cache_body_buf = sizeof buf;
	CHECK(pm_cache_open(&c, "t30", PM_CACHE_BUDGET, 8000) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	fill_folder(&c, 50, 3);
	CHECK(put_body(&c, 50, 7000, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 50, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len > 3000 && len < sizeof buf && b.more);
	CHECK(put_body(&c, 49, 1000, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 49, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK
		&& len == 1000 && !b.more);
	pm_cache_close(&c);
	pm_cache_body_buf = PM_CACHE_BODY_BUF;
}

/* A folder whose directory can't be read when it's trimmed: the cache starts again. */
static void
test_cache_trim_corrupt(void)
{
	pm_cache c;
	static pm_cache_dir dir;
	unsigned long used, budget, len, rec;

	store_wipe();
	CHECK(pm_cache_open(&c, "t11", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	fill_folder(&c, 100, 20);
	rec = c.meta.dir[c.cur];
	CHECK(pm_cache_folder(&c, "Work") == PM_OK);
	fill_folder(&c, 50, 5);
	CHECK(pm_plat_store_get(c.store, rec, &dir, sizeof dir, &len) == PM_OK);
	dir.nh = 5000;
	CHECK(pm_plat_store_put(c.store, rec, &dir, sizeof dir, NULL, 0) == PM_OK);

	pm_cache_usage(&c, &used, &budget);
	CHECK(pm_cache_set_budget(&c, used - 500) == PM_OK);
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);
	CHECK(c.meta.nfolders == 1 && c.cur == 0);
	CHECK_STR(c.meta.name[0], "Work");
	fill_folder(&c, 60, 5);
	CHECK(pm_cache_count(&c) == 5);
	pm_cache_close(&c);
}

/* Dropping the oldest header at the 200 cap drops its body too. */
static void
test_cache_cap_body(void)
{
	pm_cache c;
	pm_imap_hdr h[1];
	unsigned long u;

	store_wipe();
	CHECK(pm_cache_open(&c, "t5", 1000000UL, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (u = 1; u <= PM_CACHE_HDRS; u ++) {
		mk_hdr(&h[0], u, 0);
		CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK);
	}
	CHECK(put_body(&c, 1, 50, 0) == PM_OK && put_body(&c, 2, 50, 0) == PM_OK);
	mk_hdr(&h[0], 201, 0);
	CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK);
	CHECK(pm_cache_count(&c) == PM_CACHE_HDRS);
	CHECK(!pm_cache_has_body(&c, 1) && pm_cache_has_body(&c, 2));
	CHECK(pm_cache_body_count(&c) == 1);
	pm_cache_close(&c);
}

static void
test_cache_bodies(void)
{
	pm_cache c;
	pm_imap_msg m;
	pm_imap_body b;
	pm_textdec d;
	static char buf[PM_CACHE_BODY_BUF];
	char out[64];
	unsigned long len, used, budget;
	int i, n, restart;

	store_wipe();
	CHECK(pm_cache_open(&c, "t2", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);

	/* A body cut in the middle of an escape: the decoder state comes back. */
	mk_body(&m, &b, 4125, 6, 1);
	pm_textdec_init(&d, PM_TE_QP, PM_CS_UTF8, 0);
	n = 0;
	for (i = 0; "caf=C3"[i] != 0; i ++) {
		n += pm_textdec_byte(&d, (unsigned char)"caf=C3"[i], out + n);
	}
	out[n] = 0;
	CHECK_STR(out, "caf");
	b.dec = d;
	CHECK(pm_cache_body_put(&c, &m, &b, out, (unsigned long)n) == PM_OK);
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "t2", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_has_body(&c, 4125) && !pm_cache_has_body(&c, 4126));
	CHECK(pm_cache_body_get(&c, 4126, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_ERR_NOENT);
	CHECK(pm_cache_body_get(&c, 4125, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_OK);
	CHECK(len == 3 && !restart);
	CHECK_STR(buf, "caf");
	CHECK(b.more && b.offset == 6 && b.size == 9000);
	CHECK_STR(b.section, "1");
	CHECK(m.nparts == 1 && m.text == 0 && m.part[0].attach);
	CHECK_STR(m.part[0].name, "Report.pdf");
	CHECK_STR(m.part[0].subtype, "pdf");
	CHECK(m.part[0].size == 48212 && m.part[0].enc == PM_TE_BASE64);
	n = pm_textdec_byte(&b.dec, '=', out);
	n += pm_textdec_byte(&b.dec, 'A', out + n);
	n += pm_textdec_byte(&b.dec, '9', out + n);
	out[n] = 0;
	CHECK_STR(out, "\xe9");
	pm_cache_close(&c);

	/* Text past the body cap is cut and says it isn't complete. */
	CHECK(pm_cache_open(&c, "t2", PM_CACHE_BUDGET, 100) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(put_body(&c, 4200, 300, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 4200, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_OK);
	CHECK(len == 100 && strlen(buf) == 100);
	CHECK(b.more && restart && b.offset == 0);
	/* Short and complete: kept whole, nothing more to load. */
	CHECK(put_body(&c, 4201, 60, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 4201, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_OK);
	CHECK(len == 60 && !b.more && !restart && b.offset == 60);
	/* The same message again replaces it. */
	CHECK(put_body(&c, 4201, 30, 0) == PM_OK);
	CHECK(pm_cache_body_count(&c) == 3);
	CHECK(pm_cache_body_get(&c, 4201, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_OK && len == 30);
	pm_cache_usage(&c, &used, &budget);
	CHECK(used > 0 && used < budget && budget == PM_CACHE_BUDGET);

	/* Only 50 bodies; the one opened longest ago goes. */
	CHECK(pm_cache_clear(&c) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 52; i ++) {
		CHECK(put_body(&c, 9000 + (unsigned long)i, 50, 0) == PM_OK);
	}
	CHECK(pm_cache_body_count(&c) == PM_CACHE_BODIES);
	CHECK(!pm_cache_has_body(&c, 9000) && !pm_cache_has_body(&c, 9001)
		&& pm_cache_has_body(&c, 9002) && pm_cache_has_body(&c, 9051));

	/* Clear leaves only the bookkeeping. */
	CHECK(pm_cache_clear(&c) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_body_count(&c) == 0 && !pm_cache_has_body(&c, 9051));
	pm_cache_usage(&c, &used, &budget);
	CHECK(used < sizeof(pm_cache_dir) + sizeof(pm_cache_meta) + 100);
	pm_cache_close(&c);
}

/* Bodies by last opened go first, then the oldest headers. */
static void
test_cache_budget(void)
{
	pm_cache c;
	pm_imap_msg m;
	pm_imap_body b;
	pm_imap_hdr h[20];
	static char buf[PM_CACHE_BODY_BUF];
	unsigned long len, used, budget, base;
	int i, restart;

	store_wipe();
	CHECK(pm_cache_open(&c, "t3", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	pm_cache_usage(&c, &base, &budget);
	/* Room for the bookkeeping and three 2000-byte bodies. */
	CHECK(pm_cache_set_budget(&c, base + 3 * (2000 + 400)) == PM_OK);
	CHECK(put_body(&c, 11, 2000, 0) == PM_OK);
	CHECK(put_body(&c, 12, 2000, 0) == PM_OK);
	CHECK(put_body(&c, 13, 2000, 0) == PM_OK);
	CHECK(pm_cache_body_count(&c) == 3);
	/* Open 11 again, so 12 was opened longest ago. */
	CHECK(pm_cache_body_get(&c, 11, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_OK);
	CHECK(put_body(&c, 14, 2000, 0) == PM_OK);
	CHECK(pm_cache_has_body(&c, 11) && !pm_cache_has_body(&c, 12)
		&& pm_cache_has_body(&c, 13) && pm_cache_has_body(&c, 14));
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);

	/* Headers are only dropped once no body is left, the oldest first. */
	for (i = 0; i < 20; i ++) {
		mk_hdr(&h[i], 100 - (unsigned long)i, 0);
	}
	CHECK(pm_cache_hdr_add(&c, h, 20) == PM_OK);
	CHECK(pm_cache_count(&c) == 20);
	CHECK(pm_cache_body_count(&c) < 3);
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);
	CHECK(pm_cache_set_budget(&c, base + 10 * 120) == PM_OK);
	CHECK(pm_cache_body_count(&c) == 0);
	CHECK(pm_cache_count(&c) < 20 && pm_cache_count(&c) > 0);
	{
		pm_imap_hdr g;

		CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 100);
		CHECK(pm_cache_hdr(&c, pm_cache_count(&c) - 1, &g) == PM_OK
			&& g.uid == 100UL - (unsigned long)pm_cache_count(&c) + 1);
	}
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);
	/* The count of used bytes holds up through a reopen. */
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "t3", base + 10 * 120, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	{
		unsigned long used2;

		pm_cache_usage(&c, &used2, &budget);
		CHECK(used2 == used);
	}
	pm_cache_close(&c);
}

static void
cache_session(pm_imap *im, const char *transcript, int chunk)
{
	if (!fake_load(&fk, transcript, chunk)) {
		return;
	}
	fake_imap(im, &fk);
	CHECK(pm_imap_greeting(im) == PM_OK);
	CHECK(pm_imap_select(im, "INBOX") == PM_OK);
}

extern unsigned long pm_posix_store_gets;

/* A directory from before the flags were kept (version 1) is brought up to date. */
static void
test_cache_dir_v1(void)
{
	typedef struct {
		unsigned long uid, rec;
	} hent1;
	static unsigned char raw[sizeof(pm_cache_dir)];
	pm_cache c;
	pm_imap_hdr h[3], g;
	unsigned long dirrec, used, used2, budget, len, off;
	long st;
	int i;

	store_wipe();
	CHECK(pm_cache_open(&c, "t9", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 3; i ++) {
		memset(&h[i], 0, sizeof h[i]);
		h[i].uid = 30UL - (unsigned long)i;
		strcpy(h[i].subject, "Old dir");
		h[i].flags = i == 1 ? PM_IMAP_SEEN | PM_IMAP_ANSWERED : 0;
	}
	CHECK(pm_cache_hdr_add(&c, h, 3) == PM_OK);
	CHECK(put_body(&c, 29, 40, 0) == PM_OK);
	dirrec = c.meta.dir[c.cur];
	/* The directory written as version 1 would have had it. */
	memset(raw, 0, sizeof raw);
	off = offsetof(pm_cache_dir, hdr);
	memcpy(raw, &c.dir, off);
	((pm_cache_dir *)raw)->ver = 1;
	for (i = 0; i < PM_CACHE_HDRS; i ++) {
		hent1 e;

		e.uid = c.dir.hdr[i].uid;
		e.rec = c.dir.hdr[i].rec;
		memcpy(raw + off + (unsigned long)i * sizeof e, &e, sizeof e);
	}
	off += PM_CACHE_HDRS * sizeof(hent1);
	memcpy(raw + off, c.dir.body, sizeof c.dir.body);
	off += sizeof c.dir.body;
	pm_cache_usage(&c, &used, &budget);
	pm_cache_close(&c);
	st = pm_plat_store_open("t9");
	CHECK(pm_plat_store_put(st, dirrec, raw, off, NULL, 0) == PM_OK);
	pm_plat_store_close(st);

	CHECK(pm_cache_open(&c, "t9", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 3 && pm_cache_has_body(&c, 29));
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 30 && g.flags == 0);
	CHECK(pm_cache_hdr(&c, 1, &g) == PM_OK && g.uid == 29
		&& g.flags == (PM_IMAP_SEEN | PM_IMAP_ANSWERED));
	CHECK(pm_cache_hdr(&c, 2, &g) == PM_OK && g.uid == 28 && g.flags == 0);
	/* Counted with the directory's new size (the old count was with the new size too). */
	pm_cache_usage(&c, &used2, &budget);
	CHECK(used2 == used + sizeof(pm_cache_dir) - off);
	pm_cache_close(&c);
	st = pm_plat_store_open("t9");
	CHECK(pm_plat_store_get(st, dirrec, raw, sizeof raw, &len) == PM_OK
		&& len == sizeof(pm_cache_dir) && ((pm_cache_dir *)raw)->ver == 2);
	pm_plat_store_close(st);
	/* Flags set afterwards stay in the directory. */
	CHECK(pm_cache_open(&c, "t9", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_hdr_flags(&c, 28, PM_IMAP_FLAGGED) == PM_OK);
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "t9", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_hdr(&c, 2, &g) == PM_OK && g.uid == 28 && g.flags == PM_IMAP_FLAGGED);
	pm_cache_close(&c);
}

/* Syncs against four replayed sessions, each opening the cache afresh. */
static void
test_cache_sync(int chunk)
{
	pm_cache c;
	pm_imap im;
	pm_imap_hdr tmp[40], g;
	pm_imap_msg m;
	pm_imap_body b;
	static char buf[PM_CACHE_BODY_BUF];
	unsigned long len;
	int nnew, restart;

	store_wipe();
	/* First run: everything on the server. */
	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	cache_session(&im, "sync-1.txt", chunk);
	CHECK(pm_cache_sync(&c, &im, tmp, 40, &nnew) == PM_OK);
	check_done(&fk, __LINE__);
	CHECK(nnew == 3 && pm_cache_count(&c) == 3);
	CHECK(pm_cache_highuid(&c) == 102 && pm_cache_uidvalidity(&c) == 7);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 102);
	CHECK_STR(g.subject, "Three");
	CHECK(pm_cache_hdr(&c, 2, &g) == PM_OK && g.uid == 100 && g.flags == 0);
	CHECK(put_body(&c, 101, 40, 0) == PM_OK);
	CHECK(put_body(&c, 100, 40, 0) == PM_OK);
	pm_cache_close(&c);

	/* Second run: asks for UIDs from 103 on and the flags of the old ones. */
	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	cache_session(&im, "sync-2.txt", chunk);
	CHECK(pm_cache_sync(&c, &im, tmp, 40, &nnew) == PM_OK);
	check_done(&fk, __LINE__);
	CHECK(nnew == 2 && pm_cache_count(&c) == 4);
	CHECK(pm_cache_highuid(&c) == 105);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 105 && g.flags == PM_IMAP_SEEN);
	CHECK(pm_cache_hdr(&c, 1, &g) == PM_OK && g.uid == 104);
	CHECK(pm_cache_hdr(&c, 2, &g) == PM_OK && g.uid == 102);
	CHECK(pm_cache_hdr(&c, 3, &g) == PM_OK && g.uid == 100 && g.flags == PM_IMAP_SEEN);
	/* 101 was expunged: its header and body are gone, 100's body stays. */
	CHECK(!pm_cache_has_body(&c, 101) && pm_cache_has_body(&c, 100));
	CHECK(pm_cache_body_get(&c, 100, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_OK && len == 40);
	pm_cache_close(&c);

	/* Third run: nothing new, UIDNEXT says so, only flags are asked for. */
	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	cache_session(&im, "sync-3.txt", chunk);
	pm_posix_store_gets = 0;
	CHECK(pm_cache_sync(&c, &im, tmp, 40, &nnew) == PM_OK);
	check_done(&fk, __LINE__);
	/* The flags are in the directory: no header record is read. */
	CHECK(pm_posix_store_gets == 0);
	CHECK(nnew == 0 && pm_cache_count(&c) == 4);
	CHECK(pm_cache_hdr(&c, 2, &g) == PM_OK && g.uid == 102 && g.flags == PM_IMAP_SEEN);
	CHECK(pm_cache_hdr(&c, 1, &g) == PM_OK && g.uid == 104 && g.flags == 0);
	pm_cache_close(&c);

	/* Fourth run: a new UIDVALIDITY drops it all and starts over. */
	CHECK(pm_cache_open(&c, "t4", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	cache_session(&im, "sync-4.txt", chunk);
	CHECK(pm_cache_sync(&c, &im, tmp, 40, &nnew) == PM_OK);
	check_done(&fk, __LINE__);
	CHECK(nnew == 2 && pm_cache_count(&c) == 2 && pm_cache_uidvalidity(&c) == 9);
	CHECK(pm_cache_highuid(&c) == 2 && pm_cache_body_count(&c) == 0);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 2);
	CHECK_STR(g.subject, "Fresh two");
	pm_cache_close(&c);
}

/* Delete and archive: MOVE with SPECIAL-USE names, COPY and EXPUNGE, and Gmail's names. */
static void
test_move(int chunk)
{
	pm_imap im;

	if (fake_load(&fk, "move-gmail.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK((im.caps & PM_CAP_MOVE) && (im.caps & PM_CAP_SPECIALUSE)
			&& (im.caps & PM_CAP_LISTEXT));
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_trash(&im, 150) == PM_OK);
		CHECK_STR(im.trash, "[Gmail]/Trash");
		CHECK_STR(im.allmail, "[Gmail]/All Mail");
		CHECK(pm_imap_archive(&im, 151) == PM_OK);
		CHECK(im.exists == 28);
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "move-copy.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(!(im.caps & PM_CAP_MOVE) && (im.caps & PM_CAP_UIDPLUS));
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_trash(&im, 101) == PM_OK);
		CHECK_STR(im.trash, "[Google Mail]/Papierkorb");
		CHECK_STR(im.allmail, "[Google Mail]/Alle Nachrichten");
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "move-nolist.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_archive(&im, 102) == PM_OK);
		CHECK_STR(im.trash, "[Gmail]/Trash");
		check_done(&fk, __LINE__);
	}
	CHECK(pm_imap_move(&im, 0, "x") == PM_ERR_PARAM);
}

/* Servers other than Gmail: \Archive, a Trash by name, and neither (expunge). */
static void
test_move_other(int chunk)
{
	pm_imap im;
	pm_imap_box b[8];
	pm_folders f;
	int n;
	char d;

	if (fake_load(&fk, "move-archive.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_trash(&im, 40) == PM_OK);
		CHECK_STR(im.trash, "Trash");
		CHECK_STR(im.allmail, "Archive");
		CHECK(pm_imap_archive(&im, 41) == PM_OK);
		CHECK(im.exists == 8);
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "move-trashname.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_list(&im, b, 8, &n, &d) == PM_OK && n == 5);
		CHECK_STR(im.trash, "Deleted Items");
		CHECK_STR(im.allmail, "");
		CHECK(b[2].flags == 0 && b[3].flags == PM_BOX_TRASH);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_archive(&im, 7) == PM_ERR_PARAM);   /* nothing sent */
		CHECK(pm_imap_trash(&im, 7) == PM_OK);
		check_done(&fk, __LINE__);

		/* The kept list gives a later session the same, with no archive. */
		f.n = n;
		f.delim = d;
		memcpy(f.b, b, sizeof b[0] * (unsigned long)n);
		memset(&im, 0, sizeof im);
		CHECK(pm_folders_specials(&f, &im) == 1 && im.specials);
		CHECK_STR(im.trash, "Deleted Items");
		CHECK_STR(im.allmail, "");
		/* On Gmail a list without both makes it LIST again. */
		memset(&im, 0, sizeof im);
		im.caps = PM_CAP_GMAIL;
		CHECK(pm_folders_specials(&f, &im) == 0 && !im.specials);
		/* \Archive is taken before All Mail. */
		f.b[1].flags = PM_BOX_ALL;
		f.b[4].flags = PM_BOX_ARCHIVE;
		CHECK(pm_folders_specials(&f, &im) == 1);
		CHECK_STR(im.allmail, "Sent Items");
		pm_folders_init(&f);
		CHECK(pm_folders_specials(&f, &im) == 0);
	}
	if (fake_load(&fk, "move-specialuse-name.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_trash(&im, 30) == PM_OK);
		CHECK_STR(im.trash, "TRASH");
		CHECK_STR(im.allmail, "Archive");
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "list-trash-full.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_list(&im, b, 4, &n, &d) == PM_OK && n == 4);
		CHECK_STR(b[0].name, "Alpha");
		CHECK_STR(b[1].name, "Beta");
		CHECK_STR(b[2].name, "Trash");
		CHECK_STR(b[3].name, "INBOX");
		CHECK(b[2].flags == PM_BOX_TRASH && b[0].flags == 0);
		CHECK_STR(im.trash, "Trash");
		check_done(&fk, __LINE__);
		/* A kept list with the name but not the mark still gives Trash. */
		f.n = n;
		f.delim = d;
		memcpy(f.b, b, sizeof b[0] * (unsigned long)n);
		f.b[2].flags = 0;
		memset(&im, 0, sizeof im);
		CHECK(pm_folders_specials(&f, &im) == 1);
		CHECK_STR(im.trash, "Trash");
	}
	if (fake_load(&fk, "list-inbox-trash.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_list(&im, b, 8, &n, &d) == PM_OK && n == 3 && d == '.');
		CHECK_STR(im.trash, "INBOX.trash");
		CHECK(b[2].flags == PM_BOX_TRASH);
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "move-expunge.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_archive(&im, 20) == PM_ERR_PARAM);
		CHECK_STR(im.trash, "");
		CHECK(pm_imap_trash(&im, 20) == PM_OK);
		CHECK(im.exists == 3);
		check_done(&fk, __LINE__);
	}
	if (fake_load(&fk, "move-expunge-plain.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_imap_trash(&im, 21) == PM_OK);
		CHECK(im.exists == 3);
		/* Another \Deleted message there: left marked, no EXPUNGE. */
		CHECK(pm_imap_trash(&im, 22) == PM_OK);
		CHECK(im.exists == 3);
		im.specials = 0;
		CHECK(pm_imap_trash(&im, 23) == PM_ERR_IMAP_NO);
		CHECK(im.list_refused);
		CHECK(pm_imap_trash(&im, 23) == PM_ERR_IMAP_NO);   /* nothing sent */
		check_done(&fk, __LINE__);
	}
}

/* Headers 100 to 105 in a fresh cache with UIDVALIDITY 7. */
static void
queue_cache(pm_cache *c)
{
	pm_imap_hdr h[6];
	int i;

	CHECK(pm_cache_open(c, "t5", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_clear(c) == PM_OK);
	CHECK(pm_cache_folder(c, "INBOX") == PM_OK);
	CHECK(pm_cache_check_validity(c, 7) == 1);
	for (i = 0; i < 6; i ++) {
		mk_hdr(&h[i], 105 - (unsigned long)i, 0);
	}
	CHECK(pm_cache_hdr_add(c, h, 6) == PM_OK);
	CHECK(pm_cache_count(c) == 6);
}

/* The queue: kept in its store, shown in the cache, sent before a sync. */
/* What the queue's store holds as the fourth command goes out. */
static int queue_saved_n;

static void
queue_peek_line(fake *f, const char *line)
{
	pm_queue q;

	if (strncmp(line, "a4 ", 3) == 0 && pm_queue_open(&q, "q1") == PM_OK) {
		queue_saved_n = q.n;
	}
	script_line(f, line);
}

static void
test_queue(int chunk)
{
	pm_queue q, q2;
	pm_cache c;
	pm_imap im;
	pm_imap_hdr tmp[40], g;
	int sent, nnew, i;

	store_wipe();
	queue_cache(&c);
	CHECK(put_body(&c, 104, 40, 0) == PM_OK);
	CHECK(pm_cache_drop(&c, 999) == PM_ERR_NOENT);

	CHECK(pm_queue_open(&q, "q1") == PM_OK && q.n == 0);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "INBOX", 7, 105) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 7, 104) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "INBOX", 7, 103) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 7, 102) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "INBOX", 7, 100) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "Work", 7, 101) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 6, 99) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 7, 104) == PM_OK);   /* kept once */
	CHECK(pm_queue_add(&q, 9, "INBOX", 7, 1) == PM_ERR_PARAM);
	CHECK(q.n == 7 && pm_queue_count(&q, "INBOX") == 6 && pm_queue_count(&q, NULL) == 7);

	/* Read back from the store. */
	CHECK(pm_queue_open(&q2, "q1") == PM_OK && q2.n == 7);
	CHECK(q2.e[5].uid == 101 && q2.e[5].op == PM_Q_SEEN);
	CHECK_STR(q2.e[5].folder, "Work");
	CHECK(q2.e[6].uidvalidity == 6);

	/* In the cache at once: 104, 103 and 102 gone (104's body too), 105 and 100 read. */
	CHECK(pm_queue_apply(&q, &c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 3 && pm_cache_body_count(&c) == 0);
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 105 && g.flags == PM_IMAP_SEEN);
	CHECK(pm_cache_hdr(&c, 1, &g) == PM_OK && g.uid == 101 && g.flags == 0);
	CHECK(pm_cache_hdr(&c, 2, &g) == PM_OK && g.uid == 100 && g.flags == PM_IMAP_SEEN);
	CHECK(pm_cache_hdr_find(&c, 101) == 1 && pm_cache_hdr_find(&c, 104) < 0);

	/* Sent: 105 and 104 go through, 103 is gone, 102 and 100 are refused and stay. */
	if (fake_load(&fk, "queue-send.txt", chunk)) {
		fake_imap(&im, &fk);
		fk.on_line = queue_peek_line;
		queue_saved_n = 0;
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_queue_send(&q, &im, NULL, "INBOX", 0, &sent) == PM_OK);
		CHECK(queue_saved_n == 6);   /* 105 went, and is off the store already */
		CHECK(sent == 2 && q.n == 3);
		CHECK(q.e[0].uid == 102 && q.e[0].tries == 1);
		CHECK(q.e[1].uid == 100 && q.e[1].tries == 1);
		CHECK(q.e[2].uid == 101);
		CHECK(pm_queue_open(&q2, "q1") == PM_OK && q2.n == 3 && q2.e[0].tries == 1);

		/* A cache cleared before the sync gets 102 back from the server, and 100 unread. */
		CHECK(pm_cache_clear(&c) == PM_OK && pm_cache_folder(&c, "INBOX") == PM_OK);
		CHECK(pm_cache_sync(&c, &im, tmp, 40, &nnew) == PM_OK);
		CHECK(nnew == 4 && pm_cache_hdr_find(&c, 102) >= 0);
		check_done(&fk, __LINE__);
		CHECK(pm_queue_apply(&q, &c, "INBOX") == PM_OK);
		CHECK(pm_cache_count(&c) == 3 && pm_cache_hdr_find(&c, 102) < 0);
		i = pm_cache_hdr_find(&c, 100);
		CHECK(i >= 0 && pm_cache_hdr(&c, i, &g) == PM_OK && g.flags == PM_IMAP_SEEN);
	}

	/* Refused PM_QUEUE_TRIES times in all, it's given up. */
	q.n = 1;
	q.e[0].tries = PM_QUEUE_TRIES - 1;
	if (fake_load(&fk, "queue-tries.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_cache_count(&c) > 0 && pm_cache_highuid(&c) != 0);
		CHECK(pm_queue_send(&q, &im, &c, "INBOX", 0, &sent) == PM_OK);
		CHECK(sent == 0 && q.n == 0);
		/* Given up: the folder is empty and refetched whole by the next sync. */
		CHECK(pm_cache_count(&c) == 0 && pm_cache_highuid(&c) == 0);
		check_done(&fk, __LINE__);
	}

	/* A dropped connection keeps everything. */
	CHECK(pm_queue_open(&q, "q2") == PM_OK && q.n == 0);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "INBOX", 7, 102) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 7, 101) == PM_OK);
	if (fake_load(&fk, "queue-lost.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_queue_send(&q, &im, NULL, "INBOX", 102, &sent) < 0);
		CHECK(sent == 0 && q.n == 2);
		CHECK(pm_queue_open(&q2, "q2") == PM_OK && q2.n == 2 && q2.e[0].tries == 0);
	}
	pm_cache_close(&c);
}

/* Mark read and unread: the last of the two counts, in the cache and on the server. */
static void
test_queue_unseen(int chunk)
{
	pm_queue q;
	pm_cache c;
	pm_imap im;
	pm_imap_hdr g;
	int sent, i;

	store_wipe();
	queue_cache(&c);
	{
		int unread = pm_cache_unread(&c);

		CHECK(pm_cache_hdr_flags(&c, 105, 0) == PM_OK);
		unread = pm_cache_unread(&c);
		CHECK(unread > 0);
		CHECK(pm_cache_hdr_flags(&c, 105, PM_IMAP_SEEN) == PM_OK);
		CHECK(pm_cache_unread(&c) == unread - 1);
	}
	CHECK(pm_queue_open(&q, "q4") == PM_OK && q.n == 0);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "INBOX", 7, 105) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_UNSEEN, "INBOX", 7, 105) == PM_OK);
	CHECK(q.n == 1 && q.e[0].op == PM_Q_UNSEEN);
	CHECK(pm_queue_add(&q, PM_Q_UNSEEN, "INBOX", 7, 100) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "INBOX", 7, 100) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "INBOX", 7, 101) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_UNSEEN, "INBOX", 7, 101) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_UNSEEN, "INBOX", 7, 101) == PM_OK);   /* kept once */
	CHECK(pm_queue_add(&q, 5, "INBOX", 7, 1) == PM_ERR_PARAM);
	CHECK(q.n == 3 && q.e[1].op == PM_Q_SEEN && q.e[2].op == PM_Q_UNSEEN);
	CHECK(pm_queue_open(&q, "q4") == PM_OK && q.n == 3 && q.e[0].op == PM_Q_UNSEEN);
	/* A failed save leaves the queue as it was, the replaced entry included. */
	{
		pm_queue bad;

		bad = q;
		strcpy(bad.store, "bad/q4");
		CHECK(pm_queue_add(&bad, PM_Q_UNSEEN, "INBOX", 7, 100) == PM_ERR_STORE);
		CHECK(bad.n == 3 && memcmp(bad.e, q.e, sizeof q.e[0] * 3) == 0);
		CHECK(pm_queue_add(&bad, PM_Q_SEEN, "INBOX", 7, 101) == PM_ERR_STORE);
		CHECK(bad.n == 3 && memcmp(bad.e, q.e, sizeof q.e[0] * 3) == 0);
	}

	/* In the cache: 105 unread again, 100 read, 101 still unread. */
	CHECK(pm_queue_apply(&q, &c, "INBOX") == PM_OK);
	i = pm_cache_hdr_find(&c, 105);
	CHECK(i >= 0 && pm_cache_hdr(&c, i, &g) == PM_OK && g.flags == 0);
	i = pm_cache_hdr_find(&c, 100);
	CHECK(i >= 0 && pm_cache_hdr(&c, i, &g) == PM_OK && g.flags == PM_IMAP_SEEN);
	i = pm_cache_hdr_find(&c, 101);
	CHECK(i >= 0 && pm_cache_hdr(&c, i, &g) == PM_OK && g.flags == 0);

	if (fake_load(&fk, "queue-unseen.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_queue_send(&q, &im, &c, "INBOX", 0, &sent) == PM_OK);
		CHECK(sent == 3 && q.n == 0);
		check_done(&fk, __LINE__);
	}
	pm_cache_close(&c);
}

/* The queue on a server with no archive or Trash, and a pMQ1 queue's ops as before. */
static void
test_queue_other(int chunk)
{
	pm_queue q;
	pm_cache c;
	pm_imap im;
	int sent;

	store_wipe();
	queue_cache(&c);
	CHECK(pm_queue_open(&q, "q3") == PM_OK && q.n == 0);
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "INBOX", 7, 103) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 7, 104) == PM_OK);
	CHECK(pm_queue_apply(&q, &c, "INBOX") == PM_OK && pm_cache_count(&c) == 4);
	if (fake_load(&fk, "queue-noarchive.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		CHECK(pm_queue_send(&q, &im, &c, "INBOX", 0, &sent) == PM_OK);
		CHECK(sent == 1 && q.n == 0);
		/* The archive given up: the next sync fetches the folder again. */
		CHECK(pm_cache_count(&c) == 0 && pm_cache_highuid(&c) == 0);
		check_done(&fk, __LINE__);
	}
	pm_cache_close(&c);
}

/* Labels: UID COPY through the queue, kept with their label, and older queue records. */
static void
test_queue_label(int chunk)
{
	static unsigned char rec[6 + 58];
	pm_queue q, q2;
	pm_cache c;
	pm_imap im;
	int sent;
	long h;

	store_wipe();
	queue_cache(&c);
	CHECK(pm_queue_open(&q, "q5") == PM_OK && q.n == 0);
	/* Offline: queued, and the message stays in the list. */
	CHECK(pm_queue_add_label(&q, "INBOX", 7, 105, "Work") == PM_OK);
	CHECK(pm_queue_add_label(&q, "INBOX", 7, 105, "Work") == PM_OK);   /* kept once */
	CHECK(pm_queue_add_label(&q, "INBOX", 7, 105, "Travel") == PM_OK);
	CHECK(pm_queue_add_label(&q, "INBOX", 7, 103, "INBOX") == PM_OK);
	CHECK(pm_queue_add_label(&q, "INBOX", 7, 103, "") == PM_ERR_PARAM);
	CHECK(pm_queue_add(&q, PM_Q_LABEL, "INBOX", 7, 103) == PM_ERR_PARAM);
	CHECK(q.n == 3 && q.e[0].op == PM_Q_LABEL);
	CHECK_STR(q.e[1].dest, "Travel");
	CHECK(pm_queue_apply(&q, &c, "INBOX") == PM_OK && pm_cache_count(&c) == 6);
	CHECK(pm_queue_open(&q2, "q5") == PM_OK && q2.n == 3 && q2.e[0].uid == 105);
	CHECK_STR(q2.e[0].dest, "Work");
	CHECK_STR(q2.e[1].dest, "Travel");

	if (fake_load(&fk, "queue-label.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_select(&im, "INBOX") == PM_OK);
		/* Online: queued and sent at once, on its own. */
		CHECK(pm_queue_add_label(&q, "INBOX", 7, 104, "Work") == PM_OK);
		CHECK(pm_queue_send(&q, &im, &c, "INBOX", 104, &sent) == PM_OK);
		CHECK(sent == 1 && q.n == 3);
		/* The rest on the next sync: Travel refused and kept, INBOX to itself dropped. */
		CHECK(pm_queue_send(&q, &im, &c, "INBOX", 0, &sent) == PM_OK);
		CHECK(sent == 1 && q.n == 1 && q.e[0].tries == 1);
		CHECK_STR(q.e[0].dest, "Travel");
		/* Refused the last time: given up, and the list isn't fetched again. */
		q.e[0].tries = PM_QUEUE_TRIES - 1;
		CHECK(pm_queue_send(&q, &im, &c, "INBOX", 0, &sent) == PM_OK);
		CHECK(sent == 0 && q.n == 0);
		/* ...and said: the label and the server's words are kept for the caller. */
		CHECK_STR(q.lost, "Travel");
		CHECK(q.lost_text[0] != 0);
		CHECK(pm_cache_count(&c) == 6 && pm_cache_highuid(&c) != 0);
		check_done(&fk, __LINE__);
	}

	/* A "pMQ2" record (no label in it) still loads. */
	memcpy(rec, "pMQ2", 4);
	rec[4] = 0;
	rec[5] = 1;
	rec[6 + 3] = 100;
	rec[6 + 7] = 7;
	rec[6 + 8] = PM_Q_TRASH;
	memcpy(rec + 6 + 10, "INBOX", 5);
	h = pm_plat_store_open("q6");
	CHECK(h >= 0 && pm_plat_store_put(h, 0, rec, sizeof rec, NULL, 0) == PM_OK);
	pm_plat_store_close(h);
	CHECK(pm_queue_open(&q, "q6") == PM_OK && q.n == 1);
	CHECK(q.e[0].uid == 100 && q.e[0].uidvalidity == 7 && q.e[0].op == PM_Q_TRASH);
	CHECK_STR(q.e[0].folder, "INBOX");
	CHECK_STR(q.e[0].dest, "");
	/* Written back as "pMQ3" with a label added, and read again. */
	CHECK(pm_queue_add_label(&q, "INBOX", 7, 101, "Work") == PM_OK);
	CHECK(pm_queue_open(&q2, "q6") == PM_OK && q2.n == 2 && q2.e[1].op == PM_Q_LABEL);
	CHECK_STR(q2.e[1].dest, "Work");
	pm_cache_close(&c);
}

/* The reply fields kept with a body, and a body from before them. */
static void
test_cache_env(void)
{
	pm_cache c;
	pm_imap_msg m;
	pm_imap_body b;
	static char buf[PM_CACHE_BODY_BUF];
	static unsigned char raw[PM_CACHE_BODY_BUF];
	static char big[PM_CACHE_BODY_BUF];
	unsigned long len, rlen, rec;
	int restart, i;

	store_wipe();
	CHECK(pm_cache_open(&c, "t7", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	mk_body(&m, &b, 700, 5, 0);
	m.env.have = 1;
	strcpy(m.env.msgid, "<id@x>");
	strcpy(m.env.refs, "<a@x> <b@x>");
	strcpy(m.env.from, "A <a@x>");
	strcpy(m.env.to, "me@x, \"B, C\" <bc@x>");
	strcpy(m.env.cc, "");
	strcpy(m.env.date, "Wed, 9 Dec 2026 10:15:00 -0500");
	strcpy(m.env.subject, "Hi");
	CHECK(pm_cache_body_put(&c, &m, &b, "hello", 5) == PM_OK);
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "t7", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	memset(&m, 0x55, sizeof m);
	CHECK(pm_cache_body_get(&c, 700, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK);
	CHECK(len == 5 && strcmp(buf, "hello") == 0);
	CHECK(m.env.have && m.nparts == 1);
	CHECK_STR(m.env.msgid, "<id@x>");
	CHECK_STR(m.env.refs, "<a@x> <b@x>");
	CHECK_STR(m.env.from, "A <a@x>");
	CHECK_STR(m.env.replyto, "");
	CHECK_STR(m.env.to, "me@x, \"B, C\" <bc@x>");
	CHECK_STR(m.env.cc, "");
	CHECK_STR(m.env.subject, "Hi");
	pm_cache_close(&c);

	/* Every field full: the record still fits the reader's buffer, with the text cut. */
	CHECK(pm_cache_open(&c, "t7", PM_CACHE_BUDGET, PM_CACHE_BODY_MAX) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	mk_body(&m, &b, 701, 0, 0);
	for (i = 1; i < PM_IMAP_PARTS; i ++) {
		m.part[i] = m.part[1];
	}
	m.nparts = PM_IMAP_PARTS;
	m.env.have = 1;
	memset(m.env.msgid, 'i', PM_ENV_ID - 1);
	memset(m.env.refs, 'r', PM_ENV_REFS - 1);
	memset(m.env.from, 'f', PM_ENV_ADDR - 1);
	memset(m.env.replyto, 'p', PM_ENV_ADDR - 1);
	memset(m.env.to, 't', PM_ENV_LIST - 1);
	memset(m.env.cc, 'c', PM_ENV_LIST - 1);
	memset(m.env.date, 'd', PM_ENV_DATE - 1);
	memset(m.env.subject, 's', PM_ENV_SUBJ - 1);
	memset(big, 'x', sizeof big);
	CHECK(pm_cache_body_put(&c, &m, &b, big, PM_CACHE_BODY_MAX) == PM_OK);
	CHECK(pm_cache_body_get(&c, 701, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK);
	CHECK(len < PM_CACHE_BODY_MAX && len > 25000 && b.more && restart);
	CHECK(m.env.have && strlen(m.env.refs) == PM_ENV_REFS - 1);
	CHECK(strlen(m.env.subject) == PM_ENV_SUBJ - 1 && m.nparts == PM_IMAP_PARTS - 1);

	/* A version 1 record (no reply fields) reads back with none. */
	mk_body(&m, &b, 702, 5, 0);
	CHECK(pm_cache_body_put(&c, &m, &b, "old", 3) == PM_OK);
	rec = c.dir.body[c.dir.nb - 1].rec;
	CHECK(pm_plat_store_get(c.store, rec, raw, sizeof raw, &rlen) == PM_OK);
	CHECK(raw[0] == 2);
	raw[0] = 1;
	CHECK(pm_plat_store_put(c.store, rec, raw, rlen, NULL, 0) == PM_OK);
	memset(&m, 0x55, sizeof m);
	CHECK(pm_cache_body_get(&c, 702, &m, &b, buf, sizeof buf, &len, &restart) == PM_OK);
	CHECK(!m.env.have && m.env.msgid[0] == 0 && m.env.to[0] == 0);
	CHECK(len == 3 && strcmp(buf, "old") == 0 && m.nparts == 1);
	/* Version 1 with bytes left over, or reply fields that don't parse: corrupt. */
	memmove(raw + rlen - 2, raw + rlen - 3, 3);
	raw[rlen - 3] = 'z';
	CHECK(pm_plat_store_put(c.store, rec, raw, rlen + 1, NULL, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 702, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_ERR_CORRUPT);
	raw[0] = 2;
	CHECK(pm_plat_store_put(c.store, rec, raw, rlen + 1, NULL, 0) == PM_OK);
	CHECK(pm_cache_body_get(&c, 702, &m, &b, buf, sizeof buf, &len, &restart)
		== PM_ERR_CORRUPT);
	pm_cache_close(&c);
}

/* Subject, addresses and the quoted text of a reply or forward. */
static void
test_reply(void)
{
	pm_imap_env e;
	pm_imap_msg m;
	pm_imap_hdr h;
	pm_imap_body b;
	static char out[PM_REPLY_BODY_MAX + 1];
	static char text[40000];
	char s[PM_ENV_REFS];
	int k;
	unsigned long n, i;

	pm_reply_subject("Lunch", "Re: ", s, sizeof s);
	CHECK_STR(s, "Re: Lunch");
	pm_reply_subject("RE: Lunch", "Re: ", s, sizeof s);
	CHECK_STR(s, "RE: Lunch");
	pm_reply_subject("re:Lunch", "Re: ", s, sizeof s);
	CHECK_STR(s, "re:Lunch");
	pm_reply_subject("Read this", "Re: ", s, sizeof s);
	CHECK_STR(s, "Re: Read this");
	pm_reply_subject("", "Re: ", s, sizeof s);
	CHECK_STR(s, "Re: ");
	pm_reply_subject("Fw: x", "Fwd: ", s, sizeof s);
	CHECK_STR(s, "Fw: x");
	pm_reply_subject("Re: x", "Fwd: ", s, sizeof s);
	CHECK_STR(s, "Fwd: Re: x");
	pm_reply_subject("abcdefgh", "Re: ", s, 8);
	CHECK_STR(s, "Re: abc");

	memset(&e, 0, sizeof e);
	strcpy(e.from, "A <a@x.com>");
	CHECK_STR(pm_reply_to(&e, "me@x.com"), "A <a@x.com>");
	strcpy(e.replyto, "List <l@x.com>");
	CHECK_STR(pm_reply_to(&e, "me@x.com"), "List <l@x.com>");
	/* Your own message: back to its To. */
	strcpy(e.from, "Me <ME@x.com>");
	e.replyto[0] = 0;
	strcpy(e.to, "Bob <bob@x.com>");
	CHECK_STR(pm_reply_to(&e, "me@x.com"), "Bob <bob@x.com>");
	CHECK_STR(pm_reply_to(&e, "you@x.com"), "Me <ME@x.com>");
	/* A decoded name with a comma still reads back as one address. */
	strcpy(text, "=?ISO-8859-1?Q?M=FCller=2C_Hans?= <h@x.de>");
	pm_mime_addrs(text, e.from, sizeof e.from);
	CHECK(pm_smtp_addr_check(pm_reply_to(&e, "me@x.com"), &k, s) == PM_OK && k == 1);

	/* Reply all: own address (any case) and the To dropped, each once, names kept. */
	strcpy(e.to, "\"Martin, Alex\" <alex@x.com>, Me <ME@x.com>, l@x.com, bob@x.com");
	strcpy(e.cc, "bob@x.com, Carol <carol@x.com>, Alex <ALEX@x.com>, undisclosed-recipients:;");
	CHECK(pm_reply_cc(&e, "List <l@x.com>", "me@x.com", s, sizeof s) == 3);
	CHECK_STR(s, "\"Martin, Alex\" <alex@x.com>, bob@x.com, Carol <carol@x.com>");
	CHECK(pm_reply_cc(&e, "", "me@x.com", s, 40) == 2);
	CHECK_STR(s, "\"Martin, Alex\" <alex@x.com>, l@x.com");

	/* References: the original's and its Message-ID, oldest dropped. */
	memset(&e, 0, sizeof e);
	strcpy(e.msgid, "<m@x>");
	pm_reply_refs(&e, s, sizeof s);
	CHECK_STR(s, "<m@x>");
	strcpy(e.refs, "<a@x> <b@x> <c@x>");
	pm_reply_refs(&e, s, sizeof s);
	CHECK_STR(s, "<a@x> <b@x> <c@x> <m@x>");
	pm_reply_refs(&e, s, 18);
	CHECK_STR(s, "<b@x> <c@x> <m@x>");
	e.msgid[0] = 0;
	pm_reply_refs(&e, s, sizeof s);
	CHECK_STR(s, "<a@x> <b@x> <c@x>");

	/* Quoting: blank line first, blank lines as ">", trailing ones dropped. */
	strcpy(text, "Hi,\n\nSee you.\n\n");
	n = pm_reply_quote(out, sizeof out, "", "9 Dec 2026", "Alex", text, strlen(text), 0);
	CHECK_STR(out, "\n\nOn 9 Dec 2026, Alex wrote:\n> Hi,\n>\n> See you.\n");
	CHECK(n == strlen(out));
	n = pm_reply_quote(out, sizeof out, "", "9 Dec 2026", "Alex", "Hi", 2, 1);
	CHECK_STR(out, "\n\nOn 9 Dec 2026, Alex wrote:\n> Hi\n\n(cut off)\n");
	/* Past the field's limit: cut at a line and said so. */
	for (i = 0; i + 10 < sizeof text; i += 10) {
		memcpy(text + i, "123456789\n", 10);
	}
	n = pm_reply_quote(out, sizeof out, "", "d", "w", text, i, 0);
	CHECK(n == strlen(out) && n <= PM_REPLY_BODY_MAX && n > PM_REPLY_BODY_MAX - 20);
	CHECK(strcmp(out + n - 23, "> 123456789\n\n(cut off)\n") == 0);
	/* One line longer than all of it is cut inside the line. */
	memset(text, 'y', sizeof text);
	n = pm_reply_quote(out, 100, "", "d", "w", text, sizeof text, 0);
	CHECK(n == 98 && strcmp(out + n - 11, "\n(cut off)\n") == 0 && out[n - 12] == 'y');

	/* Forward: the block, attachments not included, the text as it is. */
	mk_body(&m, &b, 9, 0, 0);
	memset(&h, 0, sizeof h);
	strcpy(h.from, "Alex");
	strcpy(h.date, "9 Dec 2026");
	strcpy(h.subject, "Short subj");
	n = pm_reply_forward(out, sizeof out, "", &m, &h, "Body\n> old\n", 11, 0);
	CHECK_STR(out, "\n\n---------- Forwarded message ----------\nFrom: Alex\n"
		"Date: 9 Dec 2026\nSubject: Short subj\nNot included: Report.pdf\n\nBody\n> old\n");
	m.env.have = 1;
	strcpy(m.env.from, "Alex <a@x.com>");
	strcpy(m.env.date, "Wed, 9 Dec 2026 10:15:00 -0500");
	strcpy(m.env.subject, "Long subject");
	strcpy(m.env.to, "me@x.com");
	strcpy(m.env.cc, "c@x.com");
	m.nparts = 0;
	n = pm_reply_forward(out, sizeof out, "", &m, &h, "Body", 4, 1);
	CHECK_STR(out, "\n\n---------- Forwarded message ----------\nFrom: Alex <a@x.com>\n"
		"Date: Wed, 9 Dec 2026 10:15:00 -0500\nSubject: Long subject\nTo: me@x.com\n"
		"Cc: c@x.com\n\nBody\n\n(cut off)\n");

	/* The signature: under a "-- " line, above the quote or the forwarded block. */
	n = pm_reply_quote(out, sizeof out, "Sam\nsam.example\n\n", "9 Dec 2026", "Alex",
		"Hi", 2, 0);
	CHECK_STR(out, "\n\n-- \nSam\nsam.example\n\nOn 9 Dec 2026, Alex wrote:\n> Hi\n");
	CHECK(n == strlen(out));
	n = pm_reply_forward(out, sizeof out, "Sam", &m, &h, "Body", 4, 0);
	CHECK(strncmp(out, "\n\n-- \nSam\n\n---------- Forwarded message", 39) == 0);
	CHECK(n == strlen(out));
	/* Blanks only is no signature. */
	n = pm_reply_quote(out, sizeof out, " \n", "d", "w", "Hi", 2, 0);
	CHECK_STR(out, "\n\nOn d, w wrote:\n> Hi\n");
	/* Cut to the field's limit with the signature in front. */
	for (i = 0; i + 10 < sizeof text; i += 10) {
		memcpy(text + i, "123456789\n", 10);
	}
	n = pm_reply_quote(out, sizeof out, "Sam", "d", "w", text, i, 0);
	CHECK(n == strlen(out) && n <= PM_REPLY_BODY_MAX && strncmp(out, "\n\n-- \nSam\n\nOn d", 15) == 0);
	CHECK(strcmp(out + n - 23, "> 123456789\n\n(cut off)\n") == 0);

	/* A new message's body: only the signature block. */
	n = pm_sig_text(out, sizeof out, "Sam\n");
	CHECK_STR(out, "\n\n-- \nSam");
	CHECK(n == 9);
	CHECK(pm_sig_text(out, sizeof out, "") == 0 && out[0] == 0);
	CHECK(pm_sig_text(out, 9, "Sam") == 0 && out[0] == 0);
	CHECK(pm_sig_text(out, 10, "Sam") == 9);
	memset(text, 'x', PM_SIG_MAX);
	text[PM_SIG_MAX] = 0;
	CHECK(pm_sig_text(out, sizeof out, text) == 6 + PM_SIG_MAX);
}

/* Modified UTF-7 names to Latin-1. */
static void
test_utf7(void)
{
	char out[48];

	pm_utf7_decode("Re&AOc-us", out, sizeof out);
	CHECK_STR(out, "Re\xe7us");
	pm_utf7_decode("A&-B", out, sizeof out);
	CHECK_STR(out, "A&B");
	/* Two in one run, one past Latin-1 (U+20AC), then plain again. */
	pm_utf7_decode("x&AOkgrADp-y", out, sizeof out);
	CHECK_STR(out, "x\xe9?\xe9y");
	/* A surrogate pair is one '?'. */
	pm_utf7_decode("&2D3eAA-!", out, sizeof out);
	CHECK_STR(out, "?!");
	/* Bad base64 and an unended run. */
	pm_utf7_decode("a&*AOk-b&AOk", out, sizeof out);
	CHECK_STR(out, "a?b\xe9");
	pm_utf7_decode("Caf&AOk-", out, 4);
	CHECK_STR(out, "Caf");
	pm_folders_show("[Gmail]/Sent Mail", PM_BOX_SENT, '/', out, sizeof out);
	CHECK_STR(out, "Sent Mail");
	pm_folders_show("Work/Projects", 0, '/', out, sizeof out);
	CHECK_STR(out, "Work/Projects");
	pm_folders_show("inbox", 0, '/', out, sizeof out);
	CHECK_STR(out, "Inbox");
	pm_folders_show("[Google Mail]/Papierkorb", PM_BOX_TRASH, '/', out, sizeof out);
	CHECK_STR(out, "Papierkorb");
	/* Only Gmail's specials lose their first part. */
	pm_folders_show("INBOX.Trash", PM_BOX_TRASH, '.', out, sizeof out);
	CHECK_STR(out, "INBOX.Trash");
}

/* LIST into the folder list, its order, and the list in its store. */
static void
test_list_folders(int chunk)
{
	pm_imap im;
	pm_folders f, g;
	pm_imap_box b[4];
	char cur[PM_IMAP_BOX], d;
	int n, i;

	store_wipe();
	if (fake_load(&fk, "list-labels.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_list(&im, f.b, PM_FOLDERS_MAX, &f.n, &f.delim) == PM_OK);
		check_done(&fk, __LINE__);
		/* Noselect and the long name left out. */
		CHECK(f.n == 10 && f.delim == '/');
		CHECK(im.specials && strcmp(im.trash, "[Gmail]/Trash") == 0
			&& strcmp(im.allmail, "[Gmail]/All Mail") == 0);
		pm_folders_order(&f);
		{
			static const char *const want[] = { "INBOX", "[Gmail]/Starred",
				"[Gmail]/Sent Mail", "[Gmail]/Drafts", "[Gmail]/All Mail",
				"[Gmail]/Spam", "[Gmail]/Trash", "[Gmail]/Important",
				"Re&AOc-us", "Work/Projects" };

			for (i = 0; i < 10; i ++) {
				CHECK_STR(f.b[i].name, want[i]);
			}
		}
		CHECK(f.b[1].flags == PM_BOX_FLAGGED && f.b[6].flags == PM_BOX_TRASH
			&& f.b[9].flags == 0);
		CHECK(pm_folders_find(&f, "Work/Projects") == 9 && pm_folders_find(&f, "Work") < 0);

		/* Kept with the open folder; a store with nothing reads as INBOX. */
		CHECK(pm_folders_load(&g, cur, "lab1") == PM_OK && g.n == 1);
		CHECK_STR(cur, "INBOX");
		CHECK(pm_folders_save_cur("Work/Projects", "lab1") == PM_OK);
		CHECK(pm_folders_load(&g, cur, "lab1") == PM_OK && g.n == 1);
		CHECK_STR(cur, "Work/Projects");
		CHECK(pm_folders_save(&f, "lab1") == PM_OK);
		memset(&g, 0x55, sizeof g);
		CHECK(pm_folders_load(&g, cur, "lab1") == PM_OK && g.n == 10 && g.delim == '/');
		CHECK_STR(cur, "Work/Projects");
		for (i = 0; i < 10; i ++) {
			CHECK(strcmp(g.b[i].name, f.b[i].name) == 0 && g.b[i].flags == f.b[i].flags);
		}
	}

	/* Room for four: Trash takes Gamma's place, Delta is left out. */
	if (fake_load(&fk, "list-plain.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_list(&im, b, 4, &n, &d) == PM_OK);
		CHECK(n == 4 && d == '.');
		CHECK_STR(b[0].name, "Alpha");
		CHECK_STR(b[1].name, "Beta");
		CHECK_STR(b[2].name, "Deleted");
		CHECK_STR(b[3].name, "INBOX");
		CHECK(b[2].flags == PM_BOX_TRASH);
		CHECK_STR(im.allmail, "");
		CHECK_STR(im.trash, "Deleted");
		CHECK(pm_imap_list(&im, b, 4, &n, &d) == PM_ERR_IMAP_NO);
		check_done(&fk, __LINE__);
	}

	/* No INBOX in the answer: it's added first. */
	f.n = 2;
	strcpy(f.b[0].name, "Zed");
	f.b[0].flags = 0;
	strcpy(f.b[1].name, "Bin");
	f.b[1].flags = PM_BOX_TRASH;
	pm_folders_order(&f);
	CHECK(f.n == 3);
	CHECK_STR(f.b[0].name, "INBOX");
	CHECK_STR(f.b[1].name, "Bin");
	CHECK_STR(f.b[2].name, "Zed");
}

/* Headers uid0 down, n of them, into the current folder. */
static void
fill_folder(pm_cache *c, unsigned long uid0, int n)
{
	pm_imap_hdr h[20];
	int i;

	for (i = 0; i < n; i ++) {
		mk_hdr(&h[i], uid0 - (unsigned long)i, 0);
	}
	CHECK(pm_cache_check_validity(c, 7) == 1);
	CHECK(pm_cache_hdr_add(c, h, n) == PM_OK);
}

/* Folders share the budget: the one opened longest ago gives way first. A full table drops one. */
static void
test_cache_folders(void)
{
	pm_cache c;
	pm_imap_hdr g;
	unsigned long used, budget, base;
	char name[16];
	int i;

	store_wipe();
	CHECK(pm_cache_open(&c, "t8", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	fill_folder(&c, 100, 10);
	CHECK(put_body(&c, 100, 2000, 0) == PM_OK);
	CHECK(pm_cache_folder(&c, "Work") == PM_OK);
	CHECK(pm_cache_count(&c) == 0 && pm_cache_highuid(&c) == 0);
	fill_folder(&c, 50, 10);
	CHECK(put_body(&c, 50, 2000, 0) == PM_OK);
	CHECK(pm_cache_folder(&c, "Re&AOc-us") == PM_OK);
	fill_folder(&c, 20, 5);
	pm_cache_close(&c);

	/* Each folder reads back its own. */
	CHECK(pm_cache_open(&c, "t8", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(pm_cache_count(&c) == 10 && pm_cache_has_body(&c, 100));
	CHECK(pm_cache_hdr(&c, 0, &g) == PM_OK && g.uid == 100);
	CHECK(pm_cache_folder(&c, "Work") == PM_OK);
	CHECK(pm_cache_count(&c) == 10 && pm_cache_has_body(&c, 50) && !pm_cache_has_body(&c, 100));
	CHECK(pm_cache_hdr(&c, 9, &g) == PM_OK && g.uid == 41);
	CHECK(pm_cache_folder(&c, "Re&AOc-us") == PM_OK && pm_cache_count(&c) == 5);
	CHECK(c.meta.nfolders == 3);

	/* Opened in the order INBOX, Work, Re&AOc-us: a smaller budget empties INBOX first. */
	pm_cache_usage(&c, &used, &budget);
	CHECK(pm_cache_set_budget(&c, used - 1500) == PM_OK);
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);
	CHECK(pm_cache_count(&c) == 5);
	CHECK(pm_cache_folder(&c, "Work") == PM_OK);
	CHECK(pm_cache_count(&c) == 10 && pm_cache_has_body(&c, 50));
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(!pm_cache_has_body(&c, 100) && pm_cache_count(&c) == 10);

	/* Now INBOX is newest and Re&AOc-us oldest: it goes, all of it, before Work. */
	pm_cache_usage(&c, &used, &budget);
	CHECK(pm_cache_set_budget(&c, used - 2000) == PM_OK);
	CHECK(pm_cache_count(&c) == 10);
	CHECK(pm_cache_folder(&c, "Re&AOc-us") == PM_OK);
	CHECK(pm_cache_count(&c) == 0 && pm_cache_highuid(&c) == 0);
	CHECK(pm_cache_folder(&c, "Work") == PM_OK);
	CHECK(pm_cache_count(&c) > 0 && !pm_cache_has_body(&c, 50));
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);

	/* New headers in the current folder take room from the others. */
	CHECK(pm_cache_set_budget(&c, PM_CACHE_BUDGET) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	pm_cache_usage(&c, &used, &budget);
	CHECK(pm_cache_set_budget(&c, used + 300) == PM_OK);
	{
		pm_imap_hdr h[10];

		for (i = 0; i < 10; i ++) {
			mk_hdr(&h[i], 200 - (unsigned long)i, 0);
		}
		CHECK(pm_cache_hdr_add(&c, h, 10) == PM_OK);
	}
	CHECK(pm_cache_count(&c) == 20);
	pm_cache_usage(&c, &used, &budget);
	CHECK(used <= budget);
	CHECK(pm_cache_folder(&c, "Work") == PM_OK && pm_cache_count(&c) < 10);

	/* A full table: the one opened longest ago (Re&AOc-us) is dropped. */
	CHECK(pm_cache_set_budget(&c, PM_CACHE_BUDGET) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	pm_cache_usage(&c, &base, &budget);
	for (i = 0; i < PM_CACHE_FOLDERS - 3; i ++) {
		sprintf(name, "L%d", i);
		CHECK(pm_cache_folder(&c, name) == PM_OK);
	}
	CHECK(c.meta.nfolders == PM_CACHE_FOLDERS);
	CHECK(pm_cache_folder(&c, "Last") == PM_OK && c.meta.nfolders == PM_CACHE_FOLDERS);
	for (i = 0; i < (int)c.meta.nfolders; i ++) {
		CHECK(strcmp(c.meta.name[i], "Re&AOc-us") != 0);
	}
	fill_folder(&c, 10, 3);
	/* Work is next: its headers go with it, and the bytes come back. */
	CHECK(pm_cache_folder(&c, "Again") == PM_OK && c.meta.nfolders == PM_CACHE_FOLDERS);
	for (i = 0; i < (int)c.meta.nfolders; i ++) {
		CHECK(strcmp(c.meta.name[i], "Work") != 0);
	}
	CHECK(pm_cache_folder(&c, "Last") == PM_OK && pm_cache_count(&c) == 3);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK && pm_cache_count(&c) == 20);
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "t8", PM_CACHE_BUDGET, 4096) == PM_OK);
	pm_cache_usage(&c, &used, &budget);
	CHECK(c.meta.nfolders == PM_CACHE_FOLDERS);
	pm_cache_close(&c);
	(void)base;
}

/* The queue across folders: each sent from its own, an old pMQ1 store still read. */
static void
test_queue_folders(int chunk)
{
	pm_queue q, q2;
	pm_imap im;
	pm_folders f;
	unsigned char raw[6 + 2 * 34];
	long h;
	int sent;

	store_wipe();
	CHECK(pm_queue_open(&q, "q3") == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "Re&AOc-us", 11, 5) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "Work/Projects", 13, 2) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "[Gmail]/All Mail", 12, 301) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "Re&AOc-us", 11, 6) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "[Gmail]/All Mail", 12, 300) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "Old", 1, 9) == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "A folder name of forty-seven bytes, the longest",
		1, 9) == PM_OK);
	CHECK(pm_queue_open(&q2, "q3") == PM_OK && q2.n == 7);
	CHECK_STR(q2.e[6].folder, "A folder name of forty-seven bytes, the longest");
	q.n --;
	if (fake_load(&fk, "queue-folders.txt", chunk)) {
		fake_imap(&im, &fk);
		CHECK(pm_imap_greeting(&im) == PM_OK);
		CHECK(pm_imap_list(&im, f.b, PM_FOLDERS_MAX, &f.n, &f.delim) == PM_OK);
		CHECK(pm_queue_send_others(&q, &im, NULL, "Work/Projects", &sent) == PM_OK);
		CHECK(sent == 3 && q.n == 2);
		CHECK_STR(q.e[0].folder, "Work/Projects");
		CHECK_STR(q.e[1].folder, "Old");
		CHECK(q.e[1].tries == 1);
		CHECK(pm_imap_select(&im, "Work/Projects") == PM_OK);
		CHECK(pm_queue_send(&q, &im, NULL, "Work/Projects", 0, &sent) == PM_OK);
		CHECK(sent == 1 && q.n == 1 && q.e[0].uid == 9);
		check_done(&fk, __LINE__);
		CHECK(pm_queue_open(&q2, "q3") == PM_OK && q2.n == 1 && q2.e[0].tries == 1);
	}

	/* A queue written before 6b, with 24-byte folder names. */
	memset(raw, 0, sizeof raw);
	memcpy(raw, "pMQ1", 4);
	raw[5] = 2;
	raw[6 + 3] = 104;
	raw[6 + 7] = 7;
	raw[6 + 8] = PM_Q_TRASH;
	strcpy((char *)raw + 6 + 10, "INBOX");
	raw[40 + 3] = 105;
	raw[40 + 7] = 7;
	raw[40 + 8] = PM_Q_SEEN;
	raw[40 + 9] = 2;
	strcpy((char *)raw + 40 + 10, "Twenty-three bytes long");
	h = pm_plat_store_open("q4");
	CHECK(h >= 0 && pm_plat_store_put(h, 0, raw, sizeof raw, NULL, 0) == PM_OK);
	pm_plat_store_close(h);
	CHECK(pm_queue_open(&q, "q4") == PM_OK && q.n == 2);
	CHECK(q.e[0].uid == 104 && q.e[0].uidvalidity == 7 && q.e[0].op == PM_Q_TRASH);
	CHECK_STR(q.e[0].folder, "INBOX");
	CHECK(q.e[1].uid == 105 && q.e[1].tries == 2);
	CHECK_STR(q.e[1].folder, "Twenty-three bytes long");
	/* Written back as pMQ2. */
	CHECK(pm_queue_add(&q, PM_Q_SEEN, "Work/Projects", 13, 1) == PM_OK);
	CHECK(pm_queue_open(&q2, "q4") == PM_OK && q2.n == 3);
	CHECK_STR(q2.e[1].folder, "Twenty-three bytes long");
}

/* Session reuse */

extern unsigned long pm_host_fake_time;
extern int pm_host_link_down;

static const char *sess_next[3];   /* transcripts the next opens serve, in turn */
static int sess_chunk, sess_opens;

/* pm_sess's open on the fake: the next transcript, greeting, login, select. */
static int
sess_open_fake(pm_sess *s)
{
	const char *name;
	int err;

	name = sess_next[sess_opens];
	sess_opens ++;
	if (name == NULL || !fake_load(&fk, name, sess_chunk)) {
		return PM_ERR_CONNECT;
	}
	fake_imap(s->im, &fk);
	s->online = 1;
	err = pm_imap_greeting(s->im);
	if (err == PM_OK) {
		err = pm_imap_login(s->im, "test.user@example.com", "abcd efgh ijkl mnop");
	}
	if (err == PM_OK) {
		err = pm_imap_select(s->im, "INBOX");
	}
	return err;
}

static int sess_closes;

static void
sess_close_fake(pm_sess *s, int logout)
{
	(void)s;
	(void)logout;
	sess_closes ++;
}

static int
op_flags(pm_sess *s, void *arg)
{
	pm_imap_flag f[8];
	unsigned long over;
	int err, n;

	err = pm_imap_flags(s->im, 100, 105, f, 8, &n, &over);
	if (err == PM_OK) {
		*(int *)arg = n;
	}
	return err;
}

static int
op_seen(pm_sess *s, void *arg)
{
	(void)arg;
	return pm_imap_seen(s->im, 105);
}

static void
sess_start(pm_sess *s, pm_imap *im, int chunk, const char *a, const char *b)
{
	sess_next[0] = a;
	sess_next[1] = b;
	sess_next[2] = NULL;
	sess_opens = sess_closes = 0;
	sess_chunk = chunk;
	pm_sess_init(s, im, sess_open_fake, sess_close_fake, NULL);
}

static void
test_sess(int chunk)
{
	pm_sess s;
	pm_imap im;
	int n, err;

	CHECK(pm_sess_dropped(PM_ERR_CLOSED) && pm_sess_dropped(PM_ERR_H_RESET)
		&& pm_sess_dropped(PM_ERR_IMAP_BYE) && !pm_sess_dropped(PM_ERR_IMAP_NO)
		&& !pm_sess_dropped(PM_ERR_LOGIN) && !pm_sess_dropped(PM_ERR_CANCEL));

	/* Idle and gone: NOOP finds it closed, a new session does the fetch. */
	sess_start(&s, &im, chunk, "sess-idle.txt", "sess-open.txt");
	CHECK(pm_sess_run(&s, op_seen, NULL, 1) == PM_OK);
	CHECK(s.online && s.fresh && sess_opens == 1 && s.noops == 0);
	s.idle_ms = 0;   /* anything is idle long enough */
	n = 0;
	CHECK(pm_sess_run(&s, op_flags, &n, 1) == PM_OK);
	CHECK(n == 3 && s.noops == 1 && s.reopens == 1 && s.retries == 0);
	CHECK(s.why == PM_SESS_IDLE && s.fresh && !s.in_open && sess_closes == 1);
	check_done(&fk, __LINE__);

	/* Asleep since last used: closed with no NOOP, a new session does the fetch. */
	pm_host_fake_time = 1000000UL;
	sess_start(&s, &im, chunk, "sess-slept.txt", "sess-open.txt");
	CHECK(pm_sess_run(&s, op_seen, NULL, 1) == PM_OK && s.last_sec == 1000000UL);
	check_done(&fk, __LINE__);
	pm_host_fake_time += 3600UL;
	n = 0;
	CHECK(pm_sess_run(&s, op_flags, &n, 1) == PM_OK);
	CHECK(n == 3 && s.noops == 0 && s.reopens == 1 && s.retries == 0);
	CHECK(s.why == PM_SESS_SLEPT && s.fresh && sess_closes == 1 && sess_opens == 2);
	check_done(&fk, __LINE__);
	/* A few seconds of drift, or the clock set back: no sleep, no I/O. */
	pm_host_fake_time += PM_SESS_SLEPT_S;
	CHECK(pm_sess_ready(&s) == PM_OK && s.why == PM_SESS_NEW && sess_opens == 2);
	pm_host_fake_time -= 7200UL;
	CHECK(pm_sess_ready(&s) == PM_OK && s.why == PM_SESS_NEW && sess_opens == 2);
	pm_host_fake_time = 0;

	/* The link went down while idle: closed with no NOOP, a new session does the fetch. */
	sess_start(&s, &im, chunk, "sess-slept.txt", "sess-open.txt");
	CHECK(pm_sess_run(&s, op_seen, NULL, 1) == PM_OK);
	check_done(&fk, __LINE__);
	pm_host_link_down = 1;
	n = 0;
	CHECK(pm_sess_run(&s, op_flags, &n, 1) == PM_OK);
	pm_host_link_down = 0;
	CHECK(n == 3 && s.noops == 0 && s.reopens == 1 && s.retries == 0);
	CHECK(s.why == PM_SESS_LINK && s.fresh && sess_closes == 1 && sess_opens == 2);
	check_done(&fk, __LINE__);

	/* Idle past the server's limit: BYE to the NOOP. */
	sess_start(&s, &im, chunk, "sess-idle-bye.txt", "sess-open.txt");
	CHECK(pm_sess_ready(&s) == PM_OK && sess_opens == 1);
	s.idle_ms = 0;
	CHECK(pm_sess_run(&s, op_flags, &n, 1) == PM_OK);
	CHECK(s.why == PM_SESS_IDLE && sess_opens == 2 && n == 3);
	check_done(&fk, __LINE__);

	/* Idle but still there: NOOP and on with the same session. */
	sess_start(&s, &im, chunk, "sess-noop.txt", NULL);
	CHECK(pm_sess_ready(&s) == PM_OK);
	s.idle_ms = 0;
	CHECK(pm_sess_run(&s, op_flags, &n, 1) == PM_OK);
	CHECK(n == 1 && s.noops == 1 && s.reopens == 0 && !s.fresh && sess_opens == 1);
	CHECK(im.exists == 4);
	check_done(&fk, __LINE__);

	/* Not idle: no NOOP. Dropped mid-fetch on a session already open: once more on a new one. */
	sess_start(&s, &im, chunk, "sess-drop.txt", "sess-open.txt");
	CHECK(pm_sess_run(&s, op_seen, NULL, 1) == PM_OK);
	n = 0;
	CHECK(pm_sess_run(&s, op_flags, &n, 1) == PM_OK);
	CHECK(n == 3 && s.noops == 0 && s.retries == 1 && s.why == PM_SESS_DROPPED);
	CHECK(sess_opens == 2 && sess_closes == 1 && s.online);
	check_done(&fk, __LINE__);

	/* The same drop on an op that isn't safe to repeat: the error, closed. */
	sess_start(&s, &im, chunk, "sess-drop.txt", "sess-open.txt");
	CHECK(pm_sess_run(&s, op_seen, NULL, 1) == PM_OK);
	err = pm_sess_run(&s, op_flags, &n, 0);
	CHECK(pm_sess_dropped(err) && s.retries == 0 && !s.online && sess_opens == 1);

	/* A session just opened that drops: no second try either. */
	sess_start(&s, &im, chunk, "sess-drop-new.txt", "sess-open.txt");
	err = pm_sess_run(&s, op_flags, &n, 1);
	CHECK(pm_sess_dropped(err) && s.retries == 0 && !s.online && sess_opens == 1);

	/* Opening fails: its error, marked as open's. */
	sess_start(&s, &im, chunk, "sess-login-no.txt", NULL);
	err = pm_sess_run(&s, op_flags, &n, 1);
	CHECK(err == PM_ERR_LOGIN && s.in_open);
	/* And a reopen that fails after a drop says so too. */
	sess_start(&s, &im, chunk, "sess-drop.txt", NULL);
	CHECK(pm_sess_run(&s, op_seen, NULL, 1) == PM_OK);
	err = pm_sess_run(&s, op_flags, &n, 1);
	CHECK(err == PM_ERR_CONNECT && s.in_open && s.retries == 1);
}

/* Low storage */

extern unsigned long pm_posix_store_cap;

static void
test_store_full(void)
{
	pm_cache c;
	pm_queue q;
	pm_imap_hdr h[10];
	unsigned long used, budget;
	int i, nb;

	/* Storage full: the cache drops the bodies opened longest ago and writes it. */
	store_wipe();
	CHECK(pm_cache_open(&c, "full", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	for (i = 0; i < 10; i ++) {
		mk_hdr(&h[i], 200 - (unsigned long)i, 0);
	}
	CHECK(pm_cache_hdr_add(&c, h, 10) == PM_OK);
	for (i = 0; i < 5; i ++) {
		CHECK(put_body(&c, 200 - (unsigned long)i, 3000, 0) == PM_OK);
	}
	pm_cache_usage(&c, &used, &budget);
	/* Room for what's there and 1000 bytes more. */
	pm_posix_store_cap = used + 1000;
	CHECK(put_body(&c, 195, 3000, 0) == PM_OK);
	nb = pm_cache_body_count(&c);
	CHECK(nb < 6 && pm_cache_has_body(&c, 195) && !pm_cache_has_body(&c, 200));
	CHECK(pm_cache_count(&c) == 10);
	/* A new header the same way. */
	mk_hdr(&h[0], 300, 0);
	CHECK(pm_cache_hdr_add(&c, h, 1) == PM_OK && pm_cache_count(&c) == 11);
	/* With nothing to drop that's enough, the write fails and the cache is still readable. */
	pm_posix_store_cap = 1;
	CHECK(put_body(&c, 194, 3000, 0) == PM_ERR_STORE);
	CHECK(pm_cache_count(&c) >= 0 && !pm_cache_has_body(&c, 194));
	pm_posix_store_cap = 0;
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "full", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	CHECK(put_body(&c, 194, 3000, 0) == PM_OK && pm_cache_has_body(&c, 194));

	/* pm_cache_squeeze for the queue and drafts: frees what's asked. */
	pm_cache_usage(&c, &used, &budget);
	CHECK(pm_cache_squeeze(&c, 1000) == PM_OK);
	{
		unsigned long after;

		pm_cache_usage(&c, &after, &budget);
		CHECK(after + 1000 <= used);
	}

	/* The test switch: writes that need room fail after N. */
	pm_plat_fail_after = 0;
	CHECK(put_body(&c, 190, 3000, 0) == PM_ERR_STORE);
	pm_plat_fail_after = -1;
	CHECK(put_body(&c, 190, 3000, 0) == PM_OK);
	pm_cache_close(&c);

	/* A queue write that fails leaves the queue as it was, in memory and stored. */
	CHECK(pm_queue_open(&q, "fullq") == PM_OK);
	CHECK(pm_queue_add(&q, PM_Q_TRASH, "INBOX", 7, 104) == PM_OK);
	pm_plat_fail_after = 0;
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "INBOX", 7, 103) == PM_ERR_STORE);
	pm_plat_fail_after = -1;
	CHECK(q.n == 1);
	CHECK(pm_queue_open(&q, "fullq") == PM_OK && q.n == 1 && q.e[0].uid == 104);
	CHECK(pm_queue_add(&q, PM_Q_ARCHIVE, "INBOX", 7, 103) == PM_OK && q.n == 2);

	/* A new folder when full: the others give way. */
	CHECK(pm_cache_open(&c, "full", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK);
	pm_cache_usage(&c, &used, &budget);
	for (i = 0; i < 4; i ++) {
		CHECK(put_body(&c, 200 - (unsigned long)i, 3000, 0) == PM_OK);
	}
	pm_cache_usage(&c, &used, &budget);
	pm_posix_store_cap = used + 100;
	CHECK(pm_cache_folder(&c, "Work") == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK && pm_cache_body_count(&c) < 5);
	pm_posix_store_cap = 0;

	/* Squeezed empty, the current folder is fetched again from scratch. */
	CHECK(pm_cache_highuid(&c) != 0);
	pm_cache_squeeze(&c, 100000000UL);
	CHECK(pm_cache_count(&c) == 0 && pm_cache_highuid(&c) == 0);
	pm_cache_close(&c);
	CHECK(pm_cache_open(&c, "full", PM_CACHE_BUDGET, 4096) == PM_OK);
	CHECK(pm_cache_folder(&c, "INBOX") == PM_OK && pm_cache_highuid(&c) == 0);
	pm_cache_close(&c);
}

int
main(void)
{
	int chunk;

	test_mime_words();
	test_mime_from();
	test_mime_date();
	test_mime_qp_b64();
	test_mime_text();
	test_mime_html();
	test_hdrscan();
	test_quote();
	test_utf7();
	for (chunk = 0; chunk <= 7; chunk += 7) {
		test_list_folders(chunk);
		test_gmail_list(chunk);
		test_logins(chunk);
		test_list_flags(chunk);
		test_body_quoted_long(chunk);
		test_imap_limits(chunk);
		test_bodies(chunk);
		test_body_cap(chunk);
	}
	test_greeting_bye();
	test_cache_headers();
	test_cache_bodies();
	test_cache_corrupt();
	test_cache_replace();
	test_cache_small_buf();
	test_cache_trim_corrupt();
	test_cache_cap_body();
	test_cache_budget();
	test_cache_env();
	test_cache_folders();
	test_cache_dir_v1();
	test_reply();
	for (chunk = 0; chunk <= 7; chunk += 7) {
		test_cache_sync(chunk);
		test_move(chunk);
		test_move_other(chunk);
		test_queue(chunk);
		test_queue_unseen(chunk);
		test_queue_other(chunk);
		test_queue_label(chunk);
		test_queue_folders(chunk);
		test_sess(chunk);
	}
	test_store_full();
	printf("sizes: pm_cache %u, pm_queue %u, ", (unsigned)sizeof(pm_cache),
		(unsigned)sizeof(pm_queue));
	printf("pm_imap %u, pm_imap_msg %u, pm_imap_body %u, pm_imap_hdr %u, pm_imap_env %u\n",
		(unsigned)sizeof(pm_imap), (unsigned)sizeof(pm_imap_msg),
		(unsigned)sizeof(pm_imap_body), (unsigned)sizeof(pm_imap_hdr),
		(unsigned)sizeof(pm_imap_env));
	if (failures != 0) {
		printf("%d failed\n", failures);
		return 1;
	}
	printf("all imap tests passed\n");
	return 0;
}
