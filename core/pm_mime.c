#include <string.h>

#include "pm_mime.h"

/* Bounded output for the string decoders. */
typedef struct {
	char *p;
	unsigned long n, max;
} outbuf;

static void
out_c(outbuf *o, char c)
{
	if (o->n + 1 < o->max) {
		o->p[o->n ++] = c;
	}
}

static void
out_cp(outbuf *o, unsigned long cp)
{
	char tmp[4];
	int i, k;

	k = pm_mime_latin1(cp, tmp);
	for (i = 0; i < k; i ++) {
		out_c(o, tmp[i]);
	}
}

static int
lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int
is_ws(int c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

int
pm_mime_ieq(const char *a, const char *b)
{
	while (*a != 0 && lower((unsigned char)*a) == lower((unsigned char)*b)) {
		a ++;
		b ++;
	}
	return *a == 0 && *b == 0;
}

int
pm_mime_iprefix(const char *s, const char *prefix)
{
	while (*prefix != 0) {
		if (lower((unsigned char)*s) != lower((unsigned char)*prefix)) {
			return 0;
		}
		s ++;
		prefix ++;
	}
	return 1;
}

int
pm_mime_charset(const char *name)
{
	if (pm_mime_ieq(name, "utf-8") || pm_mime_ieq(name, "utf8")) {
		return PM_CS_UTF8;
	}
	if (pm_mime_ieq(name, "us-ascii") || pm_mime_ieq(name, "ascii")) {
		return PM_CS_ASCII;
	}
	if (pm_mime_ieq(name, "iso-8859-1") || pm_mime_ieq(name, "iso8859-1")
		|| pm_mime_ieq(name, "iso_8859-1") || pm_mime_ieq(name, "latin1")
		|| pm_mime_ieq(name, "windows-1252") || pm_mime_ieq(name, "cp1252")) {
		return PM_CS_CP1252;
	}
	if (pm_mime_ieq(name, "iso-8859-15") || pm_mime_ieq(name, "iso8859-15")
		|| pm_mime_ieq(name, "latin9") || pm_mime_ieq(name, "latin-9")) {
		return PM_CS_LATIN9;
	}
	return PM_CS_UNKNOWN;
}

int
pm_mime_encoding(const char *name)
{
	if (pm_mime_ieq(name, "quoted-printable")) {
		return PM_TE_QP;
	}
	if (pm_mime_ieq(name, "base64")) {
		return PM_TE_BASE64;
	}
	return PM_TE_NONE;
}

/* windows-1252 0x80 to 0x9F; 0 where it has nothing. */
static const unsigned short cp1252_hi[32] = {
	0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
	0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
	0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
	0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178
};

static unsigned long
cp1252(unsigned char b)
{
	if (b >= 0x80 && b < 0xA0) {
		return cp1252_hi[b - 0x80] != 0 ? cp1252_hi[b - 0x80] : 0xFFFDUL;
	}
	return b;
}

static unsigned long
latin9(unsigned char b)
{
	switch (b) {
	case 0xA4: return 0x20AC;
	case 0xA6: return 0x0160;
	case 0xA8: return 0x0161;
	case 0xB4: return 0x017D;
	case 0xB8: return 0x017E;
	case 0xBC: return 0x0152;
	case 0xBD: return 0x0153;
	case 0xBE: return 0x0178;
	default:   return b;
	}
}

static int
put_s(char *out, const char *s)
{
	int n;

	for (n = 0; s[n] != 0; n ++) {
		out[n] = s[n];
	}
	return n;
}

int
pm_mime_latin1(unsigned long cp, char *out)
{
	if (cp < 0x80) {
		out[0] = (char)cp;
		return 1;
	}
	if (cp == 0xA0) {
		out[0] = ' ';
		return 1;
	}
	if (cp == 0xAD) {
		return 0;
	}
	if (cp > 0xA0 && cp <= 0xFF) {
		out[0] = (char)cp;
		return 1;
	}
	switch (cp) {
	case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x2032:
	case 0x02BC:
		out[0] = '\'';
		return 1;
	case 0x201C: case 0x201D: case 0x201E: case 0x201F: case 0x2033:
		out[0] = '"';
		return 1;
	case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014:
	case 0x2015: case 0x2212:
		out[0] = '-';
		return 1;
	case 0x2026: return put_s(out, "...");
	case 0x2022: case 0x2023: case 0x25CF: case 0x2043:
		out[0] = '*';
		return 1;
	case 0x2002: case 0x2003: case 0x2004: case 0x2005: case 0x2006:
	case 0x2007: case 0x2008: case 0x2009: case 0x200A: case 0x202F:
	case 0x205F: case 0x3000:
		out[0] = ' ';
		return 1;
	case 0x200B: case 0x200C: case 0x200D: case 0x200E: case 0x200F:
	case 0x2060: case 0xFEFF: case 0xFE0F: case 0xFE0E:
		return 0;
	case 0x2028: case 0x2029:
		out[0] = '\n';
		return 1;
	case 0x20AC: return put_s(out, "EUR");
	case 0x2122: return put_s(out, "(TM)");
	case 0x2039: out[0] = '<'; return 1;
	case 0x203A: out[0] = '>'; return 1;
	case 0x2190: return put_s(out, "<-");
	case 0x2192: return put_s(out, "->");
	case 0x02C6: out[0] = '^'; return 1;
	case 0x02DC: out[0] = '~'; return 1;
	case 0x0152: return put_s(out, "OE");
	case 0x0153: return put_s(out, "oe");
	case 0x0160: out[0] = 'S'; return 1;
	case 0x0161: out[0] = 's'; return 1;
	case 0x0178: out[0] = 'Y'; return 1;
	case 0x017D: out[0] = 'Z'; return 1;
	case 0x017E: out[0] = 'z'; return 1;
	case 0x0192: out[0] = 'f'; return 1;
	case 0x2020: out[0] = '+'; return 1;
	case 0x2030: return put_s(out, "%o");
	default:
		out[0] = '?';
		return 1;
	}
}

void
pm_cs_init(pm_cs_dec *d, int cs)
{
	/* 8-bit text labelled US-ASCII is usually UTF-8 or Latin-1. */
	d->cs = cs == PM_CS_ASCII ? PM_CS_UTF8 : cs;
	d->cp = 0;
	d->need = 0;
	d->nsaved = 0;
}

/* The bytes of an unfinished UTF-8 sequence, read as windows-1252. */
static int
cs_flush(pm_cs_dec *d, unsigned long *cp)
{
	int i, n;

	n = d->nsaved;
	for (i = 0; i < n; i ++) {
		cp[i] = cp1252(d->saved[i]);
	}
	d->nsaved = 0;
	d->need = 0;
	return n;
}

int
pm_cs_byte(pm_cs_dec *d, unsigned char b, unsigned long *cp)
{
	int n;

	switch (d->cs) {
	case PM_CS_UTF8:
		break;
	case PM_CS_CP1252:
		cp[0] = cp1252(b);
		return 1;
	case PM_CS_LATIN9:
		cp[0] = latin9(b);
		return 1;
	default:
		cp[0] = b < 0x80 ? b : 0xFFFDUL;
		return 1;
	}

	n = 0;
	if (d->need > 0) {
		if ((b & 0xC0) == 0x80) {
			d->saved[d->nsaved ++] = b;
			d->cp = (d->cp << 6) | (b & 0x3F);
			if (-- d->need == 0) {
				d->nsaved = 0;
				cp[0] = d->cp;
				return 1;
			}
			return 0;
		}
		n = cs_flush(d, cp);
	}
	if (b < 0x80) {
		cp[n ++] = b;
	} else if (b >= 0xC2 && b < 0xE0) {
		d->cp = b & 0x1F;
		d->need = 1;
	} else if (b >= 0xE0 && b < 0xF0) {
		d->cp = b & 0x0F;
		d->need = 2;
	} else if (b >= 0xF0 && b < 0xF5) {
		d->cp = b & 0x07;
		d->need = 3;
	} else {
		cp[n ++] = cp1252(b);
	}
	if (d->need > 0) {
		d->saved[0] = b;
		d->nsaved = 1;
	}
	return n;
}

int
pm_cs_end(pm_cs_dec *d, unsigned long *cp)
{
	if (d->cs != PM_CS_UTF8) {
		return 0;
	}
	return cs_flush(d, cp);
}

void
pm_te_init(pm_te_dec *d, int te)
{
	d->te = te;
	d->st = 0;
	d->acc = 0;
	d->n = 0;
	d->hex = 0;
}

static int
hexval(int c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	c = lower(c);
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	return -1;
}

static int
b64val(int c)
{
	if (c >= 'A' && c <= 'Z') {
		return c - 'A';
	}
	if (c >= 'a' && c <= 'z') {
		return c - 'a' + 26;
	}
	if (c >= '0' && c <= '9') {
		return c - '0' + 52;
	}
	if (c == '+' || c == '-') {
		return 62;
	}
	if (c == '/' || c == '_') {
		return 63;
	}
	return -1;
}

int
pm_te_byte(pm_te_dec *d, unsigned char c, unsigned char *out)
{
	int v;

	if (d->te == PM_TE_BASE64) {
		if (c == '=') {
			/* Padding ends a group early. */
			v = 0;
			if (d->n == 2) {
				out[v ++] = (unsigned char)(d->acc >> 4);
			} else if (d->n == 3) {
				out[v ++] = (unsigned char)(d->acc >> 10);
				out[v ++] = (unsigned char)(d->acc >> 2);
			}
			d->n = 0;
			d->acc = 0;
			return v;
		}
		v = b64val(c);
		if (v < 0) {
			return 0;
		}
		d->acc = (d->acc << 6) | (unsigned long)v;
		if (++ d->n < 4) {
			return 0;
		}
		out[0] = (unsigned char)(d->acc >> 16);
		out[1] = (unsigned char)(d->acc >> 8);
		out[2] = (unsigned char)d->acc;
		d->n = 0;
		d->acc = 0;
		return 3;
	}
	if (d->te != PM_TE_QP) {
		out[0] = c;
		return 1;
	}
	switch (d->st) {
	case 0:
		if (c == '=') {
			d->st = 1;
			return 0;
		}
		out[0] = c;
		return 1;
	case 1:
		if (c == '\r') {
			d->st = 3;
			return 0;
		}
		if (c == '\n') {
			d->st = 0;
			return 0;
		}
		if (c == ' ' || c == '\t') {
			/* A soft break only if the line ends after the spaces. */
			d->hex = c == '\t';
			d->st = 4;
			return 0;
		}
		v = hexval(c);
		if (v < 0) {
			out[0] = '=';
			out[1] = c;
			d->st = 0;
			return 2;
		}
		d->hex = v;
		d->st = 2;
		return 0;
	case 2:
		v = hexval(c);
		d->st = 0;
		if (v < 0) {
			out[0] = '=';
			out[1] = (unsigned char)"0123456789ABCDEF"[d->hex];
			out[2] = c;
			return 3;
		}
		out[0] = (unsigned char)(d->hex * 16 + v);
		return 1;
	case 3:
		d->st = 0;
		if (c == '\n') {
			return 0;
		}
		return pm_te_byte(d, c, out);
	default:
		if (c == ' ' || c == '\t') {
			return 0;
		}
		if (c == '\r') {
			d->st = 3;
			return 0;
		}
		d->st = 0;
		if (c == '\n') {
			return 0;
		}
		/* Text after all: "=", one space for the run, and on. */
		out[0] = '=';
		out[1] = d->hex ? '\t' : ' ';
		return 2 + pm_te_byte(d, c, out + 2);
	}
}

static unsigned long
te_buf(int te, const char *in, unsigned long len, unsigned char *out,
	unsigned long max)
{
	pm_te_dec d;
	unsigned char tmp[3];
	unsigned long i, n;
	int k, j;

	pm_te_init(&d, te);
	n = 0;
	for (i = 0; i < len; i ++) {
		k = pm_te_byte(&d, (unsigned char)in[i], tmp);
		for (j = 0; j < k && n < max; j ++) {
			out[n ++] = tmp[j];
		}
	}
	return n;
}

unsigned long
pm_mime_qp(const char *in, unsigned long len, unsigned char *out,
	unsigned long max)
{
	return te_buf(PM_TE_QP, in, len, out, max);
}

unsigned long
pm_mime_b64(const char *in, unsigned long len, unsigned char *out,
	unsigned long max)
{
	return te_buf(PM_TE_BASE64, in, len, out, max);
}

unsigned long
pm_mime_b64_encode(const unsigned char *in, unsigned long len, char *out,
	unsigned long max)
{
	static const char abc[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned long i, n, v;

	if ((len + 2) / 3 * 4 + 1 > max) {
		return 0;
	}
	n = 0;
	for (i = 0; i + 2 < len; i += 3) {
		v = ((unsigned long)in[i] << 16) | ((unsigned long)in[i + 1] << 8) | in[i + 2];
		out[n ++] = abc[(v >> 18) & 63];
		out[n ++] = abc[(v >> 12) & 63];
		out[n ++] = abc[(v >> 6) & 63];
		out[n ++] = abc[v & 63];
	}
	if (i < len) {
		v = (unsigned long)in[i] << 16;
		if (i + 1 < len) {
			v |= (unsigned long)in[i + 1] << 8;
		}
		out[n ++] = abc[(v >> 18) & 63];
		out[n ++] = abc[(v >> 12) & 63];
		out[n ++] = i + 1 < len ? abc[(v >> 6) & 63] : '=';
		out[n ++] = '=';
	}
	out[n] = 0;
	return n;
}

/*
 * An encoded word at s: "=?charset?B?text?=". Returns its length, or 0
 * if it isn't one. Sets the charset, encoding and text bounds.
 */
static unsigned long
ew_parse(const char *s, char *cs, unsigned long csmax, int *enc,
	const char **text, unsigned long *tlen)
{
	unsigned long i, n;

	if (s[0] != '=' || s[1] != '?') {
		return 0;
	}
	i = 2;
	n = 0;
	while (s[i] != 0 && s[i] != '?' && !is_ws((unsigned char)s[i])) {
		/* "*lang" after the charset (RFC 2231) is dropped. */
		if (s[i] == '*') {
			csmax = n + 1;
		}
		if (n + 1 < csmax) {
			cs[n ++] = s[i];
		}
		i ++;
	}
	cs[n] = 0;
	if (s[i] != '?' || n == 0) {
		return 0;
	}
	i ++;
	if (lower((unsigned char)s[i]) == 'b') {
		*enc = PM_TE_BASE64;
	} else if (lower((unsigned char)s[i]) == 'q') {
		*enc = PM_TE_QP;
	} else {
		return 0;
	}
	if (s[i + 1] != '?') {
		return 0;
	}
	i += 2;
	*text = s + i;
	while (s[i] != 0 && !(s[i] == '?' && s[i + 1] == '=')) {
		if (is_ws((unsigned char)s[i])) {
			return 0;
		}
		i ++;
	}
	if (s[i] == 0) {
		return 0;
	}
	*tlen = (unsigned long)(s + i - *text);
	return i + 2;
}

static void
cs_out(outbuf *o, pm_cs_dec *d, unsigned char b)
{
	unsigned long cp[PM_CS_OUT];
	int i, k;

	k = pm_cs_byte(d, b, cp);
	for (i = 0; i < k; i ++) {
		if (cp[i] < 0x20 || cp[i] == 0x7F) {
			cp[i] = ' ';
		}
		out_cp(o, cp[i]);
	}
}

static void
cs_out_end(outbuf *o, pm_cs_dec *d)
{
	unsigned long cp[PM_CS_OUT];
	int i, k;

	k = pm_cs_end(d, cp);
	for (i = 0; i < k; i ++) {
		out_cp(o, cp[i]);
	}
}

void
pm_mime_header(const char *in, char *out, unsigned long max)
{
	outbuf o;
	pm_cs_dec raw, ew;
	pm_te_dec te;
	char cs[24], prevcs[24];
	unsigned char tmp[3];
	const char *text;
	unsigned long i, n, tlen, j;
	int enc, k, m, last_ew, ws, in_ew;

	if (max == 0) {
		return;
	}
	o.p = out;
	o.n = 0;
	o.max = max;
	pm_cs_init(&raw, PM_CS_UTF8);
	pm_cs_init(&ew, PM_CS_UNKNOWN);
	prevcs[0] = 0;
	last_ew = 0;
	in_ew = 0;
	ws = 0;
	i = 0;
	while (in[i] != 0) {
		n = ew_parse(in + i, cs, sizeof cs, &enc, &text, &tlen);
		if (n > 0) {
			cs_out_end(&o, &raw);
			if (!last_ew || !pm_mime_ieq(cs, prevcs)) {
				if (in_ew) {
					cs_out_end(&o, &ew);
				}
				pm_cs_init(&ew, pm_mime_charset(cs));
				strcpy(prevcs, cs);
			}
			if (ws && !last_ew && o.n > 0) {
				out_c(&o, ' ');
			}
			ws = 0;
			pm_te_init(&te, enc);
			for (j = 0; j < tlen; j ++) {
				k = pm_te_byte(&te, (unsigned char)(enc == PM_TE_QP && text[j] == '_'
					? ' ' : text[j]), tmp);
				for (m = 0; m < k; m ++) {
					cs_out(&o, &ew, tmp[m]);
				}
			}
			last_ew = 1;
			in_ew = 1;
			i += n;
			continue;
		}
		if (is_ws((unsigned char)in[i])) {
			ws = 1;
			i ++;
			continue;
		}
		if (in_ew) {
			cs_out_end(&o, &ew);
			in_ew = 0;
		}
		if (ws && o.n > 0) {
			out_c(&o, ' ');
		}
		ws = 0;
		last_ew = 0;
		cs_out(&o, &raw, (unsigned char)in[i]);
		i ++;
	}
	cs_out_end(&o, &raw);
	if (in_ew) {
		cs_out_end(&o, &ew);
	}
	/* Trim and collapse what decoding produced. */
	n = 0;
	ws = 0;
	for (j = 0; j < o.n; j ++) {
		if (out[j] == ' ') {
			ws = 1;
			continue;
		}
		if (ws && n > 0) {
			out[n ++] = ' ';
		}
		ws = 0;
		out[n ++] = out[j];
	}
	out[n] = 0;
}

/* in[a..b) decoded onto the end of out (n bytes so far). Returns the new length. */
static unsigned long
addr_part(char *in, unsigned long a, unsigned long b, char *out,
	unsigned long n, unsigned long max)
{
	char c;

	c = in[b];
	in[b] = 0;
	pm_mime_header(in + a, out + n, max - n);
	in[b] = c;
	return n + strlen(out + n);
}

void
pm_mime_addrs(char *in, char *out, unsigned long max)
{
	unsigned long i, a, lt, start, n, len, j, k;
	int q, ang, par, has_lt, special;
	char c;

	if (max == 0) {
		return;
	}
	n = 0;
	i = 0;
	for (;;) {
		while (in[i] == ' ' || in[i] == '\t' || in[i] == ',') {
			i ++;
		}
		if (in[i] == 0) {
			break;
		}
		/* One address is in[a..i); lt is its first '<' outside quotes and comments. */
		a = i;
		lt = 0;
		q = ang = par = has_lt = 0;
		for (; in[i] != 0; i ++) {
			c = in[i];
			if (q) {
				if (c == '\\' && in[i + 1] != 0) {
					i ++;
				} else if (c == '"') {
					q = 0;
				}
			} else if (c == '"') {
				q = 1;
			} else if (c == '(') {
				par ++;
			} else if (c == ')') {
				par -= par > 0;
			} else if (par > 0) {
				continue;
			} else if (c == '<') {
				if (!has_lt) {
					lt = i;
					has_lt = 1;
				}
				ang = 1;
			} else if (c == '>') {
				ang = 0;
			} else if (c == ',' && !ang) {
				break;
			}
		}
		start = n;
		if (n > 0) {
			if (n + 3 > max) {
				break;
			}
			out[n ++] = ',';
			out[n ++] = ' ';
		}
		if (has_lt && lt > a) {
			len = addr_part(in, a, lt, out, n, max) - n;
			/* Only a name from encoded words; raw specials are the sender's own syntax. */
			special = 0;
			for (j = a; j + 1 < lt && !special; j ++) {
				special = in[j] == '=' && in[j + 1] == '?';
			}
			for (j = 0; j < len && special == 1; j ++) {
				if (strchr(",;:<>@()[]\\\"", out[n + j]) != NULL) {
					special = 2;
				}
			}
			if (special == 2 && out[n] != '"') {
				/* Quotes and backslashes in the name are dropped, then it's quoted. */
				for (j = k = 0; j < len; j ++) {
					if (out[n + j] != '"' && out[n + j] != '\\') {
						out[n + k ++] = out[n + j];
					}
				}
				len = k;
				if (n + len + 2 < max) {
					memmove(out + n + 1, out + n, len);
					out[n] = '"';
					out[n + len + 1] = '"';
					len += 2;
				}
			}
			n += len;
			if (len > 0 && n + 1 < max) {
				out[n ++] = ' ';
			}
			out[n] = 0;
			a = lt;
		}
		n = addr_part(in, a, i, out, n, max);
		if (n + 1 >= max && start > 0) {
			n = start;   /* didn't fit whole */
			break;
		}
	}
	out[n] = 0;
}

/* Copy s[a..b) to out trimmed, without surrounding quotes, unescaped. */
static void
copy_name(const char *s, unsigned long a, unsigned long b, char *out,
	unsigned long max)
{
	unsigned long n;

	while (a < b && s[a] == ' ') {
		a ++;
	}
	while (b > a && s[b - 1] == ' ') {
		b --;
	}
	if (b - a >= 2 && (s[a] == '"' || s[a] == '\'') && s[b - 1] == s[a]) {
		a ++;
		b --;
	}
	n = 0;
	while (a < b) {
		if (s[a] == '\\' && a + 1 < b) {
			a ++;
		}
		if (n + 1 < max) {
			out[n ++] = s[a];
		}
		a ++;
	}
	out[n] = 0;
}

void
pm_mime_from(const char *in, char *out, unsigned long max)
{
	char s[PM_HS_FROM];
	unsigned long i, lt, gt, lp, rp, end;
	int q;

	if (max == 0) {
		return;
	}
	pm_mime_header(in, s, sizeof s);
	lt = gt = lp = rp = 0;
	end = strlen(s);
	q = 0;
	for (i = 0; s[i] != 0; i ++) {
		if (s[i] == '\\' && q && s[i + 1] != 0) {
			i ++;
			continue;
		}
		if (s[i] == '"') {
			q = !q;
		} else if (!q && s[i] == '<' && lt == 0) {
			lt = i + 1;
		} else if (!q && s[i] == '>' && lt != 0 && gt == 0) {
			gt = i + 1;
		} else if (!q && s[i] == '(' && lp == 0) {
			lp = i + 1;
		} else if (!q && s[i] == ')' && lp != 0 && rp == 0) {
			rp = i + 1;
		} else if (!q && s[i] == ',' && (lt == 0 || gt != 0)) {
			end = i;
			break;
		}
	}
	if (lt != 0) {
		copy_name(s, 0, lt - 1, out, max);
		if (out[0] == 0) {
			copy_name(s, lt, gt != 0 ? gt - 1 : end, out, max);
		}
		return;
	}
	if (lp != 0 && rp != 0 && rp - 1 > lp) {
		copy_name(s, lp, rp - 1, out, max);
		if (out[0] != 0) {
			return;
		}
	}
	copy_name(s, 0, lp != 0 ? lp - 1 : end, out, max);
}

static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";

static int
read_num(const char *s, unsigned long *i, int *v)
{
	int n;

	n = 0;
	*v = 0;
	while (s[*i] >= '0' && s[*i] <= '9' && n < 6) {
		*v = *v * 10 + (s[*i] - '0');
		(*i) ++;
		n ++;
	}
	return n;
}

static void
skip_sp(const char *s, unsigned long *i)
{
	while (s[*i] == ' ' || s[*i] == '\t' || s[*i] == ','
		|| (s[*i] == '-' && !(s[*i + 1] >= '0' && s[*i + 1] <= '9'))) {
		(*i) ++;
	}
}

/* Days since 1970-01-01 for a proleptic Gregorian date. */
static long
days_from_civil(long y, int m, int d)
{
	long era, yoe, doy, doe;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097L + doe - 719468L;
}

int
pm_mime_date(const char *s, pm_date *d)
{
	unsigned long i;
	long days, secs;
	int v, n, k, sign;
	char z[6];

	memset(d, 0, sizeof *d);
	i = 0;
	skip_sp(s, &i);
	/* Optional day name. */
	if (!(s[i] >= '0' && s[i] <= '9')) {
		while (s[i] != 0 && s[i] != ',' && s[i] != ' ') {
			i ++;
		}
		skip_sp(s, &i);
	}
	if (read_num(s, &i, &v) == 0 || v < 1 || v > 31) {
		return 0;
	}
	d->day = v;
	skip_sp(s, &i);
	d->mon = 0;
	for (k = 0; k < 12; k ++) {
		if (lower((unsigned char)s[i]) == months[k * 3]
			&& lower((unsigned char)s[i + 1]) == months[k * 3 + 1]
			&& lower((unsigned char)s[i + 2]) == months[k * 3 + 2]) {
			d->mon = k + 1;
			break;
		}
	}
	if (d->mon == 0) {
		return 0;
	}
	while (s[i] != 0 && s[i] != ' ' && s[i] != '-') {
		i ++;
	}
	skip_sp(s, &i);
	if (s[i] == '-') {
		i ++;
	}
	n = read_num(s, &i, &v);
	if (n == 0) {
		return 0;
	}
	if (n <= 2) {
		v += v < 50 ? 2000 : 1900;
	} else if (n == 3) {
		v += 1900;
	}
	d->year = v;
	skip_sp(s, &i);
	if (read_num(s, &i, &v) > 0 && s[i] == ':') {
		d->hour = v;
		i ++;
		read_num(s, &i, &v);
		d->min = v;
		if (s[i] == ':') {
			i ++;
			read_num(s, &i, &v);
			d->sec = v;
		}
	}
	while (s[i] == ' ' || s[i] == '\t') {
		i ++;
	}
	if (s[i] == '+' || s[i] == '-') {
		sign = s[i] == '-' ? -1 : 1;
		i ++;
		if (read_num(s, &i, &v) == 4) {
			d->tz = sign * (long)(v / 100 * 60 + v % 100);
		}
	} else {
		/* US zone names; UT, GMT, Z and the rest count as UTC. */
		for (n = 0; n < 5 && ((s[i] >= 'A' && s[i] <= 'Z')
			|| (s[i] >= 'a' && s[i] <= 'z')); n ++) {
			z[n] = (char)lower((unsigned char)s[i ++]);
		}
		z[n] = 0;
		if (n == 3 && z[2] == 't' && (z[1] == 's' || z[1] == 'd')) {
			k = z[0] == 'e' ? 5 : z[0] == 'c' ? 6 : z[0] == 'm' ? 7
				: z[0] == 'p' ? 8 : 0;
			if (k != 0) {
				d->tz = (long)(z[1] == 'd' ? 1 - k : -k) * 60;
			}
		}
	}
	if (d->hour > 23 || d->min > 59 || d->sec > 60) {
		d->hour = d->min = d->sec = 0;
	}
	days = days_from_civil(d->year, d->mon, d->day);
	secs = days * 86400L + d->hour * 3600L + d->min * 60L + d->sec - d->tz * 60L;
	d->when = secs > 0 ? (unsigned long)secs : 0;
	return 1;
}

void
pm_mime_date_short(const pm_date *d, char *out)
{
	int n, y;

	n = 0;
	if (d->mon < 1 || d->mon > 12) {
		out[0] = 0;
		return;
	}
	if (d->day >= 10) {
		out[n ++] = (char)('0' + d->day / 10);
	}
	out[n ++] = (char)('0' + d->day % 10);
	out[n ++] = ' ';
	out[n ++] = (char)(months[(d->mon - 1) * 3] - 32);
	out[n ++] = months[(d->mon - 1) * 3 + 1];
	out[n ++] = months[(d->mon - 1) * 3 + 2];
	out[n ++] = ' ';
	y = d->year % 10000;
	out[n ++] = (char)('0' + y / 1000);
	out[n ++] = (char)('0' + y / 100 % 10);
	out[n ++] = (char)('0' + y / 10 % 10);
	out[n ++] = (char)('0' + y % 10);
	out[n] = 0;
}

/* HTML */

#define H_TEXT    0
#define H_TAG     1
#define H_ENT     2
#define H_COMMENT 3

/* Named entities for 160 to 207 and 208 to 255, in order. */
static const char ent_latin1a[] =
	"nbsp iexcl cent pound curren yen brvbar sect uml copy ordf laquo "
	"not shy reg macr deg plusmn sup2 sup3 acute micro para middot cedil "
	"sup1 ordm raquo frac14 frac12 frac34 iquest Agrave Aacute Acirc "
	"Atilde Auml Aring AElig Ccedil Egrave Eacute Ecirc Euml Igrave Iacute "
	"Icirc Iuml ";

static const char ent_latin1b[] =
	"ETH Ntilde Ograve Oacute Ocirc Otilde Ouml times Oslash "
	"Ugrave Uacute Ucirc Uuml Yacute THORN szlig agrave aacute acirc atilde "
	"auml aring aelig ccedil egrave eacute ecirc euml igrave iacute icirc "
	"iuml eth ntilde ograve oacute ocirc otilde ouml divide oslash ugrave "
	"uacute ucirc uuml yacute thorn yuml ";

static const char ent_other[] =
	"amp lt gt quot apos hellip mdash ndash lsquo rsquo sbquo ldquo rdquo "
	"bdquo bull trade euro zwnj zwj thinsp ensp emsp lrm rlm dagger permil "
	"OElig oelig Scaron scaron Yuml rarr larr minus prime Prime ";

static const unsigned short ent_other_cp[] = {
	38, 60, 62, 34, 39, 0x2026, 0x2014, 0x2013, 0x2018, 0x2019, 0x201A,
	0x201C, 0x201D, 0x201E, 0x2022, 0x2122, 0x20AC, 0x200C, 0x200D, 0x2009,
	0x2002, 0x2003, 0x200E, 0x200F, 0x2020, 0x2030, 0x0152, 0x0153, 0x0160,
	0x0161, 0x0178, 0x2192, 0x2190, 0x2212, 0x2032, 0x2033
};

/* Index of name in a space-separated list, or -1. */
static int
list_find(const char *list, const char *name)
{
	int idx, n;

	idx = 0;
	while (*list != 0) {
		for (n = 0; name[n] != 0 && list[n] == name[n]; n ++) {
		}
		if (name[n] == 0 && list[n] == ' ') {
			return idx;
		}
		while (*list != ' ') {
			list ++;
		}
		list ++;
		idx ++;
	}
	return -1;
}

static unsigned long
ent_value(const char *e)
{
	unsigned long v;
	int i, k;

	if (e[0] == '#') {
		v = 0;
		if (e[1] == 'x' || e[1] == 'X') {
			if (e[2] == 0) {
				return 0;
			}
			for (i = 2; e[i] != 0; i ++) {
				k = hexval((unsigned char)e[i]);
				if (k < 0) {
					return 0;
				}
				v = v * 16 + (unsigned long)k;
			}
		} else {
			if (e[1] == 0) {
				return 0;
			}
			for (i = 1; e[i] != 0; i ++) {
				if (e[i] < '0' || e[i] > '9') {
					return 0;
				}
				v = v * 10 + (unsigned long)(e[i] - '0');
			}
		}
		if (v >= 0x80 && v < 0xA0) {
			v = cp1252((unsigned char)v);
		}
		return v == 0 || v > 0x10FFFFUL ? 0xFFFDUL : v;
	}
	k = list_find(ent_latin1a, e);
	if (k >= 0) {
		return 160UL + (unsigned long)k;
	}
	k = list_find(ent_latin1b, e);
	if (k >= 0) {
		return 208UL + (unsigned long)k;
	}
	k = list_find(ent_other, e);
	if (k >= 0) {
		return ent_other_cp[k];
	}
	return 0;
}

void
pm_html_init(pm_html *h)
{
	memset(h, 0, sizeof *h);
}

static int
h_text(pm_html *h, unsigned long c, unsigned long *out, int n)
{
	if (h->skip) {
		return n;
	}
	if (h->started) {
		if (h->nl > 0) {
			out[n ++] = '\n';
			if (h->nl > 1) {
				out[n ++] = '\n';
			}
		} else if (h->sp) {
			out[n ++] = ' ';
		}
	}
	if (h->bullet) {
		out[n ++] = '*';
		out[n ++] = ' ';
	}
	h->nl = 0;
	h->sp = 0;
	h->bullet = 0;
	h->started = 1;
	out[n ++] = c;
	return n;
}

static int
tag_is(const pm_html *h, const char *list)
{
	return list_find(list, h->tag) >= 0;
}

static void
h_break(pm_html *h, int k)
{
	if (h->nl < k) {
		h->nl = k;
	}
}

static void
h_tag(pm_html *h)
{
	if (h->tag[0] == 0) {
		return;
	}
	if (h->skip) {
		if (h->tclose && tag_is(h, "script style title ")) {
			h->skip = 0;
		}
		return;
	}
	if (tag_is(h, "script style title ")) {
		h->skip = !h->tclose;
	} else if (tag_is(h, "br ")) {
		if (h->nl < 2) {
			h->nl ++;
		}
	} else if (tag_is(h, "p h1 h2 h3 h4 h5 h6 blockquote table ul ol pre hr ")) {
		h_break(h, 2);
		if (tag_is(h, "pre ")) {
			h->pre = !h->tclose;
		}
	} else if (tag_is(h, "div tr li dt dd dl section article header footer "
		"address center form nav main aside figure caption ")) {
		h_break(h, 1);
		if (!h->tclose && tag_is(h, "li ")) {
			h->bullet = 1;
		}
	} else if (tag_is(h, "td th ")) {
		h->sp = 1;
	}
}

/* An entity that didn't resolve: its text as it was. */
static int
h_ent_literal(pm_html *h, unsigned long *out, int n)
{
	int i;

	n = h_text(h, '&', out, n);
	for (i = 0; i < h->elen; i ++) {
		n = h_text(h, (unsigned char)h->ent[i], out, n);
	}
	h->elen = 0;
	return n;
}

static int
h_cp(pm_html *h, unsigned long c, unsigned long *out, int n)
{
	unsigned long v;

	switch (h->st) {
	case H_TAG:
		if (c == '<' && h->tquote == 0) {
			/* A stray < (as in script text) starts over. */
			h->st = H_TEXT;
			break;
		}
		if (h->tquote != 0) {
			if (c == (unsigned long)h->tquote) {
				h->tquote = 0;
			}
			return n;
		}
		if (!h->tname) {
			if (h->tlen == 0 && !h->tclose && c == '/') {
				h->tclose = 1;
				return n;
			}
			if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
				|| (c >= '0' && c <= '9') || (c == '!' && h->tlen == 0)
				|| (c == '-' && h->tlen > 0)) {
				if (h->tlen + 1 < (int)sizeof h->tag) {
					h->tag[h->tlen ++] = (char)lower((int)c);
					h->tag[h->tlen] = 0;
				}
				if (h->tlen == 3 && h->tag[0] == '!' && h->tag[1] == '-'
					&& h->tag[2] == '-') {
					h->st = H_COMMENT;
					h->dashes = 0;
				}
				return n;
			}
			h->tname = 1;
		}
		if (c == '"' || c == '\'') {
			h->tquote = (int)c;
		} else if (c == '>') {
			h->st = H_TEXT;
			h_tag(h);
		}
		return n;
	case H_COMMENT:
		if (c == '>' && h->dashes >= 2) {
			h->st = H_TEXT;
		} else if (c == '-') {
			h->dashes ++;
		} else {
			h->dashes = 0;
		}
		return n;
	case H_ENT:
		if (c == ';') {
			h->ent[h->elen] = 0;
			v = ent_value(h->ent);
			h->st = H_TEXT;
			if (v == 0) {
				n = h_ent_literal(h, out, n);
				return h_text(h, ';', out, n);
			}
			h->elen = 0;
			if (v == ' ' || v == 0xA0) {
				v = 0xA0;
			}
			return h_text(h, v, out, n);
		}
		if (((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
			|| (c >= '0' && c <= '9') || (c == '#' && h->elen == 0))
			&& h->elen + 1 < (int)sizeof h->ent) {
			h->ent[h->elen ++] = (char)c;
			return n;
		}
		h->st = H_TEXT;
		n = h_ent_literal(h, out, n);
		return h_cp(h, c, out, n);
	default:
		break;
	}
	if (c == '<') {
		h->st = H_TAG;
		h->tlen = 0;
		h->tag[0] = 0;
		h->tclose = 0;
		h->tquote = 0;
		h->tname = 0;
		return n;
	}
	if (h->skip) {
		return n;
	}
	if (c == '&') {
		h->st = H_ENT;
		h->elen = 0;
		return n;
	}
	if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') {
		if (h->pre) {
			if (c == '\n') {
				if (h->started) {
					out[n ++] = '\n';
				}
			} else if (c != '\r') {
				n = h_text(h, ' ', out, n);
			}
		} else {
			h->sp = 1;
		}
		return n;
	}
	return h_text(h, c, out, n);
}

int
pm_html_cp(pm_html *h, unsigned long c, unsigned long *out)
{
	return h_cp(h, c, out, 0);
}

int
pm_html_end(pm_html *h, unsigned long *out)
{
	if (h->st == H_ENT) {
		h->st = H_TEXT;
		return h_ent_literal(h, out, 0);
	}
	return 0;
}

void
pm_textdec_init(pm_textdec *d, int te, int cs, int is_html)
{
	pm_te_init(&d->te, te);
	pm_cs_init(&d->cs, cs);
	pm_html_init(&d->html);
	d->is_html = is_html;
}

/* Code points after the charset step to Latin-1 text. */
static int
text_cps(pm_textdec *d, const unsigned long *cp, int k, char *out, int n)
{
	unsigned long h[24];
	int i, j, m;

	for (i = 0; i < k; i ++) {
		if (d->is_html) {
			m = pm_html_cp(&d->html, cp[i], h);
			for (j = 0; j < m; j ++) {
				n += pm_mime_latin1(h[j], out + n);
			}
			continue;
		}
		if (cp[i] == '\r' || (cp[i] < 0x20 && cp[i] != '\n' && cp[i] != '\t')
			|| cp[i] == 0x7F) {
			continue;
		}
		if (cp[i] == '\t') {
			out[n ++] = ' ';
			continue;
		}
		n += pm_mime_latin1(cp[i], out + n);
	}
	return n;
}

int
pm_textdec_byte(pm_textdec *d, unsigned char b, char *out)
{
	unsigned char raw[3];
	unsigned long cp[PM_CS_OUT];
	int i, k, n;

	n = 0;
	k = pm_te_byte(&d->te, b, raw);
	for (i = 0; i < k; i ++) {
		n = text_cps(d, cp, pm_cs_byte(&d->cs, raw[i], cp), out, n);
	}
	return n;
}

int
pm_textdec_end(pm_textdec *d, char *out)
{
	unsigned long cp[24];
	int n, k, j;

	n = text_cps(d, cp, pm_cs_end(&d->cs, cp), out, 0);
	if (d->is_html) {
		k = pm_html_end(&d->html, cp);
		for (j = 0; j < k; j ++) {
			n += pm_mime_latin1(cp[j], out + n);
		}
	}
	return n;
}

/* Header scanner */

#define HS_START 0
#define HS_NAME  1
#define HS_VALUE 2
#define HS_SKIP  3

void
pm_hdrscan_init(pm_hdrscan *s)
{
	memset(s, 0, sizeof *s);
}

static void
hs_put(pm_hdrscan *s, char c)
{
	char *p;
	unsigned long max;
	int f;

	f = s->field - 1;
	if (f < 0) {
		return;
	}
	p = f == 0 ? s->from : f == 1 ? s->subj : s->date;
	max = f == 0 ? sizeof s->from : f == 1 ? sizeof s->subj : sizeof s->date;
	if (s->flen[f] + 1 < max) {
		p[s->flen[f] ++] = c;
	}
}

void
pm_hdrscan_byte(pm_hdrscan *s, unsigned char c)
{
	if (c == '\r') {
		return;
	}
	switch (s->st) {
	case HS_START:
		if (c == ' ' || c == '\t') {
			/* Folded line: more of the last field. */
			s->st = HS_VALUE;
			hs_put(s, ' ');
			return;
		}
		if (c == '\n') {
			s->field = 0;
			return;
		}
		s->field = 0;
		s->nlen = 0;
		s->st = HS_NAME;
		/* fall through */
	case HS_NAME:
		if (c == ':') {
			s->name[s->nlen] = 0;
			if (pm_mime_ieq(s->name, "from")) {
				s->field = 1;
			} else if (pm_mime_ieq(s->name, "subject")) {
				s->field = 2;
			} else if (pm_mime_ieq(s->name, "date")) {
				s->field = 3;
			}
			/* A repeated field keeps its first value. */
			if (s->field != 0 && s->flen[s->field - 1] != 0) {
				s->field = 0;
			}
			s->st = HS_VALUE;
		} else if (c == '\n') {
			s->st = HS_START;
		} else if (s->nlen + 1 < (int)sizeof s->name) {
			s->name[s->nlen ++] = (char)c;
		}
		return;
	default:
		if (c == '\n') {
			s->st = HS_START;
			return;
		}
		hs_put(s, (char)c);
		return;
	}
}

void
pm_hdrscan_end(pm_hdrscan *s)
{
	s->from[s->flen[0]] = 0;
	s->subj[s->flen[1]] = 0;
	s->date[s->flen[2]] = 0;
}
