/* The queue of changes for the server, see pm_queue.h. */
#include <string.h>

#include "pm_queue.h"
#include "pm_plat.h"
#include "pm_prog.h"

/*
 * Record 0: "pMQ3", entry count (2 bytes), then each entry: uid 4,
 * uidvalidity 4, op 1, tries 1, folder and dest (PM_CACHE_NAME each, NUL
 * padded). "pMQ2" had no dest and "pMQ1" 24 bytes for the folder and no
 * dest; both still read.
 */
#define MAGIC     "pMQ3"
#define MAGIC2    "pMQ2"
#define MAGIC1    "pMQ1"
#define NAME1     24
#define HEAD      6
#define ENT       (10 + 2 * PM_CACHE_NAME)
#define REC_MAX   (HEAD + PM_QUEUE_MAX * ENT)

static unsigned char b[REC_MAX];   /* the record, read or being written */

static void
put32(unsigned char *p, unsigned long v)
{
	p[0] = (unsigned char)(v >> 24);
	p[1] = (unsigned char)(v >> 16);
	p[2] = (unsigned char)(v >> 8);
	p[3] = (unsigned char)v;
}

static unsigned long
get32(const unsigned char *p)
{
	return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16)
		| ((unsigned long)p[2] << 8) | (unsigned long)p[3];
}

int
pm_queue_open(pm_queue *q, const char *store)
{
	pm_queue_ent *e;
	unsigned long len, ent, name;
	long h;
	int i, n, dest;

	memset(q, 0, sizeof *q);
	if (strlen(store) >= sizeof q->store) {
		return PM_ERR_PARAM;
	}
	strcpy(q->store, store);
	h = pm_plat_store_open(store);
	if (h < 0) {
		return (int)h;
	}
	if (pm_plat_store_get(h, 0, b, sizeof b, &len) != PM_OK || len < HEAD
		|| len > sizeof b
		|| (memcmp(b, MAGIC, 4) != 0 && memcmp(b, MAGIC2, 4) != 0
		&& memcmp(b, MAGIC1, 4) != 0))
	{
		pm_plat_store_close(h);
		return PM_OK;
	}
	pm_plat_store_close(h);
	name = memcmp(b, MAGIC1, 4) == 0 ? NAME1 : PM_CACHE_NAME;
	dest = memcmp(b, MAGIC, 4) == 0;
	ent = 10 + name + (dest ? PM_CACHE_NAME : 0);
	n = (b[4] << 8) | b[5];
	if (n > PM_QUEUE_MAX || len != HEAD + (unsigned long)n * ent) {
		return PM_OK;
	}
	for (i = 0; i < n; i ++) {
		const unsigned char *p = b + HEAD + (unsigned long)i * ent;

		e = &q->e[q->n];
		e->uid = get32(p);
		e->uidvalidity = get32(p + 4);
		e->op = p[8];
		e->tries = p[9];
		memcpy(e->folder, p + 10, name);
		e->folder[name - 1] = 0;
		e->dest[0] = 0;
		if (dest) {
			memcpy(e->dest, p + 10 + name, PM_CACHE_NAME);
			e->dest[PM_CACHE_NAME - 1] = 0;
		}
		if (e->op >= PM_Q_SEEN && e->op <= PM_Q_LABEL && e->uid != 0
			&& (e->op == PM_Q_LABEL) == (e->dest[0] != 0))
		{
			q->n ++;
		}
	}
	return PM_OK;
}

/* Copies s to out, cut to fit. */
static void
note(char *out, unsigned long max, const char *s)
{
	unsigned long n = strlen(s);

	if (n >= max) {
		n = max - 1;
	}
	memcpy(out, s, n);
	out[n] = 0;
}

static int
save(const pm_queue *q)
{
	const pm_queue_ent *e;
	unsigned long len;
	long h;
	int i, err;

	memcpy(b, MAGIC, 4);
	b[4] = (unsigned char)(q->n >> 8);
	b[5] = (unsigned char)q->n;
	for (i = 0; i < q->n; i ++) {
		unsigned char *p = b + HEAD + i * ENT;

		e = &q->e[i];
		put32(p, e->uid);
		put32(p + 4, e->uidvalidity);
		p[8] = e->op;
		p[9] = e->tries;
		memset(p + 10, 0, 2 * PM_CACHE_NAME);
		strcpy((char *)p + 10, e->folder);
		strcpy((char *)p + 10 + PM_CACHE_NAME, e->dest);
	}
	len = HEAD + (unsigned long)q->n * ENT;
	h = pm_plat_store_open(q->store);
	if (h < 0) {
		return (int)h;
	}
	err = pm_plat_store_put(h, 0, b, len, NULL, 0);
	pm_plat_store_close(h);
	return err == PM_OK ? PM_OK : PM_ERR_STORE;
}

static int
add(pm_queue *q, int op, const char *folder, unsigned long uidvalidity,
	unsigned long uid, const char *dest)
{
	pm_queue_ent *e, old;
	int i, other, at;

	if (uid == 0 || op < PM_Q_SEEN || op > PM_Q_LABEL
		|| strlen(folder) >= PM_CACHE_NAME || strlen(dest) >= PM_CACHE_NAME
		|| (op == PM_Q_LABEL) != (dest[0] != 0))
	{
		return PM_ERR_PARAM;
	}
	other = op == PM_Q_SEEN ? PM_Q_UNSEEN : op == PM_Q_UNSEEN ? PM_Q_SEEN : 0;
	at = -1;
	for (i = 0; i < q->n; i ++) {
		e = &q->e[i];
		if (e->uid != uid || e->uidvalidity != uidvalidity
			|| strcmp(e->folder, folder) != 0)
		{
			continue;
		}
		if (e->op == op && strcmp(e->dest, dest) == 0) {
			return PM_OK;
		}
		if (e->op == other) {
			/* Read then unread (or the other way): only the last goes. */
			old = *e;
			at = i;
			memmove(e, e + 1, sizeof *e * (unsigned long)(q->n - i - 1));
			q->n --;
			break;
		}
	}
	if (q->n >= PM_QUEUE_MAX) {
		return PM_ERR_NOMEM;
	}
	e = &q->e[q->n ++];
	memset(e, 0, sizeof *e);
	e->uid = uid;
	e->uidvalidity = uidvalidity;
	e->op = (unsigned char)op;
	strcpy(e->folder, folder);
	strcpy(e->dest, dest);
	if (save(q) != PM_OK) {
		/* Back as it was, with the entry this one replaced in its place. */
		q->n --;
		if (at >= 0) {
			memmove(&q->e[at + 1], &q->e[at],
				sizeof *e * (unsigned long)(q->n - at));
			q->e[at] = old;
			q->n ++;
		}
		return PM_ERR_STORE;
	}
	return PM_OK;
}

int
pm_queue_add(pm_queue *q, int op, const char *folder,
	unsigned long uidvalidity, unsigned long uid)
{
	return op == PM_Q_LABEL ? PM_ERR_PARAM : add(q, op, folder, uidvalidity, uid, "");
}

int
pm_queue_add_label(pm_queue *q, const char *folder, unsigned long uidvalidity,
	unsigned long uid, const char *label)
{
	return add(q, PM_Q_LABEL, folder, uidvalidity, uid, label);
}

int
pm_queue_count(const pm_queue *q, const char *folder)
{
	int i, n;

	n = 0;
	for (i = 0; i < q->n; i ++) {
		if (folder == NULL || strcmp(q->e[i].folder, folder) == 0) {
			n ++;
		}
	}
	return n;
}

int
pm_queue_apply(const pm_queue *q, pm_cache *c, const char *folder)
{
	const pm_queue_ent *e;
	pm_imap_hdr h;
	int i, k, err;

	for (i = 0; i < q->n; i ++) {
		e = &q->e[i];
		if (strcmp(e->folder, folder) != 0
			|| e->uidvalidity != pm_cache_uidvalidity(c))
		{
			continue;
		}
		k = pm_cache_hdr_find(c, e->uid);
		if (k < 0 || e->op == PM_Q_LABEL) {
			continue;
		}
		if (e->op == PM_Q_SEEN || e->op == PM_Q_UNSEEN) {
			int want = e->op == PM_Q_SEEN ? PM_IMAP_SEEN : 0;

			err = pm_cache_hdr(c, k, &h);
			if (err == PM_OK && (h.flags & PM_IMAP_SEEN) != want) {
				err = pm_cache_hdr_flags(c, e->uid, (unsigned char)(h.flags
					^ PM_IMAP_SEEN));
			}
		} else {
			err = pm_cache_drop(c, e->uid);
		}
		if (err != PM_OK && err != PM_ERR_NOENT) {
			return err;
		}
	}
	return PM_OK;
}

/* Is the message still in the selected folder? 1, 0 or an error. */
static int
still_there(pm_imap *im, unsigned long uid)
{
	pm_imap_flag f;
	unsigned long over;
	int n, err;

	err = pm_imap_flags(im, uid, uid, &f, 1, &n, &over);
	if (err != PM_OK) {
		return err;
	}
	return n > 0 || over > 0;
}

/*
 * The folder can't be selected (gone or renamed): each of its entries
 * counts a refusal, and goes after PM_QUEUE_TRIES.
 */
static int
refuse(pm_queue *q, pm_cache *c, const char *folder)
{
	int i, gave;

	gave = 0;

	i = 0;
	while (i < q->n) {
		if (strcmp(q->e[i].folder, folder) == 0
			&& ++ q->e[i].tries >= PM_QUEUE_TRIES)
		{
			memmove(&q->e[i], &q->e[i + 1], sizeof q->e[0] * (unsigned long)(q->n - i - 1));
			q->n --;
			gave = 1;
		} else {
			i ++;
		}
	}
	if (gave && c != NULL) {
		pm_cache_refetch(c, folder);
	}
	return save(q);
}

int
pm_queue_send(pm_queue *q, pm_imap *im, pm_cache *c, const char *folder,
	unsigned long uid, int *sent)
{
	pm_queue_ent *e;
	int i, err, there, drop, changed, gave, total, done;

	*sent = 0;
	changed = 0;
	gave = 0;
	err = PM_OK;
	total = 0;
	for (i = 0; i < q->n; i ++) {
		if (strcmp(q->e[i].folder, folder) == 0 && (uid == 0 || q->e[i].uid == uid)) {
			total ++;
		}
	}
	done = 0;
	i = 0;
	while (i < q->n) {
		e = &q->e[i];
		if (strcmp(e->folder, folder) != 0 || (uid != 0 && e->uid != uid)) {
			i ++;
			continue;
		}
		done ++;
		if (pm_prog(PM_PROG_COUNT, (unsigned long)done, (unsigned long)total)) {
			err = PM_ERR_CANCEL;
			break;
		}
		drop = 1;
		err = PM_OK;
		if (e->op == PM_Q_TRASH || e->op == PM_Q_ARCHIVE) {
			err = pm_imap_specials(im);
			if (err != PM_OK && err != PM_ERR_IMAP_NO && err != PM_ERR_IMAP_BAD) {
				break;
			}
		}
		if (err == PM_OK && e->op == PM_Q_ARCHIVE && im->allmail[0] == 0) {
			/* The server has nowhere to archive to: back in the list. */
			gave = 1;
		} else if (e->uidvalidity == im->uidvalidity && (e->op == PM_Q_SEEN
			|| e->op == PM_Q_UNSEEN
			|| strcmp(folder, e->op == PM_Q_LABEL ? e->dest
				: e->op == PM_Q_TRASH ? im->trash : im->allmail) != 0))
		{
			/*
			 * Above, nothing to do for archive in the archive, delete in
			 * Trash or a label in its own folder.
			 */
			if (err != PM_OK) {
				/* A refused LIST counts as a refusal of this one. */
			} else if (e->op == PM_Q_SEEN) {
				err = pm_imap_seen(im, e->uid);
			} else if (e->op == PM_Q_UNSEEN) {
				err = pm_imap_unseen(im, e->uid);
			} else if (e->op == PM_Q_LABEL) {
				err = pm_imap_copy(im, e->uid, e->dest);
			} else if (e->op == PM_Q_TRASH) {
				err = pm_imap_trash(im, e->uid);
			} else {
				err = pm_imap_archive(im, e->uid);
			}
			if (err == PM_OK) {
				(*sent) ++;
			} else if (err == PM_ERR_IMAP_NO || err == PM_ERR_IMAP_BAD) {
				there = still_there(im, e->uid);
				if (there < 0) {
					err = there;
					break;
				}
				if (there && e->tries + 1 < PM_QUEUE_TRIES) {
					e->tries ++;
					drop = 0;
				} else if (there && e->op != PM_Q_LABEL) {
					/* The message comes back to the list; a label leaves it there anyway. */
					gave = 1;
				} else if (there) {
					note(q->lost, sizeof q->lost, e->dest);
					note(q->lost_text, sizeof q->lost_text, im->text);
				}
				changed = 1;
				err = PM_OK;
			} else {
				break;
			}
		} else if (e->uidvalidity != im->uidvalidity) {
			gave = 1;
		}
		if (err == PM_ERR_IMAP_NO || err == PM_ERR_IMAP_BAD) {
			err = PM_OK;   /* a refused LIST, for an entry dropped anyway */
		}
		if (drop) {
			/* Its refetch first, so a reset after the save can't lose it. */
			if (gave && c != NULL) {
				pm_cache_refetch(c, folder);
			}
			gave = 0;
			memmove(e, e + 1, sizeof *e * (unsigned long)(q->n - i - 1));
			q->n --;
			/* Saved at once, so a reset mid-run doesn't send it again. */
			err = save(q);
			if (err != PM_OK) {
				changed = 1;
				break;
			}
			changed = 0;
		} else {
			i ++;
		}
	}
	if (changed) {
		int serr = save(q);

		if (err == PM_OK) {
			err = serr;
		}
	}
	return err;
}

int
pm_queue_send_others(pm_queue *q, pm_imap *im, pm_cache *c, const char *skip,
	int *sent)
{
	char folder[PM_CACHE_NAME];
	int i, j, n, err, dup;

	*sent = 0;
	i = 0;
	while (i < q->n) {
		dup = strcmp(q->e[i].folder, skip) == 0;
		for (j = 0; j < i && !dup; j ++) {
			dup = strcmp(q->e[j].folder, q->e[i].folder) == 0;
		}
		if (dup) {
			i ++;
			continue;
		}
		strcpy(folder, q->e[i].folder);
		err = pm_imap_select(im, folder);
		if (err == PM_OK) {
			err = pm_queue_send(q, im, c, folder, 0, &n);
			*sent += n;
		} else if (err == PM_ERR_NOMAILBOX || err == PM_ERR_PARAM) {
			err = refuse(q, c, folder);
		}
		if (err != PM_OK) {
			return err;
		}
		/* Past what's left of this folder; later ones of it are dups now. */
		while (i < q->n && strcmp(q->e[i].folder, folder) == 0) {
			i ++;
		}
	}
	return PM_OK;
}
