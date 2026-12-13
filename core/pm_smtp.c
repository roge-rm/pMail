#include <string.h>

#include "pm_plat.h"
#include "pm_smtp.h"
#ifndef PM_NO_DIRECT_TLS
#include "pm_rand.h"
#endif

/* Longest header line before folding, and quoted-printable line. */
#define HDR_FOLD  76
#define QP_LINE   76

void
pm_smtp_init(pm_smtp *sm, const pm_imap_io *io)
{
	memset(sm, 0, sizeof *sm);
	sm->io = *io;
	sm->bol = 1;
}

static void
copy_cut(char *dst, const char *src, unsigned long n, unsigned long max)
{
	if (n + 1 > max) {
		n = max - 1;
	}
	memcpy(dst, src, n);
	dst[n] = 0;
}

static int
is_sp(int c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* strchr, which Palm's libc doesn't have. */
static const char *
find_c(const char *s, int c)
{
	for (; *s != 0; s ++) {
		if (*s == c) {
			return s;
		}
	}
	return NULL;
}

static const char hexd[] = "0123456789ABCDEF";

/* Writing */

static void
wflush(pm_smtp *sm)
{
	int err;

	if (sm->err != PM_OK || sm->wlen == 0) {
		return;
	}
	err = sm->io.write(sm->io.ctx, sm->wbuf, sm->wlen);
	sm->wlen = 0;
	if (err != PM_OK) {
		sm->err = err;
	}
}

/* One byte out; in the message a '.' starting a line is doubled. */
static void
putb(pm_smtp *sm, int c)
{
	if (sm->data && sm->bol && c == '.') {
		if (sm->wlen >= sizeof sm->wbuf) {
			wflush(sm);
		}
		sm->wbuf[sm->wlen ++] = '.';
	}
	if (sm->wlen >= sizeof sm->wbuf) {
		wflush(sm);
	}
	sm->wbuf[sm->wlen ++] = (unsigned char)c;
	sm->bol = c == '\n';
}

static void
putn(pm_smtp *sm, const char *s, unsigned long n)
{
	unsigned long i;

	for (i = 0; i < n; i ++) {
		putb(sm, (unsigned char)s[i]);
	}
}

static void
puts_(pm_smtp *sm, const char *s)
{
	putn(sm, s, strlen(s));
}

/* Reading */

static int
fill(pm_smtp *sm)
{
	long r;

	if (sm->err != PM_OK) {
		return sm->err;
	}
	r = sm->io.read(sm->io.ctx, sm->rbuf, sizeof sm->rbuf);
	if (r <= 0) {
		sm->err = r < 0 ? (int)r : PM_ERR_LOST;
		return sm->err;
	}
	sm->rpos = 0;
	sm->rlen = (unsigned)r;
	return PM_OK;
}

/* One line into sm->line, CR LF dropped, cut to fit. */
static int
read_line(pm_smtp *sm)
{
	unsigned long n;
	int c, err;

	n = 0;
	for (;;) {
		if (sm->rpos >= sm->rlen) {
			err = fill(sm);
			if (err != PM_OK) {
				return err;
			}
		}
		c = sm->rbuf[sm->rpos ++];
		if (c == '\n') {
			break;
		}
		if (n + 1 < sizeof sm->line) {
			sm->line[n ++] = (char)c;
		}
	}
	if (n > 0 && sm->line[n - 1] == '\r') {
		n --;
	}
	sm->line[n] = 0;
	return PM_OK;
}

static int
word_is(const char *s, unsigned long n, const char *w)
{
	unsigned long i;
	int a, b;

	for (i = 0; i < n; i ++) {
		a = (unsigned char)s[i];
		b = (unsigned char)w[i];
		if (b == 0) {
			return 0;
		}
		if (a >= 'a' && a <= 'z') {
			a -= 32;
		}
		if (a != b) {
			return 0;
		}
	}
	return w[n] == 0;
}

/* An EHLO line's keyword and parameters. */
static void
ehlo_line(pm_smtp *sm, const char *s)
{
	unsigned long n;
	int auth;

	auth = 0;
	for (;;) {
		while (*s == ' ') {
			s ++;
		}
		if (*s == 0) {
			break;
		}
		for (n = 0; s[n] != 0 && s[n] != ' ' && s[n] != '='; n ++) {
		}
		if (auth == 0) {
			if (word_is(s, n, "AUTH")) {
				auth = 1;
			} else if (word_is(s, n, "8BITMIME")) {
				sm->caps |= PM_SMTP_8BITMIME;
			} else if (word_is(s, n, "PIPELINING")) {
				sm->caps |= PM_SMTP_PIPELINING;
			}
			if (!auth) {
				return;
			}
		} else if (word_is(s, n, "PLAIN")) {
			sm->caps |= PM_SMTP_AUTHPLAIN;
		}
		s += n;
		if (*s == '=') {
			s ++;
		}
	}
}

/* Add a reply line's text to sm->text, with its status code taken off. */
static void
add_text(pm_smtp *sm, const char *s, int first)
{
	unsigned long n, i;
	int c;

	while (*s == ' ') {
		s ++;
	}
	/* Enhanced status code: digit.digits.digits */
	if (s[0] >= '2' && s[0] <= '5' && s[1] == '.') {
		for (i = 2; (s[i] >= '0' && s[i] <= '9') || s[i] == '.'; i ++) {
		}
		if (s[i] == ' ' || s[i] == 0) {
			if (first) {
				copy_cut(sm->code, s, i, sizeof sm->code);
			}
			s += i;
			while (*s == ' ') {
				s ++;
			}
		}
	}
	n = strlen(sm->text);
	if (n > 0 && *s != 0 && n + 1 < sizeof sm->text) {
		sm->text[n ++] = ' ';
	}
	/* Control bytes as spaces, runs of spaces as one. */
	for (; *s != 0 && n + 1 < sizeof sm->text; s ++) {
		c = (unsigned char)*s < 0x20 ? ' ' : *s;
		if (c != ' ' || (n > 0 && sm->text[n - 1] != ' ')) {
			sm->text[n ++] = (char)c;
		}
	}
	sm->text[n] = 0;
}

/*
 * Read a reply, all its lines (NNN-text ... NNN text). Returns the code,
 * or an error.
 */
static int
reply(pm_smtp *sm, int ehlo)
{
	int err, code, first;
	const char *s;

	sm->text[0] = 0;
	sm->code[0] = 0;
	first = 1;
	for (;;) {
		err = read_line(sm);
		if (err != PM_OK) {
			return err;
		}
		s = sm->line;
		if (s[0] < '1' || s[0] > '5' || s[1] < '0' || s[1] > '9'
			|| s[2] < '0' || s[2] > '9'
			|| (s[3] != ' ' && s[3] != '-' && s[3] != 0))
		{
			return sm->err = PM_ERR_PROTO;
		}
		code = (s[0] - '0') * 100 + (s[1] - '0') * 10 + (s[2] - '0');
		if (first) {
			sm->reply = code;
		}
		if (ehlo && !first) {
			ehlo_line(sm, s + 4);
		} else {
			add_text(sm, s[3] != 0 ? s + 4 : s + 3, first);
		}
		first = 0;
		if (s[3] != '-') {
			return sm->reply;
		}
	}
}

/*
 * Read a reply and check its class against want (2 or 3). A 4xx is
 * PM_ERR_SMTP_TEMP, a 5xx err5, anything else PM_ERR_PROTO.
 */
static int
expect(pm_smtp *sm, int want, int ehlo, int err5)
{
	int r;

	r = reply(sm, ehlo);
	if (r < 0) {
		return r;
	}
	if (r / 100 == want) {
		return PM_OK;
	}
	if (r / 100 == 4) {
		return PM_ERR_SMTP_TEMP;
	}
	if (r / 100 == 5) {
		return err5;
	}
	return sm->err = PM_ERR_PROTO;
}

/* Send what's in the write buffer as a command line, and wipe it. */
static int
command(pm_smtp *sm)
{
	int err;

	putb(sm, '\r');
	putb(sm, '\n');
	wflush(sm);
	memset(sm->wbuf, 0, sizeof sm->wbuf);
	if (sm->err == PM_OK) {
		err = sm->io.flush(sm->io.ctx);
		if (err != PM_OK) {
			sm->err = err;
		}
	}
	return sm->err;
}

int
pm_smtp_greeting(pm_smtp *sm)
{
	return expect(sm, 2, 0, PM_ERR_SMTP_NO);
}

int
pm_smtp_login(pm_smtp *sm, const char *user, const char *pass)
{
	unsigned char raw[2 * PM_IMAP_USER_MAX + 2];
	char b64[(sizeof raw + 2) / 3 * 4 + 1];
	unsigned long nu, np;
	int err;

	nu = strlen(user);
	np = strlen(pass);
	if (nu > PM_IMAP_USER_MAX || np > PM_IMAP_USER_MAX) {
		return PM_ERR_PARAM;
	}
	if (sm->err != PM_OK) {
		return sm->err;
	}
	puts_(sm, "EHLO [127.0.0.1]");
	err = command(sm);
	if (err == PM_OK) {
		err = expect(sm, 2, 1, PM_ERR_SMTP_NO);
	}
	if (err != PM_OK) {
		return err;
	}
	sm->caps |= PM_SMTP_EHLO;
	if (!(sm->caps & PM_SMTP_AUTHPLAIN)) {
		return PM_ERR_NOAUTH;
	}

	raw[0] = 0;
	memcpy(raw + 1, user, nu);
	raw[nu + 1] = 0;
	memcpy(raw + nu + 2, pass, np);
	pm_mime_b64_encode(raw, nu + np + 2, b64, sizeof b64);
	memset(raw, 0, sizeof raw);
	puts_(sm, "AUTH PLAIN ");
	puts_(sm, b64);
	memset(b64, 0, sizeof b64);
	err = command(sm);
	if (err != PM_OK) {
		return err;
	}
	err = expect(sm, 2, 0, PM_ERR_LOGIN);
	if (err == PM_ERR_LOGIN && sm->reply == 504) {
		err = PM_ERR_NOAUTH;
	}
	return err;
}

int
pm_smtp_quit(pm_smtp *sm)
{
	int err;

	if (sm->err != PM_OK) {
		return sm->err;
	}
	puts_(sm, "QUIT");
	err = command(sm);
	if (err == PM_OK) {
		err = expect(sm, 2, 0, PM_ERR_SMTP_NO);
	}
	return err;
}

/* Addresses */

/* A bare address: one @, something on each side, no spaces or specials. */
static int
addr_ok(const char *s)
{
	unsigned long n, at;
	int c;

	if (find_c(s, '@') == NULL) {
		return PM_ERR_NOAT;
	}
	at = 0;
	for (n = 0; s[n] != 0; n ++) {
		c = (unsigned char)s[n];
		if (c <= 0x20 || c >= 0x7f || c == '<' || c == '>' || c == ','
			|| c == ';' || c == '"' || c == '(' || c == ')' || c == '\\'
			|| (c == '@' && (at != 0 || n == 0)))
		{
			return PM_ERR_ADDR;
		}
		if (c == '@') {
			at = n;
		}
	}
	if (n > 254 || at + 1 >= n) {
		return PM_ERR_ADDR;
	}
	return PM_OK;
}

/* Trim spaces off both ends of s[a..b). */
static void
trim(const char *s, unsigned long *a, unsigned long *b)
{
	while (*a < *b && is_sp((unsigned char)s[*a])) {
		(*a) ++;
	}
	while (*b > *a && is_sp((unsigned char)s[*b - 1])) {
		(*b) --;
	}
}

int
pm_smtp_addr_next(const char **p, pm_smtp_addr *a)
{
	const char *s;
	unsigned long e, i, lt, gt, na, nb, n;
	int q, ang, err;

	s = *p;
	while (*s == ',' || *s == ';' || is_sp((unsigned char)*s)) {
		s ++;
	}
	a->name[0] = 0;
	a->addr[0] = 0;
	if (*s == 0) {
		*p = s;
		return 0;
	}
	/* The piece up to a comma or semicolon outside quotes and <>. */
	q = 0;
	ang = 0;
	lt = gt = (unsigned long)-1;
	for (e = 0; s[e] != 0; e ++) {
		if (q) {
			if (s[e] == '\\' && s[e + 1] != 0) {
				e ++;
			} else if (s[e] == '"') {
				q = 0;
			}
		} else if (s[e] == '"') {
			q = 1;
		} else if (s[e] == '<' && !ang) {
			ang = 1;
			if (lt == (unsigned long)-1) {
				lt = e;
			}
		} else if (s[e] == '>' && ang) {
			ang = 0;
			if (gt == (unsigned long)-1) {
				gt = e;
			}
		} else if ((s[e] == ',' || s[e] == ';') && !ang) {
			break;
		}
	}
	*p = s + e;

	if (lt == (unsigned long)-1) {
		/* a@b on its own */
		na = 0;
		nb = e;
		trim(s, &na, &nb);
		copy_cut(a->addr, s + na, nb - na, sizeof a->addr);
		err = nb - na >= sizeof a->addr ? PM_ERR_ADDR : addr_ok(a->addr);
		return err == PM_OK ? 1 : err;
	}
	if (gt == (unsigned long)-1) {
		na = 0;
		nb = e;
		trim(s, &na, &nb);
		copy_cut(a->addr, s + na, nb - na, sizeof a->addr);
		return PM_ERR_ADDR;
	}
	/* Name <a@b> */
	na = lt + 1;
	nb = gt;
	trim(s, &na, &nb);
	copy_cut(a->addr, s + na, nb - na, sizeof a->addr);
	if (nb - na >= sizeof a->addr || addr_ok(a->addr) != PM_OK) {
		err = nb - na >= sizeof a->addr ? PM_ERR_ADDR : addr_ok(a->addr);
		return err;
	}
	na = 0;
	nb = lt;
	trim(s, &na, &nb);
	if (nb - na >= 2 && s[na] == '"' && s[nb - 1] == '"') {
		na ++;
		nb --;
	}
	n = 0;
	for (i = na; i < nb && n + 1 < sizeof a->name; i ++) {
		if (s[i] == '\\' && i + 1 < nb) {
			i ++;
		} else if (s[i] == '"') {
			continue;
		}
		a->name[n ++] = (char)((unsigned char)s[i] < 0x20 ? ' ' : s[i]);
	}
	a->name[n] = 0;
	return 1;
}

int
pm_smtp_addr_check(const char *list, int *count, char *bad)
{
	pm_smtp_addr a;
	int r;

	*count = 0;
	bad[0] = 0;
	if (list == NULL) {
		return PM_OK;
	}
	while ((r = pm_smtp_addr_next(&list, &a)) == 1) {
		(*count) ++;
	}
	if (r < 0) {
		copy_cut(bad, a.addr, strlen(a.addr), PM_SMTP_ADDR);
		return r;
	}
	return PM_OK;
}

/* Headers */

static void
hdr_start(pm_smtp *sm, const char *name)
{
	puts_(sm, name);
	putb(sm, ':');
	sm->col = (int)strlen(name) + 1;
	sm->hw = 0;
}

/*
 * A space, or a fold (CR LF and a space) instead if a word of n bytes
 * would make the line too long. Never folds before the first word or
 * an empty one, as a folded line can't be all white space.
 */
static void
hdr_sep(pm_smtp *sm, unsigned long n)
{
	if (n > 0 && sm->hw && sm->col + 1 + (long)n > HDR_FOLD) {
		puts_(sm, "\r\n ");
		sm->col = 1;
	} else {
		putb(sm, ' ');
		sm->col ++;
	}
	sm->col += (int)n;
	sm->hw = 1;
}

static void
hdr_word(pm_smtp *sm, const char *w, unsigned long n)
{
	hdr_sep(sm, n);
	putn(sm, w, n);
}

static void
hdr_end(pm_smtp *sm)
{
	puts_(sm, "\r\n");
}

/* Words split on single spaces, so runs of spaces come back the same. */
static void
hdr_text(pm_smtp *sm, const char *s)
{
	unsigned long n;

	for (;;) {
		for (n = 0; s[n] != 0 && s[n] != ' '; n ++) {
		}
		hdr_word(sm, s, n);
		if (s[n] == 0) {
			break;
		}
		s += n + 1;
	}
}

/* Words split on any white space, which is dropped, and 8-bit bytes left out. */
static void
hdr_ids(pm_smtp *sm, const char *s)
{
	unsigned long n, e, i;

	for (;;) {
		while (*s != 0 && (unsigned char)*s <= 0x20) {
			s ++;
		}
		if (*s == 0) {
			break;
		}
		n = 0;
		for (e = 0; (unsigned char)s[e] > 0x20; e ++) {
			n += (unsigned char)s[e] < 0x7f;
		}
		hdr_sep(sm, n);
		for (i = 0; i < e; i ++) {
			if ((unsigned char)s[i] < 0x7f) {
				putb(sm, (unsigned char)s[i]);
			}
		}
		s += e;
	}
}

/* Has to go as an encoded word: 8-bit or control bytes, "=?", or a run too long to fold. */
static int
needs_ew(const char *s)
{
	unsigned long run;
	int c;

	run = 0;
	for (; *s != 0; s ++) {
		c = (unsigned char)*s;
		if (c < 0x20 || c >= 0x7f || (c == '=' && s[1] == '?')) {
			return 1;
		}
		run = c == ' ' ? 0 : run + 1;
		if (run > 900) {
			return 1;
		}
	}
	return 0;
}

/*
 * RFC 2047 Q words in ISO-8859-1, each 75 bytes at most. The first is
 * cut to fit the rest of the line, or folds to its own line if little
 * room is left, so no line goes past 76.
 */
static void
hdr_ew(pm_smtp *sm, const char *s)
{
	char w[76];
	unsigned long n, max;
	int c, lit;

	max = 75;
	if (HDR_FOLD - sm->col - 1 < 30) {
		sm->hw = 1;
	} else if (HDR_FOLD - sm->col - 1 < 75) {
		max = (unsigned long)(HDR_FOLD - sm->col - 1);
	}
	n = 0;
	while (*s != 0) {
		if (n == 0) {
			memcpy(w, "=?ISO-8859-1?Q?", 15);
			n = 15;
		}
		c = (unsigned char)*s ++;
		lit = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			|| (c >= '0' && c <= '9') || c == '!' || c == '*' || c == '+'
			|| c == '-' || c == '/' || c == ' ';
		if (lit) {
			w[n ++] = (char)(c == ' ' ? '_' : c);
		} else {
			w[n ++] = '=';
			w[n ++] = hexd[c >> 4];
			w[n ++] = hexd[c & 15];
		}
		if (n + 3 + 2 > max || *s == 0) {
			w[n ++] = '?';
			w[n ++] = '=';
			hdr_word(sm, w, n);
			n = 0;
			max = 75;
		}
	}
}

/* A display name: as is, quoted if it has specials, or encoded words. */
static void
hdr_name(pm_smtp *sm, const char *s)
{
	char w[2 * PM_SMTP_NAME + 3];
	const char *p;
	unsigned long n;
	int quote;

	if (needs_ew(s)) {
		hdr_ew(sm, s);
		return;
	}
	quote = 0;
	for (p = s; *p != 0; p ++) {
		if (find_c("()<>[]:;@\\,.\"", *p) != NULL) {
			quote = 1;
		}
	}
	if (!quote) {
		hdr_ids(sm, s);
		return;
	}
	n = 0;
	w[n ++] = '"';
	for (p = s; *p != 0 && n + 3 < sizeof w; p ++) {
		if (*p == '"' || *p == '\\') {
			w[n ++] = '\\';
		}
		w[n ++] = *p;
	}
	w[n ++] = '"';
	hdr_word(sm, w, n);
}

static void
hdr_addr(pm_smtp *sm, const pm_smtp_addr *a)
{
	char w[PM_SMTP_ADDR + 2];
	unsigned long n;

	n = strlen(a->addr);
	if (a->name[0] == 0) {
		hdr_word(sm, a->addr, n);
		return;
	}
	hdr_name(sm, a->name);
	w[0] = '<';
	memcpy(w + 1, a->addr, n);
	w[n + 1] = '>';
	hdr_word(sm, w, n + 2);
}

/* A header with the addresses of a typed list (already checked). */
static void
hdr_list(pm_smtp *sm, const char *name, const char *list)
{
	int first;

	hdr_start(sm, name);
	first = 1;
	while (pm_smtp_addr_next(&list, &sm->a) == 1) {
		if (!first) {
			putb(sm, ',');
			sm->col ++;
		}
		hdr_addr(sm, &sm->a);
		first = 0;
	}
	hdr_end(sm);
}

static int
put_num(char *out, unsigned long v, int width)
{
	int i;

	for (i = width - 1; i >= 0; i --) {
		out[i] = (char)('0' + v % 10);
		v /= 10;
	}
	return width;
}

/* "Sat, 12 Dec 2026 09:54:55 -0500" (31 bytes and a NUL). */
static void
date_str(unsigned long when, long tz, char *out)
{
	static const char days[] = "ThuFriSatSunMonTueWed";
	static const char mons[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	long t, z, era, doe, yoe, doy, mp, d, m, y, secs, a;
	int n;

	t = (long)when + tz * 60;
	if (t < 0) {
		t = 0;
	}
	z = t / 86400;
	secs = t % 86400;
	memcpy(out, days + (z % 7) * 3, 3);
	out[3] = ',';
	out[4] = ' ';
	/* Civil date from days since 1970 (Howard Hinnant's method). */
	z += 719468;
	era = z / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	y = yoe + era * 400;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	d = doy - (153 * mp + 2) / 5 + 1;
	m = mp < 10 ? mp + 3 : mp - 9;
	if (m <= 2) {
		y ++;
	}
	n = 5;
	n += put_num(out + n, (unsigned long)d, d < 10 ? 1 : 2);
	out[n ++] = ' ';
	memcpy(out + n, mons + (m - 1) * 3, 3);
	n += 3;
	out[n ++] = ' ';
	n += put_num(out + n, (unsigned long)y, 4);
	out[n ++] = ' ';
	n += put_num(out + n, (unsigned long)(secs / 3600), 2);
	out[n ++] = ':';
	n += put_num(out + n, (unsigned long)(secs / 60 % 60), 2);
	out[n ++] = ':';
	n += put_num(out + n, (unsigned long)(secs % 60), 2);
	out[n ++] = ' ';
	a = tz < 0 ? -tz : tz;
	out[n ++] = tz < 0 ? '-' : '+';
	n += put_num(out + n, (unsigned long)(a / 60 % 100), 2);
	n += put_num(out + n, (unsigned long)(a % 60), 2);
	out[n] = 0;
}


/* "<hex time.hex random@domain>" into sm->msgid. */
static void
make_msgid(pm_smtp *sm, const pm_smtp_msg *m, unsigned long when)
{
	unsigned char r[8];
	unsigned long n, i;
	const char *dom;

#ifndef PM_NO_DIRECT_TLS
	if (m->rnd != NULL) {
		pm_rand_bytes(m->rnd, r, sizeof r);
	} else
#endif
	{
		memset(r, 0, sizeof r);
		pm_plat_entropy(r, sizeof r);
		n = pm_plat_msec();
		r[0] ^= (unsigned char)n;
		r[1] ^= (unsigned char)(n >> 8);
		r[2] ^= (unsigned char)(n >> 16);
	}
	n = 0;
	sm->msgid[n ++] = '<';
	for (i = 0; i < 8; i ++) {
		sm->msgid[n ++] = (char)(hexd[(when >> (28 - 4 * i)) & 15] | 0x20);
	}
	sm->msgid[n ++] = '.';
	for (i = 0; i < sizeof r; i ++) {
		sm->msgid[n ++] = (char)(hexd[r[i] >> 4] | 0x20);
		sm->msgid[n ++] = (char)(hexd[r[i] & 15] | 0x20);
	}
	memset(r, 0, sizeof r);
	sm->msgid[n ++] = '@';
	dom = find_c(m->from, '@') + 1;   /* from is checked to have one */
	for (; *dom != 0 && n + 2 < sizeof sm->msgid; dom ++) {
		sm->msgid[n ++] = *dom;
	}
	sm->msgid[n ++] = '>';
	sm->msgid[n] = 0;
}

static void
write_headers(pm_smtp *sm, const pm_smtp_msg *m, int ncc)
{
	char date[40];
	unsigned long when;

	when = m->when != 0 ? m->when : pm_plat_time();
	date_str(when, m->tz, date);
	hdr_start(sm, "Date");
	hdr_text(sm, date);
	hdr_end(sm);

	hdr_start(sm, "From");
	sm->a.name[0] = 0;
	if (m->from_name != NULL) {
		copy_cut(sm->a.name, m->from_name, strlen(m->from_name), sizeof sm->a.name);
	}
	copy_cut(sm->a.addr, m->from, strlen(m->from), sizeof sm->a.addr);
	hdr_addr(sm, &sm->a);
	hdr_end(sm);

	hdr_list(sm, "To", m->to);
	if (ncc > 0) {
		hdr_list(sm, "Cc", m->cc);
	}

	hdr_start(sm, "Subject");
	if (m->subject != NULL && m->subject[0] != 0) {
		if (needs_ew(m->subject)) {
			hdr_ew(sm, m->subject);
		} else {
			hdr_text(sm, m->subject);
		}
	}
	hdr_end(sm);

	make_msgid(sm, m, when);
	hdr_start(sm, "Message-ID");
	hdr_word(sm, sm->msgid, strlen(sm->msgid));
	hdr_end(sm);
	if (m->in_reply_to != NULL && m->in_reply_to[0] != 0) {
		hdr_start(sm, "In-Reply-To");
		hdr_ids(sm, m->in_reply_to);
		hdr_end(sm);
	}
	if (m->references != NULL && m->references[0] != 0) {
		hdr_start(sm, "References");
		hdr_ids(sm, m->references);
		hdr_end(sm);
	}
	puts_(sm, "MIME-Version: 1.0\r\n"
		"Content-Type: text/plain; charset=ISO-8859-1\r\n"
		"Content-Transfer-Encoding: quoted-printable\r\n"
		"\r\n");
}

/* The body as quoted-printable, LF to CR LF, lines of 76 at most. */
static void
write_body(pm_smtp *sm, const char *body, unsigned long len)
{
	unsigned long i, sent;
	int c, nx, enc, col, k;

	col = 0;
	sent = 0;
	for (i = 0; i < len && sm->err == PM_OK; i ++) {
		c = (unsigned char)body[i];
		if (c == '\r' && i + 1 < len && body[i + 1] == '\n') {
			continue;
		}
		if (c == '\n') {
			puts_(sm, "\r\n");
			col = 0;
		} else {
			nx = i + 1 < len ? (unsigned char)body[i + 1] : '\n';
			if (nx == '\r' && i + 2 < len && body[i + 2] == '\n') {
				nx = '\n';
			}
			enc = c == '=' || c >= 0x7f || (c < 0x20 && c != '\t')
				|| ((c == ' ' || c == '\t') && nx == '\n');
			k = enc ? 3 : 1;
			/* Room for the soft break's '=' too. */
			if (col + k > QP_LINE - 1) {
				puts_(sm, "=\r\n");
				col = 0;
			}
			if (enc) {
				putb(sm, '=');
				putb(sm, hexd[c >> 4]);
				putb(sm, hexd[c & 15]);
			} else {
				putb(sm, c);
			}
			col += k;
		}
		if (sm->progress != NULL && i + 1 - sent >= 512) {
			sent = i + 1;
			if (sm->progress(sm->pctx, sent)) {
				sm->err = PM_ERR_CANCEL;
			}
		}
	}
	if (col > 0) {
		puts_(sm, "\r\n");
	}
}

int
pm_smtp_send(pm_smtp *sm, const pm_smtp_msg *m)
{
	const char *p;
	int err, nto, ncc, r;

	sm->text[0] = 0;
	sm->code[0] = 0;
	sm->bad[0] = 0;
	sm->msgid[0] = 0;
	if (m->from == NULL || m->to == NULL || (m->body == NULL && m->body_len > 0)) {
		return PM_ERR_PARAM;
	}
	err = strlen(m->from) >= PM_SMTP_ADDR ? PM_ERR_ADDR : addr_ok(m->from);
	if (err != PM_OK) {
		copy_cut(sm->bad, m->from, strlen(m->from), sizeof sm->bad);
		return err;
	}
	err = pm_smtp_addr_check(m->to, &nto, sm->bad);
	if (err == PM_OK) {
		err = pm_smtp_addr_check(m->cc, &ncc, sm->bad);
	}
	if (err != PM_OK) {
		return err;
	}
	if (nto + ncc == 0) {
		return PM_ERR_NORCPT;
	}
	if (sm->err != PM_OK) {
		return sm->err;
	}

	puts_(sm, "MAIL FROM:<");
	puts_(sm, m->from);
	putb(sm, '>');
	err = command(sm);
	if (err == PM_OK) {
		err = expect(sm, 2, 0, PM_ERR_SMTP_NO);
	}
	if (err != PM_OK) {
		return err;
	}
	for (r = 0; r < 2; r ++) {
		p = r == 0 ? m->to : m->cc;
		while (p != NULL && pm_smtp_addr_next(&p, &sm->a) == 1) {
			puts_(sm, "RCPT TO:<");
			puts_(sm, sm->a.addr);
			putb(sm, '>');
			err = command(sm);
			if (err == PM_OK) {
				err = expect(sm, 2, 0, PM_ERR_RCPT);
			}
			if (err != PM_OK) {
				strcpy(sm->bad, sm->a.addr);
				return err;
			}
		}
	}
	puts_(sm, "DATA");
	err = command(sm);
	if (err == PM_OK) {
		err = expect(sm, 3, 0, PM_ERR_SMTP_NO);
	}
	if (err != PM_OK) {
		return err;
	}

	sm->data = 1;
	sm->bol = 1;
	write_headers(sm, m, ncc);
	write_body(sm, m->body, m->body_len);
	sm->data = 0;
	puts_(sm, ".");
	err = command(sm);
	if (err == PM_OK) {
		err = expect(sm, 2, 0, PM_ERR_SMTP_NO);
	}
	return err;
}
