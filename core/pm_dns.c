/*
 * DNS A queries and replies as bytes (RFC 1035). Every read of a reply
 * is checked against its length, and compression pointers only go
 * backwards, a few times at most.
 */
#include "pm_dns.h"
#include "pm_err.h"

#define NAME_MAX_WIRE  255   /* a name in wire form, with its final 0 */
#define JUMPS_MAX      16    /* compression pointers followed in one name */
#define CNAME_MAX      8     /* CNAMEs followed in one answer */

#define TYPE_A      1
#define TYPE_CNAME  5
#define CLASS_IN    1

static unsigned int
get16(const unsigned char *p)
{
	return ((unsigned int)p[0] << 8) | p[1];
}

static void
put16(unsigned char *p, unsigned int v)
{
	p[0] = (unsigned char)(v >> 8);
	p[1] = (unsigned char)v;
}

static unsigned char
lower(unsigned char c)
{
	return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
}

/*
 * host in wire form, lowercased, in out (max bytes). One final dot is
 * allowed. Returns the length or -1.
 */
static int
host_wire(const char *host, unsigned char *out, unsigned long max)
{
	unsigned long w, lab, n;
	unsigned char c;
	const char *s;

	if (max > NAME_MAX_WIRE) {
		max = NAME_MAX_WIRE;
	}
	if (host == 0 || max < 2) {
		return -1;
	}
	lab = 0;            /* where the current label's length goes */
	w = 1;
	for (s = host; ; s ++) {
		c = (unsigned char)*s;
		if (c == '.' || c == 0) {
			n = w - lab - 1;
			if (n == 0) {
				/* empty label: only a final dot after a label */
				if (c == 0 && lab > 0) {
					out[lab] = 0;
					return (int)(lab + 1);
				}
				return -1;
			}
			if (n > 63) {
				return -1;
			}
			out[lab] = (unsigned char)n;
			lab = w;
			w = lab + 1;
			if (c == 0) {
				out[lab] = 0;
				return (int)(lab + 1);
			}
			continue;
		}
		if (c <= 0x20 || c >= 0x7F || w + 2 > max) {
			return -1;
		}
		out[w ++] = lower(c);
	}
}

/*
 * Walks the name at off in m. With out, writes it lowercased in wire
 * form (NAME_MAX_WIRE bytes at most); with cmp (a lowercase name in wire
 * form), compares it. *end gets the offset just past the name where it
 * starts. Returns its wire length, 0 if it isn't cmp, -1 if it can't be
 * read.
 */
static int
name_walk(const unsigned char *m, unsigned long len, unsigned long off,
	unsigned char *out, const unsigned char *cmp, unsigned long *end)
{
	unsigned long p, seg, n, i;
	unsigned int c, jumps;
	int w, ended, differs;
	unsigned char ch;

	p = off;
	seg = off;
	w = 0;
	jumps = 0;
	ended = 0;
	differs = 0;
	for (;;) {
		if (p >= len) {
			return -1;
		}
		c = m[p];
		if ((c & 0xC0) == 0xC0) {
			if (p + 1 >= len) {
				return -1;
			}
			if (!ended) {
				*end = p + 2;
				ended = 1;
			}
			n = ((unsigned long)(c & 0x3F) << 8) | m[p + 1];
			/* Each jump lands before the last, so it can't loop. */
			if (n >= seg || ++ jumps > JUMPS_MAX) {
				return -1;
			}
			p = n;
			seg = n;
			continue;
		}
		if (c & 0xC0) {
			return -1;      /* label types 01 and 10 aren't used */
		}
		if ((unsigned long)w + 1 + c > NAME_MAX_WIRE || p + 1 + c > len) {
			return -1;
		}
		/* cmp is a whole name: a length byte that matches has its label after it. */
		if (cmp != 0 && !differs && cmp[w] != c) {
			differs = 1;
		}
		if (out != 0) {
			out[w] = (unsigned char)c;
		}
		w ++;
		if (c == 0) {
			if (!ended) {
				*end = p + 1;
			}
			break;
		}
		for (i = 0; i < c; i ++) {
			ch = lower(m[p + 1 + i]);
			if (cmp != 0 && !differs && cmp[w] != ch) {
				differs = 1;
			}
			if (out != 0) {
				out[w] = ch;
			}
			w ++;
		}
		p += 1 + c;
	}
	return differs ? 0 : w;
}

int
pm_dns_ipv4(const char *host, unsigned char addr[4])
{
	unsigned int part, v, digits;
	unsigned char a[4];
	const char *s;

	if (host == 0) {
		return 0;
	}
	part = 0;
	v = 0;
	digits = 0;
	for (s = host; ; s ++) {
		if (*s >= '0' && *s <= '9') {
			v = v * 10 + (unsigned int)(*s - '0');
			if (++ digits > 3 || v > 255) {
				return 0;
			}
			continue;
		}
		if (digits == 0 || (*s != '.' && *s != 0)) {
			return 0;
		}
		a[part ++] = (unsigned char)v;
		if (*s == 0) {
			break;
		}
		if (part == 4) {
			return 0;
		}
		v = 0;
		digits = 0;
	}
	if (part != 4) {
		return 0;
	}
	addr[0] = a[0];
	addr[1] = a[1];
	addr[2] = a[2];
	addr[3] = a[3];
	return 1;
}

int
pm_dns_query(unsigned char *buf, unsigned long max, const char *host,
	unsigned int id)
{
	int n;

	if (max < 12 + 1 + 4) {
		return PM_ERR_PARAM;
	}
	n = host_wire(host, buf + 12, max - 12 - 4);
	if (n < 0) {
		return PM_ERR_PARAM;
	}
	put16(buf, id & 0xFFFF);
	put16(buf + 2, 0x0100);         /* a standard query, recursion desired */
	put16(buf + 4, 1);              /* one question */
	put16(buf + 6, 0);
	put16(buf + 8, 0);
	put16(buf + 10, 0);
	put16(buf + 12 + n, TYPE_A);
	put16(buf + 12 + n + 2, CLASS_IN);
	return 12 + n + 4;
}

int
pm_dns_reply(const unsigned char *m, unsigned long len, const char *host,
	unsigned int id, unsigned char addr[4])
{
	unsigned char t[NAME_MAX_WIRE];
	unsigned long p, r, e, rd, rdlen, cn;
	unsigned int flags, rcode, qd, an, i, hop;
	unsigned int type, klass;
	int w, bad;

	if (len < 12 || get16(m) != (id & 0xFFFF)) {
		return PM_DNS_SKIP;
	}
	flags = get16(m + 2);
	if (!(flags & 0x8000) || (flags & 0x7800)) {
		return PM_DNS_SKIP;         /* not a response to a standard query */
	}
	rcode = flags & 0x0F;
	qd = get16(m + 4);
	an = get16(m + 6);
	if (host_wire(host, t, sizeof t) < 0) {
		return PM_ERR_PARAM;
	}
	if (qd != 1) {
		/* Some servers leave the question out of an error. */
		return (qd == 0 && rcode != 0) ? PM_DNS_FAIL : PM_DNS_SKIP;
	}
	if (name_walk(m, len, 12, 0, t, &p) <= 0 || p + 4 > len
		|| get16(m + p) != TYPE_A || get16(m + p + 2) != CLASS_IN)
	{
		return PM_DNS_SKIP;
	}
	p += 4;
	if (rcode == 3) {
		return PM_ERR_DNS;          /* NXDOMAIN */
	}
	if (rcode != 0) {
		return PM_DNS_FAIL;
	}

	/* t is the name wanted: an A for it, else a CNAME to follow. */
	bad = 0;
	for (hop = 0; hop <= CNAME_MAX; hop ++) {
		r = p;
		cn = 0;
		for (i = 0; i < an; i ++) {
			w = name_walk(m, len, r, 0, t, &e);
			if (w < 0 || e + 10 > len) {
				bad = 1;
				break;
			}
			type = get16(m + e);
			klass = get16(m + e + 2);
			rdlen = get16(m + e + 8);
			rd = e + 10;
			if (rd + rdlen > len) {
				bad = 1;
				break;
			}
			if (w > 0 && klass == CLASS_IN) {
				if (type == TYPE_A && rdlen == 4) {
					addr[0] = m[rd];
					addr[1] = m[rd + 1];
					addr[2] = m[rd + 2];
					addr[3] = m[rd + 3];
					return PM_OK;
				}
				if (type == TYPE_CNAME && cn == 0) {
					cn = rd;
				}
			}
			r = rd + rdlen;
		}
		if (cn == 0) {
			break;
		}
		/* rd >= 12, so cn != 0 means one was found. */
		if (name_walk(m, len, cn, t, 0, &e) <= 0) {
			bad = 1;
			break;
		}
	}
	if (bad) {
		return PM_DNS_SKIP;
	}
	/* Truncated: the A may be in what was cut off. */
	return (flags & 0x0200) ? PM_DNS_FAIL : PM_ERR_DNS;
}
