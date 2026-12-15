/*
 * See pm_wire.h. Each struct is its fields in order; char arrays go as
 * they are (their sizes are the same on both sides), ints and longs as
 * 4 bytes big-endian.
 */
#include <string.h>
#include "pm_wire.h"

void
pm_wire_start(pm_wire *w, void *buf, unsigned long max, int out)
{
	w->p = (unsigned char *)buf;
	w->len = 0;
	w->max = max;
	w->out = out;
	w->over = 0;
}

static void
bytes(pm_wire *w, void *v, unsigned long n)
{
	if (w->len + n > w->max) {
		w->over = 1;
		return;
	}
	if (w->out) {
		memcpy(w->p + w->len, v, n);
	} else {
		memcpy(v, w->p + w->len, n);
	}
	w->len += n;
}

static void
u32(pm_wire *w, unsigned long *v)
{
	unsigned char *b;

	if (w->len + 4 > w->max) {
		w->over = 1;
		return;
	}
	b = w->p + w->len;
	if (w->out) {
		b[0] = (unsigned char)(*v >> 24);
		b[1] = (unsigned char)(*v >> 16);
		b[2] = (unsigned char)(*v >> 8);
		b[3] = (unsigned char)*v;
	} else {
		*v = ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16)
			| ((unsigned long)b[2] << 8) | b[3];
	}
	w->len += 4;
}

static void
i32(pm_wire *w, int *v)
{
	unsigned long u;

	u = (unsigned long)(long)*v;
	u32(w, &u);
	if (!w->out) {
		*v = (int)(long)u;
	}
}

void
pm_wire_hdr(pm_wire *w, pm_imap_hdr *h)
{
	u32(w, &h->seq);
	u32(w, &h->uid);
	u32(w, &h->size);
	u32(w, &h->when);
	bytes(w, &h->flags, 1);
	bytes(w, h->from, sizeof h->from);
	bytes(w, h->subject, sizeof h->subject);
	bytes(w, h->date, sizeof h->date);
}

void
pm_wire_acct(pm_wire *w, pm_eng_acct *a)
{
	bytes(w, a->address, sizeof a->address);
	bytes(w, a->password, sizeof a->password);
	bytes(w, a->imap_host, sizeof a->imap_host);
	bytes(w, a->smtp_host, sizeof a->smtp_host);
	bytes(w, a->helper_host, sizeof a->helper_host);
	bytes(w, a->pair_id, sizeof a->pair_id);
	bytes(w, a->pair_key, sizeof a->pair_key);
	bytes(w, a->name, sizeof a->name);
	bytes(w, a->sig, sizeof a->sig);
	bytes(w, a->cache, sizeof a->cache);
	bytes(w, a->queue, sizeof a->queue);
	bytes(w, a->labels, sizeof a->labels);
	bytes(w, a->tickets, sizeof a->tickets);
	i32(w, &a->via);
	i32(w, &a->fs);
	i32(w, &a->ready);
	u32(w, &a->imap_port);
	u32(w, &a->smtp_port);
	u32(w, &a->helper_port);
	u32(w, &a->last_dhe);
	u32(w, &a->body_cap);
	u32(w, &a->cache_budget);
}

void
pm_wire_view(pm_wire *w, pm_eng_view *v)
{
	int i;

	bytes(w, v->folder, sizeof v->folder);
	i32(w, &v->nhdr);
	i32(w, &v->nbody);
	u32(w, &v->uidvalidity);
	i32(w, &v->qfolder);
	i32(w, &v->qall);
	u32(w, &v->exists);
	i32(w, &v->newn);

	i32(w, &v->online);
	i32(w, &v->in_open);
	i32(w, &v->err_online);
	i32(w, &v->why);
	i32(w, &v->retries);
	u32(w, &v->last);
	u32(w, &v->idle_ms);
	bytes(w, v->what, sizeof v->what);

	i32(w, &v->im_err);
	i32(w, &v->selected);
	i32(w, &v->specials);
	u32(w, &v->uidnext);
	u32(w, &v->rx);
	bytes(w, v->allmail, sizeof v->allmail);
	bytes(w, v->text, sizeof v->text);
	bytes(w, v->code, sizeof v->code);
	bytes(w, v->alert, sizeof v->alert);
	bytes(w, v->note, sizeof v->note);

	pm_wire_hdr(w, &v->cur);
	i32(w, &v->has_text);
	i32(w, &v->more);
	i32(w, &v->restart);
	i32(w, &v->env_have);
	u32(w, &v->body_size);
	u32(w, &v->body_offset);
	u32(w, &v->textlen);
	bytes(w, v->to, sizeof v->to);
	bytes(w, v->cc, sizeof v->cc);
	bytes(w, v->att, sizeof v->att);

	i32(w, &v->folders.n);
	bytes(w, &v->folders.delim, 1);
	for (i = 0; i < PM_FOLDERS_MAX; i ++) {
		bytes(w, v->folders.b[i].name, sizeof v->folders.b[i].name);
		bytes(w, &v->folders.b[i].flags, 1);
		i32(w, &v->qwait[i]);
	}

	i32(w, &v->reached);
	i32(w, &v->test_dhe);
	bytes(w, v->s_text, sizeof v->s_text);
	bytes(w, v->s_code, sizeof v->s_code);
	bytes(w, v->s_bad, sizeof v->s_bad);
	bytes(w, v->s_msgid, sizeof v->s_msgid);
}
