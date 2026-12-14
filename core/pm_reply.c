/* Reply and forward texts, see pm_reply.h. */
#include <string.h>

#include "pm_reply.h"
#include "pm_sig.h"
#include "pm_smtp.h"

#define CUT_NOTE  "\n(cut off)\n"
#define CUT_ROOM  (sizeof CUT_NOTE)

typedef struct {
	char *out;
	unsigned long max, n;    /* n bytes written, out[n] is always NUL */
} wr;

static void
wr_init(wr *w, char *out, unsigned long max)
{
	w->out = out;
	w->max = max;
	w->n = 0;
	if (max > 0) {
		out[0] = 0;
	}
}

/* Room left before the cut note's space. */
static unsigned long
wr_room(const wr *w)
{
	return w->n + 1 + CUT_ROOM < w->max ? w->max - 1 - CUT_ROOM - w->n : 0;
}

/* Writes what fits of s; 0 if it didn't all fit. */
static int
wr_put(wr *w, const char *s, unsigned long len)
{
	unsigned long room;

	room = wr_room(w);
	if (len > room) {
		memcpy(w->out + w->n, s, room);
		w->n += room;
		w->out[w->n] = 0;
		return 0;
	}
	memcpy(w->out + w->n, s, len);
	w->n += len;
	w->out[w->n] = 0;
	return 1;
}

static int
wr_str(wr *w, const char *s)
{
	return wr_put(w, s, strlen(s));
}

/* The cut note, in the room kept for it. */
static void
wr_cut(wr *w)
{
	if (w->n + CUT_ROOM <= w->max) {
		memcpy(w->out + w->n, CUT_NOTE, CUT_ROOM);
		w->n += CUT_ROOM - 1;
	}
}

/* Text after a header, with prefix on each line; trailing blank lines dropped. */
static unsigned long
wr_text(wr *w, const char *prefix, const char *text, unsigned long len, int cut)
{
	unsigned long i, e, pl;

	while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == ' ')) {
		len --;
	}
	pl = strlen(prefix);
	for (i = 0; i < len; i = e + 1) {
		for (e = i; e < len && text[e] != '\n'; e ++) {
		}
		/* Cut at a line, unless the one line is most of the room. */
		if (pl + (e - i) + 1 > wr_room(w) && w->n > w->max / 2) {
			cut = 1;
			break;
		}
		if (e == i && pl > 0) {
			if (!wr_put(w, prefix, pl - (prefix[pl - 1] == ' '))) {
				cut = 1;
				break;
			}
		} else if (!wr_put(w, prefix, pl) || !wr_put(w, text + i, e - i)) {
			cut = 1;
			break;
		}
		if (!wr_put(w, "\n", 1)) {
			cut = 1;
			break;
		}
	}
	if (cut) {
		wr_cut(w);
	}
	return w->n;
}

/* Does s start with prefix up to and with its ':' (any case)? */
static int
has_prefix(const char *s, const char *prefix)
{
	unsigned char a, b;

	for (; *prefix != 0; s ++, prefix ++) {
		a = (unsigned char)*s;
		b = (unsigned char)*prefix;
		if (a >= 'A' && a <= 'Z') {
			a = (unsigned char)(a + 32);
		}
		if (b >= 'A' && b <= 'Z') {
			b = (unsigned char)(b + 32);
		}
		if (a != b) {
			return 0;
		}
		if (b == ':') {
			return 1;
		}
	}
	return 1;
}

void
pm_reply_subject(const char *subj, const char *prefix, char *out,
	unsigned long max)
{
	unsigned long n;

	if (max == 0) {
		return;
	}
	while (*subj == ' ') {
		subj ++;
	}
	n = 0;
	if (!has_prefix(subj, prefix)
		&& !(has_prefix(prefix, "fwd:") && has_prefix(subj, "fw:")))
	{
		while (prefix[n] != 0 && n + 1 < max) {
			out[n] = prefix[n];
			n ++;
		}
	}
	while (*subj != 0 && n + 1 < max) {
		out[n ++] = *subj ++;
	}
	out[n] = 0;
}

/* Is addr in the list? */
static int
in_list(const char *list, const char *addr, pm_smtp_addr *a)
{
	int r;

	for (;;) {
		r = pm_smtp_addr_next(&list, a);
		if (r == 0) {
			return 0;
		}
		if (r > 0 && pm_mime_ieq(a->addr, addr)) {
			return 1;
		}
	}
}

const char *
pm_reply_to(const pm_imap_env *e, const char *self)
{
	pm_smtp_addr a;
	const char *p;

	p = e->from;
	if (self != NULL && self[0] != 0 && e->to[0] != 0
		&& pm_smtp_addr_next(&p, &a) > 0 && pm_mime_ieq(a.addr, self))
	{
		return e->to;
	}
	return e->replyto[0] != 0 ? e->replyto : e->from;
}

/* A name needs quotes if it has any of these. */
static int
needs_quotes(const char *s)
{
	for (; *s != 0; s ++) {
		if (strchr(",;:<>@()[]\\\"", *s) != NULL) {
			return 1;
		}
	}
	return 0;
}

int
pm_reply_cc(const pm_imap_env *e, const char *to, const char *self,
	char *out, unsigned long max)
{
	pm_smtp_addr a, b;
	char one[PM_SMTP_NAME + PM_SMTP_ADDR + 8];
	const char *p;
	unsigned long n, len, k;
	int list, r, count, q, named;

	if (max == 0) {
		return 0;
	}
	out[0] = 0;
	n = 0;
	count = 0;
	for (list = 0; list < 2; list ++) {
		p = list == 0 ? e->to : e->cc;
		for (;;) {
			r = pm_smtp_addr_next(&p, &a);
			if (r == 0) {
				break;
			}
			if (r < 0 || pm_mime_ieq(a.addr, self) || in_list(to, a.addr, &b)
				|| in_list(out, a.addr, &b))
			{
				continue;
			}
			len = 0;
			named = a.name[0] != 0 && !pm_mime_ieq(a.name, a.addr);
			if (named) {
				q = needs_quotes(a.name);
				if (q) {
					one[len ++] = '"';
				}
				for (k = 0; a.name[k] != 0; k ++) {
					if (a.name[k] != '"' && a.name[k] != '\\') {
						one[len ++] = a.name[k];
					}
				}
				if (q) {
					one[len ++] = '"';
				}
				one[len ++] = ' ';
				one[len ++] = '<';
			}
			k = strlen(a.addr);
			memcpy(one + len, a.addr, k);
			len += k;
			if (named) {
				one[len ++] = '>';
			}
			if (n + (n > 0 ? 2 : 0) + len + 1 > max) {
				continue;
			}
			if (n > 0) {
				out[n ++] = ',';
				out[n ++] = ' ';
			}
			memcpy(out + n, one, len);
			n += len;
			out[n] = 0;
			count ++;
		}
	}
	return count;
}

void
pm_reply_refs(const pm_imap_env *e, char *out, unsigned long max)
{
	const char *s, *q;
	unsigned long rl, il, n;

	if (max == 0) {
		return;
	}
	s = e->refs;
	rl = strlen(s);
	il = strlen(e->msgid);
	/* The oldest IDs go until the rest and the Message-ID fit. */
	while (rl > 0 && rl + 1 + il + 1 > max) {
		q = strchr(s, '>');
		if (q == NULL) {
			rl = 0;
			break;
		}
		q ++;
		while (*q == ' ') {
			q ++;
		}
		rl -= (unsigned long)(q - s);
		s = q;
	}
	n = 0;
	if (rl > 0) {
		memcpy(out, s, rl);
		n = rl;
	}
	if (il > 0 && n + (n > 0) + il + 1 <= max) {
		if (n > 0) {
			out[n ++] = ' ';
		}
		memcpy(out + n, e->msgid, il);
		n += il;
	}
	out[n] = 0;
}

unsigned long
pm_reply_quote(char *out, unsigned long max, const char *sig, const char *date,
	const char *who, const char *text, unsigned long len, int cut)
{
	wr w;
	unsigned long n;

	n = pm_sig_text(out, max / 2, sig);
	wr_init(&w, out + n, max - n);
	wr_str(&w, "\n\nOn ");
	wr_str(&w, date[0] != 0 ? date : "an earlier day");
	wr_str(&w, ", ");
	wr_str(&w, who[0] != 0 ? who : "someone");
	wr_str(&w, " wrote:\n");
	return n + wr_text(&w, "> ", text, len, cut);
}

static void
wr_field(wr *w, const char *name, const char *v)
{
	if (v[0] != 0) {
		wr_str(w, name);
		wr_str(w, v);
		wr_str(w, "\n");
	}
}

unsigned long
pm_reply_forward(char *out, unsigned long max, const char *sig, const pm_imap_msg *m,
	const pm_imap_hdr *h, const char *text, unsigned long len, int cut)
{
	const pm_imap_env *e;
	wr w;
	unsigned long k;
	int i, n;

	e = &m->env;
	k = pm_sig_text(out, max / 2, sig);
	wr_init(&w, out + k, max - k);
	wr_str(&w, "\n\n---------- Forwarded message ----------\n");
	wr_field(&w, "From: ", e->have && e->from[0] != 0 ? e->from : h->from);
	wr_field(&w, "Date: ", e->have && e->date[0] != 0 ? e->date : h->date);
	wr_field(&w, "Subject: ", e->have && e->subject[0] != 0 ? e->subject : h->subject);
	wr_field(&w, "To: ", e->to);
	if (e->cc[0] != 0) {
		wr_field(&w, "Cc: ", e->cc);
	}
	n = 0;
	for (i = 0; i < m->nparts; i ++) {
		if (!m->part[i].attach) {
			continue;
		}
		wr_str(&w, n == 0 ? "Not included: " : ", ");
		if (m->part[i].name[0] != 0) {
			wr_str(&w, m->part[i].name);
		} else {
			wr_str(&w, m->part[i].type);
			wr_str(&w, "/");
			wr_str(&w, m->part[i].subtype);
		}
		n ++;
	}
	if (n > 0) {
		wr_str(&w, "\n");
	}
	wr_str(&w, "\n");
	return k + wr_text(&w, "", text, len, cut);
}
