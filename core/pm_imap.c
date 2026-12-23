#include <string.h>

#include "pm_imap.h"
#include "pm_prog.h"

/* Token types */
#define T_EOL   1
#define T_LP    2
#define T_RP    3
#define T_ATOM  4
#define T_STR   5
#define T_LIT   6
#define T_NIL   7

/* What response() read */
#define R_TAGGED_OK   1
#define R_TAGGED_NO   2
#define R_TAGGED_BAD  3
#define R_UNTAGGED    4
#define R_CONT        5

/* What a command collects from FETCH */
#define M_NONE    0
#define M_HDRS    1
#define M_STRUCT  2
#define M_BODY    3
#define M_UIDHDRS 4
#define M_FLAGS   5
#define M_ENV     6
#define M_LIST    7
#define M_SEARCH  8

#define MAX_DEPTH 8
/* Longest literal taken, far past anything asked for, so the count can't wrap. */
#define LIT_MAX   0x4000000UL

#define ENV_ITEM  "BODY.PEEK[HEADER.FIELDS (MESSAGE-ID REFERENCES FROM REPLY-TO TO CC DATE SUBJECT)]"

/* pm_conn as an io */

static long
conn_read(void *ctx, void *buf, unsigned long len)
{
	return pm_conn_read((pm_conn *)ctx, buf, len);
}

static int
conn_write(void *ctx, const void *buf, unsigned long len)
{
	return pm_conn_write((pm_conn *)ctx, buf, len);
}

static int
conn_flush(void *ctx)
{
	return pm_conn_flush((pm_conn *)ctx);
}

void
pm_imap_io_conn(pm_imap_io *io, pm_conn *c)
{
	io->read = conn_read;
	io->write = conn_write;
	io->flush = conn_flush;
	io->ctx = c;
}

void
pm_imap_init(pm_imap *im, const pm_imap_io *io)
{
	memset(im, 0, sizeof *im);
	im->io = *io;
}

/* Small string helpers; Palm's libc has only the basics. */

static void
copy_cut(char *dst, const char *src, unsigned long max)
{
	unsigned long n;

	for (n = 0; src[n] != 0 && n + 1 < max; n ++) {
		dst[n] = src[n];
	}
	dst[n] = 0;
}

static void
lower_str(char *s)
{
	for (; *s != 0; s ++) {
		if (*s >= 'A' && *s <= 'Z') {
			*s = (char)(*s + 32);
		}
	}
}

/* Decimal number; 0 if s isn't one. */
static int
to_ul(const char *s, unsigned long *v)
{
	*v = 0;
	if (*s == 0) {
		return 0;
	}
	for (; *s != 0; s ++) {
		if (*s < '0' || *s > '9') {
			return 0;
		}
		*v = *v * 10 + (unsigned long)(*s - '0');
	}
	return 1;
}

static int
ul_str(unsigned long v, char *out)
{
	char tmp[12];
	int n, i;

	n = 0;
	do {
		tmp[n ++] = (char)('0' + v % 10);
		v /= 10;
	} while (v != 0);
	for (i = 0; i < n; i ++) {
		out[i] = tmp[n - 1 - i];
	}
	out[n] = 0;
	return n;
}

/* Reading */

static int
fill(pm_imap *im)
{
	long r;

	if (im->err != PM_OK) {
		return im->err;
	}
	r = im->io.read(im->io.ctx, im->rbuf, sizeof im->rbuf);
	if (r <= 0) {
		im->err = r < 0 ? (int)r : PM_ERR_LOST;
		return im->err;
	}
	im->rpos = 0;
	im->rlen = (unsigned)r;
	im->rx += (unsigned long)r;
	if (im->progress != NULL && im->progress(im->pctx, im->rx)) {
		im->err = PM_ERR_CANCEL;
	}
	return im->err;
}

/* Next byte without taking it, or an error. */
static int
peekc(pm_imap *im)
{
	int err;

	if (im->rpos >= im->rlen) {
		err = fill(im);
		if (err != PM_OK) {
			return err;
		}
	}
	return im->rbuf[im->rpos];
}

static int
getc_(pm_imap *im)
{
	int c;

	c = peekc(im);
	if (c >= 0) {
		im->rpos ++;
	}
	return c;
}

static void
tok_put(pm_imap *im, int c)
{
	if (im->toklen + 1 < sizeof im->tok) {
		im->tok[im->toklen] = (char)c;
		im->tok[im->toklen + 1] = 0;
	}
	im->toklen ++;
}

/*
 * Next token. Literals come back as T_LIT with im->lit bytes still
 * unread; everything else lands in im->tok, cut to fit.
 */
static int
lex(pm_imap *im)
{
	unsigned long n;
	int c, br;

	if (im->again) {
		im->again = 0;
		return im->tt;
	}
	im->tok[0] = 0;
	im->toklen = 0;
	for (;;) {
		c = peekc(im);
		if (c < 0) {
			return c;
		}
		if (c != ' ') {
			break;
		}
		im->rpos ++;
	}
	if (c == '\r' || c == '\n') {
		im->rpos ++;
		if (c == '\r') {
			c = peekc(im);
			if (c < 0) {
				return c;
			}
			if (c == '\n') {
				im->rpos ++;
			}
		}
		return im->tt = T_EOL;
	}
	if (c == '(' || c == ')') {
		im->rpos ++;
		return im->tt = c == '(' ? T_LP : T_RP;
	}
	if (c == '"') {
		im->rpos ++;
		for (;;) {
			c = getc_(im);
			if (c < 0) {
				return c;
			}
			if (c == '"') {
				break;
			}
			if (c == '\r' || c == '\n') {
				return im->err = PM_ERR_PROTO;
			}
			if (c == '\\') {
				c = getc_(im);
				if (c < 0) {
					return c;
				}
			}
			tok_put(im, c);
		}
		return im->tt = T_STR;
	}
	if (c == '{') {
		im->rpos ++;
		n = 0;
		for (;;) {
			c = getc_(im);
			if (c < 0) {
				return c;
			}
			if (c >= '0' && c <= '9') {
				n = n * 10 + (unsigned long)(c - '0');
				if (n > LIT_MAX) {
					return im->err = PM_ERR_PROTO;
				}
			} else if (c == '}') {
				break;
			} else if (c != '+') {
				return im->err = PM_ERR_PROTO;
			}
		}
		c = getc_(im);
		if (c == '\r') {
			c = getc_(im);
		}
		if (c != '\n') {
			return c < 0 ? c : (im->err = PM_ERR_PROTO);
		}
		im->lit = n;
		return im->tt = T_LIT;
	}
	/* Atom, with anything in [] kept whole: BODY[HEADER.FIELDS (DATE)]<0> */
	br = 0;
	for (;;) {
		c = peekc(im);
		if (c < 0) {
			return c;
		}
		if (c == '\r' || c == '\n') {
			break;
		}
		if (!br && (c == ' ' || c == '(' || c == ')' || c == '"')) {
			break;
		}
		if (c == '[') {
			br = 1;
		} else if (c == ']') {
			br = 0;
		}
		tok_put(im, c);
		im->rpos ++;
	}
	if (im->toklen == 3 && pm_mime_ieq(im->tok, "NIL")) {
		return im->tt = T_NIL;
	}
	return im->tt = T_ATOM;
}

/* Read up to max literal bytes into dst. Returns how many, or an error. */
static long
lit_read(pm_imap *im, unsigned char *dst, unsigned long max)
{
	unsigned long n, k;
	int err;

	n = 0;
	while (n < max && im->lit > 0) {
		if (im->rpos >= im->rlen) {
			err = fill(im);
			if (err != PM_OK) {
				return err;
			}
		}
		k = im->rlen - im->rpos;
		if (k > im->lit) {
			k = im->lit;
		}
		if (k > max - n) {
			k = max - n;
		}
		if (dst != NULL) {
			memcpy(dst + n, im->rbuf + im->rpos, k);
		}
		im->rpos += (unsigned)k;
		im->lit -= k;
		n += k;
	}
	return (long)n;
}

static int
lit_skip(pm_imap *im)
{
	long r;

	r = lit_read(im, NULL, im->lit);
	return r < 0 ? (int)r : PM_OK;
}

/* Like lex, with a literal read into tok (cut to fit) as T_STR. */
static int
next(pm_imap *im)
{
	unsigned long len;
	long r;
	int t;

	t = lex(im);
	if (t != T_LIT) {
		return t;
	}
	len = im->lit;
	r = lit_read(im, (unsigned char *)im->tok,
		len < sizeof im->tok - 1 ? len : sizeof im->tok - 1);
	if (r < 0) {
		return (int)r;
	}
	im->tok[r] = 0;
	im->toklen = len;
	t = lit_skip(im);
	if (t != PM_OK) {
		return t;
	}
	return im->tt = T_STR;
}

/* Skip a value whose first token t was just read. */
static int
skip_value(pm_imap *im, int t)
{
	int depth;

	if (t == T_LIT) {
		return lit_skip(im);
	}
	if (t != T_LP) {
		return t < 0 ? t : PM_OK;
	}
	depth = 1;
	while (depth > 0) {
		t = next(im);
		if (t < 0) {
			return t;
		}
		if (t == T_LP) {
			depth ++;
		} else if (t == T_RP) {
			depth --;
		} else if (t == T_EOL) {
			return im->err = PM_ERR_PROTO;
		}
	}
	return PM_OK;
}

/* Skip values up to and including the ) that closes this list. */
static int
skip_rest(pm_imap *im)
{
	int t;

	for (;;) {
		t = lex(im);
		if (t < 0) {
			return t;
		}
		if (t == T_RP) {
			return PM_OK;
		}
		if (t == T_EOL) {
			return im->err = PM_ERR_PROTO;
		}
		t = skip_value(im, t);
		if (t < 0) {
			return t;
		}
	}
}

static int
skip_line(pm_imap *im)
{
	int t;

	for (;;) {
		t = lex(im);
		if (t < 0 || t == T_EOL) {
			return t < 0 ? t : PM_OK;
		}
		if (t == T_LIT) {
			t = lit_skip(im);
			if (t < 0) {
				return t;
			}
		}
	}
}

static void
cap_word(pm_imap *im, const char *w)
{
	if (pm_mime_ieq(w, "IMAP4rev1")) {
		im->caps |= PM_CAP_IMAP4REV1;
	} else if (pm_mime_ieq(w, "LOGINDISABLED")) {
		im->caps |= PM_CAP_LOGINDIS;
	} else if (pm_mime_ieq(w, "AUTH=PLAIN")) {
		im->caps |= PM_CAP_AUTHPLAIN;
	} else if (pm_mime_ieq(w, "SASL-IR")) {
		im->caps |= PM_CAP_SASLIR;
	} else if (pm_mime_ieq(w, "IDLE")) {
		im->caps |= PM_CAP_IDLE;
	} else if (pm_mime_ieq(w, "X-GM-EXT-1")) {
		im->caps |= PM_CAP_GMAIL;
	} else if (pm_mime_ieq(w, "UIDPLUS")) {
		im->caps |= PM_CAP_UIDPLUS;
	} else if (pm_mime_ieq(w, "MOVE")) {
		im->caps |= PM_CAP_MOVE;
	} else if (pm_mime_ieq(w, "SPECIAL-USE")) {
		im->caps |= PM_CAP_SPECIALUSE;
	} else if (pm_mime_ieq(w, "LIST-EXTENDED")) {
		im->caps |= PM_CAP_LISTEXT;
	}
}

/* Capability words up to stop (']') or the line end, which is left unread. */
static int
read_caps(pm_imap *im, int stop)
{
	char w[24];
	int c, n;

	im->caps = PM_CAP_KNOWN;
	n = 0;
	for (;;) {
		c = peekc(im);
		if (c < 0) {
			return c;
		}
		if (c == ' ' || c == stop || c == '\r' || c == '\n') {
			w[n] = 0;
			if (n > 0) {
				cap_word(im, w);
			}
			n = 0;
			if (c != ' ') {
				return PM_OK;
			}
		} else if (n + 1 < (int)sizeof w) {
			w[n ++] = (char)c;
		}
		im->rpos ++;
	}
}

/*
 * The rest of a status line: an optional [CODE args], then text up to
 * the line end. Picks up CAPABILITY, UIDVALIDITY and UIDNEXT on the way.
 */
static int
resp_text(pm_imap *im, char *code, char *text, unsigned long tmax)
{
	unsigned long n, v;
	int c, num;

	code[0] = 0;
	text[0] = 0;
	while ((c = peekc(im)) == ' ') {
		im->rpos ++;
	}
	if (c < 0) {
		return c;
	}
	if (c == '[') {
		im->rpos ++;
		n = 0;
		for (;;) {
			c = peekc(im);
			if (c < 0) {
				return c;
			}
			if (c == ' ' || c == ']' || c == '\r' || c == '\n') {
				break;
			}
			if (n + 1 < PM_IMAP_CODE) {
				code[n ++] = (char)c;
			}
			im->rpos ++;
		}
		code[n] = 0;
		if (pm_mime_ieq(code, "CAPABILITY")) {
			c = read_caps(im, ']');
			if (c < 0) {
				return c;
			}
		}
		num = pm_mime_ieq(code, "UIDVALIDITY") ? 1
			: pm_mime_ieq(code, "UIDNEXT") ? 2 : 0;
		v = 0;
		for (;;) {
			c = peekc(im);
			if (c < 0) {
				return c;
			}
			if (c == '\r' || c == '\n') {
				break;
			}
			im->rpos ++;
			if (c == ']') {
				break;
			}
			if (c >= '0' && c <= '9') {
				v = v * 10 + (unsigned long)(c - '0');
			}
		}
		if (num == 1) {
			im->uidvalidity = v;
		} else if (num == 2) {
			im->uidnext = v;
		}
		while ((c = peekc(im)) == ' ') {
			im->rpos ++;
		}
	}
	n = 0;
	for (;;) {
		c = getc_(im);
		if (c < 0) {
			return c;
		}
		if (c == '\n') {
			break;
		}
		if (c != '\r' && n + 1 < tmax) {
			text[n ++] = (char)(c < 0x20 ? ' ' : c);
		}
	}
	text[n] = 0;
	return PM_OK;
}

/* FETCH */

static int
feed_hdrs(pm_imap *im, int t)
{
	unsigned long i;
	long r;
	unsigned char b[32];
	int k;

	if (t == T_STR) {
		for (i = 0; im->tok[i] != 0; i ++) {
			pm_hdrscan_byte(&im->hs, (unsigned char)im->tok[i]);
		}
		return PM_OK;
	}
	if (t != T_LIT) {
		return PM_OK;
	}
	while (im->lit > 0) {
		r = lit_read(im, b, sizeof b);
		if (r < 0) {
			return (int)r;
		}
		for (k = 0; k < (int)r; k ++) {
			pm_hdrscan_byte(&im->hs, b[k]);
		}
	}
	return PM_OK;
}

/* Reply fields: Message-ID, References, From, Reply-To, To, Cc, Date, Subject. */

#define ES_START 0
#define ES_NAME  1
#define ES_VALUE 2

static const char *const env_names[PM_ENV_FIELDS] = {
	"message-id", "references", "from", "reply-to", "to", "cc", "date", "subject"
};

static char *
env_slot(pm_imap_env *e, int f, unsigned *max)
{
	switch (f) {
	case 0: *max = sizeof e->msgid; return e->msgid;
	case 1: *max = sizeof e->refs; return e->refs;
	case 2: *max = sizeof e->from; return e->from;
	case 3: *max = sizeof e->replyto; return e->replyto;
	case 4: *max = sizeof e->to; return e->to;
	case 5: *max = sizeof e->cc; return e->cc;
	case 6: *max = sizeof e->date; return e->date;
	default: *max = sizeof e->subject; return e->subject;
	}
}

/* Length of the whole addresses at the start of an address list cut at n. */
static unsigned
list_whole(const char *s, unsigned n)
{
	unsigned i, last;
	int q, a;

	last = 0;
	q = a = 0;
	for (i = 0; i < n; i ++) {
		if (q) {
			if (s[i] == '\\' && i + 1 < n) {
				i ++;
			} else if (s[i] == '"') {
				q = 0;
			}
		} else if (s[i] == '"') {
			q = 1;
		} else if (s[i] == '<') {
			a = 1;
		} else if (s[i] == '>') {
			a = 0;
		} else if ((s[i] == ',' || s[i] == ';') && !a) {
			last = i;
		}
	}
	return last;
}

/* The field being read is done: a cut value is trimmed to what's still right. */
static void
env_field_end(pm_imap_env *e, pm_envscan *s)
{
	char *p;
	unsigned max;

	if (s->field <= 0 || !s->over) {
		return;
	}
	p = env_slot(e, s->field - 1, &max);
	switch (s->field - 1) {
	case 0:
		p[0] = 0;
		break;
	case 2: case 3: case 4: case 5:
		p[list_whole(p, s->len)] = 0;
		break;
	default:
		break;
	}
}

static void
env_put(pm_imap_env *e, pm_envscan *s, char c)
{
	char *p, *q;
	unsigned max;

	if (s->field <= 0) {
		return;
	}
	p = env_slot(e, s->field - 1, &max);
	if (s->len + 1 >= max && s->field - 1 == 1) {
		/* References: drop the oldest IDs to make room. */
		q = strchr(p, '>');
		if (q == NULL) {
			s->len = 0;
		} else {
			q ++;
			while (*q == ' ') {
				q ++;
			}
			s->len = (unsigned)strlen(q);
			memmove(p, q, s->len);
		}
		p[s->len] = 0;
	}
	if (s->len + 1 >= max) {
		s->over = 1;
		return;
	}
	if (c == '\t') {
		c = ' ';
	}
	p[s->len ++] = c;
	p[s->len] = 0;
}

static void
env_byte(pm_imap_env *e, pm_envscan *s, unsigned char c)
{
	char *p;
	unsigned max;
	int f;

	if (c == '\r') {
		return;
	}
	switch (s->st) {
	case ES_START:
		if (c == ' ' || c == '\t') {
			s->st = ES_VALUE;
			env_put(e, s, ' ');
			return;
		}
		env_field_end(e, s);
		s->field = 0;
		if (c == '\n') {
			return;
		}
		s->nlen = 0;
		s->st = ES_NAME;
		/* fall through */
	case ES_NAME:
		if (c == ':') {
			s->name[s->nlen] = 0;
			s->st = ES_VALUE;
			for (f = 0; f < PM_ENV_FIELDS; f ++) {
				if (pm_mime_ieq(s->name, env_names[f])) {
					p = env_slot(e, f, &max);
					/* A repeated field keeps its first value. */
					if (p[0] == 0) {
						s->field = f + 1;
						s->len = 0;
						s->over = 0;
					}
					break;
				}
			}
		} else if (c == '\n') {
			s->st = ES_START;
		} else if (s->nlen + 1 < (int)sizeof s->name) {
			s->name[s->nlen ++] = (char)c;
		}
		return;
	default:
		if (c == '\n') {
			s->st = ES_START;
			return;
		}
		env_put(e, s, (char)c);
		return;
	}
}

/* White space collapsed and trimmed, in place. */
static void
squeeze(char *p)
{
	char *o, *start;
	int sp;

	o = start = p;
	sp = 0;
	for (; *p != 0; p ++) {
		if (*p == ' ') {
			sp = o != start;
			continue;
		}
		if (sp) {
			*o ++ = ' ';
		}
		sp = 0;
		*o ++ = *p;
	}
	*o = 0;
}

/* All of it read: values decoded. */
static void
env_end(pm_imap_env *e, pm_envscan *s)
{
	char tmp[PM_ENV_LIST];
	char *p;
	unsigned max;
	int f;

	env_field_end(e, s);
	s->field = 0;
	for (f = 0; f < PM_ENV_FIELDS; f ++) {
		p = env_slot(e, f, &max);
		if (f < 2) {
			squeeze(p);
			continue;
		}
		copy_cut(tmp, p, sizeof tmp);
		if (f < 6) {
			pm_mime_addrs(tmp, p, max);   /* From, Reply-To, To, Cc */
		} else {
			pm_mime_header(tmp, p, max);
		}
	}
	e->have = 1;
}

static int
feed_env(pm_imap *im, pm_imap_env *e, int t)
{
	unsigned long i;
	long r;
	unsigned char b[32];
	int k;

	memset(e, 0, sizeof *e);
	memset(&im->es, 0, sizeof im->es);
	if (t == T_STR) {
		for (i = 0; im->tok[i] != 0; i ++) {
			env_byte(e, &im->es, (unsigned char)im->tok[i]);
		}
	} else if (t == T_LIT) {
		while (im->lit > 0) {
			r = lit_read(im, b, sizeof b);
			if (r < 0) {
				return (int)r;
			}
			for (k = 0; k < (int)r; k ++) {
				env_byte(e, &im->es, b[k]);
			}
		}
	}
	env_end(e, &im->es);
	return PM_OK;
}

static void
body_byte(pm_imap *im, unsigned char c)
{
	pm_imap_body *b;

	b = (pm_imap_body *)im->dst;
	im->olen += (unsigned long)pm_textdec_byte(&b->dec, c, im->obuf + im->olen);
	im->fed ++;
}

/* Decode a BODY[...] value into the caller's buffer while it has room. */
static int
feed_body(pm_imap *im, int t)
{
	unsigned long i;
	int c;

	if (t == T_STR) {
		/* A quoted body longer than the token would lose its end. */
		if (im->toklen >= sizeof im->tok) {
			return im->err = PM_ERR_PROTO;
		}
		im->litlen = im->toklen;
		for (i = 0; im->tok[i] != 0; i ++) {
			if (im->olen + PM_TEXTDEC_OUT + 1 > im->omax) {
				im->stopped = 1;
				break;
			}
			body_byte(im, (unsigned char)im->tok[i]);
		}
		return PM_OK;
	}
	if (t != T_LIT) {
		im->litlen = 0;
		return PM_OK;
	}
	im->litlen = im->lit;
	while (im->lit > 0) {
		if (im->olen + PM_TEXTDEC_OUT + 1 > im->omax) {
			im->stopped = 1;
			return lit_skip(im);
		}
		c = peekc(im);
		if (c < 0) {
			return c;
		}
		im->rpos ++;
		im->lit --;
		body_byte(im, (unsigned char)c);
	}
	return PM_OK;
}

/* BODYSTRUCTURE */

/* "?" for a section too long to keep, and for everything inside it. */
static void
add_section(char *out, const char *sect, int idx)
{
	char num[12];
	unsigned long n, k;

	n = strlen(sect);
	ul_str((unsigned long)idx, num);
	k = strlen(num);
	if (sect[0] == '?' || n + k + 2 > PM_IMAP_SECT) {
		out[0] = '?';
		out[1] = 0;
		return;
	}
	memcpy(out, sect, n);
	if (n > 0) {
		out[n ++] = '.';
	}
	memcpy(out + n, num, k + 1);
}

/* RFC 2231 value "charset'lang'text%XX" to Latin-1. */
static void
rfc2231(const char *v, char *out, unsigned long max)
{
	char cs[24], raw[PM_IMAP_TOK];
	pm_cs_dec d;
	unsigned long cp[PM_CS_OUT];
	unsigned long i, n, o;
	int q, k, j, hi, lo;
	char tmp[4];

	n = 0;
	q = 0;
	cs[0] = 0;
	for (i = 0; v[i] != 0 && q < 2; i ++) {
		if (v[i] == '\'') {
			if (q == 0) {
				cs[n < sizeof cs ? n : sizeof cs - 1] = 0;
			}
			q ++;
		} else if (q == 0 && n + 1 < sizeof cs) {
			cs[n ++] = v[i];
		}
	}
	if (q < 2) {
		i = 0;
		strcpy(cs, "utf-8");
	}
	n = 0;
	for (; v[i] != 0 && n + 1 < sizeof raw; i ++) {
		if (v[i] == '%' && v[i + 1] != 0 && v[i + 2] != 0) {
			hi = v[i + 1] <= '9' ? v[i + 1] - '0' : (v[i + 1] | 32) - 'a' + 10;
			lo = v[i + 2] <= '9' ? v[i + 2] - '0' : (v[i + 2] | 32) - 'a' + 10;
			if (hi >= 0 && hi < 16 && lo >= 0 && lo < 16) {
				raw[n ++] = (char)(hi * 16 + lo);
				i += 2;
				continue;
			}
		}
		raw[n ++] = v[i];
	}
	pm_cs_init(&d, pm_mime_charset(cs));
	o = 0;
	for (i = 0; i <= n; i ++) {
		k = i < n ? pm_cs_byte(&d, (unsigned char)raw[i], cp) : pm_cs_end(&d, cp);
		for (j = 0; j < k; j ++) {
			int m, z;

			m = pm_mime_latin1(cp[j], tmp);
			for (z = 0; z < m && o + 1 < max; z ++) {
				out[o ++] = tmp[z];
			}
		}
	}
	out[o] = 0;
}

/* A parameter list ( "k" "v" ... ), its ( already read, into p. */
static int
bs_params(pm_imap *im, pm_imap_part *p)
{
	char key[16];
	int t, star;

	for (;;) {
		t = next(im);
		if (t < 0 || t == T_RP) {
			return t < 0 ? t : PM_OK;
		}
		if (t == T_LP) {
			t = skip_value(im, t);
			if (t < 0) {
				return t;
			}
			continue;
		}
		if (t != T_STR && t != T_ATOM) {
			return im->err = PM_ERR_PROTO;
		}
		copy_cut(key, im->tok, sizeof key);
		lower_str(key);
		t = next(im);
		if (t < 0) {
			return t;
		}
		if (t == T_RP) {
			return PM_OK;
		}
		if (t == T_LP) {
			t = skip_value(im, t);
			if (t < 0) {
				return t;
			}
			continue;
		}
		if (p == NULL || t != T_STR) {
			continue;
		}
		star = strcmp(key, "filename*") == 0 || strcmp(key, "filename*0*") == 0
			|| strcmp(key, "name*") == 0 || strcmp(key, "name*0*") == 0;
		if (strcmp(key, "charset") == 0) {
			p->cs = (unsigned char)pm_mime_charset(im->tok);
		} else if (star) {
			rfc2231(im->tok, p->name, sizeof p->name);
		} else if (strcmp(key, "filename") == 0 || strcmp(key, "filename*0") == 0
			|| ((strcmp(key, "name") == 0 || strcmp(key, "name*0") == 0)
			&& p->name[0] == 0)) {
			pm_mime_header(im->tok, p->name, sizeof p->name);
		}
	}
}

/* Disposition ( "attachment" (params) ), its ( already read. */
static int
bs_disp(pm_imap *im, pm_imap_part *p)
{
	int t, i;

	for (i = 0; ; i ++) {
		t = next(im);
		if (t < 0 || t == T_RP) {
			return t < 0 ? t : PM_OK;
		}
		if (i == 0 && t == T_STR && p != NULL) {
			p->attach = pm_mime_ieq(im->tok, "attachment");
		} else if (i == 1 && t == T_LP) {
			t = bs_params(im, p);
			if (t < 0) {
				return t;
			}
		} else {
			t = skip_value(im, t);
			if (t < 0) {
				return t;
			}
		}
	}
}

/* One body, its ( already read, through its ). */
static int
bs_body(pm_imap *im, pm_imap_msg *m, const char *sect, int depth)
{
	char child[PM_IMAP_SECT];
	pm_imap_part *p;
	int t, idx, i, text, msg, disp;

	t = next(im);
	if (t < 0) {
		return t;
	}
	if (depth >= MAX_DEPTH) {
		/* Too deep to keep: skip it whole. */
		if (t == T_LP) {
			t = skip_value(im, t);
			if (t < 0) {
				return t;
			}
		}
		return skip_rest(im);
	}
	if (t == T_LP) {
		/* multipart: bodies, then the subtype and extension data */
		idx = 1;
		while (t == T_LP) {
			add_section(child, sect, idx ++);
			t = bs_body(im, m, child, depth + 1);
			if (t < 0) {
				return t;
			}
			t = next(im);
			if (t < 0) {
				return t;
			}
		}
		if (t == T_RP) {
			return PM_OK;
		}
		return skip_rest(im);
	}

	p = NULL;
	if (m->nparts < PM_IMAP_PARTS && sect[0] != '?') {
		p = &m->part[m->nparts ++];
		memset(p, 0, sizeof *p);
		copy_cut(p->section, sect[0] != 0 ? sect : "1", sizeof p->section);
	} else {
		m->dropped ++;
	}
	text = msg = 0;
	disp = 8;
	for (i = 0; ; i ++) {
		if (i > 0) {
			t = next(im);
			if (t < 0) {
				return t;
			}
		}
		if (t == T_RP) {
			break;
		}
		if (t == T_EOL) {
			return im->err = PM_ERR_PROTO;
		}
		if (t == T_LP) {
			if (i == 2) {
				t = bs_params(im, p);
			} else if (i == disp) {
				t = bs_disp(im, p);
			} else {
				t = skip_value(im, t);
			}
			if (t < 0) {
				return t;
			}
			continue;
		}
		if (p == NULL) {
			continue;
		}
		switch (i) {
		case 0:
			copy_cut(p->type, im->tok, sizeof p->type);
			lower_str(p->type);
			text = strcmp(p->type, "text") == 0;
			break;
		case 1:
			copy_cut(p->subtype, im->tok, sizeof p->subtype);
			lower_str(p->subtype);
			msg = strcmp(p->type, "message") == 0
				&& strcmp(p->subtype, "rfc822") == 0;
			/* Where the disposition sits: after lines (text), after
			   envelope, body and lines (message/rfc822), after md5. */
			disp = text ? 9 : msg ? 11 : 8;
			break;
		case 5:
			p->enc = (unsigned char)pm_mime_encoding(im->tok);
			break;
		case 6:
			to_ul(im->tok, &p->size);
			break;
		default:
			break;
		}
	}
	if (p != NULL && (msg || (p->name[0] != 0 && !text))) {
		p->attach = 1;
	}
	return PM_OK;
}

/* The items of "* n FETCH (", through its ). */
static int
fetch_items(pm_imap *im, unsigned long seq)
{
	pm_imap_hdr *h;
	pm_imap_msg *m;
	pm_imap_flag *fe;
	unsigned char *fl;
	pm_date d;
	unsigned long v;
	int t, any;

	h = NULL;
	m = NULL;
	fe = NULL;
	any = 0;
	if (im->mode == M_HDRS && seq >= im->lo && seq <= im->hi) {
		h = (pm_imap_hdr *)im->dst + (im->hi - seq);
		h->seq = seq;
		pm_hdrscan_init(&im->hs);
	} else if (im->mode == M_UIDHDRS) {
		/* Slots fill in the order sent; past the end the entry is
		   read into oh and the rest shifted down when it's done. */
		if (im->n < im->hi) {
			h = (pm_imap_hdr *)im->dst + im->n;
		} else {
			h = &im->oh;
		}
		memset(h, 0, sizeof *h);
		pm_hdrscan_init(&im->hs);
	} else if (im->mode == M_FLAGS) {
		if (im->n < im->hi) {
			fe = (pm_imap_flag *)im->dst + im->n;
			memset(fe, 0, sizeof *fe);
		}
	} else if (im->mode == M_STRUCT) {
		m = (pm_imap_msg *)im->dst;
	}
	fl = h != NULL ? &h->flags : fe != NULL ? &fe->flags : NULL;
	for (;;) {
		t = next(im);
		if (t < 0) {
			return t;
		}
		if (t == T_RP) {
			break;
		}
		if (t != T_ATOM) {
			return im->err = PM_ERR_PROTO;
		}
		if (pm_mime_ieq(im->tok, "UID")) {
			t = next(im);
			if (t < 0) {
				return t;
			}
			to_ul(im->tok, &v);
			if (h != NULL) {
				h->uid = v;
			} else if (fe != NULL) {
				fe->uid = v;
			}
			continue;
		}
		if (pm_mime_ieq(im->tok, "RFC822.SIZE")) {
			t = next(im);
			if (t < 0) {
				return t;
			}
			if (h != NULL) {
				to_ul(im->tok, &h->size);
			}
			continue;
		}
		if (pm_mime_ieq(im->tok, "FLAGS") && fl != NULL) {
			t = next(im);
			if (t != T_LP) {
				return t < 0 ? t : (im->err = PM_ERR_PROTO);
			}
			for (;;) {
				t = next(im);
				if (t < 0) {
					return t;
				}
				if (t == T_RP) {
					break;
				}
				if (pm_mime_ieq(im->tok, "\\Seen")) {
					*fl |= PM_IMAP_SEEN;
				} else if (pm_mime_ieq(im->tok, "\\Answered")) {
					*fl |= PM_IMAP_ANSWERED;
				} else if (pm_mime_ieq(im->tok, "\\Flagged")) {
					*fl |= PM_IMAP_FLAGGED;
				} else if (pm_mime_ieq(im->tok, "\\Deleted")) {
					*fl |= PM_IMAP_DELETED;
				}
			}
			continue;
		}
		if (pm_mime_ieq(im->tok, "BODYSTRUCTURE") && m != NULL) {
			t = next(im);
			if (t != T_LP) {
				return t < 0 ? t : (im->err = PM_ERR_PROTO);
			}
			m->nparts = 0;
			m->dropped = 0;
			t = bs_body(im, m, "", 0);
			if (t < 0) {
				return t;
			}
			any = 1;
			continue;
		}
		if (pm_mime_iprefix(im->tok, "BODY[HEADER.FIELDS")
			&& (m != NULL || im->mode == M_ENV)) {
			t = lex(im);
			if (t < 0) {
				return t;
			}
			t = feed_env(im, m != NULL ? &m->env : (pm_imap_env *)im->dst, t);
			if (t < 0) {
				return t;
			}
			any = 1;
			continue;
		}
		if (pm_mime_iprefix(im->tok, "BODY[") && (h != NULL || im->mode == M_BODY)) {
			t = lex(im);
			if (t < 0) {
				return t;
			}
			t = h != NULL ? feed_hdrs(im, t) : feed_body(im, t);
			if (t < 0) {
				return t;
			}
			any = 1;
			continue;
		}
		t = lex(im);
		if (t < 0) {
			return t;
		}
		t = skip_value(im, t);
		if (t < 0) {
			return t;
		}
	}
	if (fe != NULL || (im->mode == M_FLAGS && fl == NULL)) {
		/* Only entries with a UID count; a flags-only update has none. */
		if (fe != NULL && fe->uid != 0) {
			im->n ++;
		} else if (fe == NULL) {
			im->over ++;
		}
	} else if (h != NULL && any) {
		/* A FETCH without BODY[ (unsolicited flags) only updates flags. */
		pm_hdrscan_end(&im->hs);
		pm_mime_from(im->hs.from, h->from, sizeof h->from);
		pm_mime_header(im->hs.subj, h->subject, sizeof h->subject);
		if (pm_mime_date(im->hs.date, &d)) {
			h->when = d.when;
			pm_mime_date_short(&d, h->date);
		}
		if (im->mode == M_UIDHDRS && h == &im->oh) {
			memmove(im->dst, (pm_imap_hdr *)im->dst + 1,
				sizeof *h * (im->hi - 1));
			((pm_imap_hdr *)im->dst)[im->hi - 1] = *h;
			im->over ++;
		} else {
			im->n ++;
		}
		if (im->n + im->over > im->expect) {
			im->expect = 0;   /* more than the guess: count without a total */
		}
		if (pm_prog(PM_PROG_COUNT, im->n + im->over, im->expect)) {
			return im->err = PM_ERR_CANCEL;
		}
	} else if (h == NULL && any) {
		im->n ++;
	}
	return PM_OK;
}

/* The LIST attributes that name a special mailbox, as PM_BOX_* bits. */
static const char *const box_attr[] = {
	"\\Trash", "\\All", "\\Sent", "\\Drafts", "\\Junk", "\\Flagged", "\\Important",
	"\\Archive"
};

/* Names a server without \Trash may use for it. */
static const char *const trash_names[] = { "Trash", "Deleted Items", "Deleted Messages" };

int
pm_imap_trash_name(const char *name, char delim)
{
	char top[6];
	unsigned i;

	if (delim != 0 && strlen(name) > 6 && name[5] == delim) {
		memcpy(top, name, 5);
		top[5] = 0;
		if (pm_mime_ieq(top, "INBOX")) {
			name += 6;
		}
	}
	for (i = 0; i < sizeof trash_names / sizeof trash_names[0]; i ++) {
		if (pm_mime_ieq(name, trash_names[i])) {
			return 1;
		}
	}
	return 0;
}

/* Keep name in dst if it was found a better way (how) than what's there. */
static void
keep_box(char *dst, unsigned char *have, int how, const char *name)
{
	if (how > *have) {
		strcpy(dst, name);
		*have = (unsigned char)how;
	}
}

/*
 * "* LIST (attributes) delimiter name": Trash and the archive are kept as
 * pm_imap_specials says, and with pm_imap_list each one into im->dst.
 */
static int
list_line(pm_imap *im)
{
	pm_imap_box *b;
	unsigned i;
	int t, flags, skip, k;

	flags = 0;
	skip = 0;
	t = next(im);
	if (t != T_LP) {
		return t < 0 ? t : t == T_EOL ? PM_OK : skip_line(im);
	}
	for (;;) {
		t = next(im);
		if (t < 0 || t == T_EOL) {
			return t < 0 ? t : (im->err = PM_ERR_PROTO);
		}
		if (t == T_RP) {
			break;
		}
		if (t != T_ATOM) {
			continue;
		}
		if (pm_mime_ieq(im->tok, "\\Noselect") || pm_mime_ieq(im->tok, "\\NonExistent")) {
			skip = 1;
		}
		for (i = 0; i < sizeof box_attr / sizeof box_attr[0]; i ++) {
			if (pm_mime_ieq(im->tok, box_attr[i])) {
				flags |= 1 << i;
			}
		}
	}
	t = next(im);   /* the delimiter */
	if (t < 0 || t == T_EOL) {
		return t < 0 ? t : PM_OK;
	}
	if (t == T_STR && im->toklen == 1) {
		im->delim = im->tok[0];
	}
	t = next(im);
	if (t < 0 || t == T_EOL) {
		return t < 0 ? t : PM_OK;
	}
	if ((t != T_STR && t != T_ATOM) || im->toklen >= PM_IMAP_BOX || skip) {
		return skip_line(im);
	}
	if (flags & PM_BOX_TRASH) {
		keep_box(im->trash, &im->trash_how, 2, im->tok);
	} else if (pm_imap_trash_name(im->tok, im->delim)) {
		keep_box(im->trash, &im->trash_how, 1, im->tok);
		/* The one picked counts as special while the list fills; pm_imap_list unmarks it if a \Trash came later. */
		if (im->trash_how == 1 && strcmp(im->trash, im->tok) == 0) {
			flags |= PM_BOX_TRASH;
		}
	}
	if (flags & (PM_BOX_ARCHIVE | PM_BOX_ALL)) {
		keep_box(im->allmail, &im->arch_how, (flags & PM_BOX_ARCHIVE) ? 2 : 1, im->tok);
	}
	if (im->dst != NULL) {
		b = (pm_imap_box *)im->dst;
		k = (int)im->n;
		if (im->n >= im->hi) {
			/* Full: INBOX and the special ones push out the last of the others. */
			k = -1;
			if (flags != 0 || pm_mime_ieq(im->tok, "INBOX")) {
				for (k = (int)im->hi - 1; k >= 0; k --) {
					if (b[k].flags == 0 && !pm_mime_ieq(b[k].name, "INBOX")) {
						break;
					}
				}
			}
			im->over ++;
		} else {
			im->n ++;
		}
		if (k >= 0) {
			strcpy(b[k].name, im->tok);
			b[k].flags = (unsigned char)flags;
		}
	}
	return skip_line(im);
}

/* "* SEARCH n ...": hi set if im->lo is there, n counts the others. */
static int
search_line(pm_imap *im)
{
	unsigned long v;
	int t;

	for (;;) {
		t = next(im);
		if (t < 0 || t == T_EOL) {
			return t < 0 ? t : PM_OK;
		}
		if (t == T_ATOM && to_ul(im->tok, &v)) {
			if (v == im->lo) {
				im->hi = 1;
			} else {
				im->n ++;
			}
		}
	}
}

/* "* ..." after the star. */
static int
untagged(pm_imap *im)
{
	char code[PM_IMAP_CODE], text[PM_IMAP_TEXT];
	unsigned long n;
	int t;

	t = next(im);
	if (t < 0) {
		return t;
	}
	if (t == T_ATOM && to_ul(im->tok, &n)) {
		t = next(im);
		if (t < 0) {
			return t;
		}
		if (pm_mime_ieq(im->tok, "EXISTS")) {
			im->exists = n;
		} else if (pm_mime_ieq(im->tok, "RECENT")) {
			im->recent = n;
		} else if (pm_mime_ieq(im->tok, "EXPUNGE")) {
			if (im->exists > 0) {
				im->exists --;
			}
		} else if (pm_mime_ieq(im->tok, "FETCH")) {
			t = next(im);
			if (t != T_LP) {
				return t < 0 ? t : (im->err = PM_ERR_PROTO);
			}
			t = fetch_items(im, n);
			if (t < 0) {
				return t;
			}
		}
		return skip_line(im);
	}
	if (t != T_ATOM) {
		return t == T_EOL ? PM_OK : skip_line(im);
	}
	if (pm_mime_ieq(im->tok, "CAPABILITY")) {
		t = read_caps(im, '\n');
		return t < 0 ? t : skip_line(im);
	}
	if (im->mode == M_LIST && pm_mime_ieq(im->tok, "LIST")) {
		return list_line(im);
	}
	if (im->mode == M_SEARCH && pm_mime_ieq(im->tok, "SEARCH")) {
		return search_line(im);
	}
	if (pm_mime_ieq(im->tok, "BYE")) {
		im->bye = 1;
		return resp_text(im, im->code, im->text, sizeof im->text);
	}
	if (pm_mime_ieq(im->tok, "OK") || pm_mime_ieq(im->tok, "NO")
		|| pm_mime_ieq(im->tok, "BAD") || pm_mime_ieq(im->tok, "PREAUTH")) {
		t = resp_text(im, code, text, sizeof text);
		if (t < 0) {
			return t;
		}
		if (pm_mime_ieq(code, "ALERT")) {
			copy_cut(im->alert, text, sizeof im->alert);
		}
		return PM_OK;
	}
	return skip_line(im);
}

/* One whole response. Returns R_* or an error. */
static int
response(pm_imap *im)
{
	int t;

	t = next(im);
	if (t < 0) {
		return t;
	}
	if (t == T_EOL) {
		return R_UNTAGGED;
	}
	if (t == T_ATOM && strcmp(im->tok, "*") == 0) {
		t = untagged(im);
		return t < 0 ? t : R_UNTAGGED;
	}
	if (t == T_ATOM && im->tok[0] == '+' && im->tok[1] == 0) {
		t = resp_text(im, im->code, im->text, sizeof im->text);
		return t < 0 ? t : R_CONT;
	}
	if (t == T_ATOM && strcmp(im->tok, im->tag) == 0) {
		t = next(im);
		if (t < 0) {
			return t;
		}
		if (pm_mime_ieq(im->tok, "OK")) {
			t = R_TAGGED_OK;
		} else if (pm_mime_ieq(im->tok, "NO")) {
			t = R_TAGGED_NO;
		} else if (pm_mime_ieq(im->tok, "BAD")) {
			t = R_TAGGED_BAD;
		} else {
			return im->err = PM_ERR_PROTO;
		}
		if (resp_text(im, im->code, im->text, sizeof im->text) < 0) {
			return im->err;
		}
		if (pm_mime_ieq(im->code, "ALERT")) {
			copy_cut(im->alert, im->text, sizeof im->alert);
		}
		return t;
	}
	t = skip_line(im);
	return t < 0 ? t : R_UNTAGGED;
}

/* Wait for the tagged reply (or a continuation): PM_OK, R_CONT or an error. */
static int
wait_tagged(pm_imap *im)
{
	int r;

	for (;;) {
		r = response(im);
		if (r < 0) {
			if (im->bye && (r == PM_ERR_CLOSED || r == PM_ERR_LOST
				|| r == PM_ERR_RESET || r == PM_ERR_H_RESET)) {
				return PM_ERR_IMAP_BYE;
			}
			return r;
		}
		switch (r) {
		case R_TAGGED_OK:  return PM_OK;
		case R_TAGGED_NO:  return PM_ERR_IMAP_NO;
		case R_TAGGED_BAD: return PM_ERR_IMAP_BAD;
		case R_CONT:       return R_CONT;
		default:           break;
		}
	}
}

/* Commands */

static void
cmd_add(pm_imap *im, const char *s)
{
	unsigned long n;

	n = strlen(s);
	if (im->cmdlen + n + 3 > sizeof im->cmd) {
		im->cmdlen = sizeof im->cmd;   /* marks it too long */
		return;
	}
	memcpy(im->cmd + im->cmdlen, s, n);
	im->cmdlen += n;
}

static void
cmd_num(pm_imap *im, unsigned long v)
{
	char num[12];

	ul_str(v, num);
	cmd_add(im, num);
}

static void
cmd_begin(pm_imap *im)
{
	im->tag[0] = 'a';
	ul_str(++ im->tagn, im->tag + 1);
	im->cmdlen = 0;
	cmd_add(im, im->tag);
	cmd_add(im, " ");
	im->text[0] = 0;
	im->code[0] = 0;
	im->mode = M_NONE;
}

/* Send a line (CR LF added) and clear the buffer after. */
static int
send_line(pm_imap *im)
{
	int err;

	if (im->err != PM_OK) {
		return im->err;
	}
	if (im->cmdlen + 2 > sizeof im->cmd) {
		memset(im->cmd, 0, sizeof im->cmd);
		return PM_ERR_PARAM;
	}
	im->cmd[im->cmdlen ++] = '\r';
	im->cmd[im->cmdlen ++] = '\n';
	im->rx = 0;
	err = im->io.write(im->io.ctx, im->cmd, im->cmdlen);
	if (err == PM_OK) {
		err = im->io.flush(im->io.ctx);
	}
	/* It may have held the password. */
	memset(im->cmd, 0, sizeof im->cmd);
	im->cmdlen = 0;
	if (err != PM_OK) {
		im->err = err;
	}
	return err;
}

static int
command(pm_imap *im)
{
	int err;

	err = send_line(im);
	if (err != PM_OK) {
		return err;
	}
	err = wait_tagged(im);
	im->mode = M_NONE;
	return err == R_CONT ? (im->err = PM_ERR_PROTO) : err;
}

int
pm_imap_quote(const char *s, char *out, unsigned long max)
{
	unsigned long n;

	n = 0;
	if (max < 3) {
		return 0;
	}
	out[n ++] = '"';
	for (; *s != 0; s ++) {
		if (*s == '\r' || *s == '\n' || (unsigned char)*s >= 0x80) {
			return 0;
		}
		if (n + 4 > max) {
			return 0;
		}
		if (*s == '"' || *s == '\\') {
			out[n ++] = '\\';
		}
		out[n ++] = *s;
	}
	out[n ++] = '"';
	out[n] = 0;
	return 1;
}

int
pm_imap_greeting(pm_imap *im)
{
	int t;

	t = next(im);
	if (t < 0) {
		return t;
	}
	if (t != T_ATOM || strcmp(im->tok, "*") != 0) {
		return im->err = PM_ERR_PROTO;
	}
	t = next(im);
	if (t < 0) {
		return t;
	}
	if (im->mode == M_LIST && pm_mime_ieq(im->tok, "LIST")) {
		return list_line(im);
	}
	if (pm_mime_ieq(im->tok, "BYE")) {
		im->bye = 1;
		resp_text(im, im->code, im->text, sizeof im->text);
		return PM_ERR_IMAP_BYE;
	}
	if (!pm_mime_ieq(im->tok, "OK") && !pm_mime_ieq(im->tok, "PREAUTH")) {
		return im->err = PM_ERR_PROTO;
	}
	return resp_text(im, im->code, im->text, sizeof im->text);
}

static int
login_plain(pm_imap *im, const char *user, const char *pass)
{
	unsigned char raw[2 * PM_IMAP_USER_MAX + 2];
	char b64[(sizeof raw + 2) / 3 * 4 + 1];
	unsigned long nu, np;
	int err;

	nu = strlen(user);
	np = strlen(pass);
	raw[0] = 0;
	memcpy(raw + 1, user, nu);
	raw[nu + 1] = 0;
	memcpy(raw + nu + 2, pass, np);
	pm_mime_b64_encode(raw, nu + np + 2, b64, sizeof b64);
	memset(raw, 0, sizeof raw);

	cmd_begin(im);
	cmd_add(im, "AUTHENTICATE PLAIN");
	if (im->caps & PM_CAP_SASLIR) {
		cmd_add(im, " ");
		cmd_add(im, b64);
		memset(b64, 0, sizeof b64);
		return command(im);
	}
	err = send_line(im);
	if (err == PM_OK) {
		err = wait_tagged(im);
	}
	if (err != R_CONT) {
		memset(b64, 0, sizeof b64);
		return err == PM_OK ? (im->err = PM_ERR_PROTO) : err;
	}
	im->cmdlen = 0;
	cmd_add(im, b64);
	memset(b64, 0, sizeof b64);
	err = send_line(im);
	if (err == PM_OK) {
		err = wait_tagged(im);
	}
	return err == R_CONT ? (im->err = PM_ERR_PROTO) : err;
}

int
pm_imap_login(pm_imap *im, const char *user, const char *pass)
{
	char qu[2 * PM_IMAP_USER_MAX + 3], qp[2 * PM_IMAP_USER_MAX + 3];
	int err, quoted;

	if (strlen(user) > PM_IMAP_USER_MAX || strlen(pass) > PM_IMAP_USER_MAX) {
		return PM_ERR_PARAM;
	}
	if (!(im->caps & PM_CAP_KNOWN)) {
		cmd_begin(im);
		cmd_add(im, "CAPABILITY");
		err = command(im);
		if (err != PM_OK) {
			return err;
		}
	}
	quoted = pm_imap_quote(user, qu, sizeof qu) && pm_imap_quote(pass, qp, sizeof qp);
	if (quoted && !(im->caps & PM_CAP_LOGINDIS)) {
		cmd_begin(im);
		cmd_add(im, "LOGIN ");
		cmd_add(im, qu);
		cmd_add(im, " ");
		cmd_add(im, qp);
		memset(qp, 0, sizeof qp);
		err = command(im);
	} else if ((im->caps & PM_CAP_AUTHPLAIN) || !(im->caps & PM_CAP_LOGINDIS)) {
		memset(qp, 0, sizeof qp);
		err = login_plain(im, user, pass);
	} else {
		return PM_ERR_NOAUTH;
	}
	return err == PM_ERR_IMAP_NO ? PM_ERR_LOGIN : err;
}

int
pm_imap_select(pm_imap *im, const char *mailbox)
{
	char q[2 * PM_IMAP_BOX + 4];
	int err;

	if (!pm_imap_quote(mailbox, q, sizeof q)) {
		return PM_ERR_PARAM;
	}
	im->exists = im->recent = im->uidvalidity = im->uidnext = 0;
	im->selected = 0;
	cmd_begin(im);
	cmd_add(im, "SELECT ");
	cmd_add(im, q);
	err = command(im);
	if (err == PM_ERR_IMAP_NO) {
		return PM_ERR_NOMAILBOX;
	}
	if (err == PM_OK) {
		im->selected = 1;
	}
	return err;
}

int
pm_imap_headers(pm_imap *im, unsigned long top, pm_imap_hdr *h, int max,
	int *n)
{
	int err, i, k;

	*n = 0;
	if (max <= 0) {
		return PM_ERR_PARAM;
	}
	if (top == 0 || top > im->exists) {
		top = im->exists;
	}
	if (top == 0) {
		return PM_OK;
	}
	memset(h, 0, sizeof *h * (unsigned long)max);
	im->hi = top;
	im->lo = top >= (unsigned long)max ? top - (unsigned long)max + 1 : 1;
	cmd_begin(im);
	cmd_add(im, "FETCH ");
	cmd_num(im, im->lo);
	cmd_add(im, ":");
	cmd_num(im, im->hi);
	cmd_add(im, " (UID FLAGS RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])");
	im->mode = M_HDRS;
	im->dst = h;
	im->n = 0;
	im->over = 0;
	im->expect = im->hi - im->lo + 1;
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	/* Drop slots the server sent nothing for (expunged meanwhile). */
	k = 0;
	for (i = 0; i < (int)(im->hi - im->lo + 1); i ++) {
		if (h[i].uid != 0) {
			if (k != i) {
				h[k] = h[i];
			}
			k ++;
		}
	}
	*n = k;
	return PM_OK;
}

int
pm_imap_headers_uid(pm_imap *im, unsigned long from_uid, pm_imap_hdr *h,
	int max, int *n, unsigned long *over)
{
	pm_imap_hdr t;
	int err, i, k;

	*n = 0;
	*over = 0;
	if (max <= 0 || from_uid == 0) {
		return PM_ERR_PARAM;
	}
	memset(h, 0, sizeof *h * (unsigned long)max);
	cmd_begin(im);
	cmd_add(im, "UID FETCH ");
	cmd_num(im, from_uid);
	cmd_add(im, ":* (UID FLAGS RFC822.SIZE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])");
	im->mode = M_UIDHDRS;
	im->dst = h;
	im->hi = (unsigned long)max;
	im->n = 0;
	im->over = 0;
	/* UIDs can have gaps, so this is at most what comes. */
	im->expect = im->uidnext > from_uid ? im->uidnext - from_uid : 0;
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	/* "n:*" always includes the last message, even if it's older. */
	k = 0;
	for (i = 0; i < (int)im->n; i ++) {
		if (h[i].uid >= from_uid) {
			if (k != i) {
				h[k] = h[i];
			}
			k ++;
		}
	}
	/* Oldest first as sent; hand them back newest first. */
	for (i = 0; i < k / 2; i ++) {
		t = h[i];
		h[i] = h[k - 1 - i];
		h[k - 1 - i] = t;
	}
	*n = k;
	*over = im->over;
	return PM_OK;
}

int
pm_imap_flags(pm_imap *im, unsigned long lo, unsigned long hi,
	pm_imap_flag *f, int max, int *n, unsigned long *over)
{
	int err;

	*n = 0;
	*over = 0;
	if (max <= 0 || lo == 0 || hi < lo) {
		return PM_ERR_PARAM;
	}
	cmd_begin(im);
	cmd_add(im, "UID FETCH ");
	cmd_num(im, lo);
	cmd_add(im, ":");
	cmd_num(im, hi);
	cmd_add(im, " (FLAGS)");
	im->mode = M_FLAGS;
	im->dst = f;
	im->hi = (unsigned long)max;
	im->n = 0;
	im->over = 0;
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	*n = (int)im->n;
	*over = im->over;
	return PM_OK;
}

int
pm_imap_structure(pm_imap *im, unsigned long uid, pm_imap_msg *m)
{
	int err, i, plain, html;
	pm_imap_part *p;

	memset(m, 0, sizeof *m);
	m->uid = uid;
	m->text = -1;
	cmd_begin(im);
	cmd_add(im, "UID FETCH ");
	cmd_num(im, uid);
	cmd_add(im, " (BODYSTRUCTURE " ENV_ITEM ")");
	im->mode = M_STRUCT;
	im->dst = m;
	im->n = 0;
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	if (im->n == 0) {
		return PM_ERR_GONE;
	}
	plain = html = -1;
	for (i = 0; i < m->nparts; i ++) {
		p = &m->part[i];
		if (p->attach || strcmp(p->type, "text") != 0) {
			continue;
		}
		if (plain < 0 && strcmp(p->subtype, "plain") == 0) {
			plain = i;
		} else if (html < 0 && strcmp(p->subtype, "html") == 0) {
			html = i;
		}
	}
	if (plain >= 0) {
		m->text = plain;
	} else if (html >= 0) {
		m->text = html;
		m->text_html = 1;
	}
	return PM_OK;
}

int
pm_imap_envelope(pm_imap *im, unsigned long uid, pm_imap_env *env)
{
	int err;

	memset(env, 0, sizeof *env);
	cmd_begin(im);
	cmd_add(im, "UID FETCH ");
	cmd_num(im, uid);
	cmd_add(im, " " ENV_ITEM);
	im->mode = M_ENV;
	im->dst = env;
	im->n = 0;
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	return im->n == 0 ? PM_ERR_GONE : PM_OK;
}

void
pm_imap_body_init(pm_imap_body *b, const pm_imap_msg *m, int part)
{
	const pm_imap_part *p;

	memset(b, 0, sizeof *b);
	b->uid = m->uid;
	b->more = 1;
	if (part < 0 || part >= m->nparts) {
		b->more = 0;
		return;
	}
	p = &m->part[part];
	copy_cut(b->section, p->section, sizeof b->section);
	b->size = p->size;
	/* No charset or one we don't know: UTF-8, which falls back to
	   windows-1252 byte by byte. */
	pm_textdec_init(&b->dec, p->enc, p->cs == PM_CS_UNKNOWN ? PM_CS_UTF8 : p->cs,
		strcmp(p->subtype, "html") == 0);
}

int
pm_imap_body_fetch(pm_imap *im, pm_imap_body *b, unsigned long cap,
	char *out, unsigned long max, unsigned long *len)
{
	int err;

	*len = 0;
	if (max < PM_TEXTDEC_OUT + 1 || cap == 0) {
		return PM_ERR_PARAM;
	}
	out[0] = 0;
	if (!b->more || b->section[0] == 0) {
		b->more = 0;
		return PM_OK;
	}
	cmd_begin(im);
	cmd_add(im, "UID FETCH ");
	cmd_num(im, b->uid);
	cmd_add(im, " BODY.PEEK[");
	cmd_add(im, b->section);
	cmd_add(im, "]<");
	cmd_num(im, b->offset);
	cmd_add(im, ".");
	cmd_num(im, cap);
	cmd_add(im, ">");
	im->mode = M_BODY;
	im->dst = b;
	im->n = 0;
	im->obuf = out;
	im->omax = max;
	im->olen = 0;
	im->fed = 0;
	im->litlen = 0;
	im->stopped = 0;
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	if (im->n == 0) {
		return PM_ERR_GONE;
	}
	b->offset += im->fed;
	b->more = im->stopped || (im->litlen >= cap
		&& (b->size == 0 || b->offset < b->size));
	if (!b->more) {
		im->olen += (unsigned long)pm_textdec_end(&b->dec, out + im->olen);
	}
	out[im->olen] = 0;
	*len = im->olen;
	return PM_OK;
}

static int
seen_store(pm_imap *im, unsigned long uid, const char *how)
{
	if (uid == 0) {
		return PM_ERR_PARAM;
	}
	cmd_begin(im);
	cmd_add(im, "UID STORE ");
	cmd_num(im, uid);
	cmd_add(im, how);
	return command(im);
}

int
pm_imap_seen(pm_imap *im, unsigned long uid)
{
	return seen_store(im, uid, " +FLAGS.SILENT (\\Seen)");
}

int
pm_imap_unseen(pm_imap *im, unsigned long uid)
{
	return seen_store(im, uid, " -FLAGS.SILENT (\\Seen)");
}

/* Before a LIST that finds Trash and the archive. */
static void
specials_reset(pm_imap *im)
{
	im->trash[0] = 0;
	im->allmail[0] = 0;
	im->trash_how = 0;
	im->arch_how = 0;
}

/* After it: Gmail's names for what it didn't find, on Gmail only. */
static void
specials_done(pm_imap *im)
{
	if (im->caps & PM_CAP_GMAIL) {
		if (im->trash[0] == 0) {
			strcpy(im->trash, "[Gmail]/Trash");
		}
		if (im->allmail[0] == 0) {
			strcpy(im->allmail, "[Gmail]/All Mail");
		}
	}
	im->specials = 1;
}

int
pm_imap_specials(pm_imap *im)
{
	int err;

	if (im->specials) {
		return PM_OK;
	}
	if (im->list_refused) {
		return PM_ERR_IMAP_NO;   /* once a session is enough */
	}
	specials_reset(im);
	cmd_begin(im);
	if ((im->caps & PM_CAP_SPECIALUSE) && (im->caps & PM_CAP_LISTEXT)) {
		cmd_add(im, "LIST (SPECIAL-USE) \"\" \"*\"");
	} else {
		cmd_add(im, "LIST \"\" \"*\"");
	}
	im->mode = M_LIST;
	im->dst = NULL;
	err = command(im);
	/* LIST (SPECIAL-USE) leaves out a plain Trash folder: look for one by name. */
	if (err == PM_OK && im->trash_how == 0 && !(im->caps & PM_CAP_GMAIL)
		&& (im->caps & PM_CAP_SPECIALUSE) && (im->caps & PM_CAP_LISTEXT))
	{
		cmd_begin(im);
		cmd_add(im, "LIST \"\" \"*\"");
		im->mode = M_LIST;
		err = command(im);
	}
	/*
	 * A refused LIST still leaves Gmail's names to try. Elsewhere it's
	 * an error, so a delete never expunges for want of a Trash it missed.
	 */
	if (err != PM_OK && (!(im->caps & PM_CAP_GMAIL)
		|| (err != PM_ERR_IMAP_NO && err != PM_ERR_IMAP_BAD)))
	{
		if (err == PM_ERR_IMAP_NO || err == PM_ERR_IMAP_BAD) {
			im->list_refused = 1;
		}
		return err;
	}
	specials_done(im);
	return PM_OK;
}

int
pm_imap_list(pm_imap *im, pm_imap_box *b, int max, int *n, char *delim)
{
	int err, i;

	*n = 0;
	specials_reset(im);
	im->delim = '/';
	cmd_begin(im);
	cmd_add(im, "LIST \"\" \"*\"");
	if ((im->caps & PM_CAP_SPECIALUSE) && (im->caps & PM_CAP_LISTEXT)) {
		cmd_add(im, " RETURN (SPECIAL-USE)");
	}
	im->mode = M_LIST;
	im->dst = b;
	im->n = 0;
	im->hi = max > 0 ? (unsigned long)max : 0;
	im->over = 0;
	err = command(im);
	im->dst = NULL;
	*n = (int)im->n;
	*delim = im->delim;
	if (err != PM_OK) {
		return err;
	}
	/* Of the folders marked as Trash by name, only the one picked keeps it. */
	for (i = 0; i < *n; i ++) {
		if ((b[i].flags & PM_BOX_TRASH) && strcmp(b[i].name, im->trash) != 0
			&& pm_imap_trash_name(b[i].name, *delim))
		{
			b[i].flags &= (unsigned char)~PM_BOX_TRASH;
		}
	}
	specials_done(im);
	return PM_OK;
}

static void
cmd_uid(pm_imap *im, const char *what, unsigned long uid)
{
	cmd_begin(im);
	cmd_add(im, what);
	cmd_num(im, uid);
}

int
pm_imap_move(pm_imap *im, unsigned long uid, const char *mailbox)
{
	char q[2 * PM_IMAP_BOX + 4];
	int err;

	if (uid == 0 || !pm_imap_quote(mailbox, q, sizeof q)) {
		return PM_ERR_PARAM;
	}
	im->copied = 0;
	cmd_uid(im, (im->caps & PM_CAP_MOVE) ? "UID MOVE " : "UID COPY ", uid);
	cmd_add(im, " ");
	cmd_add(im, q);
	/* Once a COPY is out, doing it all again could copy twice. */
	im->copied = !(im->caps & PM_CAP_MOVE);
	err = command(im);
	if (err != PM_OK || (im->caps & PM_CAP_MOVE)) {
		return err;
	}
	cmd_uid(im, "UID STORE ", uid);
	cmd_add(im, " +FLAGS.SILENT (\\Deleted)");
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	if (im->caps & PM_CAP_UIDPLUS) {
		cmd_uid(im, "UID EXPUNGE ", uid);
		err = command(im);
		if (err != PM_OK) {
			return err;
		}
	}
	im->copied = 0;
	return PM_OK;
}

int
pm_imap_copy(pm_imap *im, unsigned long uid, const char *mailbox)
{
	char q[2 * PM_IMAP_BOX + 4];

	if (uid == 0 || !pm_imap_quote(mailbox, q, sizeof q)) {
		return PM_ERR_PARAM;
	}
	cmd_uid(im, "UID COPY ", uid);
	cmd_add(im, " ");
	cmd_add(im, q);
	return command(im);
}

int
pm_imap_trash(pm_imap *im, unsigned long uid)
{
	int err;

	err = pm_imap_specials(im);
	if (err != PM_OK || im->trash[0] != 0) {
		return err != PM_OK ? err : pm_imap_move(im, uid, im->trash);
	}
	/* No Trash: deleted for good. */
	if (uid == 0) {
		return PM_ERR_PARAM;
	}
	cmd_uid(im, "UID STORE ", uid);
	cmd_add(im, " +FLAGS.SILENT (\\Deleted)");
	err = command(im);
	if (err != PM_OK) {
		return err;
	}
	if (im->caps & PM_CAP_UIDPLUS) {
		cmd_uid(im, "UID EXPUNGE ", uid);
		return command(im);
	}
	/*
	 * EXPUNGE takes every \Deleted message in the folder, so only when
	 * this is the only one; else it's left marked, which the cache skips.
	 */
	cmd_begin(im);
	cmd_add(im, "UID SEARCH DELETED");
	im->mode = M_SEARCH;
	im->lo = uid;
	im->hi = 0;
	im->n = 0;
	err = command(im);
	if (err != PM_OK || im->hi == 0 || im->n != 0) {
		return err;
	}
	cmd_begin(im);
	cmd_add(im, "EXPUNGE");
	return command(im);
}

int
pm_imap_archive(pm_imap *im, unsigned long uid)
{
	int err;

	err = pm_imap_specials(im);
	if (err == PM_OK && im->allmail[0] == 0) {
		return PM_ERR_PARAM;
	}
	return err != PM_OK ? err : pm_imap_move(im, uid, im->allmail);
}

int
pm_imap_noop(pm_imap *im)
{
	cmd_begin(im);
	cmd_add(im, "NOOP");
	return command(im);
}

int
pm_imap_logout(pm_imap *im)
{
	int err;

	cmd_begin(im);
	cmd_add(im, "LOGOUT");
	err = command(im);
	/* The server may close right after its BYE. */
	if (err == PM_ERR_IMAP_BYE) {
		return PM_OK;
	}
	return err;
}
